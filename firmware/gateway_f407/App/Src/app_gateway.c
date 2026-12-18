#include "app_gateway.h"

#include "can_proto.h"
#include "log.h"
#include "version.h"

#include <stddef.h>
#include <string.h>

static app_gateway_node_t nodes[APP_GATEWAY_REMOTE_NODES];
static app_gateway_bus_stat_t bus_stat;
static uint32_t bad_frames;
static uint32_t report_count;
static uint32_t start_ms;
static uint32_t next_report_ms;

static const char *state_name(uint8_t state)
{
    switch (state) {
    case CAN_PROTO_STATE_BOOT:
        return "BOOT";
    case CAN_PROTO_STATE_APP:
        return "APP";
    case CAN_PROTO_STATE_OTA:
        return "OTA";
    case CAN_PROTO_STATE_TRIAL:
        return "TRIAL";
    default:
        return "UNKNOWN";
    }
}

static app_gateway_node_t *find_node(uint8_t node_id)
{
    uint32_t i;

    for (i = 0U; i < APP_GATEWAY_REMOTE_NODES; i++) {
        if (nodes[i].node_id == node_id) {
            return &nodes[i];
        }
    }
    return NULL;
}

void app_gateway_init(uint32_t now_ms)
{
    memset(nodes, 0, sizeof(nodes));
    nodes[0].node_id = BUSOTA_NODE_ID_NODE_A;
    nodes[0].name = "NODE-A";
    nodes[1].node_id = BUSOTA_NODE_ID_NODE_B;
    nodes[1].name = "NODE-B";

    memset(&bus_stat, 0, sizeof(bus_stat));
    bad_frames = 0U;
    report_count = 0U;
    start_ms = now_ms;
    next_report_ms = now_ms + APP_GATEWAY_REPORT_PERIOD_MS;
}

void app_gateway_set_bus_stat(const app_gateway_bus_stat_t *stat)
{
    if (stat != NULL) {
        bus_stat = *stat;
    }
}

void app_gateway_handle_frame(const can_frame_t *frame, uint32_t now_ms)
{
    can_proto_heartbeat_t hb;
    app_gateway_node_t *node;

    if (frame == NULL) {
        return;
    }
    /* W2 只处理 0x100 心跳，其它 ID 留给后续周 */
    if (frame->id != CAN_PROTO_ID_HEARTBEAT) {
        return;
    }

    if (can_proto_decode_heartbeat(frame->data, frame->dlc, &hb) != 0) {
        bad_frames++;
        if (frame->dlc >= 1U) {
            node = find_node(frame->data[0]);
            if (node != NULL) {
                node->bad_count++;
            }
        }
        return;
    }

    node = find_node(hb.node_id);
    if (node == NULL) {
        bad_frames++;
        return;
    }

    if (!node->online) {
        log_printf("[NET] %s ONLINE id=0x%02X ver=v%u.%u.%u state=%s hb=%lu\r\n",
                   node->name,
                   (unsigned int)node->node_id,
                   (unsigned int)hb.fw_major,
                   (unsigned int)hb.fw_minor,
                   (unsigned int)hb.fw_patch,
                   state_name(hb.state),
                   (unsigned long)(node->rx_count + 1U));
    }

    node->seen = 1U;
    node->online = 1U;
    node->fw_major = hb.fw_major;
    node->fw_minor = hb.fw_minor;
    node->fw_patch = hb.fw_patch;
    node->state = hb.state;
    node->last_seq = hb.seq;
    node->last_rx_ms = now_ms;
    node->rx_count++;
}

void app_gateway_poll(uint32_t now_ms)
{
    uint32_t i;

    for (i = 0U; i < APP_GATEWAY_REMOTE_NODES; i++) {
        app_gateway_node_t *node = &nodes[i];

        if (node->online &&
            (int32_t)(now_ms - node->last_rx_ms) >
                (int32_t)APP_GATEWAY_HEARTBEAT_TIMEOUT_MS) {
            node->online = 0U;
            log_printf("[NET] %s OFFLINE timeout=%lums age=%lums hb=%lu\r\n",
                       node->name,
                       (unsigned long)APP_GATEWAY_HEARTBEAT_TIMEOUT_MS,
                       (unsigned long)(now_ms - node->last_rx_ms),
                       (unsigned long)node->rx_count);
        }
    }

    if ((int32_t)(now_ms - next_report_ms) < 0) {
        return;
    }
    next_report_ms = now_ms + APP_GATEWAY_REPORT_PERIOD_MS;
    report_count++;

    log_printf("[NET] GW ver=v%u.%u.%u id=0x%02X state=APP online=1 uptime=%lums hb=%lu bad=%lu drop=%lu err=%lu lec=%u tec=%u rec=%u\r\n",
               (unsigned int)BUSOTA_FW_VERSION_MAJOR,
               (unsigned int)BUSOTA_FW_VERSION_MINOR,
               (unsigned int)BUSOTA_FW_VERSION_PATCH,
               (unsigned int)BUSOTA_NODE_ID_GATEWAY,
               (unsigned long)(now_ms - start_ms),
               (unsigned long)report_count,
               (unsigned long)bad_frames,
               (unsigned long)bus_stat.rx_drop,
               (unsigned long)bus_stat.err_count,
               (unsigned int)bus_stat.lec,
               (unsigned int)bus_stat.tec,
               (unsigned int)bus_stat.rec);

    for (i = 0U; i < APP_GATEWAY_REMOTE_NODES; i++) {
        app_gateway_node_t *node = &nodes[i];

        if (node->seen) {
            log_printf("[NET] %s ver=v%u.%u.%u id=0x%02X state=%s online=%u age=%lums hb=%lu last_seq=%u bad=%lu\r\n",
                       node->name,
                       (unsigned int)node->fw_major,
                       (unsigned int)node->fw_minor,
                       (unsigned int)node->fw_patch,
                       (unsigned int)node->node_id,
                       state_name(node->state),
                       (unsigned int)node->online,
                       (unsigned long)(now_ms - node->last_rx_ms),
                       (unsigned long)node->rx_count,
                       (unsigned int)node->last_seq,
                       (unsigned long)node->bad_count);
        } else {
            log_printf("[NET] %s ver=unknown id=0x%02X state=unknown online=0 age=-- hb=0 last_seq=-- bad=%lu\r\n",
                       node->name,
                       (unsigned int)node->node_id,
                       (unsigned long)node->bad_count);
        }
    }
}

const app_gateway_node_t *app_gateway_node(uint8_t node_id)
{
    app_gateway_node_t *node = find_node(node_id);
    return node;
}

uint32_t app_gateway_bad_frames(void)
{
    return bad_frames;
}

uint32_t app_gateway_report_count(void)
{
    return report_count;
}
