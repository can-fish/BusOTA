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

static void report_progress(const app_ota_tx_io_t *io, uint8_t node_id,
                            uint16_t base, uint16_t total,
                            uint32_t *last_percent)
{
    uint32_t percent;

    if (io->progress == NULL || last_percent == NULL || total == 0U) {
        return;
    }
    percent = ((uint32_t)base * 100U) / (uint32_t)total;
    if (percent > 100U) {
        percent = 100U;
    }
    if (percent == *last_percent) {
        return;
    }
    *last_percent = percent;
    io->progress(io->ctx, node_id, (uint8_t)percent);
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

static int target_confirmed(const app_ota_tx_io_t *io, const app_ota_job_t *job,
                            uint8_t node_id)
{
    if (io->target_confirmed == NULL) {
        return 0;
    }
    return io->target_confirmed(io->ctx, node_id, job->ver_major,
                                job->ver_minor, job->ver_patch) != 0 ? 1 : 0;
}

static void flush_link(const app_ota_tx_io_t *io)
{
    if (io->flush_tx != NULL) {
        io->flush_tx(io->ctx);
    }
    if (io->flush_acks != NULL) {
        io->flush_acks(io->ctx);
    }
}

/* 等待链路探测间隔；期间收到的残留帧直接丢弃 */
static void link_wait(const app_ota_tx_io_t *io, uint32_t ms)
{
    uint32_t start = io->now_ms(io->ctx);

    while ((uint32_t)(io->now_ms(io->ctx) - start) < ms) {
        uint32_t elapsed = (uint32_t)(io->now_ms(io->ctx) - start);
        can_frame_t frame;
        int r = io->recv_frame(io->ctx, &frame, ms - elapsed);

        if (r <= 0) {
            break;
        }
    }
}

/* 链路挂起/END 响应丢失后的重连同步：
 * 每 500ms 重发同参数 START，节点在 RECEIVING/PAUSED 下回 ACK(next_seq=expected_seq)，
 * 在 IDLE（节点重启）下回 ACK(0) 触发安全重传。allow_confirm=1 时先看心跳目标版本。 */
static int wait_link_resume(const app_ota_job_t *job, uint8_t node_id,
                            const app_ota_tx_io_t *io, uint16_t total,
                            int allow_confirm, uint16_t *out_next,
                            int *out_confirmed)
{
    uint32_t probes = 0U;

    *out_confirmed = 0;
    for (;;) {
        ota_proto_ack_t ack;
        int wr;

        if (abort_requested(io) != 0) {
            (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
            return tx_fail(io, node_id, "aborted", APP_OTA_TX_ERR_ABORTED);
        }
        if (allow_confirm != 0 && target_confirmed(io, job, node_id) != 0) {
            *out_next = total;
            *out_confirmed = 1;
            return APP_OTA_TX_OK;
        }

        flush_link(io);
        if (send_ctrl(io, node_id, OTA_PROTO_CMD_START, job) != 0) {
            return tx_fail(io, node_id, "send", APP_OTA_TX_ERR_SEND);
        }
        wr = wait_ack(io, node_id, APP_OTA_START_TIMEOUT_MS, &ack);
        if (wr < 0) {
            return tx_fail(io, node_id, "send", APP_OTA_TX_ERR_SEND);
        }
        if (wr > 0) {
            if (ack.type == OTA_PROTO_ACK_ACK &&
                ack.err == (uint8_t)OTA_PROTO_ERR_OK) {
                if (ack.seq > total) {
                    return tx_fail(io, node_id, "protocol", APP_OTA_TX_ERR_DATA);
                }
                if (allow_confirm != 0 && ack.seq == 0U) {
                    /* END 后若节点已复位成新 App，START 会回 0；先等一个心跳周期确认版本，
                     * 避免把已升级成功的节点误当成重启回 0 再刷一遍。 */
                    link_wait(io, APP_OTA_END_CONFIRM_GRACE_MS);
                    if (target_confirmed(io, job, node_id) != 0) {
                        *out_next = total;
                        *out_confirmed = 1;
                        return APP_OTA_TX_OK;
                    }
                }
                *out_next = ack.seq;
                tx_logf(io, "[OTA] RESUME node=%c next_seq=%u/%u\r\n",
                        node_char(node_id), (unsigned int)ack.seq,
                        (unsigned int)total);
                return APP_OTA_TX_OK;
            }
            if (ack.type == OTA_PROTO_ACK_NACK) {
                return tx_fail(io, node_id, err_name(ack.err), APP_OTA_TX_ERR_DATA);
            }
        }

        probes++;
        tx_logf(io, "[OTA] WAIT_LINK node=%c retry=%lu\r\n",
                node_char(node_id), (unsigned long)probes);
        link_wait(io, OTA_PROTO_LINK_PROBE_INTERVAL_MS);
    }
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
    uint32_t last_percent = 0xFFFFFFFFU;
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

    /* START/续传握手：START ACK 的 seq 为节点下一期望帧序号 next_seq */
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
            if (ack.seq > total) {
                return tx_fail(io, node_id, "protocol", APP_OTA_TX_ERR_START);
            }
            base = ack.seq;
            next = base;
            started = 1;
            break;
        }
        if (wr > 0 && ack.type == OTA_PROTO_ACK_NACK) {
            return tx_fail(io, node_id, err_name(ack.err), APP_OTA_TX_ERR_START);
        }
    }
    if (started == 0) {
        int confirmed = 0;
        int ret;

        /* START 阶段无响应不终止任务：可能升级前/刚开始就拔线，进入 WAIT_LINK 探测 */
        tx_logf(io, "[OTA] WAIT_LINK node=%c\r\n", node_char(node_id));
        ret = wait_link_resume(job, node_id, io, total, 0, &base, &confirmed);
        if (ret != APP_OTA_TX_OK) {
            return ret;
        }
        next = base;
    }
    report_progress(io, node_id, base, total, &last_percent);

    /* 数据窗口 + END；断链/END 丢失后可从外层循环重新进入 */
    for (;;) {
        /* 数据窗口：窗口大小 8，逐帧 ACK 推进 base；NACK/超时从 base 重发 */
        while (base < total) {
            int wr;

            if (abort_requested(io) != 0) {
                (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
                return tx_fail(io, node_id, "aborted", APP_OTA_TX_ERR_ABORTED);
            }
            while (next < total &&
                   next < (uint16_t)(base + OTA_PROTO_WINDOW_SIZE)) {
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
                    uint16_t new_base = base;
                    int confirmed = 0;
                    int ret;

                    /* 连续超时视为链路挂起：不发 ABORT，保留任务，START 探测后按节点 next_seq 继续 */
                    tx_logf(io, "[OTA] WAIT_LINK node=%c\r\n", node_char(node_id));
                    ret = wait_link_resume(job, node_id, io, total, 0,
                                           &new_base, &confirmed);
                    if (ret != APP_OTA_TX_OK) {
                        return ret;
                    }
                    base = new_base;
                    next = base;
                    retries = 0;
                    report_progress(io, node_id, base, total,
                                    &last_percent);
                    continue;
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
                    return tx_fail(io, node_id, err_name(ack.err),
                                   APP_OTA_TX_ERR_DATA);
                }
                retries++;
                if (retries > (int)OTA_PROTO_MAX_RETRIES) {
                    (void)send_ctrl(io, node_id, OTA_PROTO_CMD_ABORT, job);
                    return tx_fail(io, node_id, err_name(ack.err),
                                   APP_OTA_TX_ERR_DATA);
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
                        node_char(node_id), err_name(ack.err),
                        (unsigned int)ack.seq, retries);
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
            report_progress(io, node_id, base, total, &last_percent);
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
            if (wr < 0) {
                return tx_fail(io, node_id, "send", APP_OTA_TX_ERR_SEND);
            }
            if (wr == 0) {
                int confirmed = 0;
                uint16_t new_base = base;
                int ret;

                if (target_confirmed(io, job, node_id) != 0) {
                    tx_logf(io, "[OTA] RESUME node=%c target=ok\r\n",
                            node_char(node_id));
                    break;
                }
                tx_logf(io, "[OTA] WAIT_LINK node=%c\r\n", node_char(node_id));
                ret = wait_link_resume(job, node_id, io, total, 1,
                                       &new_base, &confirmed);
                if (ret != APP_OTA_TX_OK) {
                    return ret;
                }
                if (confirmed != 0) {
                    tx_logf(io, "[OTA] RESUME node=%c target=ok\r\n",
                            node_char(node_id));
                    break;
                }
                base = new_base;
                next = base;
                retries = 0;
                continue;
            }
            if (ack.err == (uint8_t)OTA_PROTO_ERR_OK) {
                break;
            }
            if (ack.err == (uint8_t)OTA_PROTO_ERR_IDLE &&
                target_confirmed(io, job, node_id) != 0) {
                tx_logf(io, "[OTA] RESUME node=%c target=ok\r\n",
                        node_char(node_id));
                break;
            }
            return tx_fail(io, node_id, err_name(ack.err), APP_OTA_TX_ERR_END);
        }
    }

    tx_logf(io, "[OTA] TX ok node=%c\r\n", node_char(node_id));
    return APP_OTA_TX_OK;
}
