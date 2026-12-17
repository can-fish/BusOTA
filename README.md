# BusOTA — 车载多节点 OTA 固件分发原型

![status](https://img.shields.io/badge/status-W2%20完成-brightgreen)
![mcu](https://img.shields.io/badge/MCU-STM32F407%20%2B%20STM32F103-blue)
![bus](https://img.shields.io/badge/Bus-CAN%20500kbps-green)

用三块成品模块板 + 一根 CAN 总线，实现「整车 OTA 的缩小版」：

- **网关**（STM32F407；当前 HAL 裸机轮询，W3 迁移 FreeRTOS）从 PC 收固件，经 CAN 分发给多个节点
- **节点**（STM32F103）各自维护双分区 Bootloader，支持分块传输、CRC 校验、**断点续传**、试运行确认与失败回滚
- 全部硬件为成品模块，无自制 PCB

> 本项目为个人学习 / 求职作品，协议为自研简化版，**不是**完整 ISO 14229 UDS 实现。

---

## 演示

| 场景 | 说明 | 视频 |
|---|---|---|
| 三节点在线 | 总线拓扑、心跳、版本号（W2 已实现，串口验证） | 待补 |
| 断点续传 | 升级中拔掉 CAN 线，插回后从断点继续 | 待补 |
| 失败回滚 | 下发坏固件，节点自动回滚旧版本继续工作 | 待补 |

---

## 系统架构

```
PC 上位机 (Python / Tkinter)
   │ USB 串口 115200
   ▼
网关 STM32F407 (W2: HAL 裸机轮询；W3: FreeRTOS)
   ├─ uart_rx   上位机协议解析（W3 任务化）
   ├─ can_tx    CAN 发送队列
   ├─ ota_sched 分块调度 / 断点续传（W4）
   └─ log       日志缓冲
        │ CAN 500kbps（双端 120Ω）
        ├──────────────┬──────────────
        ▼              ▼
   节点 A F103      节点 B F103
   电机节点          人机节点
   TB6612 + 编码器   OLED + 按键
   各自：Bootloader(8K) + App A(24K) + App B(24K) + 参数区(4K)
```

**CAN 报文分配**

| CAN ID | 方向 | 内容 | 周期 |
|---|---|---|---|
| 0x100 | 节点 → 网关 | 心跳 + 版本 + 状态（DLC=8，CRC16） | 100ms |
| 0x200 | 网关 → 节点 | 控制指令 | 20ms |
| 0x300 | 节点 → 网关 | 状态上报 | 50ms |
| 0x7E0 / 0x7E8 | 双向 | 诊断（会话 / 读版本 / 擦除 / 校验） | 事件 |
| 0x700+ | 网关 → 节点 | OTA 数据块（序号 + 负载） | 事件 |

**W2 已实现（0x100 心跳）**：DLC=8，负载为 `[node_id, fw_major, fw_minor, fw_patch, state, seq, crc16_lo, crc16_hi]`，CRC-16/CCITT-FALSE 覆盖前 6 字节；节点 A=`0x01`、节点 B=`0x02` 每 100ms 发送，网关 500ms 无心跳判离线，每秒打印 `[NET] GW/NODE-A/NODE-B` 版本与在线状态。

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
│   ├── Inc/             can_frame.h log.h ringbuf.h crc16.h can_proto.h app_node_proto.h version.h
│   ├── Src/             ringbuf.c log.c crc16.c can_proto.c app_node_proto.c
│   └── test/            test_w2.c  run_host_tests.sh（主机单测）
├── gateway_f407/        工程1  网关（HAL；W3 迁移 FreeRTOS）
│   └── App/             bsp_can  app_gateway
├── node_a_app_f103/     工程2  电机节点应用（App：bsp_can + 心跳接入）
├── node_b_app_f103/     工程3  人机节点应用（App：bsp_can + 心跳接入）
└── node_boot_f103/      工程4  Bootloader（W3 开始，链接在 0x08000000，≤8K）
tools/                   上位机与固件打包工具（W4 加入）
```

**Flash 分区（节点）**

| 区域 | 起始地址 | 大小 |
|---|---|---|
| Bootloader | 0x08000000 | 8K |
| 元数据（双备份） | 0x08002000 | 4K |
| App A（运行区） | 0x08003000 | 24K |
| App B（升级区） | 0x08009000 | 24K |
| 参数区 | 0x0800F000 | 4K |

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
6. 主机单测（可选）：`bash firmware/common/test/run_host_tests.sh`（当前 `W2 HOST TESTS PASS 86/86`）

---

## 工程约定

1. **所有自写代码只写在 `/* USER CODE BEGIN */ … /* USER CODE END */` 之间**，其余区域禁止手改——CubeMX 重新生成会覆盖。
2. `.ioc`、`Drivers/`、`Middlewares/`、`CMakeLists.txt` **必须提交**，保证 clone 下来不装 CubeMX 也能编译。
3. CubeMX 重新生成后，先 `git diff`，确认没有覆盖自写代码、CMakeLists 里的 `common` 库引用还在。
4. 提交信息用 `<type>(<scope>): <中文描述>`，例如 `feat(can): 实现发送队列`。
5. 每个里程碑打 tag：已使用 `v0.1-w1`（W1）、`v0.2-w2`（W2）；后续如 `v0.3-bootloader`、`v0.4-ota` …

---

## 当前进度

- **W0（环境与串口）**：完成。
- **W1（CAN 基础与链路测试）**：完成单板 Silent Loopback 1000 帧零错误与 CAN 驱动栈基线（双板物理层 Bit0 问题记为已知限制跳过）。
- **W2（应用层协议 + 三节点心跳）**：完成。三工程统一 `v0.2.0`，节点 A/B 每 100ms 发送 `0x100` 心跳（版本号/状态/序号/CRC16）；网关 NORMAL 模式监控并在 500ms 无心跳时判离线，串口每秒打印 `[NET] GW/NODE-A/NODE-B` 三节点版本与在线状态。主机单测 `86/86` 通过（`firmware/common/test/run_host_tests.sh`），三工程编译通过（F407 19376B FLASH / 4456B RAM，node A/B 各 15956B / 4400B）。里程碑已合并 `main` 并打 tag `v0.2-w2`。
- **下一阶段 W3**：节点 Bootloader 骨架（Flash 分区/元数据/A-B 切换）；**同期完成网关 FreeRTOS 迁移**（HAL 时基改 TIM6，拆出 `uart_rx` / `can_tx` / `ota_sched` / `log` 任务骨架，先迁移现有心跳与日志，以 W2 三节点串口输出作为回归判据）。FreeRTOS 最迟在 **W4 单节点 OTA 开始前**落地。

---

## 已知限制

- STM32F103 为单 Bank Flash，**升级的节点自身会停机重启**；网关与其他节点不中断。硬件双 Bank 无缝升级需要 Traveo II 这类芯片，属于后续升级方向。
- 协议为自研简化版，未实现 ISO 14229 完整服务集与安全访问。
- 节点应用当前 CAN/外设仍使用 HAL（STM32 的 bxCAN 无 LL 驱动），后续在 W3 Flash 分区落地后按 24KB 实测裁剪 GPIO/USART/TIM 为 LL。
- 网关当前为 HAL 裸机轮询（`HAL_GetTick()` 时间片），FreeRTOS 迁移安排在 W3 前半（计划见 `docs/01` 修订），W2 应用层协议与串口输出不受影响。

---

## License

MIT License，见 [LICENSE](LICENSE)。

> 若后续引入 GPL-3.0 授权的第三方库（如逐飞 CYT4BB7 库），本仓库需相应调整授权方式，或将第三方库隔离为独立仓库。
