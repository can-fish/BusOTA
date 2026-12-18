# 断点续传调试记录（拔 CAN 线场景，2026-12-18）

> 分支：从双节点 OTA 提交 `1b0b91c` 新建 `feature/ota-resume`，测试通过后合并 `main`。
> 范围：升级中拔 CAN 线、节点/网关保持供电，插回后从断点继续，最终双节点版本一致。不包含网关/节点掉电重启后的持久化恢复。

## 一、协议与行为

- 节点 `app_update`：
  - 状态 `IDLE(0)` / `RECEIVING(1)` / `READY(2)` / 新增 `PAUSED(3)`。
  - `RECEIVING` 下 2s 无有效 DATA -> `PAUSED`，保留镜像参数、`expected_seq`、`last_acked` 和 Flash 页位图（B 区前缀不丢）。
  - `PAUSED` 忽略旧 DATA（不回 ACK/NACK），避免残留窗口帧污染重连探测。
  - `RECEIVING/PAUSED` 收到同参数 `START`：不擦除、不重置进度，转回 `RECEIVING` 并回 `ACK(seq=expected_seq)`（下一期望帧序号，0..总帧数，最大 4096）；参数不同回 `NACK(BUSY)`。
  - `IDLE` 下 `START` 仍按新会话 `flash_begin` 并回 `ACK(seq=0)`；节点重启后自动回此路径，作为最低保证的安全降级（从 0 重写）。
  - `ABORT` 清理状态回 `IDLE`。
- 网关 `app_ota_tx`：
  - START ACK `seq` 语义改为 `next_seq`（数据帧 ACK 仍为 `acked_seq`）；`ota_proto` 允许 ACK/NACK `seq` 最大 4096。
  - START/DATA 连续超时耗尽重试后进入 `WAIT_LINK`，不发 ABORT、不丢弃任务与 24KB 镜像缓存；每 500ms 重发同参数 START 探测（等待 ACK 200ms），收到 ACK 后以节点 `next_seq` 为 `base` 继续并输出 `[OTA] RESUME node=A next_seq=k/total`。
  - END 等待 DONE 1s 超时后：先由 `target_confirmed` 回调检查心跳是否已是目标版本（`state=APP` 且版本匹配）；否则进入 `WAIT_LINK` 探测，节点仍挂起时回 `next_seq=total` 后补发 END；若 START ACK 回 0 且允许确认，额外等 300ms 心跳宽限再判断是否重启回 0，避免误刷已升级节点。
  - 每次探测前调用 `flush_tx` + `flush_acks`：`can_tx` 任务清空 `ota_tx_queue` 与 `bsp_can` 发送 ringbuf，并 `HAL_CAN_AbortTxRequest` 中止 3 个邮箱；清空 `ota_ack_queue`。
- 上位机：
  - 解析并显示 `WAIT_LINK`、`RESUME next_seq`、`RESUME target=ok`。
  - `--final-timeout` 默认 `0`（无限等待），END 之后的最终等待超时不自动发 `OTA_ABORT`；上传阶段超时/报错仍发送 ABORT。
  - 收到网关 `TX err` 或最终 `DONE err=` 时按错误退出。

## 二、改动文件

- 公共：`ota_proto.h/.c`（ACK seq 上界 4096、探测间隔宏）、`app_update.h/.c`（PAUSED/续传）。
- 网关：`app_ota.h`、`app_ota_tx.h/.c`（WAIT_LINK/RESUME/target_confirmed/flush_tx）、`bsp_can.h/.c`（`bsp_can_abort_tx`）、`freertos.c`（目标版本确认、清队列握手）。
- 上位机：`tools/ota_tool.py`、`tools/test_ota_tool.py`。
- 测试：`firmware/common/test/test_w5_resume.c`、现有 W4/NODE/E2E 用例适配 PAUSED 与 START ACK 语义。

## 三、主机验证结果

- `bash firmware/common/test/run_host_tests.sh`：
  - W2 `86/86`、W3 `88/88`、W4 `299/299`
  - W4 NODE `1001/1001`、FLASH `72/72`、BOOT `161/161`、GATEWAY `89/89`
  - W5 DUAL `197/197`、W5 RESUME `245/245`、W4 E2E `4585/4585`
- `python tools/test_ota_tool.py`：`10/10`（新增断链进度显示、最终超时不发 ABORT 用例）。
- 固件构建：
  - 网关 FLASH `46192B/512KB`，RAM `58344B/128KB`
  - 节点 A/B FLASH `19416B/24KB`，RAM `4312B`
  - Bootloader 不变 `7640B/8KB`

## 四、硬件验收（项目结项说明）

> 项目已于 2026-12-18 在 W7 硬件验收通过后结项，W8 不再执行；以下为原计划验收步骤留档，不再单列后续验收项。

1. 两节点烧录含断点续传的基线版镜像。
2. `--node AB` 上传新版本；A 进度约 30% 时拔 CAN 线保持 >5s，确认网关输出 `WAIT_LINK`，插回输出 `RESUME node=A next_seq=k/total` 并从断点继续。
3. 在 B 升级过程中重复拔插。
4. 最终两节点重启后网关 `[NET]` 均显示目标版本；观察 `[OTA] DONE ok nodes=AB`。
5. 负向：等待期间 `OTA_ABORT` 可中止；节点复位后从 `next_seq=0` 安全重写；CAN 控制器 bus-off 自动恢复。
