#include "app_ota_rx.h"

#include "crc16.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static void rx_emit(app_ota_rx_t *rx, const char *fmt, ...)
{
    /* 仅 uart_rx 任务调用，用静态缓冲区降低 1KB 任务栈压力 */
    static char line[160];
    va_list ap;
    int n;

    if (rx->io.emit_line == NULL) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    rx->io.emit_line(rx->io.ctx, line);
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static int parse_u32(const char *s, uint32_t base, uint32_t *out, const char **end)
{
    uint32_t value = 0U;
    uint32_t digits = 0U;

    while (*s != '\0') {
        uint32_t d;
        if (*s >= '0' && *s <= '9') {
            d = (uint32_t)(*s - '0');
        } else if (base == 16U && *s >= 'a' && *s <= 'f') {
            d = (uint32_t)(*s - 'a' + 10);
        } else if (base == 16U && *s >= 'A' && *s <= 'F') {
            d = (uint32_t)(*s - 'A' + 10);
        } else {
            break;
        }
        if (d >= base) {
            break;
        }
        if (value > ((0xFFFFFFFFU - d) / base)) {
            return -1;
        }
        value = value * base + d;
        digits++;
        s++;
    }
    if (digits == 0U) {
        return -1;
    }
    *out = value;
    if (end != NULL) {
        *end = s;
    }
    return 0;
}

static int parse_version(const char *s, uint8_t ver[3], const char **end)
{
    uint32_t v;
    uint32_t i;
    const char *p = s;

    for (i = 0U; i < 3U; i++) {
        if (parse_u32(p, 10U, &v, &p) != 0 || v > 255U) {
            return -1;
        }
        ver[i] = (uint8_t)v;
        if (i < 2U) {
            if (*p != '.') {
                return -1;
            }
            p++;
        }
    }
    if (*end != NULL) {
        *end = p;
    }
    return 0;
}

static int match_cmd(const char *line, const char *cmd, const char **rest)
{
    size_t n = strlen(cmd);

    if (strncmp(line, cmd, n) != 0) {
        return 0;
    }
    if (line[n] != '\0' && line[n] != ' ') {
        return 0;
    }
    *rest = line + n;
    while (**rest == ' ') {
        (*rest)++;
    }
    return 1;
}

static void handle_begin(app_ota_rx_t *rx, const char *rest)
{
    const char *p = rest;
    uint8_t node_mask = 0U;
    uint32_t size = 0U;
    uint32_t crc = 0U;
    uint8_t ver[3] = {0U, 0U, 0U};
    uint32_t seen = 0U;

    if (rx->receiving != 0U || rx->tx_busy != 0U) {
        rx_emit(rx, "[OTA] BEGIN err=busy\r\n");
        return;
    }

    while (*p != '\0') {
        while (*p == ' ') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (strncmp(p, "node=", 5) == 0 && *(p + 5) != '\0') {
            char c0 = *(p + 5);
            char c1 = *(p + 6);
            if ((c0 == 'A' || c0 == 'a') && (c1 == 'B' || c1 == 'b')) {
                node_mask = OTA_PROTO_NODE_MASK_ALL;
                p += 7;
            } else if (c0 == 'A' || c0 == 'a') {
                node_mask = OTA_PROTO_NODE_MASK_A;
                p += 6;
            } else if (c0 == 'B' || c0 == 'b') {
                node_mask = OTA_PROTO_NODE_MASK_B;
                p += 6;
            } else {
                rx_emit(rx, "[OTA] BEGIN err=bad_param\r\n");
                return;
            }
            seen |= 1U;
        } else if (strncmp(p, "size=", 5) == 0) {
            p += 5;
            if (parse_u32(p, 10U, &size, &p) != 0) {
                rx_emit(rx, "[OTA] BEGIN err=bad_param\r\n");
                return;
            }
            seen |= 2U;
        } else if (strncmp(p, "crc=", 4) == 0) {
            p += 4;
            if (*p == '0' && (*(p + 1) == 'x' || *(p + 1) == 'X')) {
                p += 2;
            }
            if (parse_u32(p, 16U, &crc, &p) != 0 || crc > 0xFFFFU) {
                rx_emit(rx, "[OTA] BEGIN err=bad_param\r\n");
                return;
            }
            seen |= 4U;
        } else if (strncmp(p, "ver=", 4) == 0) {
            p += 4;
            if (parse_version(p, ver, &p) != 0) {
                rx_emit(rx, "[OTA] BEGIN err=bad_param\r\n");
                return;
            }
            seen |= 8U;
        } else {
            rx_emit(rx, "[OTA] BEGIN err=bad_param\r\n");
            return;
        }
        if (*p != '\0' && *p != ' ') {
            rx_emit(rx, "[OTA] BEGIN err=bad_param\r\n");
            return;
        }
    }

    if (seen != 0x0FU || size == 0U || size > rx->image_capacity ||
        size > OTA_PROTO_MAX_IMAGE_SIZE) {
        rx_emit(rx, "[OTA] BEGIN err=bad_param\r\n");
        return;
    }
    if (node_mask == 0U ||
        (node_mask & (uint8_t)~OTA_PROTO_NODE_MASK_ALL) != 0U) {
        rx_emit(rx, "[OTA] BEGIN err=bad_node\r\n");
        return;
    }

    rx->expected_node_mask = node_mask;
    rx->expected_size = size;
    rx->expected_crc = (uint16_t)crc;
    rx->ver_major = ver[0];
    rx->ver_minor = ver[1];
    rx->ver_patch = ver[2];
    rx->next_seq = 0U;
    rx->received_bytes = 0U;
    rx->receiving = 1U;
    rx_emit(rx, "[OTA] BEGIN ok node=%s size=%lu crc=0x%04X ver=%u.%u.%u\r\n",
            ota_proto_node_mask_name(node_mask),
            (unsigned long)size, (unsigned int)rx->expected_crc,
            (unsigned int)ver[0], (unsigned int)ver[1], (unsigned int)ver[2]);
}

static void handle_data(app_ota_rx_t *rx, const char *rest)
{
    const char *p = rest;
    const char *hex = NULL;
    uint32_t seq = 0U;
    uint32_t hex_len = 0U;
    uint8_t seen_seq = 0U;
    uint32_t len;
    uint32_t i;

    while (*p != '\0') {
        while (*p == ' ') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (strncmp(p, "seq=", 4) == 0) {
            p += 4;
            if (parse_u32(p, 10U, &seq, &p) != 0 || seq > 0xFFFFU) {
                rx_emit(rx, "[OTA] DATA err=bad_param\r\n");
                return;
            }
            seen_seq = 1U;
        } else if (strncmp(p, "hex=", 4) == 0) {
            p += 4;
            hex = p;
            while (*p != '\0' && *p != ' ') {
                p++;
            }
            hex_len = (uint32_t)(p - hex);
        } else {
            rx_emit(rx, "[OTA] DATA err=bad_param\r\n");
            return;
        }
        if (*p != '\0' && *p != ' ') {
            rx_emit(rx, "[OTA] DATA err=bad_param\r\n");
            return;
        }
    }

    if (seen_seq == 0U || hex == NULL || hex_len == 0U || (hex_len & 1U) != 0U ||
        hex_len > (APP_OTA_RX_CHUNK_MAX * 2U)) {
        rx_emit(rx, "[OTA] DATA seq=%lu err=bad_param\r\n", (unsigned long)seq);
        return;
    }
    if (rx->receiving == 0U) {
        rx_emit(rx, "[OTA] DATA seq=%lu err=idle\r\n", (unsigned long)seq);
        return;
    }
    len = hex_len / 2U;

    if (seq < (uint32_t)rx->next_seq) {
        /* 重复块：网关已收到并缓存，幂等回 ok（工具重发同一行时使用） */
        rx_emit(rx, "[OTA] DATA seq=%lu ok\r\n", (unsigned long)seq);
        return;
    }
    if (seq > (uint32_t)rx->next_seq) {
        rx_emit(rx, "[OTA] DATA seq=%lu err=seq\r\n", (unsigned long)seq);
        return;
    }
    if (len > (rx->expected_size - rx->received_bytes) ||
        rx->received_bytes + len > rx->image_capacity) {
        rx_emit(rx, "[OTA] DATA seq=%lu err=size\r\n", (unsigned long)seq);
        return;
    }
    for (i = 0U; i < len; i++) {
        int hi = hex_value(hex[i * 2U]);
        int lo = hex_value(hex[i * 2U + 1U]);
        if (hi < 0 || lo < 0) {
            rx_emit(rx, "[OTA] DATA seq=%lu err=hex\r\n", (unsigned long)seq);
            return;
        }
        rx->image[rx->received_bytes + i] = (uint8_t)((hi << 4) | lo);
    }
    rx->received_bytes += len;
    rx->next_seq++;
    rx_emit(rx, "[OTA] DATA seq=%lu ok\r\n", (unsigned long)seq);
}

static void handle_end(app_ota_rx_t *rx)
{
    uint16_t crc;
    app_ota_job_t job;

    if (rx->receiving == 0U) {
        rx_emit(rx, "[OTA] END err=idle\r\n");
        return;
    }
    if (rx->received_bytes != rx->expected_size) {
        rx->receiving = 0U;
        rx_emit(rx, "[OTA] END err=size\r\n");
        return;
    }
    crc = crc16_ccitt(rx->image, (uint16_t)rx->expected_size);
    if (crc != rx->expected_crc) {
        rx->receiving = 0U;
        rx_emit(rx, "[OTA] END err=crc\r\n");
        return;
    }

    job.node_mask = rx->expected_node_mask;
    job.size = rx->expected_size;
    job.crc16 = rx->expected_crc;
    job.ver_major = rx->ver_major;
    job.ver_minor = rx->ver_minor;
    job.ver_patch = rx->ver_patch;
    job.image = rx->image;

    rx->tx_busy = 1U;
    if (rx->io.submit_job == NULL || rx->io.submit_job(rx->io.ctx, &job) != 0) {
        rx->tx_busy = 0U;
        rx->receiving = 0U;
        rx_emit(rx, "[OTA] END err=busy\r\n");
        return;
    }
    rx->receiving = 0U;
    rx_emit(rx, "[OTA] END ok size=%lu crc=0x%04X\r\n",
            (unsigned long)rx->expected_size, (unsigned int)rx->expected_crc);
}

int app_ota_rx_process_line(app_ota_rx_t *rx, const char *line, uint32_t now_ms)
{
    const char *rest;

    (void)now_ms;
    if (rx == NULL || line == NULL || line[0] == '\0') {
        return 0;
    }

    if (match_cmd(line, "OTA_BEGIN", &rest)) {
        handle_begin(rx, rest);
    } else if (match_cmd(line, "OTA_DATA", &rest)) {
        handle_data(rx, rest);
    } else if (match_cmd(line, "OTA_END", &rest)) {
        handle_end(rx);
    } else if (match_cmd(line, "OTA_ABORT", &rest)) {
        if (rx->receiving != 0U) {
            rx->receiving = 0U;
        }
        if (rx->tx_busy != 0U) {
            rx->abort_request = 1U;
        }
        rx_emit(rx, "[OTA] ABORT ok\r\n");
    } else if (match_cmd(line, "OTA_STATUS", &rest)) {
        rx_emit(rx, "[OTA] STATUS rx=%u tx_busy=%u nodes=%s\r\n",
                (unsigned int)rx->receiving, (unsigned int)rx->tx_busy,
                ota_proto_node_mask_name(rx->expected_node_mask));
    } else {
        rx_emit(rx, "[OTA] ERR unknown_cmd\r\n");
    }
    return 0;
}

void app_ota_rx_init(app_ota_rx_t *rx, uint8_t *image, uint32_t image_capacity,
                     const app_ota_rx_io_t *io)
{
    if (rx == NULL) {
        return;
    }
    memset(rx, 0, sizeof(*rx));
    rx->image = image;
    rx->image_capacity = image_capacity;
    if (io != NULL) {
        rx->io = *io;
    }
}

void app_ota_rx_feed_byte(app_ota_rx_t *rx, uint8_t byte, uint32_t now_ms)
{
    if (rx == NULL) {
        return;
    }
    if (byte == '\n') {
        if (rx->line_overflow != 0U) {
            rx->line_overflow = 0U;
            rx->line_len = 0U;
            rx_emit(rx, "[OTA] ERR line_too_long\r\n");
            return;
        }
        if (rx->line_len > 0U && rx->line[rx->line_len - 1U] == '\r') {
            rx->line_len--;
        }
        if (rx->line_len > 0U) {
            rx->line[rx->line_len] = '\0';
            (void)app_ota_rx_process_line(rx, rx->line, now_ms);
        }
        rx->line_len = 0U;
        return;
    }
    if (rx->line_overflow != 0U) {
        return;
    }
    if (rx->line_len == 0U) {
        rx->line_start_ms = now_ms;
    }
    if (rx->line_len >= (APP_OTA_RX_LINE_MAX - 1U)) {
        rx->line_overflow = 1U;
        rx->line_len = 0U;
        return;
    }
    rx->line[rx->line_len++] = (char)byte;
}

void app_ota_rx_poll(app_ota_rx_t *rx, uint32_t now_ms)
{
    if (rx == NULL) {
        return;
    }
    if ((rx->line_len > 0U || rx->line_overflow != 0U) &&
        (int32_t)(now_ms - rx->line_start_ms) >= (int32_t)APP_OTA_RX_LINE_TIMEOUT_MS) {
        rx->line_len = 0U;
        rx->line_overflow = 0U;
        rx_emit(rx, "[OTA] ERR line_timeout\r\n");
    }
}

void app_ota_rx_tx_finished(app_ota_rx_t *rx)
{
    if (rx == NULL) {
        return;
    }
    rx->abort_request = 0U;
    rx->tx_busy = 0U;
}

int app_ota_rx_abort_requested(const app_ota_rx_t *rx)
{
    if (rx == NULL) {
        return 0;
    }
    return rx->abort_request != 0U ? 1 : 0;
}
