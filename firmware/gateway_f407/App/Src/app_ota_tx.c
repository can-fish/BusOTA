#include "app_ota_tx.h"

#include "ota_proto.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static void tx_logf(const app_ota_tx_io_t *io, const char *fmt, ...)
{
    /* 仅 ota_sched 任务调用，用静态缓冲区降低 1KB 任务栈压力 */
    static char line[160];
    va_list ap;
    int n;

    if (io->log_line == NULL) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    io->log_line(io->ctx, line);
}

static const char *err_name(uint8_t err)
{
    switch (err) {
    case OTA_PROTO_ERR_OK:
        return "ok";
    case OTA_PROTO_ERR_BUSY:
        return "busy";
    case OTA_PROTO_ERR_BAD_PARAM:
        return "bad_param";
    case OTA_PROTO_ERR_FLASH:
        return "flash";
    case OTA_PROTO_ERR_SEQ:
        return "seq";
    case OTA_PROTO_ERR_CRC:
        return "crc";
    case OTA_PROTO_ERR_VECTOR:
        return "vector";
    case OTA_PROTO_ERR_META:
        return "meta";
    case OTA_PROTO_ERR_ABORT:
        return "abort";
    case OTA_PROTO_ERR_IDLE:
        return "idle";
    default:
        return "unknown";
    }
}

static char node_char(uint8_t node_id)
{
    if (node_id == APP_OTA_NODE_A_ID) {
        return 'A';
    }
    if (node_id == APP_OTA_NODE_B_ID) {
        return 'B';
    }
    return '?';
}

static int tx_fail(const app_ota_tx_io_t *io, uint8_t node_id,
                   const char *reason, int code)
{
    tx_logf(io, "[OTA] TX err node=%c err=%s\r\n", node_char(node_id), reason);
    return code;
}

static int get_ids(uint8_t node_id, uint32_t *ctrl_id, uint32_t *data_id, uint32_t *ack_id)
{
    uint32_t id;

    if (ota_proto_can_id(node_id, OTA_PROTO_CAN_TYPE_CTRL, &id) != 0) {
        return -1;
    }
    if (ctrl_id != NULL) {
        *ctrl_id = id;
    }
    if (ota_proto_can_id(node_id, OTA_PROTO_CAN_TYPE_DATA, &id) != 0) {
        return -1;
    }
    if (data_id != NULL) {
        *data_id = id;
    }
    if (ota_proto_can_id(node_id, OTA_PROTO_CAN_TYPE_ACK, &id) != 0) {
        return -1;
    }
    if (ack_id != NULL) {
        *ack_id = id;
    }
    return 0;
}

static int send_ctrl(const app_ota_tx_io_t *io, uint8_t node_id, uint8_t cmd,
                     const app_ota_job_t *job)
{
    ota_proto_ctrl_t ctrl;
    can_frame_t frame;
    uint32_t ctrl_id;

    if (get_ids(node_id, &ctrl_id, NULL, NULL) != 0) {
        return -1;
    }
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.cmd = cmd;
    if (cmd == OTA_PROTO_CMD_START) {
        ctrl.size = (uint16_t)job->size;
        ctrl.crc16 = job->crc16;
        ctrl.ver_major = job->ver_major;
        ctrl.ver_minor = job->ver_minor;
        ctrl.ver_patch = job->ver_patch;
    }
    memset(&frame, 0, sizeof(frame));
    frame.id = ctrl_id;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    if (ota_proto_encode_ctrl(&ctrl, frame.data) != 0) {
        return -1;
    }
    return io->send_frame(io->ctx, &frame);
}

static int send_data(const app_ota_tx_io_t *io, uint8_t node_id, uint16_t seq,
                     const app_ota_job_t *job)
{
    ota_proto_data_t data;
    can_frame_t frame;
    uint32_t data_id;

    if (get_ids(node_id, NULL, &data_id, NULL) != 0) {
        return -1;
    }
    if (ota_proto_make_data_frame(seq, job->image, job->size, &data) != 0) {
        return -1;
    }
    memset(&frame, 0, sizeof(frame));
    frame.id = data_id;
    frame.dlc = OTA_PROTO_FRAME_DLC;
    if (ota_proto_encode_data(&data, frame.data) != 0) {
        return -1;
    }
    return io->send_frame(io->ctx, &frame);
}

/* 等待下一帧合法 ACK；返回 1 收到、0 超时、<0 传输错误 */
static int wait_ack(const app_ota_tx_io_t *io, uint8_t node_id, uint32_t timeout_ms,
                    ota_proto_ack_t *out)
{
    uint32_t ack_id;
    uint32_t start;

    if (get_ids(node_id, NULL, NULL, &ack_id) != 0 || io->now_ms == NULL) {
        return -1;
    }
    start = io->now_ms(io->ctx);
    for (;;) {
        uint32_t now = io->now_ms(io->ctx);
        uint32_t elapsed = now - start;
        uint32_t remaining;
        can_frame_t frame;
        ota_proto_ack_t ack;
        int r;

        if ((int32_t)elapsed >= (int32_t)timeout_ms) {
            return 0;
        }
        remaining = timeout_ms - elapsed;
        r = io->recv_frame(io->ctx, &frame, remaining);
        if (r < 0) {
            return -1;
        }
        if (r == 0) {
            return 0;
        }
        if (frame.id != ack_id) {
            continue;
        }
        if (ota_proto_decode_ack(frame.data, frame.dlc, &ack) != 0) {
            continue;
        }
        *out = ack;
        return 1;
    }
}

/* END 后等待 DONE 帧，期间忽略残留 ACK/NACK（重复帧的滞后确认） */
static int wait_done(const app_ota_tx_io_t *io, uint8_t node_id, uint32_t timeout_ms,
                     ota_proto_ack_t *out)
{
    uint32_t ack_id;
    uint32_t start;

    if (get_ids(node_id, NULL, NULL, &ack_id) != 0 || io->now_ms == NULL) {
        return -1;
    }
    start = io->now_ms(io->ctx);
    for (;;) {
        uint32_t now = io->now_ms(io->ctx);
        uint32_t elapsed = now - start;
        uint32_t remaining;
        can_frame_t frame;
        ota_proto_ack_t ack;
        int r;

        if ((int32_t)elapsed >= (int32_t)timeout_ms) {
            return 0;
        }
        remaining = timeout_ms - elapsed;
        r = io->recv_frame(io->ctx, &frame, remaining);
        if (r < 0) {
            return -1;
        }
        if (r == 0) {
            return 0;
        }
        if (frame.id != ack_id) {
            continue;
        }
        if (ota_proto_decode_ack(frame.data, frame.dlc, &ack) != 0) {
            continue;
        }
        if (ack.type == OTA_PROTO_ACK_DONE) {
            *out = ack;
            return 1;
        }
    }
}

static int abort_requested(const app_ota_tx_io_t *io)
{
    if (io->abort_requested == NULL) {
        return 0;
    }
    return io->abort_requested(io->ctx) != 0 ? 1 : 0;
}

int app_ota_tx_run_node(const app_ota_job_t *job, uint8_t node_id,
                        const app_ota_tx_io_t *io)
{
    uint32_t ctrl_id;
    uint32_t data_id;
    uint32_t ack_id;
    uint16_t total;
    uint16_t base = 0U;
    uint16_t next = 0U;
    int retries = 0;
    int started = 0;
    uint32_t last_decile = 0xFFFFFFFFU;
    int attempt;
    ota_proto_ack_t ack;

    if (job == NULL || io == NULL || job->image == NULL ||
        io->send_frame == NULL || io->recv_frame == NULL ||
        io->log_line == NULL || io->now_ms == NULL) {
        return APP_OTA_TX_ERR_PARAM;
    }
    if (get_ids(node_id, &ctrl_id, &data_id, &ack_id) != 0) {
        return APP_OTA_TX_ERR_PARAM;
    }
    total = ota_proto_frame_count(job->size);
    if (total == 0U) {
        return APP_OTA_TX_ERR_PARAM;
    }
    (void)ctrl_id;
    (void)data_id;
    (void)ack_id;

    if (io->flush_acks != NULL) {
        io->flush_acks(io->ctx);
    }
    tx_logf(io, "[OTA] TX begin node=%c size=%lu crc=0x%04X ver=v%u.%u.%u\r\n",
            node_char(node_id),
            (unsigned long)job->size, (unsigned int)job->crc16,
            (unsigned int)job->ver_major, (unsigned int)job->ver_minor,
            (unsigned int)job->ver_patch);

    /* START 握手 */
    for (attempt = 0; attempt <= (int)OTA_PROTO_MAX_RETRIES; attempt++) {
        int wr;
        if (abort_requested(io) != 0) {
            return tx_fail(io, node_id, "aborted", APP_OTA_TX_ERR_ABORTED);
        }
        if (send_ctrl(io, node_id, OTA_PROTO_CMD_START, job) != 0) {
            return tx_fail(io, node_id, "send", APP_OTA_TX_ERR_SEND);
        }
        wr = wait_ack(io, node_id, APP_OTA_START_TIMEOUT_MS, &ack);
        if (wr < 0) {
            return tx_fail(io, node_id, "send", APP_OTA_TX_ERR_SEND);
        }
        if (wr > 0 && ack.type == OTA_PROTO_ACK_ACK &&
            ack.err == (uint8_t)OTA_PROTO_ERR_OK) {
            started = 1;
            break;
        }
        if (wr > 0 && ack.type == OTA_PROTO_ACK_NACK) {
            return tx_fail(io, node_id, err_name(ack.err), APP_OTA_TX_ERR_START);
        }
    }
    if (started == 0) {
        return tx_fail(io, node_id, "start_timeout", APP_OTA_TX_ERR_START);
    }

    /* 数据窗口：窗口大小 8，逐帧 ACK 推进 base；NACK/超时从 base 重发 */
    while (base < total) {
        int wr;

        if (abort_requested(io) != 0) {
            (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
            return tx_fail(io, node_id, "aborted", APP_OTA_TX_ERR_ABORTED);
        }
        while (next < total && next < (uint16_t)(base + OTA_PROTO_WINDOW_SIZE)) {
            if (send_data(io, node_id, next, job) != 0) {
                (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
                return tx_fail(io, node_id, "send", APP_OTA_TX_ERR_SEND);
            }
            next++;
        }

        wr = wait_ack(io, node_id, OTA_PROTO_ACK_TIMEOUT_MS, &ack);
        if (wr < 0) {
            (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
            return tx_fail(io, node_id, "send", APP_OTA_TX_ERR_SEND);
        }
        if (wr == 0) {
            retries++;
            if (retries > (int)OTA_PROTO_MAX_RETRIES) {
                (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
                return tx_fail(io, node_id, "ack_timeout", APP_OTA_TX_ERR_DATA);
            }
            if (io->flush_acks != NULL) {
                io->flush_acks(io->ctx);
            }
            next = base;
            tx_logf(io, "[OTA] ACK timeout node=%c retry=%d base=%u\r\n",
                    node_char(node_id), retries, (unsigned int)base);
            continue;
        }
        if (ack.type == OTA_PROTO_ACK_ACK) {
            if (ack.seq < total) {
                uint16_t new_base = (uint16_t)(ack.seq + 1U);
                if (new_base > base) {
                    base = new_base;
                    retries = 0;
                }
            }
        } else if (ack.type == OTA_PROTO_ACK_NACK) {
            if (ack.err == (uint8_t)OTA_PROTO_ERR_IDLE ||
                ack.err == (uint8_t)OTA_PROTO_ERR_BUSY) {
                return tx_fail(io, node_id, err_name(ack.err), APP_OTA_TX_ERR_DATA);
            }
            retries++;
            if (retries > (int)OTA_PROTO_MAX_RETRIES) {
                (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
                return tx_fail(io, node_id, err_name(ack.err), APP_OTA_TX_ERR_DATA);
            }
            if (io->flush_acks != NULL) {
                io->flush_acks(io->ctx);
            }
            if (ack.seq < total) {
                base = ack.seq;
                next = ack.seq;
            } else {
                next = base;
            }
            tx_logf(io, "[OTA] NACK node=%c err=%s expected=%u retry=%d\r\n",
                    node_char(node_id), err_name(ack.err), (unsigned int)ack.seq,
                    retries);
        } else {
            (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
            return tx_fail(io, node_id, "protocol", APP_OTA_TX_ERR_DATA);
        }

        if (base > 0U) {
            uint32_t decile = ((uint32_t)base * 10U) / (uint32_t)total;
            if (decile != last_decile) {
                last_decile = decile;
                tx_logf(io, "[OTA] progress node=%c %u/%u\r\n",
                        node_char(node_id), (unsigned int)base,
                        (unsigned int)total);
            }
        }
    }

    if (abort_requested(io) != 0) {
        (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
        return tx_fail(io, node_id, "aborted", APP_OTA_TX_ERR_ABORTED);
    }
    if (io->flush_acks != NULL) {
        io->flush_acks(io->ctx);
    }
    if (send_ctrl(io, node_id, OTA_PROTO_CMD_END, job) != 0) {
        return tx_fail(io, node_id, "send", APP_OTA_TX_ERR_SEND);
    }
    {
        int wr = wait_done(io, node_id, APP_OTA_END_TIMEOUT_MS, &ack);
        if (wr <= 0) {
            return tx_fail(io, node_id, "end_timeout", APP_OTA_TX_ERR_END);
        }
        if (ack.err != (uint8_t)OTA_PROTO_ERR_OK) {
            return tx_fail(io, node_id, err_name(ack.err), APP_OTA_TX_ERR_END);
        }
    }
    tx_logf(io, "[OTA] TX ok node=%c\r\n", node_char(node_id));
    return APP_OTA_TX_OK;
}
