# W3 Bootloader 与网关 FreeRTOS 调试记录（2026-12-17）

> 对应里程碑：`main@836bea5` W3 收工 merge commit（合并 `feature/w3`，tag `v0.3-w3` 未打）
> 目标：节点 Bootloader 骨架（A 区启动/驻留切换）+ 网关 FreeRTOS 最小迁移

---

## 一、W3 交付内容

### 1. 网关 FreeRTOS 最小迁移（`firmware/gateway_f407`）

- CubeMX 启用 FreeRTOS **CMSIS_V2**，HAL 时基由 SysTick 切换为 **TIM6**（SysTick 专供 FreeRTOS）
- 四个任务骨架：

| 任务 | 入口 | 周期/触发 | W3 职责 |
|---|---|---|---|
| `log` | `StartTask01` | 阻塞等待日志队列 | 从 16 深度 × 160B 日志队列取行，独占 USART1 发送 |
| `uart_rx` | `StartTask02` | 100ms 空转 | 保留骨架，W4 接上位机协议解析 |
| `can_tx` | `StartTask03` | 10ms | 整体迁入 W2 裸机循环：`bsp_can_poll`、`bsp_can_recv` → `app_gateway_handle_frame`、总线统计、`app_gateway_poll` |
| `ota_sched` | `StartTask04` | 100ms 空转 | 保留骨架，W4 扩展 OTA 调度 |

- `common/Src/log.c`：`log_printf` 的 `line[160]` 由 `static` 改为栈上局部缓冲，避免多任务并发格式化互相覆盖
- `freertos.c`：新增 `log_queue` 与 `gateway_log_sink`；调度器启动前直接同步 `HAL_UART_Transmit`（保证 `[BOOT]` 日志立即输出），启动后非阻塞入队
- `main.c`：`log_init(gateway_log_sink)`；删除旧裸机 `while` 循环与同步 UART sink
- 为保持 W2 心跳状态只由一个任务访问，W2 裸机循环整体放入 `can_tx` 任务，`ota_sched` 仅留空壳，避免跨任务竞争
- 编译结果：`FLASH 33664B (6.42%)`、`RAM 32376B (24.70%)`（`text 33560 + data 96`）
- 回归：`W2 HOST TESTS PASS 86/86`；硬件串口三节点 `[NET]` 输出与 W2 一致（验收通过）

### 2. 节点 Bootloader 骨架（`firmware/node_boot_f103`）

- F103C8T6 / 72MHz / USART1 115200 / PC13 `BOOT_LED`，无 CAN、无 RTOS
- 链接：`FLASH ORIGIN=0x08000000, LENGTH=8K`；Debug 构建也强制 `-Os`
- 编译结果：**`FLASH 7860B / 8192B (95.95%)`，`text 7768 + data 92`，RAM 2072B**（余量仅 332B，W4 加功能前需先裁剪或优化）

#### Flash 分区（`common/Inc/flash_layout.h`）

| 区域 | 起始 | 大小 | 页号 |
|---|---|---|---|
| Bootloader | 0x08000000 | 8KB | 0–7 |
| 元数据 Meta | 0x08002000 | 4KB | 8–11 |
| App A（运行区） | 0x08003000 | 24KB | 12–35 |
| App B（升级区） | 0x08009000 | 24KB | 36–59 |
| Param | 0x0800F000 | 4KB | 60–63 |

元数据双备份：copy0 @ `0x08002000`，copy1 @ `0x08002400`，各占独立 1KB 页；有效判据 = magic + version + size + target + CRC16。加载时取有效且 `seq` 最大的一份；写入时擦除/写入**另一份副本**，`seq = 当前有效最大 seq + 1`，写完回读校验，旧副本保留作掉电兜底。

#### 64 字节元数据布局

| 偏移 | 字段 | 类型 |
|---|---|---|
| 0 | `magic` = `0x41544F42` ("BOTA" 小端) | u32 |
| 4 | `struct_version` = 1 | u16 |
| 6 | `meta_size` = 64 | u16 |
| 8 | `seq` | u32 |
| 12 | `boot_target` (0=A, 1=B, 0xFF=none) | u8 |
| 14 / 15 | `slot_a_state` / `slot_b_state` | u8 |
| 16 | `slot_a_size` | u32 |
| 20 | `slot_a_crc16` | u16 |
| 22..24 | `slot_a_ver_major/minor/patch` | u8×3 |
| 28 | `slot_b_size` | u32 |
| 32 | `slot_b_crc16` | u16 |
| 34..36 | `slot_b_ver_major/minor/patch` | u8×3 |
| 40 | `copy_progress`（W4/W6 预留） | u32 |
| 44..61 | 保留（全 0） | — |
| 62 | `meta_crc16`（覆盖 0..61，CRC16-CCITT） | u16 |

#### 启动决策流程（`boot_main.c`）

1. 读取两份元数据，打印选中副本、`seq`、`target`
2. 无有效元数据或 `target != A` → 驻留 Bootloader：`[BOOT] stay: ...` 周期日志 + `BOOT_LED` 1Hz 翻转，不擦写 Flash
3. `target == A` 时校验：
   - `slot_a_state == VALID`
   - `0 < slot_a_size <= 24KB`
   - A 区 `slot_a_size` 字节 CRC16 与元数据一致
   - 向量表合法：初始 MSP ∈ `0x20000000..0x20005000` 且 4 字节对齐；Reset 向量 ∈ `0x08003000..0x08008FFF` 且 bit0=1
4. 通过 → 关中断、停 SysTick、清 NVIC、`HAL_RCC_DeInit()`、设 `SCB->VTOR=0x08003000`、DSB/ISB、设置 MSP 并跳转 Reset 向量

#### 节点应用迁移

- `node_a_app_f103` / `node_b_app_f103`：
  - `STM32F103xx_FLASH.ld`：`ORIGIN = 0x08003000, LENGTH = 24K`
  - `main()` 开头（USER CODE 1）设置 `SCB->VTOR = 0x08003000U; __DSB(); __ISB();`
  - 编译结果：两节点各 **15992B / 24576B (65.07%)**

#### 元数据生成工具（`tools/meta_tool.py`）

```bash
# A 区启动元数据（copy0 1KB，烧到 0x08002000）
python tools/meta_tool.py --app <app.bin> --target a --seq 1 --version 0.2.0 --copy 0 --out meta_a.bin

# 不启动元数据
python tools/meta_tool.py --target none --seq 2 --copy 0 --out meta_none.bin

# 双份区域镜像（4KB，copy0=seq，copy1=seq+1）
python tools/meta_tool.py --app <app.bin> --target a --seq 1 --copy both --out meta_region.bin
```

`app.bin` 由 `arm-none-eabi-objcopy -O binary <app.elf> <app.bin>` 生成。

#### 测试结果

- 主机单测：`W2 HOST TESTS PASS 86/86`、`W3 HOST TESTS PASS 88/88`（`firmware/common/test/run_host_tests.sh`）
- 硬件验收（2026-12-17 用户确认通过）：
  - `target=A` 元数据：Bootloader 打印 `image A ok ... -> jump 0x08003000`，随后节点 App 正常输出心跳
  - `target=none` 元数据：仅 `[BOOT] stay: boot_target != A` 周期日志与 `BOOT_LED` 翻转，无 App 输出；重新烧 `target=A` 后恢复启动

---

## 二、踩坑与注意点

1. **CubeMX 重新生成漂移**：生成 FreeRTOS 时 CubeMX 把 `Core/Src/can.c` 的 `AutoBusOff/AutoRetransmission` 从 `ENABLE` 重写为 `DISABLE`（`.ioc` 仍为 `ENABLE`）；运行时被 `bsp_can.c::start_can()` 覆盖，不影响功能，但已随本次提交保留并在后续注意核对生成差异。
2. **8KB 塞不下 `-O0`**：Bootloader Debug 默认 `-O0` 链接溢出 3180B；改为 Debug 也 `-Os` 后 7860B 通过（仍仅余 332B）。后续加功能前先评估：
   - 可用 `boot_flash_ready`/精简日志/去掉 `vsnprintf` 等继续压缩；
   - W4 若加 B 区写入/拷贝逻辑需先留预算。
3. **`FLASH_PAGE_SIZE` 与 HAL 宏冲突**：HAL F1 头文件已定义 `FLASH_PAGE_SIZE`，公共布局头改用 `FLASH_LAYOUT_PAGE_SIZE`。
4. **`osMessageQueueGet` 签名**：CMSIS-RTOS2 版本带 `msg_prio` 参数，调用需传 4 个参数（`NULL` 占位）。
5. **日志多任务并发**：`log.c` 静态行缓冲在 FreeRTOS 下会被并发调用破坏，改为栈上局部缓冲；`log` 任务独占 UART 发送，启动阶段同步直发保证 `[BOOT]` 日志立即出现。
6. **共享状态归属**：W2 网关心跳状态机整体留在 `can_tx` 任务内访问，`ota_sched` 暂不并发访问 `app_gateway` 状态，避免引入竞争。
7. **节点烧录组合**：节点 App 已链接到 `0x08003000`，**不能脱离 Bootloader + 有效元数据单独运行**；烧录必须保证 Bootloader + Meta + App A 三件齐全，保留 ST-Link SWD 恢复路径。
8. **元数据双备份写入**：写入另一份副本前先擦目标页；若写失败/中途掉电，新副本 CRC 无效，旧副本仍可用。

---

## 三、下一步（W4）

- 单节点 OTA：`ota_proto.c`、`app_update.c`、`ota_tool.py` 初版；基于 W3 FreeRTOS 任务/队列实现串口发 `.bin` → CAN 分发 → 写入 App B → 校验 → 拷贝 → 重启生效
- 注意 Bootloader 仅余 332B FLASH 余量，涉及 Bootloader 的新增逻辑前先裁剪/优化
