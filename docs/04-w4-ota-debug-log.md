# W4 单节点 OTA 调试记录（阶段0 设计冻结 · 2026-12-17）

> 对应分支：`main` → `feature/w4` → `feature/w4-phase0`
> 阶段目标：先解决 Bootloader 仅剩 332B FLASH 余量的硬约束，冻结 W4 串口/CAN 协议与元数据状态机，并让节点固件版本可独立配置。
> 说明：本仓库 `.gitignore` 忽略 `/docs/`，本文件为本地调试/设计记录，不随 Git 提交。

---

## 一、W4 分阶段计划（6 阶段）

| 阶段 | 内容 | 主要产出 | 验收 |
|---|---|---|---|
| 0 | 设计冻结 + Bootloader 瘦身 + 版本解耦 | `boot_log.c/h`、版本宏配置、本文件 | Bootloader 至少留 1.5KB 余量；旧主机测试通过；可编出 v0.2.0/v0.3.0 节点镜像 |
| 1 | 公共 OTA 协议层 + 主机单测 + `ota_tool.py` 初版 | `common/Inc/ota_proto.h`、`Src/ota_proto.c`、`test_w4.c`、`tools/ota_tool.py` | 新旧主机测试全过；工具 dry-run 的 size/CRC16 与 `meta_tool.py` 一致 |
| 2 | 节点应用 OTA 接收 + B 区写入 | `app_flash.c`、`app_update.c`、版本宏接入 | mock flash 单测通过；硬件 B 区内容与 `.bin` 一致，旧 A 不受影响 |
| 3 | Bootloader B 校验、B→A 搬运、元数据切换 | `boot_flash.c` 可写区扩展、`boot_main.c` `target=B` 分支 | 预置 B 镜像 + `target=B` 元数据可搬运并启动新版本；拷贝中断可重拷不变砖 |
| 4 | 网关 FreeRTOS OTA 调度 + 串口桥接 | `uart_rx` 行协议解析、`ota_sched` 事件驱动调度、`can_tx` ACK 转发 | PC 发镜像网关整包 CRC 正确；节点 A 完成 CAN 分批下发 |
| 5 | 端到端联调、异常用例、文档收尾 | 验收记录、README/本文件更新 | v0.2.0→v0.3.0 一条龙通过；异常用例有记录且不变砖；主机测试全过 |

---

## 二、责任边界（阶段0 决策）

1. **节点 App（运行在 A 区）**：只负责通过 CAN 接收镜像并写入 App B 区（`0x08009000..0x0800EFFF`），校验长度/CRC16/向量表；通过后写元数据 `boot_target=B`（标注 B 区待搬运）并 `NVIC_SystemReset()`。不擦写 A 区。
2. **Bootloader**：唯一负责 A 区擦写、B→A 搬运和元数据最终切换。`target=B` 表示“B 区有待搬运镜像”，不是直接从 B 启动。
3. **网关**：`ota_sched` 独占 OTA 状态与镜像缓存，`can_tx` 仍是 `bsp_can` 唯一访问者；`uart_rx` 解析上位机行协议并缓存整包镜像，经队列交给 `ota_sched`；日志仍只走 `log` 队列。
4. **理由**：App 不能擦写正在执行自身的 A 区；Flash/元数据所有权集中在 Bootloader，掉电恢复逻辑只需在一处实现，便于 W6 增加回滚。

---

## 三、串口行协议（上位机 `ota_tool.py` ↔ 网关，阶段1/4 实现）

- 复用网关 USART1（PA9/PA10，115200 8N1，与日志共口）。
- 上位机 → 网关：ASCII 行，`\n` 结尾；网关 → 上位机：只通过现有 `log` 任务输出 `[OTA] ...` 文本行，不发送二进制，避免二进制响应与日志混流。
- 命令格式：

| 命令 | 示例 | 说明 |
|---|---|---|
| `OTA_BEGIN` | `OTA_BEGIN node=A size=15992 crc=0x1A2B ver=0.3.0` | 校验节点 A、`1 <= size <= 24576`、CRC16 十六进制与版本号；空闲才能接受，忙返回错误 |
| `OTA_DATA` | `OTA_DATA seq=0 hex=001122...` | 每行最多 128 字节 hex（最后一个块可短）；`seq` 从 0 递增；网关校验长度/seq 后写静态 24KB 镜像缓存，并回复 `[OTA] DATA seq=<n> ok`（出错回 `err=<code>`），工具收到后再发下一行 |
| `OTA_END` | `OTA_END` | 网关检查累计长度 == size 且整包 CRC16 == BEGIN 中 CRC16；成功回 `[OTA] END ok crc=0x....` 后启动 CAN 下发，失败回 `[OTA] END err=<code>` 并丢弃镜像 |
| `OTA_ABORT` | `OTA_ABORT` | 中止当前串口接收或 CAN 下发，清状态回空闲 |
| `OTA_STATUS` | `OTA_STATUS` | 返回当前状态/进度（可选，阶段4按需实现） |

- 工具对每个 `OTA_DATA` 等待网关 `[OTA] DATA seq=<n> ok`，超时 1s 重发同一行，最多 3 次；失败（重试用尽或网关报错）退出并发送 `OTA_ABORT`。
- 网关 `[OTA]` 应答行（阶段1 已按此实现 `tools/ota_tool.py`，阶段4 网关按同一格式输出）：
  - `[OTA] BEGIN ok node=A size=15992 crc=0x1A2B ver=0.3.0` / `[OTA] BEGIN err=<reason>`
  - `[OTA] DATA seq=<n> ok` / `[OTA] DATA seq=<n> err=<reason>`
  - `[OTA] END ok size=15992 crc=0x1A2B` / `[OTA] END err=<reason>`
  - `[OTA] DONE ok` / `[OTA] DONE err=<reason>`（等待 CAN 下发最终结果，工具默认超时 30s）
  - 通用错误行 `[OTA] ERR <reason>`；进度/诊断行可任意输出 `[OTA] ...`，工具原样回显为 `[GW] ...`
- 工具发送成功流程：`OTA_BEGIN`（等 `BEGIN ok`）→ 逐块 `OTA_DATA`（等对应 seq 的 `DATA ok`）→ `OTA_END`（等 `END ok`）→ 等 `DONE ok`；任一阶段超时或收到 `err` 均以非 0 退出码结束。
- 阶段4 `ota_sched` 改为事件驱动（队列阻塞 + 超时），不保留 100ms 空转轮询；镜像缓存静态分配，不放任务栈。

---

## 四、CAN OTA 协议（阶段0 冻结）

### 4.1 报文 ID

`id = 0x700 + node_id * 0x10 + type`，`type`：`0`=控制（网关→节点），`1`=数据（网关→节点），`2`=ACK/状态（节点→网关）。

- 节点 A（`node_id=0x01`）：控制 `0x710`、数据 `0x711`、ACK `0x712`。
- 节点 B（`node_id=0x02`）：预留 `0x720/0x721/0x722`，W4 不启用。
- 现有 `0x100` 心跳不变；OTA 期间节点心跳 `state=CAN_PROTO_STATE_OTA(2)`，携带原编译版本号；升级重启后新版本心跳自然体现新版本。
- `CAN_PROTO_ID_OTA_BASE 0x700` 保留为基址，阶段1 协议层按上述公式生成 ID，禁止用固定 `0x700` 单 ID。

### 4.2 控制帧（0x710，DLC=8，网关→节点）

| 字节 | 含义 |
|---|---|
| 0 | 命令：`0x01=START`、`0x02=END`、`0x03=ABORT` |
| 1..2 | START：镜像 size 低/高字节（u16 LE，1..24576）；END/ABORT：0 |
| 3..4 | START：整包 CRC16 低/高字节（u16 LE，CRC-16/CCITT-FALSE，与 `crc16.c` / `meta_tool.py` 一致） |
| 5..7 | START：版本 `major, minor, patch`；END/ABORT：0 |

START 的 8 字节布局：`[cmd=0x01][size_lo][size_hi][crc_lo][crc_hi][major][minor][patch]`。

### 4.3 数据帧（0x711，DLC=8，网关→节点）

| 字节 | 含义 |
|---|---|
| 0..1 | 数据帧序号 `seq`（u16 LE，从 0 开始，最大 4095；24576B / 6B = 4096 帧） |
| 2..7 | 6 字节镜像数据 `D0..D5` |

- 镜像偏移 `offset = seq * 6`；最大有效序号由 START 的 `size` 决定。
- 6 字节为偶数，保证每帧起始偏移都是偶地址，可直接按 F1 半字（16-bit）写入 App B。
- 最后一帧只取 `size - offset` 字节；若该帧有效字节数为奇数，节点写入最后一个半字时高字节补 `0xFF`，CRC16 仍只覆盖原始 `size` 字节。
- 传输窗口：网关最多连续发 8 帧不等 ACK；节点逐帧回复 `ACK(acked_seq=seq)`；网关收到 `acked_seq` 后推进窗口，超时 50ms 从 `acked_seq+1` 重发，连续重试 5 次失败则发 `ABORT` 并上报 `[OTA] DONE err=...`。
- 节点严格按序接收：`seq == expected` 才写 B 并推进 `expected`；重复帧（`seq < expected`）直接回 ACK 当前 `acked_seq`；跳号帧回 `NACK(expected_seq)` 且不写 Flash。节点最后只在 `END` 后做长度/CRC16/向量表校验（或按实现选择边收边累计 CRC，最终必须回读校验）。

### 4.4 ACK/状态帧（0x712，DLC=8，节点→网关）

| 字节 | 含义 |
|---|---|
| 0 | 类型：`0x01=ACK`、`0x02=NACK`、`0x03=DONE` |
| 1 | NACK/DONE 错误码；ACK 为 0 |
| 2..3 | ACK：已按序接收的 `acked_seq`（u16 LE）；NACK：期望的 `expected_seq`（u16 LE）；其余为 0 |
| 4..7 | 保留 0 |

错误码建议：`0x00=OK`、`0x01=BUSY`、`0x02=BAD_PARAM`（size/crc/版本/镜像格式非法）、`0x03=FLASH`、`0x04=SEQ`（跳号）、`0x05=CRC`（整包校验失败）、`0x06=VECTOR`（向量表非法）、`0x07=META`（元数据写入失败）、`0x08=ABORT/TIMEOUT`、`0x09=IDLE`（未在接收状态收到数据）。

- START 接受：回 `ACK(acked_seq=0)`；拒绝：回 `NACK(err=BUSY/BAD_PARAM)`。
- DATA 写入成功/重复：回 `ACK(acked_seq=已按序接收的最后 seq)`；跳号：`NACK(err=SEQ, expected_seq)`；Flash 失败：`NACK(err=FLASH, expected_seq=当前待写 seq)`，节点保持接收态，由网关重试/中止。
- END 成功：节点校验长度、CRC16、向量表（MSP 在 `0x20000000..0x20005000` 且 4 字节对齐；Reset 向量在 `0x08003000..0x08008FFF` 且 bit0=1——镜像始终链接在 A 区地址运行）通过后，写元数据 `boot_target=B`、B 信息，回 `DONE(err=OK)`，延时约 100ms 后 `NVIC_SystemReset()`。
- END 失败：清 OTA 状态回空闲，回 `DONE(err=CRC/VECTOR/META)`，不修改元数据，旧 A 继续运行。
- 接收超时：节点 2s 未收到有效 DATA（可配置，阶段2实现确认）自动回空闲，不写元数据；ABORT 收到后立即回空闲并回 `ACK(acked_seq=0)`。

---

## 五、元数据状态机与掉电安全（阶段0 冻结）

64 字节元数据格式沿用 W3（`flash_layout.h` / `boot_meta.c` / `meta_tool.py`），字段语义冻结如下：

| 状态 | `boot_target` | `slot_a_state` | `slot_b_state` | 说明 |
|---|---|---|---|---|
| 稳定运行 A | `A` | `VALID` + 旧镜像 size/crc/ver | `EMPTY`（或 W4 不关心） | 正常启动 A |
| 节点接收镜像中 / 接收失败复位 | `A`（不变） | `VALID` + 旧镜像信息 | 半成品或 `EMPTY` | 写 B 不影响 A，复位仍启动旧 A；半成品 B 无元数据标记，被忽略 |
| 节点校验 B 通过、请求搬运 | `B` | 旧镜像信息保留 | `VALID` + 新镜像 size/crc/ver | 节点 App 写元数据（双备份）后复位；Bootloader 见 `target=B` 执行搬运 |
| Bootloader 搬运中 / 搬运中断 | `B`（不变） | 旧信息（实际 A 可能已部分擦除） | `VALID` + 新镜像信息 | 掉电后重启仍见 `target=B`，B 未被改动，从头重拷 A（W4 不依赖 `copy_progress`，保持 0） |
| 搬运完成并校验 A | `A` | `VALID` + 新镜像 size/crc/ver（取 B） | `EMPTY`，B size/crc/ver 清 0 | `boot_meta_save` 自动 `seq+1` 写另一副本，成功后跳 A |
| 失败处理（W4） | 保持现状 | 保持 | 保持 | B 无效/搬运失败时打印原因并驻留，等待 W6 回滚逻辑；ST-Link 恢复路径保留 |

Bootloader `target=B` 流程（阶段3 实现）：

1. 打印 `[BOOT] meta ... target=B`。
2. 校验 B：`slot_b_state == VALID`、`0 < slot_b_size <= FLASH_APP_B_SIZE(24K)`、对 B 区 `slot_b_size` 字节计算 CRC16 与 `slot_b_crc16` 一致、读取 B 区镜像头 MSP/Reset 向量按 A 区运行地址窗口校验合法。
3. 搬运：按 1KB 页从 0 到 `ceil(size/1024)-1`，擦除 A 对应页，从 B 读 1024B 到 RAM 静态缓冲（不占栈）后按半字写入 A；每页复用 `boot_flash_erase_page` / `boot_flash_write` 回读校验。
4. 校验 A：对 A 区 `slot_b_size` 字节计算 CRC16 == `slot_b_crc16`，并校验 A 向量表。
5. 切换元数据：`boot_target=A`、`slot_a_state=VALID`、`slot_a_size/crc/ver = slot_b_*`、`slot_b_state=EMPTY`、`slot_b_size=0`、`slot_b_crc16=0`、`slot_b_ver_*=0`、`copy_progress=0`；`boot_meta_save` 成功后打印 `[BOOT] copy B->A ok ... -> jump ...`，跳转 A。
6. 失败：打印具体原因（如 `image B crc mismatch`、`copy A write failed`），调用 `boot_stay` 驻留，不修改元数据。

掉电安全性论证：

- B 写入中断/复位：元数据仍 `target=A` 且旧 A 完整，重启启动旧 A。
- 节点写 `target=B` 元数据前必须已完成 B 的长度/CRC/向量校验；元数据双备份写入中掉电，最多保留旧 `target=A` 或新 `target=B`（新镜像已完整），两者都可启动/可恢复。
- Bootloader 搬运中复位：`target=B` 元数据仍有效，B 完整未被擦写，重启从头重拷 A；重复擦写 A 不影响 B。
- 搬运后写元数据中断：旧副本仍 `target=B`，新副本无效或完整 `target=A`；前者重拷，后者 A 已通过 CRC 校验可直接启动新 A。
- 元数据 `seq` 由 `boot_meta_save` 自动取最大值 +1，写入另一副本并回读校验。

---

## 六、阶段0 实施记录

### 6.1 Bootloader 瘦身

- 基线：`text 7768 + data 92 = 7860B / 8192B (95.95%)`，余量仅 332B；`log.c` 的 `log_printf` 使用 `vsnprintf`，链接进 newlib-nano printf 家族（`_svfprintf_r`、`_printf_i`、`_printf_common`、`__ssputs_r` 及 malloc/sbrk 等）。
- 改动：
  - 新增 `firmware/node_boot_f103/App/Inc/boot_log.h`、`App/Src/boot_log.c`：Bootloader 专用最小 `boot_log_printf`，支持 `%s`、`%u`、`%lu`、`%x`、`%X` 及 `%04X`/`%08lX` 前导 0 宽度格式；单行 128B 栈缓冲，走现有 `HAL_UART_Transmit(&huart1, ...)`。
  - `boot_main.c` 日志调用从 `log_printf` 换为 `boot_log_printf`，日志文本与字段保持不变。
  - Bootloader `CMakeLists.txt` 移除 `../common/Src/log.c`，加入 `App/Src/boot_log.c`，保留 `crc16.c`。
  - `Core/Src/main.c`（仅 USER CODE 区域）移除 `log.h`、`uart_log_sink` 与 `log_init` 调用。
- 结果：**`FLASH 5768B / 8192B (70.41%)`，`text 5756 + data 12`，余量 2424B；RAM 1656B / 20KB (8.09%)**。达到“至少 1.5KB 余量、目标 ≤6.2KB”的阶段门槛，可供阶段3 搬运逻辑使用。
- 验证：Debug 预设构建通过（`-Os`）；主机临时桩对 `boot_log_printf` 5 组格式化用例（字符串/十进制/`%04X`/`%08lX`/`%%`/空指针）全部通过；W2/W3 主机测试回归通过（见 6.3）。

### 6.2 节点固件版本解耦

- `firmware/common/Inc/version.h`：`BUSOTA_FW_VERSION_MAJOR/MINOR/PATCH` 改为 `#ifndef` 包裹，保留默认 `0.2.0` 供未覆盖工程使用。
- `firmware/node_a_app_f103/CMakeLists.txt`：新增缓存变量 `NODE_A_FW_VERSION_MAJOR/MINOR/PATCH`（默认 0/2/0），通过 `target_compile_definitions` 注入 `BUSOTA_FW_VERSION_*`。
- `firmware/node_b_app_f103/CMakeLists.txt`：新增 `NODE_B_FW_VERSION_MAJOR/MINOR/PATCH`（默认 0/2/0），同样注入。
- 网关不改动，仍为默认 `v0.2.0`；节点版本独立配置，互不影响。
- 验证：节点 A 默认构建 `FLASH 15992B / 24KB (65.07%)`；执行 `cmake --preset Debug -DNODE_A_FW_VERSION_MINOR=3` 构建出 v0.3.0 镜像，`build.ninja` 中宏为 `-DBUSOTA_FW_VERSION_MAJOR=0U -DBUSOTA_FW_VERSION_MINOR=3U -DBUSOTA_FW_VERSION_PATCH=0U`，生成的 `.bin` 与 v0.2.0 SHA-256 不同、大小不变；随后恢复默认 `-DNODE_A_FW_VERSION_MINOR=2`。节点 B 默认构建 `FLASH 15992B / 24KB`。

### 6.3 阶段0 回归结果

- 主机单测：`W2 HOST TESTS PASS 86/86`、`W3 HOST TESTS PASS 88/88`。
- Bootloader 构建：`FLASH 5768B / 8192B`，`RAM 1656B`；节点 A/B 构建：`FLASH 15992B / 24576B`。
- 人工硬件回归（阶段0 收尾）：烧录瘦身版 Bootloader 后确认 `target=A` 正常打印并跳转 A 区、节点心跳恢复；`target=none` 正常打印 `[BOOT] stay: boot_target != A` 并保持 LED 翻转。W4 单节点 OTA 已于 2026-12-17 整体通过硬件验收。

### 6.4 阶段1 实施记录（提交到 `feature/w4`）

- 新增 `firmware/common/Inc/ota_proto.h`、`firmware/common/Src/ota_proto.c`：
  - `ota_proto_can_id`：校验 node_id 1..15、type 0/1/2 并生成 `0x700 + node_id*0x10 + type`。
  - 控制帧/数据帧/ACK 帧编解码：按第四节布局严格校验 DLC、字段边界（size 1..24576、seq 0..4095）、END/ABORT 保留字节为 0、ACK/NACK/DONE 错误码语义与保留字节为 0。
  - 分帧辅助：`ota_proto_frame_count`（最大 4096）、`ota_proto_frame_offset`（seq*6）、`ota_proto_frame_size`、`ota_proto_make_data_frame`（末帧补 0）。
  - 镜像校验：`ota_proto_check_image` 依次检查 size 范围、MSP/Reset 向量（按 A 区运行地址窗口，Reset 必须在 `0x08003000..0x08008FFF` 且 bit0=1）、整包 CRC16；返回 `OTA_PROTO_ERR_OK/BAD_PARAM/CRC/VECTOR`，可直接作为 0x712 错误码。
  - 冻结窗口参数：`OTA_PROTO_WINDOW_SIZE=8`、`OTA_PROTO_ACK_TIMEOUT_MS=50`、`OTA_PROTO_MAX_RETRIES=5`。
- 新增 `firmware/common/test/test_w4.c` 并接入 `run_host_tests.sh`：覆盖 CAN ID、三类帧编解码与非法语义、分帧边界（含 4096 帧/24576B）、镜像向量/CRC 校验，以及模拟双端传输（窗口 8、首次丢 seq=4/7 触发 NACK 重传、seq=2 重复投递幂等 ACK、START CRC 错误时 END 返回 CRC 错误、BUSY/BAD_PARAM/IDLE/ABORT 路径）。
- 新增 `tools/ota_tool.py` 初版：
  - `--dry-run` 读取 `.bin` 校验 1..24KB，计算 CRC16 并打印 `node/size/crc/ver/chunks/chunk_size`，不依赖串口。
  - 正常模式按行协议发送 `OTA_BEGIN`、每块最多 128B 的 `OTA_DATA`（hex）、`OTA_END`；解析 `[OTA] ...` 行回显为 `[GW] ...`，DATA 超时 1s 重发最多 3 次，失败发送 `OTA_ABORT` 并返回非 0；等待 `DONE ok` 默认 30s。
- 验证结果：
  - `bash firmware/common/test/run_host_tests.sh`：`W2 HOST TESTS PASS 86/86`、`W3 HOST TESTS PASS 88/88`、`W4 HOST TESTS PASS 296/296`。
  - 对节点 A 的 `objcopy` 生成 `.bin`（15992B）执行 `python tools/ota_tool.py <node_a.bin> --dry-run --version 0.3.0`：`crc=0xF4F8 chunks=125`，与 `meta_tool.py` 输出 `app_size=15992 app_crc=0xF4F8` 一致；`crc16_ccitt("123456789")==0x29B1` 标准向量通过。
  - Python mock 网关测试：正常 286B 镜像分块发送、seq=0 首次超时重发、seq=1 网关报错触发 `OTA_ABORT` 三条路径通过。
- 阶段1 尚未进行真实串口联调（网关 `uart_rx`/`ota_sched` 属阶段4），等待阶段4接入后复验。

### 6.5 阶段2 实施记录（提交 `feature/w4` `b05e599`）

- 新增 `node_a_app_f103/App/{Inc,Src}/app_flash.{h,c}`：
  - `app_flash_begin_update` 清空页擦除位图；`app_flash_write_b` 处理跨 1KB 页、偶数/奇数长度（末字节高字节补 0xFF）、已写同值半字幂等跳过（重试可恢复）、`boot_flash_write` 回读校验。
  - `app_flash_save_meta_b` 复用 Bootloader 的 `boot_meta_load/save`（双备份 + seq+1），保留 slot A 旧信息，写 `boot_target=B`、`slot_b_state=VALID`、`slot_b_size/crc/ver`、`copy_progress=0`。
- 新增 `node_a_app_f103/App/{Inc,Src}/app_update.{h,c}`：
  - 端口回调注入 Flash/元数据/CAN 发送/复位实现，便于主机 mock。
  - 状态机 `IDLE → RECEIVING → READY`：START 校验空闲+`flash_begin`，初始化帧数/期望 seq；DATA 按 seq 严格按序写 B，重复帧幂等 ACK，跳号 NACK(`SEQ`, expected)，写失败 NACK(`FLASH`)，逐帧回 `0x712` ACK；END 检查帧数、调用 `flash_check`（CRC/向量）与 `meta_save`，成功回 DONE OK 并 100ms 后复位，失败回相应 DONE 错误并清回 IDLE、不改元数据；ABORT 清回 IDLE 并 ACK；2s 无有效 DATA 自动回 IDLE。
  - 节点 A `main.c` 接入：CAN 接收队列入 `app_update_handle_frame`，主循环调用 `app_update_poll`，状态非 IDLE 时心跳 `state=OTA`，状态变化打印 `[NODE-A] OTA state=%u`。
- 复用 `node_boot_f103/App/Src/boot_flash.c`、`boot_meta.c` 与公共 `ota_proto.c`；扩展 `boot_flash_writable`/`boot_flash_erase_page` 允许 Meta/A/B（Boot 与 Param 仍不可写）。
- 节点 A 新增 OTA 源文件在 Debug 下单独加 `-Os` 控制体积；实测 **`FLASH 19316B / 24576B (78.60%, 余量 5260B)`**（`text 19224 + data 92`），RAM `4312B / 20KB`；Bootloader 回归构建仍 `5768B / 8192B`。
- 主机测试：新增 `test_w4_node.c`（mock 端口，覆盖完整 103B 奇数长度镜像、重复/跳号/重复 START/READY BUSY/超时/ABORT/FLASH 写失败重试/CRC 错/VECTOR 错/META 失败/复位时序）`979/979`；新增 `test_w4_flash.c`（模拟 64KB Flash，覆盖跨页/奇数补 0xFF/半字失败重试/边界/元数据 target=B 写入与双备份失败）`72/72`。

### 6.6 阶段3 实施记录（提交 `feature/w4` `8336f16`）

- 新增 `node_boot_f103/App/{Inc,Src}/boot_update.{h,c}`：
  - `boot_update_install_b` 校验 B 状态/size/CRC16/向量（向量按 A 区运行地址窗口），按 1KB 页擦 A、从 B 读入静态 1KB 缓冲并写入 A（末页奇数长度高字节补 0xFF），再次校验 A CRC/向量，最后 `boot_meta_save` 切换 `target=A`、slot A 取 B 信息、slot B 清空、`copy_progress=0`。
  - 失败码区分 B_STATE/B_SIZE/B_CRC/B_VECTOR/ERASE/WRITE/A_CRC/A_VECTOR/META；失败不改元数据，B 区保持不变，重启从头重拷。
  - 分段读取 Flash + `crc16_ccitt_update` 增量 CRC 校验，避免把镜像整体搬入 RAM，也让主机 mock 可测试。
- `boot_main.c` 增加 `target=B` 分支：调用 `boot_update_install_b`，成功打印 `[BOOT] copy B->A ok ... -> jump 0x08003000` 并跳 A；失败打印 `[BOOT] copy B->A failed: <reason>` 并 `boot_stay("copy B->A failed")`；`target=A`/`target=none` 路径保持 W3 行为。
- `crc16.c/h` 新增 `crc16_ccitt_update`（`crc16_ccitt` 改为其封装），所有既有主机测试回归通过。
- Bootloader 实测 **`FLASH 7640B / 8192B (93.26%, 余量 552B)`**（`text 7628 + data 12`），RAM `2680B / 20KB`（含 1KB 搬运缓冲）。
- 主机测试：新增 `test_w4_boot.c`（模拟 64KB Flash：3000B 跨页成功/1025B 跨页奇数成功/B CRC 错/B 向量错/状态与尺寸参数/擦除失败重试/写失败重试/元数据写失败重试/原因字符串）`161/161`。

### 6.7 阶段4 实施记录（提交 `feature/w4-phase4`）

- 分支：从 `feature/w4@8336f16` 创建 `feature/w4-phase4`，阶段4 提交在该分支。
- 新增 `gateway_f407/App/Inc/app_ota.h`：`app_ota_job_t`（node_id/size/crc16/ver/image 指针）与超时常量（START 200ms、END 1000ms）。
- 新增 `gateway_f407/App/{Inc,Src}/app_ota_rx.{h,c}`（纯 C，可主机单测）：
  - 320B 行缓存，支持 `\r\n`/`\n`、部分行 1s 超时（`[OTA] ERR line_timeout`）、行过长（`[OTA] ERR line_too_long`）。
  - `OTA_BEGIN` 解析 node/size/crc/ver，校验 1..24KB、仅节点 A、空闲（`receiving/tx_busy` 均 0），回复 `[OTA] BEGIN ok ...` 或 `err=busy/bad_node/bad_param`。
  - `OTA_DATA` 解析 seq/hex（最多 128B），顺序 seq 写静态镜像缓存；重复 seq 幂等回 `ok`（应对工具因 ACK 丢失重发），跳号回 `err=seq`，越界回 `err=size`，非法 hex 回 `err=hex/bad_param`；成功回 `[OTA] DATA seq=<n> ok`。
  - `OTA_END` 校验累计长度与整包 CRC16（`crc16_ccitt`）后提交 job 到 `ota_job_queue`，置 `tx_busy=1` 并回 `[OTA] END ok size=... crc=0x....`；失败回 `err=size/crc/busy/idle`。
  - `OTA_ABORT` 清接收态或置 `abort_request`（通知 ota_sched 中止 CAN 下发）；`OTA_STATUS` 返回状态；未知命令回 `[OTA] ERR unknown_cmd`。
- 新增 `gateway_f407/App/{Inc,Src}/app_ota_tx.{h,c}`（纯 C，可主机单测）：
  - 同步状态机 `app_ota_tx_run`：START（200ms×6 次尝试）→ 窗口 8 帧数据（每帧 ACK 推进 base）→ END（等待 DONE，1000ms）。
  - 数据超时 50ms 从 base 重发（最多 5 次）；NACK(SEQ/FLASH) 从 `expected_seq` 重发并先 `flush_acks` 清掉滞后 ACK/NACK；NACK(IDLE/BUSY) 立即失败；任何失败/中止向节点发控制帧 ABORT 并输出 `[OTA] DONE err=...`。
  - 日志：`[OTA] TX begin ...`、`[OTA] progress <base>/<total>`（按 10% 粒度）、`[OTA] NACK ...`、`[OTA] ACK timeout ...`、`[OTA] DONE ok|err=...`。
- 新增 `gateway_f407/App/{Inc,Src}/app_uart.{h,c}`：USART1 RX 中断（`USART1_IRQHandler`，优先级 6，运行时在 `app_uart_init` 中使能 `USART_CR1_RXNEIE` 与 NVIC）+ 512B 环形缓冲，`uart_rx` 任务 1ms 轮询读取字节。
- 网关任务接线（`Core/Src/freertos.c` USER CODE，未手改生成区域；`main.c` USER CODE 2 调用 `app_uart_init()`）：
  - 队列：`ota_job_queue`(深度1)、`ota_tx_queue`(32 帧)、`ota_ack_queue`(16 帧)；静态镜像缓存 `ota_image_buf[24KB]`。
  - `uart_rx`：喂字节到 `app_ota_rx_feed_byte`/`poll`，回复经 `gateway_log_sink` 直接入日志队列（绕过二次 `log_printf/vsnprintf`，降低任务栈压力）。
  - `can_tx`：仍唯一访问 `bsp_can`；每轮先排空 `ota_tx_queue` 调 `bsp_can_send`，再 `bsp_can_poll`/收帧；ID `0x712` 入 `ota_ack_queue`，其余交 `app_gateway_handle_frame`；循环 `osDelay` 由 10ms 改为 1ms（提高 CAN 吞吐与 ACK 延迟，W2 心跳逻辑/日志周期不变，仅总线统计刷新更快）。
  - `ota_sched`：`osMessageQueueGet(osWaitForever)` 事件驱动，拿到 job 后调用 `app_ota_tx_run`，结束后 `app_ota_rx_tx_finished` 清 `tx_busy/abort_request`。
  - `gateway_f407.ioc` 与 `freertos.c` 任务属性同步把 `uart_rx`、`ota_sched` 栈从 256 字提升到 512 字（2KB），降低解析/日志格式化栈风险。
- 测试：
  - 新增 `test_w4_gateway.c`：RX 行协议全流程/重复/跳号/CRC/长度/忙/超时/行过长/节点 B 拒绝，以及 TX mock 节点（正常、数据丢帧 NACK 重传、首窗 ACK 丢失超时重发、START NACK/静默超时、END CRC 失败、ABORT 中止）`W4 GATEWAY TESTS PASS 81/81`。
  - 全部主机测试：`W2 86/86`、`W3 88/88`、`W4 296/296`、`NODE 979/979`、`FLASH 72/72`、`BOOT 161/161`、`GATEWAY 81/81`。
- 网关构建：`FLASH 42848B / 512KB (8.17%)`（text 42744 + data 96），`RAM 58176B / 128KB (44.38%)`（含 24KB 静态镜像缓存、24KB FreeRTOS 堆、队列与 2KB 任务栈×2）；Bootloader/节点 A 回归构建大小不变（7640B / 19316B）。
- 待硬件联调：烧录网关新固件后运行 `python tools/ota_tool.py <v0.3.0.bin> --port COMx --version 0.3.0`，验证真实串口 `BEGIN/DATA/END/DONE` 日志、网关到节点 A 的 CAN 窗口下发与节点状态切换；同时复验 W2 三节点 `[NET]` 心跳回归（can_tx 1ms 周期仅影响总线统计刷新频率）。

### 6.8 阶段5 实施记录（提交 `feature/w4-phase4`）

- 新增 `firmware/common/test/test_w4_e2e.c` 并接入 `run_host_tests.sh`（软件级端到端）：
  - 模拟 64KB 节点 Flash（Meta/A/B 可写，Meta 双备份 + `boot_flash` 半字/擦除约束），执行节点 App `app_update` 接收 3000B 新镜像写 B → `app_flash_save_meta_b` 写 `target=B` → 100ms 复位 → 加载元数据 → `boot_update_install_b` 校验 B 并搬运 B->A → 校验 A → 切回 `target=A`；检查 A/B 内容、meta 字段（slot A 取新版本、slot B 清空、`copy_progress=0`）与 `seq` 递增。
  - 异常路径：错误 CRC 镜像使 END 返回 `DONE err=CRC`，元数据保持 `target=A`、旧 A 内容不变、不复位；半途停止/2s 超时回 IDLE 不改元数据；重新发起正确镜像并完成搬运。
  - 结果：`W4 E2E TESTS PASS 4585/4585`。
- 新增 `tools/test_ota_tool.py`（mock pyserial，主机自测）：CRC16 标准向量与分块拼接、正常 `BEGIN/DATA/END/DONE` 上传、DATA ACK 丢失重发同 seq、BEGIN 报错不发送 ABORT、END 后 `DONE err=crc` 抛错；5 个测试全部通过。
- 全量主机测试：`W2 86/86`、`W3 88/88`、`W4 296/296`、`NODE 979/979`、`FLASH 72/72`、`BOOT 161/161`、`GATEWAY 81/81`、`E2E 4585/4585`；`python tools/test_ota_tool.py` 5/5 通过。
- 版本镜像构建验证（节点 A Debug，默认配置已恢复 v0.2.0）：
  - v0.2.0：`FLASH 19316B / 24576B`，CRC16 `0x0FB1`，`chunks=151`，`ota_tool.py --dry-run` 与 `meta_tool.py` 输出一致。
  - v0.3.0：`FLASH 19316B / 24576B`，CRC16 `0xD820`，`chunks=151`，与 v0.2.0 `.bin` SHA-256 不同；临时 `.bin` 位于本地忽略目录 `firmware/node_a_app_f103/build/Debug/node_a_v020.bin` / `node_a_v030.bin`。
- 最终构建体积：网关 `FLASH 42848B/512KB (8.17%)`、`RAM 58176B/128KB (44.38%)`；Bootloader `FLASH 7640B/8192B (93.26%)`、`RAM 2680B`；节点 A `FLASH 19316B/24576B (78.60%)`、`RAM 4312B`；节点 B `FLASH 16036B/24576B (65.25%)`、`RAM 4240B`。
- 文档更新：`README.md` 更新状态、CAN OTA ID、软件结构、当前进度、构建/烧录/OTA 使用步骤与已知限制；`CLAUDE.md`（本地忽略）更新当前阶段与体积；本文件补充阶段5记录。
- 硬件验收：2026-12-17 用户确认硬件测试通过。

---

## 七、阶段0~5 收尾状态

1. 分支与合并：阶段0 提交在 `feature/w4-phase0`（`7818fab`、`e5329fe`）；阶段1~3 提交在 `feature/w4`（`b5058ee`、`33dc2b1`、`b05e599`、`8336f16`）；阶段4/5 提交在 `feature/w4-phase4`（`4c4ebd2`、`c9575af`、`2950337`）；已执行 `feature/w4-phase4` → `feature/w4` 合并提交 `adbeabd`，再 `feature/w4` → `main` 合并提交 `77d340a`。三个子分支均为 `main` 祖先，分支保留。
2. 软件测试：全量主机测试与 `test_ota_tool.py` 全部通过（见 6.8）。
3. 硬件测试：2026-12-17 用户确认通过（端到端 OTA、异常用例及 W2/W3 回归）。
4. 未执行项：tag `v0.4-w4` 未打、`develop` 未同步（均在 `bec59a9` W3 点）；无 remote，未 push。
5. 下一阶段 W5：双节点 OTA + 断点续传；Bootloader 余量 552B，W6 回滚扩展前需继续瘦身或优化。
