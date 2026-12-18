# BusOTA 项目计划与软件架构（v1.0 · 2026-11-16）

> 开发环境：CLion + STM32CubeMX + ST-Link（SWD）
> 工具链：STM32CubeCLT（含 arm-none-eabi-gcc / OpenOCD / STM32CubeProgrammer）
> 原则：三个固件工程 + 一个上位机，边界清晰，每周有可演示产物。

> **结项状态（2026-12-18 · W7 完成·项目结项）**：项目已完成 W0~W7 全部里程碑，W7 硬件验收通过（用户确认，节点 A 电机/编码器闭环与节点 B OLED/升级进度显示）即项目完成，不再进入 W8。原 W8「打磨（文档、视频、简历）」不再执行，**不录制三条演示视频**；项目进度以 W7 结束。各阶段结果详见 `README.md` 当前进度与 `docs/` 调试记录。

> **进度更新（2026-12-17 · W3 完成）**：W3 已完成、通过硬件验收并合并到 `main@836bea5`（merge commit `chore(project): W3 收工——Bootloader 骨架与网关 FreeRTOS`，tag `v0.3-w3` 未打）：网关迁移 FreeRTOS CMSIS_V2 + TIM6 时基（`log`/`uart_rx`/`can_tx`/`ota_sched` 四任务，W2 三节点 `[NET]` 回归通过）；新增 `node_boot_f103` Bootloader 骨架（0x08000000/8K，FLASH 7860B），实现 Flash 分区、64B 元数据双备份（copy0/copy1 + CRC16 + seq）、启动校验跳转 A 区/驻留切换；节点 A/B 应用迁移至 `0x08003000`（各 15992B）并重定位向量表；主机测试 `W2 86/86` + `W3 88/88` 通过，详见 `docs/03-w3-bootloader-debug-log.md`。W2 里程碑已合并 `main@9a304ed`（tag `v0.2-w2`）。

---

## 一、最终物料清单（总预算 ≈ ¥160）

| # | 物料 | 规格/搜索词 | 数量 | 参考价 |
|---|---|---|---|---|
| 1 | 网关主控 | STM32F407VET6 最小系统板 | 1 | ¥65 |
| 2 | 节点主控 | STM32F103C8T6 蓝板（原装 ST） | 2 | ¥9×2 |
| 3 | CAN 收发器 | SN65HVD230 模块 3.3V | 3 | ¥6×3 |
| 4 | 终端电阻 | 120Ω 1/4W | 4 | ¥1×4 |
| 5 | 电机驱动 | TB6612FNG 模块 | 1 | ¥6 |
| 6 | 电机 | 310 减速电机 带 AB 编码器 | 1 | ¥15 |
| 7 | 显示 | 0.96 OLED I2C SSD1306 | 1 | ¥8 |
| 8 | 串口 | USB-TTL CH340 | 1 | ¥8 |
| 9 | 逻辑电源 | 5V/2A 适配器 | 1 | ¥15 |
| 10 | 电机电源 | 6V/2A 适配器（独立） | 1 | ¥15 |
| 11 | 面包板 | 830 孔 | 3 | ¥6 |
| 12 | 杜邦线 | 公公/公母 | 若干 | ¥10 |
| 13 | 下载器 | ST-Link V2 | 1 | 已有 |
| 14 | 万用表 / 逻辑分析仪 | — | — | 工作室 |

**已有可省**：OLED、USB-TTL、面包板、杜邦线、ST-Link。
**只买缺的**：约 ¥100~120。

---

## 二、工程划分（4 个工程）

```
BusOTA/
├── 00-hardware-wiring.md
├── 01-project-plan-and-architecture.md      ← 本文件
├── firmware/
│   ├── common/                   # 三块板共用的纯 C 模块（不依赖 HAL）
│   │   ├── can_proto.c/h         # CAN 报文 ID 与编解码
│   │   ├── ota_proto.c/h         # 分块传输协议（序号/偏移/ACK）
│   │   ├── crc16.c/h             # CRC16-CCITT
│   │   ├── ringbuf.c/h           # 环形缓冲
│   │   └── version.h             # 版本号/节点 ID 定义
│   ├── gateway_f407/             # 工程 1：网关（.ioc + CMake）
│   ├── node_a_app_f103/          # 工程 2：电机节点应用
│   ├── node_b_app_f103/          # 工程 3：人机节点应用
│   └── node_boot_f103/           # 工程 4：节点 Bootloader（两个节点共用）
├── tools/
│   ├── ota_tool.py               # 上位机（Tkinter）
│   └── fw_packager.py            # .bin → 分块 + CRC
└── docs/
```

**为什么 Bootloader 单独一个工程**：它必须链接在 0x08000000、≤8KB，和应用的地址空间完全不重叠；混在一个工程里迟早踩坑。

---

## 三、驱动清单：哪些 CubeMX 生成、哪些自己写

### 3.1 CubeMX 负责生成（不用手写）

| 外设 | 生成内容 |
|---|---|
| GPIO | 初始化、时钟使能 |
| CAN1 | 位时序、过滤器、中断入口 `HAL_CAN_RxFifo0MsgPendingCallback` |
| USART1 | 波特率、DMA/中断、`HAL_UART_RxCpltCallback` |
| TIM2/3/4 | 时基、PWM、编码器模式初始化 |
| I2C1 | 初始化、`HAL_I2C_Master_Transmit` |
| FreeRTOS | 任务/队列/信号量骨架（仅网关） |
| 时钟树 | SystemInit、72/168MHz 配置 |

### 3.2 需要自己写的驱动 / 模块

| 模块 | 文件 | 难度 | 说明 |
|---|---|---|---|
| CAN 发送队列 | `bsp_can.c` | ★★ | 3 个邮箱不够用时要排队 |
| 环形缓冲 | `ringbuf.c` | ★ | 串口/CAN 接收解耦，你已会 |
| CRC16 | `crc16.c` | ★ | 查表法 |
| CAN 应用层协议 | `can_proto.c` | ★★ | 报文 ID、字节序、DLC 约定 |
| OTA 分块协议 | `ota_proto.c` | ★★★ | 序号、偏移、ACK、重传、状态机 |
| Flash 页擦写封装 | `boot_flash.c` / `app_flash.c` | ★★★ | F1 是 1KB 页，按页擦除 |
| 元数据双备份 | `boot_meta.c` | ★★★ | 断电安全，带拷贝进度 |
| Bootloader 主流程 | `boot_main.c` | ★★★ | 判断启动区、跳转、向量表 |
| 编码器测速 | `bsp_encoder.c` | ★★ | TIM2 编码器模式 + 定周期取差值 |
| 电机 PI 闭环 | `app_motor.c` | ★★ | 位置式 PI + 限幅 + 抗饱和 |
| SSD1306 OLED | `bsp_oled.c` | ★★ | I2C + 显存 + 6x8/8x16 字库 |
| 按键消抖 | `bsp_key.c` | ★ | 20ms 采样 + 状态机 |
| 上位机 | `ota_tool.py` | ★★★ | 串口 + 分块 + 进度 + 日志 |

---

## 四、CubeMX 关键配置

### 4.1 网关 STM32F407VET6

| 项 | 配置 |
|---|---|
| 时钟源 | HSE 外部晶振（先看板子丝印是 8M 还是 25M） |
| 主频 | 168MHz，APB1 = 42MHz |
| CAN1 | PB8/PB9，500kbps：Prescaler 7、BS1 8、BS2 3、SJW 1 |
| CAN 中断 | RX0 中断使能，优先级 5 |
| USART1 | PA9/PA10，115200，开启 RX 中断或 DMA |
| FreeRTOS | CMSIS_V2，4 任务：`uart_rx` / `can_tx` / `ota_sched` / `log`（W3 前半实施，当前 W2 为裸机轮询） |
| HAL 时基 | **改成 TIM6**（不要和 FreeRTOS 的 SysTick 抢） |
| 看门狗 | 可选：IWDG 4s |

### 4.2 节点应用 STM32F103C8T6

| 项 | 配置（节点 A / 节点 B） |
|---|---|
| 时钟 | HSE 8MHz → 72MHz，APB1 = 36MHz |
| CAN1 | PA11/PA12，500kbps：Prescaler 9、BS1 5、BS2 2、SJW 1 |
| TIM3 | PWM CH1 → PA6，20kHz（TB6612） |
| TIM2 | Encoder Mode，PA0/PA1（节点 A） |
| TIM4 | 1ms 中断（裸机时基） |
| I2C1 | PB6/PB7，400kHz（节点 B） |
| GPIO | PC13 LED；PB0/PB1 方向或按键 |
| 库 | **逐外设选 LL**，省 Flash（24KB 很紧） |
| 链接地址 | FLASH ORIGIN = **0x08003000**，LENGTH = 24K |
| 向量表 | `main()` 开头 `SCB->VTOR = 0x08003000;` |

### 4.3 节点 Bootloader STM32F103C8T6

| 项 | 配置 |
|---|---|
| 时钟 | 72MHz，APB1 36MHz |
| CAN1 | 同上 500kbps |
| FLASH 编程 | 使能 HAL_FLASH 或直接用标准库寄存器操作 |
| 链接地址 | FLASH ORIGIN = **0x08000000**，LENGTH = **8K** |
| 无 RTOS | 纯轮询 + 状态机 |

### 4.4 Flash 分区（两张表放一起看）

| 区域 | 起始 | 大小 | 谁写 |
|---|---|---|---|
| Bootloader | 0x08000000 | 8KB | 烧录 |
| 元数据（双备份） | 0x08002000 | 4KB | Bootloader |
| App A（运行区） | 0x08003000 | 24KB | 烧录 + 拷贝目标 |
| App B（升级区） | 0x08009000 | 24KB | OTA 写入 |
| 参数区 | 0x0800F000 | 4KB | 应用 |

> W6 实际调整为 Bootloader 10KB、元数据 2KB（0x08002800 起，双备份各 1KB），App A/B 与参数区地址不变；末页 0x0800FC00 为 swap scratch。

---

## 五、CLion + CubeMX + ST-Link 环境搭建

1. **装 STM32CubeCLT**（ST 官网免费）：一次带来 `arm-none-eabi-gcc`、OpenOCD、GDB、STM32CubeProgrammer。
2. **CLion → Settings → Toolchains**：新建一个 "Embedded" 工具链，编译器指向
   `...\STMicroelectronics\STM32CubeCLT_xxx\GNU-tools-for-STM32\bin\arm-none-eabi-gcc.exe`
3. **CLion → Settings → Embedded Development**：
   - OpenOCD 路径：`...\STM32CubeCLT_xxx\OpenOCD\bin\openocd.exe`
   - STM32CubeMX 路径、STM32CubeProgrammer 路径一并填上
4. **新建工程**：`New Project → STM32CubeMX`，选芯片 → 在 CubeMX 里按第 4 节配置 → Generate。
   （CubeMX 的 Project Manager 里 Toolchain 选 **CMake** 也可以，效果一样。）
5. **Run Configuration**：新建 `OpenOCD Download & Run`
   - F407：OpenOCD 参数 `-f interface/stlink.cfg -f target/stm32f4x.cfg`
   - F103：`-f interface/stlink.cfg -f target/stm32f1x.cfg`
6. **ST-Link 接线**：SWDIO / SWCLK / GND / 3.3V（只用 3.3V 做参考，**不要用 ST-Link 供电带电机**）。
7. **常见报错**：OpenOCD 报 `open failed` → 用 Zadig 给 ST-Link 装 WinUSB 驱动；报 `target not found` → 检查 BOOT0=0、共地。

**CMake 关键参数**（CMakeLists.txt 里确认）：
```cmake
add_compile_definitions(STM32F103xB USE_HAL_DRIVER)
add_link_options(-T${CMAKE_SOURCE_DIR}/STM32F103C8Tx_FLASH.ld
                 -specs=nano.specs -specs=nosys.specs -Wl,--gc-sections)
```

---

## 六、阶段计划大纲（项目已于 W7 结项）

| 周 | 目标 | 写什么 | 验收（周末能演示） |
|---|---|---|---|
| **W0** | 硬件找齐 + 环境搭好 | 无代码 | 三块板能被 ST-Link 识别，串口能打印 |
| **W1** | 单节点跑通 CAN | `bsp_can.c` `ringbuf.c` `main` | CAN 回环 1000 帧零错误；两板互发计数一致 |
| **W2** | 应用层协议 + 心跳（✅ 已完成） | `can_proto.c` `crc16.c` `app_node_proto.c` `app_gateway.c` | 网关串口能打印三个节点心跳与版本号（已完成；实际网关保持裸机轮询，FreeRTOS 顺延 W3） |
| **W3** | Bootloader 骨架 + 网关 FreeRTOS 迁移（✅ 已完成） | `boot_main.c` `boot_flash.c` `boot_meta.c`；网关 FreeRTOS：TIM6 时基 + `uart_rx` / `can_tx` / `ota_sched` / `log` 任务骨架，迁移现有心跳/日志 | 手动改元数据能让节点在 A 区/不启动之间切换；W2 三节点心跳串口输出在 FreeRTOS 下保持一致（均已通过，见 `docs/03-w3-bootloader-debug-log.md`） |
| **W4** | 单节点 OTA（✅ 已完成并通过硬件验收） | `ota_proto.c` `app_update.c` `ota_tool.py` 初版 | 串口发 .bin → CAN 下发 → 写入 B → 校验 → 拷贝 → 重启生效 |
| **W5** | 双节点 + 断点续传（✅ 已完成，双节点 OTA 硬件验收通过；断点续传主机测试通过） | 网关 `ota_sched`、上位机进度 | 升级中拔 CAN 线，插回后从断点继续，两节点版本一致 |
| **W6** | 回滚 + 破坏性测试（✅ 已完成并通过硬件验收） | `boot_meta.c` 完善、测试脚本 | 发坏固件自动回滚；断电/拔线 30 次零变砖 |
| **W7** | 电机与 OLED 接入（✅ 已完成并通过硬件验收，项目收尾） | `bsp_encoder.c` `app_motor.c` `bsp_oled.c` | 电机速度闭环 + OLED 显示升级进度 |
| **W8** | 打磨（❌ 不执行，项目已在 W7 结项） | 文档、视频、简历 | 三条演示视频 + 项目 README（演示视频不录制） |

**每周固定动作**：周六写代码，周日跑验收 + 记一条"这周踩的坑"（面试素材）。

> **FreeRTOS 加入时机（2026-12-16 修订）**：原 W1 计划表将"FreeRTOS 任务化"排在 W2，但 W2 实际只完成协议+心跳并保持裸机轮询，未引入 RTOS。为避免 W4 同时调 RTOS 与 OTA 调度，调整为：
> - **W3 前半**（Bootloader 开发在 F103 节点侧，不依赖 RTOS，可并行）：网关 CubeMX 启用 FreeRTOS（CMSIS_V2），HAL 时基改 TIM6，拆出 `uart_rx` / `can_tx` / `ota_sched` / `log` 四个任务骨架，先把现有 W2 心跳接收与日志迁移；以三节点 `[NET]` 输出不变作为回归判据。
> - **W3 后半 / 最迟 W4 开始前**：完成 RTOS 版本验收，`ota_sched` 空壳就位；Bootloader 骨架同步推进。
> - **W4 起**：单节点 OTA 直接在 FreeRTOS 任务/队列上实现，不再回头改裸机网关。

---

## 七、这周（W0）就做的三件事

1. 按 `00-hardware-wiring.md` 找齐物料，用万用表过一遍"上电前 5 项检查"。
2. 装 STM32CubeCLT，在 CLion 里配好 Embedded 工具链和 OpenOCD。
3. 分别新建 F407 和 F103 的空白工程，各点一个 LED + 串口打印，确认 **编译 → 下载 → 运行** 这条链路是通的。

链路没通之前，不要开始写 CAN。

---

## 八、风险与预案

| 风险 | 触发信号 | 预案 |
|---|---|---|
| 兼容片 CAN 异常 | 回环正常、Normal 模式无波形 | 换原装 F103C8T6 |
| 节点 24KB 不够 | 链接报 `region FLASH overflowed` | 节点改全 LL；仍超则 App 缩到 20KB（B 区同缩） |
| 面包板丢帧 | 错误计数随机增长 | CANH/CANL 用整根线直连，缩短总线 |
| ST-Link 连不上 | OpenOCD `open failed` | Zadig 装 WinUSB；换 USB 口 |
| 电机拉垮电源 | 加载后 MCU 重启 | 电机电源独立 + 共地 + 加大滤波电容 |
