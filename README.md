# BusOTA — 车载多节点 OTA 固件分发原型

![status](https://img.shields.io/badge/status-W7%20完成·项目结项-brightgreen)
![mcu](https://img.shields.io/badge/MCU-STM32F407%20%2B%20STM32F103-blue)
![bus](https://img.shields.io/badge/Bus-CAN%20500kbps-green)

用三块成品模块板 + 一根 CAN 总线，实现「整车 OTA 的缩小版」：

- **网关**（STM32F407 + FreeRTOS）从 PC 收固件，经 CAN 分发给多个节点，并广播升级进度
- **节点**（STM32F103）各自维护双分区 Bootloader，支持分块传输、CRC 校验、**断点续传**、试运行确认与失败回滚
- 节点 A 驱动电机速度闭环，节点 B 用 OLED 显示升级进度
- 全部硬件为成品模块，无自制 PCB

> 本项目为个人学习 / 求职作品，协议为自研简化版，**不是**完整 ISO 14229 UDS 实现。

---

## 演示

> 项目已在 W7 硬件验收通过后结项，原 W8 的演示视频录制不再执行；以下场景均已完成，验收状态见各行说明，不提供演示视频。

| 场景 | 说明 |
|---|---|
| 三节点在线 | 总线拓扑、心跳、版本号（W2 完成；W3 在 FreeRTOS 下回归通过） |
| A 区/驻留切换 | Bootloader 读取元数据跳转 App A 或驻留不启动（W3 完成） |
| 单节点 OTA | 串口发 `.bin` → 网关 → CAN → 节点 A/B 写 B → 校验 → 搬运 A → 重启生效（W4 单节点硬件验收通过） |
| 双节点 OTA | 一次上传 `node=AB`，网关依次升级 A、B 并等待两节点重启后版本校验一致（完成并通过硬件验收） |
| 断点续传 | 升级中拔掉 CAN 线，插回后从断点继续，最终两节点版本一致（实现完成、主机测试通过） |
| 失败回滚 | 下发坏固件，节点自动回滚旧版本继续工作（W6 硬件验收通过） |
| 电机速度闭环 | 节点 A 编码器测速 + 20ms PI 速度闭环，OTA 期间自动停机、升级后恢复运行（W7 硬件验收通过） |
| OLED 升级进度 | 节点 B SSD1306 OLED 显示版本与升级进度条，由网关 `0x7F0` 进度广播驱动（W7 硬件验收通过） |

---

## 系统架构

```
PC 上位机 (Python / Tkinter)
   │ USB 串口 115200
   ▼
网关 STM32F407 (FreeRTOS)
   ├─ uart_rx   上位机行协议解析 + 24KB 镜像缓存（支持 node=A/B/AB）
   ├─ can_tx    CAN 发送队列 / 心跳统计 / 0x712、0x722 ACK 路由
   ├─ ota_sched 预检在线 → 双节点串行下发 → 心跳目标版本校验
   └─ log       日志队列发送（USART1 TX）
        │ CAN 500kbps（双端 120Ω）
        ├──────────────┬──────────────
        ▼              ▼
   节点 A F103      节点 B F103
   电机节点          人机节点
   TB6612 + 编码器   OLED + 按键
   各自：Bootloader(10K) + Meta(2K) + App A(24K) + App B(24K) + 参数区(4K)
```

**CAN 报文分配**

| CAN ID | 方向 | 内容 | 周期 |
|---|---|---|---|
| 0x100 | 节点 → 网关 | 心跳 + 版本 + 状态（DLC=8，CRC16） | 100ms |
| 0x200 | 网关 → 节点 | 控制指令 | 20ms |
| 0x300 | 节点 → 网关 | 状态上报 | 50ms |
| 0x7E0 / 0x7E8 | 双向 | 诊断（预留，W4 未使用） | 事件 |
| 0x710 / 0x711 / 0x712 | 网关 ↔ 节点 A | OTA 控制 / 数据 / ACK 状态帧（DLC=8） | 事件 |
| 0x720 / 0x721 / 0x722 | 网关 ↔ 节点 B | OTA 控制 / 数据 / ACK 状态帧（DLC=8） | 事件 |
| 0x7F0 | 网关 → 节点 | OTA 进度广播（state/active_node/percent/err/ver/node_mask，DLC=8） | 事件 |

通用 OTA ID 公式：`0x700 + node_id*0x10 + type`（控制=0、数据=1、ACK=2），节点 A=`0x710~0x712`、节点 B=`0x720~0x722` 均已启用。

**W2 已实现（0x100 心跳）**：DLC=8，负载为 `[node_id, fw_major, fw_minor, fw_patch, state, seq, crc16_lo, crc16_hi]`，CRC-16/CCITT-FALSE 覆盖前 6 字节；节点 A=`0x01`、节点 B=`0x02` 每 100ms 发送，网关 500ms 无心跳判离线，每秒打印 `[NET] GW/NODE-A/NODE-B` 版本与在线状态。

**W4 已实现（单节点 OTA 链路，硬件验收通过）**：
- PC `tools/ota_tool.py` 经 USART1 115200 发送 ASCII 行协议：`OTA_BEGIN` / `OTA_DATA seq=N hex=...`（每行≤128B）/ `OTA_END` / `OTA_ABORT`；网关所有回复通过日志任务输出 `[OTA] ...` 行。
- 网关 `ota_sched` 以窗口 8 帧下发数据，每帧由节点回 `0x712` ACK 推进 `base`；50ms 超时/NACK 从 `base/expected_seq` 重发，最多 5 次，失败/中止向节点发 ABORT。
- 节点 A `app_update` 收到数据按序写入 App B，END 校验长度/CRC16/向量表后写元数据 `target=B` 并 100ms 复位；Bootloader 启动见 `target=B` 校验 B、按 1KB 页搬运到 A、校验 A 后切换 `target=A` 并启动新版本；搬运/元数据失败保留旧状态可重试。

**双节点 OTA 已实现（完成并通过硬件验收）**：
- 串口协议 `OTA_BEGIN node=<A|B|AB>`：一次上传同一份 24KB 镜像缓存，`node=AB` 时批次锁定缓存直至两节点全部结束；`OTA_STATUS` 显示当前目标掩码。
- 网关 `app_ota_sched`：下发前预检目标节点心跳在线（3s 超时）→ 按 A→B 顺序调用单节点发送状态机（各自使用 `0x710~712` / `0x720~722`）→ 每个节点 DONE 后等待重启心跳 `state=APP` 且版本等于目标版本（10s 超时）→ 全部通过才输出 `[OTA] DONE ok nodes=AB`；A 失败不开始 B。
- 节点 B 复用公共 `app_update/app_flash`（已移入 `firmware/common`），接入 `node_id=2` 的 OTA 接收、B 区写入、元数据保存与复位；W4 版节点 B 不含 OTA 接收，双节点 OTA 首次需 ST-Link 烧录基线镜像。
- 上位机 `ota_tool.py --node AB` 显示串口上传进度与 A/B 各自 CAN 进度/版本校验结果；最终仅以批次 `[OTA] DONE ok` 为准。

**断点续传已实现（拔 CAN 线场景，主机测试通过）**：
- 节点 `app_update` 在 2s 无有效 DATA 后进入 `PAUSED`，保留会话参数、`expected_seq` 与 B 区已写前缀；同参数 `START` 幂等返回 `ACK(next_seq)` 恢复接收且不重置 Flash，参数不同回 `BUSY`，`ABORT` 清理回 `IDLE`；节点重启回 `IDLE` 时同参数 `START` 回 0 安全从头重写。
- 网关 `app_ota_tx` 在 START/DATA/END 连续超时后进入 `WAIT_LINK`，不发 `ABORT`、保留任务与镜像缓存；每 500ms 重发同参数 `START` 探测，收到 ACK 后以节点回传的 `next_seq` 为恢复基准继续（`[OTA] RESUME node=A next_seq=k/total`）；重连前同步清空旧 OTA 发送队列、CAN 邮箱与 ACK 队列。
- END 响应丢失时优先通过目标版本心跳确认（避免已升级节点被误当重启重刷）；节点仍挂起则重发 START 得到 `next_seq=total` 后补发 END。
- 上位机 `ota_tool.py` 显示 `WAIT_LINK`/`RESUME` 进度，`--final-timeout` 默认 `0`（无限等待），等待批次 DONE 期间不再自动发送 `OTA_ABORT`。

**W7 已实现（电机速度闭环 + OLED 升级进度，硬件验收通过）**：
- 节点 A 电机：TIM3_CH1（PA6）20kHz PWM 驱动 TB6612，PB0/PB1 控制方向、PB5 使能（外部下拉，复位关断）；TIM2 编码器模式（PA0/PA1）测速，20ms 周期位置式 PI 速度闭环（默认目标 120rpm，可用 CMake 变量 `NODE_A_MOTOR_TARGET_RPM` 覆盖），含积分/输出限幅与抗饱和；收到 OTA 控制帧或 OTA 非 IDLE 状态时自动停机，OTA 回到 IDLE 后恢复运行。
- 节点 B 显示：I2C1（PB6/PB7，400kHz）驱动 SSD1306 128×64 OLED（地址 `0x3C`），1024B 显存按脏页分块刷新（每次最多 1 页），初始化失败每 2s 重试且不影响 CAN/OTA；显示上电版本、`OTA PREPARE`、A/B 分节点百分比进度条、`VERIFY`、`UPGRADE OK` 与错误码。
- 网关进度广播：新增 `0x7F0` 广播帧（`state` 0 IDLE/1 SENDING/2 VERIFYING/3 DONE/4 ERROR、`active_node`、`percent`、`err`、`ver`、`node_mask`），在开始下发、TX 进度变化、verify、批次 DONE（重复 3 次）与失败时发送。

---

## 硬件

| 物料 | 规格 | 数量 |
|---|---|---|
| 网关 | STM32F407VET6 最小系统板 | 1 |
| 节点 | STM32F103C8T6 最小系统板 | 2 |
| CAN 收发器 | SN65HVD230（3.3V） | 3 |
| 终端电阻 | 120Ω | 2（双端） |
| 电机驱动 | TB6612FNG | 1 |
| 电机 | 310 减速电机（带 AB 编码器） | 1 |
| 显示 | 0.96" OLED I2C | 1 |
| 电源 | 5V/2A（逻辑）+ 6V/2A（电机，独立） | 各 1 |

硬件接线按所用模块的引脚标识和本地硬件记录进行。

---

## 软件结构

```
firmware/
├── common/              三块板共用的纯 C 模块（不依赖 HAL，可单测）
│   ├── Inc/             can_frame.h log.h ringbuf.h crc16.h can_proto.h app_node_proto.h ota_proto.h app_update.h app_flash.h version.h flash_layout.h
│   ├── Src/             ringbuf.c log.c crc16.c can_proto.c app_node_proto.c ota_proto.c app_update.c app_flash.c
│   └── test/            test_w2/w3/w4/w4_node/w4_flash/w4_boot/w4_gateway/w4_e2e/w5_dual/w5_resume/w6_rollback/w7_progress.c + run_host_tests.sh
├── gateway_f407/        工程1  网关（HAL + FreeRTOS CMSIS_V2，HAL 时基 TIM6；FLASH 47060B/512KB，RAM 58344B/128KB）
│   └── App/             bsp_can  app_gateway  app_uart  app_ota_rx  app_ota_tx  app_ota_sched（含 0x7F0 进度广播）
├── node_a_app_f103/     工程2  电机节点应用（链接 0x08003000，FLASH 19364B/24KB，RAM 4488B；App：bsp_can + 心跳 + 公共 app_flash/app_update + 试运行确认 + bsp_encoder/app_motor 速度闭环）
├── node_b_app_f103/     工程3  人机节点应用（链接 0x08003000，FLASH 19924B/24KB，RAM 5568B；App：bsp_can + 心跳 + 公共 app_flash/app_update + 试运行确认 + bsp_oled SSD1306 升级进度显示）
└── node_boot_f103/      工程4  Bootloader（FLASH 9424B/10KB，Flash 分区/元数据 v2 双备份/A-B swap/试运行计数/自动回滚/跳转 A 区）
tools/
├── meta_tool.py         元数据镜像生成（W3）
├── ota_tool.py          上位机行协议/分块/CRC/重发/进度（支持 node=A/B/AB）
└── test_ota_tool.py     ota_tool.py mock 串口主机自测
```

**Flash 分区（节点）**

| 区域 | 起始地址 | 大小 |
|---|---|---|
| Bootloader | 0x08000000 | 10K |
| 元数据（双备份） | 0x08002800 | 2K |
| App A（运行区） | 0x08003000 | 24K |
| App B（升级区） | 0x08009000 | 24K |
| 参数区 | 0x0800F000 | 4K（末页 0x0800FC00 为 swap scratch） |

---

## 构建与烧录

**环境**：CLion + STM32CubeMX + STM32CubeCLT + ST-Link

1. 安装 STM32CubeCLT（含 `arm-none-eabi-gcc`、OpenOCD、GDB）
2. CLion → Settings → Toolchains 新建 Embedded 工具链，指向 CubeCLT 的 GCC
3. CLion → Settings → Embedded Development 填入 OpenOCD / CubeMX 路径
4. 打开对应工程目录（含 `.ioc`），CLion 通过 CubeMX 生成 CMake 工程
5. Run 配置选 `OpenOCD Download & Run`
   - F407：`-f interface/stlink.cfg -f target/stm32f4x.cfg`
   - F103：`-f interface/stlink.cfg -f target/stm32f1x.cfg`
6. 主机单测：`bash firmware/common/test/run_host_tests.sh`（当前 W2 `89/89`、W3 `99/99`、W4 `299/299`、NODE `1001/1001`、FLASH `75/75`、BOOT `161/161`、GATEWAY `89/89`、W5 DUAL `197/197`、W5 RESUME `245/245`、E2E `4604/4604`、W6 ROLLBACK `9842/9842`、W7 PROGRESS `29/29`）；上位机工具自测：`python tools/test_ota_tool.py`（`10/10`）
7. 节点三件套烧录顺序：Bootloader ELF → 0x08000000（10KB 布局），节点 App ELF → 0x08003000，元数据 `meta.bin`（`tools/meta_tool.py --copy both` 生成，2KB）→ 0x08002800；W6 新布局与旧 v1 元数据不兼容，升级 W6 固件前需用 ST-Link 重刷三件套；节点 App 不能脱离 Bootloader/元数据单独运行
8. 节点 A OTA 初始镜像需包含 `app_update`（v0.2.0）；升级镜像可独立配置版本后编译：
   ```bash
   cd firmware/node_a_app_f103
   cmake --preset Debug -DNODE_A_FW_VERSION_MINOR=3
   cmake --build build/Debug
   arm-none-eabi-objcopy -O binary build/Debug/node_a_app_f103.elf node_a_v030.bin
   # 恢复默认 v0.2.0: cmake --preset Debug -DNODE_A_FW_VERSION_MINOR=2
   ```
   节点 A 默认电机目标转速为 120rpm，可在配置时追加 `-DNODE_A_MOTOR_TARGET_RPM=180` 生成不同目标转速镜像，便于 OTA 前后观察转速变化。
9. 上位机 OTA（USB-TTL 接网关 USART1 PA9/PA10，115200）：
   ```bash
   python tools/ota_tool.py node_a_v030.bin --dry-run --version 0.3.0
   python tools/ota_tool.py node_a_v030.bin --node A --version 0.3.0 --port COMx
   python tools/ota_tool.py node_a_v030.bin --node AB --version 0.3.0 --port COMx
   ```
   工具会输出串口发送进度、A/B 各自的 CAN 进度与版本校验结果；最终以 `[OTA] DONE ok nodes=...` 判定成功；断链期间会显示链路等待/断点恢复进度；上传阶段失败时发送 `OTA_ABORT` 并返回非 0，等待最终 DONE 期间不自动中止网关任务。
10. 双节点 OTA 硬件验收已完成（2026-12-18 用户确认通过）。验收路径：①A、B 烧录双节点 OTA 基线版 Bootloader + `target=A` 元数据 + 节点 App（W4 节点 B 含 OTA 接收前先 ST-Link 烧录一次）；②`--node AB --version 0.3.0` 上传同一镜像，确认 `[OTA] NODE A DONE ok ver=v0.3.0` → `[OTA] NODE B DONE ok ver=v0.3.0`；③确认两节点重启后网关 `[NET]` 均显示 v0.3.0；④异常项：节点 B 离线预检失败不写 A、A 失败不开始 B、中途 `OTA_ABORT` 取消批次。
11. 断点续传硬件验收步骤（留档；项目已于 W7 硬件验收通过后结项）：①两节点烧录支持断点续传的基线镜像；②`--node AB` 上传新版本，在 A 下发约 30% 时拔掉 CAN 线并保持 >5s（超过节点 2s 挂起超时）；③插回后确认日志出现 `[OTA] WAIT_LINK node=A` → `[OTA] RESUME node=A next_seq=k/total` 且从断点继续而非从头重写；④在 B 升级过程中重复拔插；⑤最终两节点重启后版本一致且均为目标版本；⑥异常项：等待期间上位机 `OTA_ABORT` 能中止任务、节点复位后从 `next_seq=0` 安全重传。

---

## 文档与调试记录

开发期调试记录随仓库归档（历史文档，数据以 README 为准）：

| 文档 | 内容 |
|---|---|
| [00-hardware-wiring.md](docs/00-hardware-wiring.md) | 物料、引脚分配、接线与上电前检查、CAN 位时序参数 |
| [01-project-plan-and-architecture.md](docs/01-project-plan-and-architecture.md) | 八周计划、驱动清单、CubeMX 配置、Flash 分区原始设计 |
| [02-w1-can-plan.md](docs/02-w1-can-plan.md) | W1 CAN 链路调试计划 |
| [02-w1-can-link-test-guide.md](docs/02-w1-can-link-test-guide.md) | W1 CAN 回环/链路测试指南与验收判定 |
| [03-w3-bootloader-debug-log.md](docs/03-w3-bootloader-debug-log.md) | W3 Bootloader 骨架与网关 FreeRTOS 迁移调试 |
| [04-w4-ota-debug-log.md](docs/04-w4-ota-debug-log.md) | W4 单节点 OTA 协议设计与调试 |
| [05-w5-dual-node-debug-log.md](docs/05-w5-dual-node-debug-log.md) | W5 双节点 OTA 调试与硬件验收 |
| [06-w5-resume-debug-log.md](docs/06-w5-resume-debug-log.md) | 断点续传设计与调试 |
| [07-w6-rollback-debug-log.md](docs/07-w6-rollback-debug-log.md) | W6 试运行确认、自动回滚与破坏性测试验收 |

---

## 工程约定

1. **所有自写代码只写在 `/* USER CODE BEGIN */ … /* USER CODE END */` 之间**，其余区域禁止手改——CubeMX 重新生成会覆盖。
2. `.ioc`、`Drivers/`、`Middlewares/`、`CMakeLists.txt` **必须提交**，保证 clone 下来不装 CubeMX 也能编译。
3. CubeMX 重新生成后，先 `git diff`，确认没有覆盖自写代码、CMakeLists 里的 `common` 库引用还在。
4. 提交信息用 `<type>(<scope>): <中文描述>`，例如 `feat(can): 实现发送队列`。
5. 里程碑 tag：开发期曾使用 `v0.1-w1`（W1）、`v0.2-w2`（W2），结项清理时已删除，当前仓库无 tag；如需发布版本可从 `main` 重新打。

---

## 当前进度

- **W0（环境与串口）**：完成。
- **W1（CAN 基础与链路测试）**：完成单板 Silent Loopback 1000 帧零错误与 CAN 驱动栈基线（双板物理层 Bit0 问题记为已知限制跳过）。
- **W2（应用层协议 + 三节点心跳）**：完成。三工程统一 `v0.2.0`，节点 A/B 每 100ms 发送 `0x100` 心跳（版本号/状态/序号/CRC16）；网关 NORMAL 模式监控并在 500ms 无心跳时判离线，串口每秒打印 `[NET] GW/NODE-A/NODE-B` 三节点版本与在线状态。主机单测 `86/86` 通过（`firmware/common/test/run_host_tests.sh`），三工程编译通过（F407 19376B FLASH / 4456B RAM，node A/B 各 15956B / 4400B）。里程碑已合并 `main`（开发期曾打 tag `v0.2-w2`，结项清理时已删除）。
- **W3（Bootloader 骨架 + 网关 FreeRTOS）**：完成并通过硬件验收。网关迁移 FreeRTOS CMSIS_V2 + TIM6 时基，拆出 `log`/`uart_rx`/`can_tx`/`ota_sched` 四任务，W2 三节点 `[NET]` 输出保持一致；新增 `node_boot_f103`（0x08000000/8K，FLASH 7860B），实现 Flash 分区、64B 元数据双备份（copy0/copy1 + CRC16 + seq）、启动校验跳转 A 区/驻留切换；节点 A/B 应用迁移至 `0x08003000`（各 15992B）并重定位向量表；`tools/meta_tool.py` 生成元数据。主机单测 `W2 86/86` + `W3 88/88` 通过；详见 `docs/03-w3-bootloader-debug-log.md`。
- **W4（单节点 OTA，完成并通过硬件验收）**：
  - 阶段0：Bootloader 日志瘦身（`boot_log.c`）+ 节点版本独立配置（`NODE_A/B_FW_VERSION_*`）。
  - 阶段1：公共 `ota_proto.c/h`（CAN 帧编解码/分帧/镜像校验）+ `test_w4.c` + `tools/ota_tool.py` 初版。
  - 阶段2：节点 A `app_flash.c`（B 区页擦/半字写/跨页/奇数补 0xFF/重试幂等 + `target=B` 元数据保存）与 `app_update.c`（START/DATA/END/ABORT 状态机、ACK/NACK、校验后 100ms 复位），节点 A 复用 `boot_flash/boot_meta`，FLASH `19316B/24576B`（78.60%）。
  - 阶段3：Bootloader `boot_update.c`（校验 B、按 1KB 页搬运 B->A、校验 A、切换 `target=A` 清空 slot B），FLASH `7640B/8192B`（余量 552B），失败保持元数据可重试。
  - 阶段4：网关 `app_ota_rx/app_ota_tx/app_uart` + FreeRTOS 队列/任务接线（USART1 RX 中断 + 512B 环形缓冲、24KB 静态镜像缓存、窗口 8/50ms 超时重发、0x712 ACK 路由），网关 FLASH `42848B/512KB`，RAM `58176B/128KB`。
  - 阶段5：主机软件级端到端与异常用例测试（节点 App→B→元数据→Bootloader 搬运；`ota_tool.py` mock 串口流程；全量主机测试合计 `86+88+296+979+72+161+81+4585` 项全部通过）；本地测试镜像：v0.2.0 `19316B/crc=0x0FB1`、v0.3.0 `19316B/crc=0xD820`。
  - 真实硬件验收通过（2026-12-17 用户确认）；`feature/w4-phase4` → `feature/w4` → `main` 合并完成；tag `v0.4-w4` 未打。
- **双节点 OTA（完成并通过硬件验收）**：
  - 公共 `app_update/app_flash` 移入 `firmware/common`，节点 B 接入 `node_id=2` OTA 接收（CAN ID `0x720~0x722`）；节点 A/B FLASH 均 `19316B/24KB`，RAM `4312B`。
  - 网关新增 `app_ota_sched`：目标掩码 `node=A/B/AB`、预检在线、A→B 串行下发、每节点重启后心跳版本校验、失败门控与批次级 `DONE`；`can_tx` 同时路由 `0x712/0x722`；网关 FLASH `44540B/512KB`、RAM `58336B/128KB`。
  - 主机测试新增 `test_w5_dual.c`（`197/197`），W4 GATEWAY 更新为 `89/89`，Python 工具测试 `10/10`，全量主机测试与四工程构建通过；硬件验收通过（2026-12-18 用户确认，W4 烧录测试与双节点 OTA 测试均完成），代码提交见 `main@1b0b91c`。
- **断点续传（拔 CAN 线续传，实现完成、主机测试通过）**：
  - 节点 `app_update` 新增 `PAUSED` 会话态，2s 超时保留 `expected_seq` 与 B 区前缀；同参数 `START` 幂等返回 `next_seq`，PAUSED 忽略旧 DATA，ABORT/重启走清理或从 0 安全重传。
  - 网关 `app_ota_tx` 新增 `WAIT_LINK`/`RESUME`：超时不再发 ABORT，每 500ms START 探测并按节点 `next_seq` 恢复；END 响应丢失通过心跳目标版本或重发 END 收敛；`flush_tx` 清空旧发送队列与 CAN 邮箱；`target_confirmed` 确认已重启到目标版本。
  - 上位机显示断链/断点恢复进度，最终等待默认无限且不自动中止网关；新增 `test_w5_resume.c`（`245/245`），主机全量测试、Python 测试（`10/10`）与四工程构建通过；节点 A/B FLASH 均 `19416B/24KB`，网关 FLASH `46192B/512KB`、RAM `58344B/128KB`。
  - 已完成断点续传主机测试、工具测试与四工程构建验证。
- **W6 回滚（硬件验收通过，2026-12-18 用户确认）**：
  - 分区调整 Boot 10K + Meta 2K（copy0 0x08002800 / copy1 0x08002C00），App A/B/Param 地址不变；元数据 v2 增加 `trial_boots`、`swap_stage`、`swap_dir`、swap 页进度与 `TRIAL` 状态。
  - 节点 App END 写 `target=B`/`B=TRIAL`；启动并稳定运行 1s 后调用 `app_flash_confirm_a` 将 A 转 VALID 并清 B 备份；确认前心跳上报 `TRIAL`，网关 verify 只认 `APP`。
  - Bootloader 对有效旧 A 做 24 页 A/B swap（Param 末页 scratch + 元数据逐阶段日志，掉电可续跑）；A 试运行最多 3 次，超限或校验失败自动反向 swap 回滚旧版本。
  - 网关 verify 超时 10s→15s；新增 `test_w6_rollback.c`（`9842/9842`，含安装/回滚全部 flash 操作点逐点掉电注入）；节点 A/B FLASH 均 `20068B/24KB`，Bootloader `9424B/10KB`，网关 `46220B/512KB`；硬件验收步骤见 `docs/07-w6-rollback-debug-log.md`。
- **W7 电机与 OLED（完成并通过硬件验收，2026-12-18 用户确认，项目在 W7 收尾）**：
  - 节点 A：`bsp_encoder`（TIM2 编码器模式，11 PPR×30 减速比=1320 counts/rev）与 `app_motor`（TIM3_CH1 PA6 20kHz PWM，20ms 位置式 PI 速度闭环，默认目标 120rpm，`NODE_A_MOTOR_TARGET_RPM` 可覆盖，积分/输出限幅与抗饱和）；OTA 控制帧到来或 OTA 非 IDLE 状态自动停机，回到 IDLE 恢复运行；FLASH `19364B/24KB`，RAM `4488B`。
  - 节点 B：`bsp_oled` 驱动 I2C1 SSD1306 128×64 OLED（0x3C，400kHz），1024B 显存按脏页分块刷新（每次最多 1 页），初始化失败 2s 重试不影响 CAN/OTA；显示上电版本、`OTA PREPARE`、A/B 百分比进度条、`VERIFY`、`UPGRADE OK Vx.y.z` 与错误码；FLASH `19924B/24KB`，RAM `5568B`。
  - 网关/协议：`ota_proto` 新增 `0x7F0` 进度广播帧（state/active_node/percent/err/ver/node_mask，DLC=8），`app_ota_sched`/`app_ota_tx` 在开始、进度变化、verify、DONE 与失败时广播；网关 FLASH `47060B/512KB`，RAM `58344B/128KB`；Bootloader 维持 `9424B/10KB`。
  - 新增 `test_w7_progress.c`（`29/29`）；全量主机测试（含 W7 PROGRESS）与四工程构建通过；硬件验收通过（节点 A 电机/编码器闭环与节点 B OLED/进度显示实物验收通过）。
- **项目结项（2026-12-18）**：项目进度以 W7 结束，W7 硬件验收通过即项目完成；原 W8 打磨阶段（文档/视频/简历）不再执行，不录制演示视频。

---

## 已知限制

- STM32F103 为单 Bank Flash，**升级的节点自身会停机重启**；网关与其他节点不中断。硬件双 Bank 无缝升级需要 Traveo II 这类芯片，属于后续升级方向。
- 协议为自研简化版，未实现 ISO 14229 完整服务集与安全访问。
- 节点应用当前 CAN/外设仍使用 HAL（STM32 的 bxCAN 无 LL 驱动），后续按 24KB 实测裁剪 GPIO/USART/TIM 为 LL。
- 节点 Bootloader 当前占 9424B/10KB（余量 816B）；W6 将 Meta 从 4KB 缩为 2KB、Boot 扩为 10KB，元数据升级为 v2（旧 v1 元数据拒绝，需 ST-Link 重刷基线）；首次安装（A 无有效旧镜像）仍覆盖拷贝 B->A、不做 trial；swap 每页 3 次元数据保存，硬件验收已通过（2026-12-18）。
- 已支持双节点 OTA 与拔 CAN 线后的断点续传；尚未实现网关/节点掉电重启后的持久化续传（网关镜像缓存仍为 RAM 单份，节点无持久化进度；重启后最多从 `next_seq=0` 重写）；`tx_busy` 期间不接受新 BEGIN；网关 USART1 RX 中断在 `app_uart_init()` 中运行时使能（`.ioc` 未加 USART1 NVIC 项，CubeMX 重新生成不影响该自写代码）。

---

## License

MIT License，见 [LICENSE](LICENSE)。

> 若后续引入 GPL-3.0 授权的第三方库（如逐飞 CYT4BB7 库），本仓库需相应调整授权方式，或将第三方库隔离为独立仓库。
