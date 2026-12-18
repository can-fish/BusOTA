# W6 回滚与破坏性测试调试记录（2026-12-18）

> 分支：`feature/ota-rollback`，基于 `ed9549a`（已含双节点 OTA + 断点续传）
> 范围：节点 A/B 本地 A/B swap 试运行确认与自动回滚、网关/上位机配套调整、主机掉电模拟；
> 硬件验收通过（2026-12-18 用户确认），验收步骤记录见文末。

---

## 一、设计摘要

### 1. Flash 分区调整（元数据 v2）

F103C8T6 共 64KB Flash，原分区 Boot 8KB + Meta 4KB + A 24KB + B 24KB + Param 4KB 已占满。
W6 将 Meta 从 4KB 缩为 2KB（两份副本各 1KB 页），腾出 2KB 给 Bootloader，App A 起始地址不变：

| 区域 | 起始地址 | 大小 | 说明 |
|---|---|---|---|
| Bootloader | 0x08000000 | 10KB | 原 8KB，链接脚本与 `boot_flash` 同步 |
| Meta copy0/copy1 | 0x08002800 / 0x08002C00 | 各 1KB | `FLASH_META_START=0x08002800`、`FLASH_META_SIZE=2KB` |
| App A（运行区） | 0x08003000 | 24KB | 保持不变 |
| App B（升级区） | 0x08009000 | 24KB | 保持不变 |
| Param | 0x0800F000 | 4KB | 最后一页 `0x0800FC00` 作为 swap scratch，其余 3KB 可用 |

> 兼容性：`BOOT_META_VERSION` 由 1 升为 2，旧 v1 元数据直接拒绝；新布局无法通过 OTA 从旧基线迁移，
> 硬件升级前必须用 ST-Link 重刷 Bootloader(10K) + Meta v2(2KB, 地址 0x08002800) + App A 基线。

### 2. 元数据 v2（仍为 64 字节，CRC16 覆盖 0..61）

新增/复用字段：

| 偏移 | 字段 | 说明 |
|---|---|---|
| 13 | `trial_boots` (u8) | 试运行启动计数 |
| 14/15 | `slot_a_state` / `slot_b_state` | 0=EMPTY、1=VALID、2=TRIAL |
| 25 | `swap_stage` (u8) | 0=IDLE、1=A→SCRATCH、2=B→A、3=SCRATCH→B |
| 26 | `swap_dir` (u8) | 0=NONE、1=INSTALL、2=ROLLBACK |
| 40 | `copy_progress` (u32) | 复用为 swap 页进度 0..24 |

`boot_meta_encode/decode` 增加状态/交换字段合法性检查，非法返回 `BOOT_META_ERR_STATE` / `BOOT_META_ERR_PARAM`。

### 3. 节点 App 试运行确认

- `app_flash_save_meta_b`：END 校验通过后写 `boot_target=B`、`slot_b_state=TRIAL`，保留 A 旧版本信息，
  清零 `trial_boots / swap_* / copy_progress`。
- 新增 `app_flash_confirm_a(major, minor, patch)`：仅当 `target=A`、`slot_a_state=TRIAL` 且运行版本
  与元数据 A 版本一致时，置 A=`VALID`、清 `trial_boots`、清空 B 备份元数据并保存；重复调用幂等，
  版本不匹配返回 `BOOT_META_ERR_VERSION`。
- 节点 A/B `main.c`：CAN 初始化并至少发送一次心跳、运行满 1s（`APP_FLASH_CONFIRM_DELAY_MS`）后确认一次；
  确认前心跳状态上报 `CAN_PROTO_STATE_TRIAL=3`，确认后恢复 APP/OTA。网关 `target_confirmed` 只认 APP，
  因此不会在试运行确认前误判升级成功。
- 节点 A/B 支持 W6 测试坏固件编译宏 `BUSOTA_TEST_FAULT_NO_CONFIRM`（CMake 选项，默认 OFF）：
  App 启动约 300ms 后主动 `NVIC_SystemReset()`，用于产生“CRC/向量合法但启动后反复复位”的坏固件镜像。

### 4. Bootloader swap / 试运行 / 回滚

`boot_update.c`（宿主/端侧共用，无 HAL 依赖）新增：

1. **首次安装或旧 A 无效**：沿用覆盖拷贝 B→A，A=VALID，不做 trial，保持原有行为。
2. **旧 A 有效**：A/B 整区 24 页 swap，使用 Param 末页做 scratch：
   - 每页 3 个阶段：A→scratch、B→A、scratch→B；
   - 每阶段切换前先 `boot_meta_save` 写日志（双副本 + seq 保证掉电回退到上一有效阶段）；
   - 交换完成后元数据描述符互换：A=新 TRIAL、B=旧 VALID 备份、target=A、`trial_boots=0`。
3. **掉电续跑**：`boot_update_resume_swap` 在每次启动最前面处理 `swap_dir!=NONE`；
   即使 `copy_progress==24` 但最终提交未完成，也能幂等重做最终元数据提交。
4. **试运行计数**：`BOOT_TRIAL_MAX_BOOTS=3`；每次跳转 TRAIL App 前 `trial_boots++` 并保存；
   第 4 次启动达到上限，或 TRIAL A 校验（CRC/向量/MSP）失败，执行反向 swap 回滚。
5. **回滚**：校验 B 备份有效后执行 swap，元数据置 A=旧 VALID、B=EMPTY、target=A、`trial_boots=0`；
   回滚过程同样可被掉电续跑。
6. **错误处理**：B 备份不存在/无效返回 `BOOT_UPDATE_ERR_NO_BACKUP`，非 TRIAL 调用返回 `BOOT_UPDATE_ERR_TRIAL`。
7. 测试 hold 窗口：Bootloader CMake 选项 `BUSOTA_TEST_HOLD_STAGE`（0=关闭，1/2/3=交换阶段，4=最终提交前）
   与 `BUSOTA_TEST_HOLD_PAGE`（默认 0）；命中时输出 `[BOOT] TEST_HOLD ...` 并 `HAL_Delay(10000)`，
   便于硬件在指定阶段断电。生产构建默认 0，不生成额外代码。

Bootloader 日志标记：
- `[BOOT] install ok size=... crc=... ver=...`
- `[BOOT] resume swap dir=... page=... stage=...` / `[BOOT] swap ok target=A`
- `[BOOT] trial boot 1/3 ... 3/3`
- `[BOOT] trial limit 3/3 -> rollback` / `[BOOT] trial image invalid: ... -> rollback`
- `[BOOT] rollback ok size=... ver=...`

### 5. 网关与上位机

- `can_proto.h` 新增 `CAN_PROTO_STATE_TRIAL=3`；`app_gateway.c` 状态显示补 `TRIAL`。
- `APP_OTA_VERIFY_TIMEOUT_MS` 10s → 15s（覆盖 swap 安装 + 1s 试运行确认；硬件实测 swap 耗时后再评估）。
- 网关 `target_confirmed` 逻辑不变（仍只认 `state=APP` 且版本匹配）；回滚后节点一直报旧版本，
  网关按现有逻辑等待超时输出 `[OTA] DONE err=verify node=X`，上位机按错误退出，不自动重发。

---

## 二、改动文件

- 公共：`flash_layout.h`（布局/元数据 v2/状态/swap 常量）、`app_flash.h/.c`（TRIAL 保存、`app_flash_confirm_a`）、
  `can_proto.h`（TRIAL 心跳状态）
- Bootloader：`boot_meta.h/.c`（v2 字段与校验）、`boot_update.h/.c`（swap 引擎、续跑、回滚）、
  `boot_main.c`（安装/TRIAL/回滚流程）、`boot_flash.c`（scratch 页可写）、`STM32F103xx_FLASH.ld`（10K）、`CMakeLists.txt`
- 节点 A/B：`Core/Src/main.c`（试运行确认、TRIAL 心跳、测试坏固件宏）、`CMakeLists.txt`（测试宏选项）
- 网关：`app_gateway.c`（TRIAL 显示）、`app_ota.h`（verify 超时 15s）
- 工具：`tools/meta_tool.py`（新地址、2KB 区域、v2、TRIAL 常量）
- 测试：新增 `test_w6_rollback.c` 并接入 `run_host_tests.sh`；更新 `test_w2/test_w3/test_w4_boot/test_w4_flash/test_w4_e2e.c`

---

## 三、主机验证结果

`bash firmware/common/test/run_host_tests.sh`：

- W2 `89/89`（新增 TRIAL 状态显示）
- W3 `99/99`（元数据 v2 字段、状态/交换参数校验）
- W4 `299/299`
- W4 NODE `1001/1001`
- W4 FLASH `75/75`（`app_flash_save_meta_b` 写 TRIAL）
- W4 BOOT `161/161`
- W4 GATEWAY `89/89`
- W5 DUAL `197/197`
- W5 RESUME `245/245`
- W4 E2E `4604/4604`（升级后 A=TRIAL/B=旧备份，确认后 A=VALID/B 清空）
- W6 ROLLBACK `9842/9842`
  - 正常 swap 24 页内容与描述符交换
  - TRIAL 3 次试运行后回滚旧版本、回滚后稳定启动
  - TRIAL 镜像 CRC 破坏自动回滚
  - 无 B 备份/非 TRIAL 拒绝回滚
  - 确认 API：版本不匹配/状态不匹配拒绝、幂等、确认后不再试运行计数
  - **逐操作断电注入**：对安装 swap（约 290 个 flash 擦/写操作）与回滚 swap 全部操作点逐一
    `setjmp/longjmp` 模拟掉电并复电重启，均自动续跑为完整 TRIAL 或旧版 VALID，无砖
- Python 工具自测：`python tools/test_ota_tool.py` `10/10` 通过（含 `DONE err=verify` 退出用例）

固件构建（Debug）：

| 工程 | FLASH | RAM |
|---|---|---|
| node_boot_f103 | 9424B / 10KB (92.03%，余 816B) | 2680B / 20KB |
| node_a_app_f103 | 20068B / 24KB (81.66%) | 4312B / 20KB |
| node_b_app_f103 | 20068B / 24KB (81.66%) | 4312B / 20KB |
| gateway_f407 | 46220B / 512KB (8.82%) | 58344B / 128KB |

另验证：Bootloader test-hold 构建（`STAGE=1 PAGE=0`）`9476B/10KB` 通过；
节点坏固件构建（`BUSOTA_TEST_FAULT_NO_CONFIRM=ON` + 版本 9.9.9）`20144B/24KB` 通过。

---

## 四、硬件验收步骤（2026-12-18 已通过）

> 判据：每次故障后无需 ST-Link 恢复；节点能启动旧版或新版并恢复心跳；最终可再次 OTA 成功。

### 1. 烧录新基线（布局变更，必须）

1. 编译 Bootloader（默认 hold=0）与节点 A/B 默认 App（v0.2.0）。
2. 为每个节点用对应 `.bin` 生成元数据（2KB，copy0=seq1，copy1=seq2）：
   ```bash
   arm-none-eabi-objcopy -O binary firmware/node_a_app_f103/build/Debug/node_a_app_f103.elf firmware/node_a_app_f103/build/Debug/node_a_app_f103.bin
   python tools/meta_tool.py --app firmware/node_a_app_f103/build/Debug/node_a_app_f103.bin --target a --seq 1 --copy both --out firmware/node_a_app_f103/build/Debug/meta_a.bin
   ```
   节点 B 同理使用 node_b 的 .bin 生成 `meta_b.bin`。
3. ST-Link 烧录：Bootloader ELF → `0x08000000`；Meta → `0x08002800`（2KB）；App → `0x08003000`。
   旧 v1 元数据（0x08002000）已被新 Bootloader 区域覆盖/忽略。
4. 串口应看到 `[BOOT] meta copy=... seq=... target=A` → `[BOOT] image A ok ... -> jump 0x08003000`；
   网关 `[NET]` 恢复 `v0.2.0 state=APP`。

### 2. 正常升级 + 试运行确认

1. 编译目标版本（如 `cmake --preset Debug -DNODE_A_FW_VERSION_MINOR=3`，objcopy 出 .bin）。
2. `python tools/ota_tool.py <bin> --node A --version 0.3.0 --port COMx`。
3. 预期：网关 `[OTA] NODE A DONE ok ver=v0.3.0` → `[OTA] DONE ok nodes=A`；
   节点启动日志（可选接 USB-TTL 到节点 USART1）出现 `[BOOT] install ok ...` →
   `[BOOT] trial boot 1/3 ver=v0.3.0` → `[NODE-A] trial pending boot=1` →
   `[APP] NODE-A trial confirmed v0.3.0`；期间网关 `[NET]` 可能短暂显示 `state=TRIAL`，确认后 `state=APP`。
4. 断电重启节点：直接启动 v0.3.0（`A VALID`），不再出现 trial 日志。
5. 节点 B 执行同样用例（或 `--node AB`）。

### 3. 非法镜像（坏向量）

1. 复制一份镜像并修改向量表 Reset 值（文件偏移 4..7 改为 `0x08003100`，CRC 由工具重新计算仍合法）；
   用 `--version 0.4.0` 上传。
2. 预期：节点 END 校验返回 `VECTOR`，网关报 `END/TX err`，元数据不变，`[NET]` 仍为旧版本，节点正常运行。

### 4. 启动后反复复位的坏固件 → 自动回滚

1. 用测试宏编译坏镜像（版本 9.9.9）：
   ```bash
   cmake -S firmware/node_a_app_f103 -B build/w6_bad -G Ninja \
     -DCMAKE_TOOLCHAIN_FILE=firmware/node_a_app_f103/cmake/gcc-arm-none-eabi.cmake \
     -DCMAKE_BUILD_TYPE=Debug -DBUSOTA_TEST_FAULT_NO_CONFIRM=ON \
     -DNODE_A_FW_VERSION_MAJOR=9 -DNODE_A_FW_VERSION_MINOR=9 -DNODE_A_FW_VERSION_PATCH=9
   cmake --build build/w6_bad
   arm-none-eabi-objcopy -O binary build/w6_bad/node_a_app_f103.elf node_a_bad_999.bin
   ```
2. `python tools/ota_tool.py node_a_bad_999.bin --node A --version 9.9.9 --port COMx`。
3. 预期：节点 START/DATA/END 成功后安装新镜像；连续 3 次 `trial boot 1/3 → 2/3 → 3/3`（每次约 300ms 后复位），
   第 4 次启动打印 `[BOOT] trial limit 3/3 -> rollback` → `[BOOT] rollback ok ... ver=v0.2.0`，旧版本恢复心跳；
   网关等待 verify 超时（15s 内）后输出 `[OTA] DONE err=verify node=A`，上位机非 0 退出。
4. 随后重新上传正常版本（如 v0.3.0）：应成功升级并确认，证明回滚后仍可 OTA。
5. 节点 B 执行同样用例。

### 5. swap 阶段掉电（需 test-hold 构建）

1. 重新编译 Bootloader（每个阶段分别构建/烧录一次）：
   ```bash
   cd firmware/node_boot_f103
   cmake --preset Debug -DBUSOTA_TEST_HOLD_STAGE=1 -DBUSOTA_TEST_HOLD_PAGE=0
   cmake --build build/Debug
   ```
   阶段依次取 1（A→scratch）、2（B→A）、3（scratch→B）、4（最终元数据提交前），page=0；
   烧录 Bootloader ELF 到 `0x08000000`（App/Meta 不动）。节点 USART1 接 USB-TTL 观察 `[BOOT]` 日志。
2. 上传正常新版本；节点复位后 Bootloader 命中 `[BOOT] TEST_HOLD stage=N page=0`，等待 10s。
   在此 10s 窗口内断开节点电源。
3. 复电：预期日志 `[BOOT] resume swap dir=1 page=... stage=...` → `[BOOT] swap ok target=A` →
   `[BOOT] trial boot 1/3` → App 确认；升级最终成功，无需 ST-Link。
4. 四个阶段各做一次；完成后重新烧录默认 `BUSOTA_TEST_HOLD_STAGE=0` 的 Bootloader。
5. 可选补充：分别破坏试运行 A 镜像后触发校验失败回滚、连续断电触发 trial 上限回滚，预期日志
   `[BOOT] trial image invalid ... -> rollback` / `[BOOT] trial limit 3/3 -> rollback`。

---

## 五、已知边界

- 掉电续传（上传会话跨复位持久化）不在 W6 范围：节点复位后 `PAUSED` 丢失，重新 OTA 从 `next_seq=0` 重写；
  硬件断电验收判据为不砖、可重新 OTA/自动回滚。
- swap 每页写 3 次元数据，整次 swap 约 73 次元数据保存；需在硬件上实测整次安装耗时（尤其 B→A swap + 试运行确认），
  若接近 15s verify 超时再优化元数据日志或放宽超时。
- 首次安装（A 区无有效旧镜像）仍走覆盖拷贝 B→A（A=VALID，无 trial/回滚备份）。
- 试运行失败判定依赖 Bootloader 复位次数：CRC/向量非法、启动后反复复位（`NVIC_SystemReset`/看门狗复位）会在 3 次后回滚；若坏固件进入纯死循环且不复位，当前节点未启用 IWDG，Bootloader 不会介入，需后续接入看门狗并刷新才能覆盖该场景。
