#include "app_ota_sched.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

static char sched_line[160];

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

static void sched_logf(const app_ota_sched_io_t *io, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (io->log_line == NULL) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(sched_line, sizeof(sched_line), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    io->log_line(io->ctx, sched_line);
}

int app_ota_sched_run(const app_ota_job_t *job, const app_ota_sched_io_t *io)
{
    uint8_t node_id;

    if (job == NULL || io == NULL || io->tx_node == NULL ||
        io->preflight == NULL || io->verify_node == NULL ||
        io->log_line == NULL || job->node_mask == 0U ||
        (job->node_mask & (uint8_t)~OTA_PROTO_NODE_MASK_ALL) != 0U) {
        return APP_OTA_SCHED_ERR_PARAM;
    }

    if (io->preflight(io->ctx, job->node_mask,
                      APP_OTA_PREFLIGHT_TIMEOUT_MS) != 0) {
        sched_logf(io, "[OTA] DONE err=preflight nodes=%s\r\n",
                   ota_proto_node_mask_name(job->node_mask));
        return APP_OTA_SCHED_ERR_PREFLIGHT;
    }

    for (node_id = APP_OTA_NODE_A_ID; node_id <= APP_OTA_NODE_B_ID; node_id++) {
        int ret;
        uint8_t bit = ota_proto_node_mask(node_id);

        if ((job->node_mask & bit) == 0U) {
            continue;
        }

        ret = io->tx_node(io->ctx, job, node_id);
        if (ret != APP_OTA_TX_OK) {
            if (ret == APP_OTA_TX_ERR_ABORTED) {
                sched_logf(io, "[OTA] DONE err=aborted node=%c\r\n",
                           node_char(node_id));
            } else {
                sched_logf(io, "[OTA] DONE err=tx node=%c\r\n",
                           node_char(node_id));
            }
            return (ret == APP_OTA_TX_ERR_ABORTED)
                       ? APP_OTA_SCHED_ERR_ABORTED
                       : APP_OTA_SCHED_ERR_TX;
        }

        ret = io->verify_node(io->ctx, node_id, job->ver_major,
                              job->ver_minor, job->ver_patch,
                              APP_OTA_VERIFY_TIMEOUT_MS);
        if (ret != 0) {
            sched_logf(io, "[OTA] DONE err=verify node=%c\r\n",
                       node_char(node_id));
            return APP_OTA_SCHED_ERR_VERIFY;
        }
        sched_logf(io, "[OTA] NODE %c DONE ok ver=v%u.%u.%u\r\n",
                   node_char(node_id), (unsigned int)job->ver_major,
                   (unsigned int)job->ver_minor,
                   (unsigned int)job->ver_patch);
    }

    sched_logf(io, "[OTA] DONE ok nodes=%s\r\n",
               ota_proto_node_mask_name(job->node_mask));
    return APP_OTA_SCHED_OK;
}
