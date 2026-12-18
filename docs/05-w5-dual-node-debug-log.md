# W5 双节点 OTA 调试记录（阶段 D0~D5，2026-12-18）

> 范围：执行计划1「双节点升级」，尚未包含拔 CAN 线断点续传。
> 分支：`main`（用户明确要求提交到主分支）。

## 一、协议与任务边界（D0）

- 串口：`OTA_BEGIN node=<A|B|AB> size=... crc=... ver=...`，一次上传一份镜像缓存；`node=AB` 时缓存锁定直到批次完成。
- CAN：节点 A `0x710/0x711/0x712`，节点 B `0x720/0x721/0x722`；`can_tx` 通过 `ota_proto_is_ack_id` 同时路由两节点 ACK/状态帧。
- 日志：
  - 单节点 TX：`[OTA] TX begin node=A ...`、`[OTA] progress node=A base/total`、`[OTA] TX ok|err node=A ...`
  - 逐节点校验：`[OTA] NODE A DONE ok ver=vX.Y.Z`
  - 批次最终：`[OTA] DONE ok nodes=AB` / `[OTA] DONE err=preflight|tx|verify|aborted ...`
- 调度顺序固定 A → B；开始前预检目标节点心跳在线（3s），每个节点 END 后等待重启心跳 `state=APP` 且版本等于目标版本（10s），A 未通过不开始 B。

## 二、实施记录

### D1 节点 B 补齐 OTA（+ 公共模块共享）

- `app_update.c/h`、`app_flash.c/h` 从 `node_a_app_f103/App` 移到 `firmware/common`，节点 A/B 共用同一实现。
- `node_b_app_f103/Core/Src/main.c`：接入 `app_update_init(..., BUSOTA_NODE_ID_NODE_B, ...)`、接收队列交给 `app_update_handle_frame`、主循环 `app_update_poll`、OTA 状态时心跳 state=OTA、状态变化日志 `[NODE-B] OTA state=%u`。
- 节点 B 构建加入 `app_flash/app_update/ota_proto/boot_flash/boot_meta` 并同样 `-Os`。
- W4 节点 B 镜像没有 OTA 接收代码，W5 首次必须 ST-Link 烧录基线版；之后可进 OTA。

### D2/D3 网关双节点调度

- `app_ota_job_t` 由 `node_id` 改为 `node_mask`（bit0=A，bit1=B）。
- `app_ota_rx` 接受 `node=A/B/AB`；`END` 提交含掩码的批次任务；`OTA_STATUS` 增加 `nodes=<A|B|AB>`。
- 新增 `app_ota_sched.{h,c}`：预检 → 逐节点 `tx_node` → 版本校验 → 批次 DONE；失败门控与中止路径。
- `app_ota_tx_run_node(job, node_id, io)` 按节点生成 ID 与标签化日志，单节点结束不再直接输出批次 `[OTA] DONE`。
- `freertos.c`：`ota_sched` 任务改用 `app_ota_sched_run`；实现预检/版本校验回调（通过 `app_gateway_node()` 读取心跳，要求重启后 `rx_count` 刷新且 `state=APP`、版本匹配）；`can_tx` ACK 路由改用 `ota_proto_is_ack_id` 覆盖 `0x712/0x722`。

### D4 上位机

- `ota_tool.py`：`--node A|B|AB`；`parse_node` 支持 AB；解析 `progress node=A/B` 与 `NODE A/B DONE ok ver=...` 输出格式化进度；最终只认批次 `[OTA] DONE ok`；`TX err` 纳入错误行。
- `test_ota_tool.py` 增至 8 项，新增 AB 成功、AB 版本校验失败后发送 ABORT、parse_node 用例。

### D5 测试与构建

- 新增 `test_w5_dual.c`：协议节点掩码/ACK ID、RX `node=B/AB` 与忙锁定、调度顺序/预检/失败门控/中止/非法掩码、节点 B（`0x720~0x722`）复用 `app_update` 完整传输+元数据+100ms 复位，`197/197`。
- `test_w4_gateway.c` 适配单节点 API 并补充节点 B 下发，`87/87`。
- 全量主机测试：W2 `86/86`、W3 `88/88`、W4 `296/296`、NODE `979/979`、FLASH `72/72`、BOOT `161/161`、GATEWAY `87/87`、W5 DUAL `197/197`、E2E `4585/4585`。
- Python：`8/8` 通过。
- 构建：
  - 网关 FLASH `44540B/512KB`，RAM `58336B/128KB`
  - 节点 A FLASH `19316B/24KB`，RAM `4312B`
  - 节点 B FLASH `19316B/24KB`，RAM `4312B`
  - Bootloader FLASH `7640B/8KB`（93.26%，余量 552B），RAM `2680B`

## 三、硬件验收（2026-12-18 用户确认通过）

1. A、B 均烧录 W5 基线版（Bootloader + `target=A` 元数据 + W5 App），W4 烧录测试已完成。
2. W5 双节点硬件测试完成并通过（用户确认）；代码提交 `main@748234e`。
3. 后续实施断点续传（节点 PAUSED、网关 WAIT_LINK/RESUME）；tag `v0.5-w5` 尚未打。
