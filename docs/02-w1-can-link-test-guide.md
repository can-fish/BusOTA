# BusOTA CAN 链路测试指南（W1 · 2026-11-28）

> **W1 历史文档（2026-12-16 注）**：W2 起网关/节点固件已改为 `v0.2.0` 应用层协议 + 三节点心跳，W1 的 `can_test.c/h` 与两级自动测试流程已从构建中移除并删除；本文仅保留 W1 回环/链路调试参考，当前进度见 `README.md`。

> 配套固件：`gateway_f407` 与 `node_a_app_f103` 各内置一套**两级自动测试**，上电即跑，串口直接给 PASS/FAIL。
> 目标：把"软件问题"和"接线问题"彻底分开——`[LOOP]` 查软件，`[LINK]` 查物理层。

---

## 0. 这轮固件改了什么

| 改动 | 位置 | 作用 |
|---|---|---|
| L3 静默回环自检（1000 帧） | 两板 `main.c` USER CODE 0 | 不经收发器和总线，单独验证 CAN 控制器 + 位时序 |
| L5 链路状态机 | 同上 | WAIT→SYNC→ROUND→PASS/FAIL，自动判定、自动重跑 |
| 诊断日志（1s 一行） | 同上 | txok/txfail/echo/bad/LEC（带名字）/TEC/REC 实时打印 |
| FAIL 提示行 | 同上 + `common/can_diag.c` | FAIL 时打印 `[HINT]`，按 LEC 告诉你该查什么 |
| 链路自愈 | 同上 | 拔线 → 5s 内报 FAIL；插回 → 自动重跑正式轮再打一次 `[LINK]` PASS |
| 节点 LED 指示 | 节点 A `main.c` | PC13 快闪（100ms）=收帧正常；慢闪（500ms）=无帧 |

报文约定（两端固件已写死，无需配置）：

```text
0x6F0 网关→节点: [seqLo seqHi ~seqLo ~seqHi 0xA5 0x5A seqLo seqHi]（8 字节）
0x6F1 节点→网关: b0..b3 原样带回 + [rxCntLo rxCntHi 0x0E 0x0F]
```

---

## 1. CLion 烧录步骤

1. 打开 CLion，确认 Toolchains 里 Embedded 工具链可用（STM32CubeCLT 的 arm-none-eabi-gcc）。
2. 先烧**节点 A**：打开 `firmware/node_a_app_f103` 工程 → Build → 运行已有的 OpenOCD 配置
   `node_a_app_f103 Download & Run`，参数 `-f interface/stlink.cfg -f target/stm32f1x.cfg`。
3. 再烧**网关**：打开 `firmware/gateway_f407` 工程 → 运行 `gateway_f407 Download & Run`，
   参数 `-f interface/stlink.cfg -f target/stm32f4x.cfg`。
4. 串口观察（115200-8-N-1）：
   - 网关：PA9(TX)→USB-TTL RX，GND 共地；
   - 节点 A：PA9 同样接第二根 USB-TTL；
   - 只有一根 USB-TTL 时优先看**网关**串口（判定以它为准），节点状态可看 LED。

> 两板固件都会在开机自动重跑全部测试，**改完接线按一下复位即可重新验证**，不用重烧。

---

## 2. 预期串口输出（正常全通过的样子）

网关串口：

```text
[BOOT] GATEWAY v0.2 CAN link tester
[BOOT] PCLK1=42000000 BTR=0x00270006
[LOOP] start frames=1000 silent-loopback
[LOOP] tx=1000 rx=1000 bad=0 lec=0(NOERR) tec=0 rec=0 t=612ms
[LOOP] PASS
[GW] normal mode, probing for node...
[LINK] node ack received, syncing echo path...
[LINK] echo path ok, round of 1000 frames starting
[LINK] PASS round tx=1000 txok=1000 echo=1000 bad=0 tec=0 rec=0 lec=0(NOERR) t=2043ms
[GW] PASS seq=1015 txok=1015 txfail=0 echo=1000 bad=0 lec=0(NOERR) tec=0 rec=0
（此后每秒一行 [GW] PASS ...）
```

节点 A 串口：

```text
[BOOT] NODE-A v0.2 CAN link tester
[BOOT] PCLK1=36000000 BTR=0x00140008
[LOOP] start frames=1000 silent-loopback
[LOOP] PASS ...（同上格式）
[ND] normal mode, waiting for gateway...
[LINK] PASS rx=1000 bad=0 echo_txok=1000 tec=0
[ND] LIVE rx=1012 bad=0 echo=1012 txok=1000 txfail=0 lec=0(NOERR) tec=0 rec=0
（PC13 快闪）
```

**BTR 就是波特率指纹**：网关必须是 `0x00270006`，节点必须是 `0x00140008`
（都对应 500kbps、采样点 75%）。打印不是这两个值，先查时钟/位时序，再谈接线。

---

## 3. 验收判定（W1 双通过）

| 级 | 看哪一行 | 通过标准 | 证明什么 |
|---|---|---|---|
| L3 | `[LOOP] PASS` | tx=1000 rx=1000 bad=0 tec=0 | 控制器与位时序 OK，软件无问题 |
| L5 | `[LINK] PASS round ...` | txok=1000 echo=1000 bad=0 tec=0 | 双板物理链路双向 OK |
| 稳定性 | `[GW] PASS` 连续行 | txfail=0，tec 恒 0，跑 10 分钟不劣化 | 链路质量过关 |

两级 PASS 都拿到，W1 收尾；拿不到就按第 4 节查。

---

## 4. FAIL 了查什么（按打印的 LEC 对号入座）

| 打印 | bxCAN 含义 | 查这条 |
|---|---|---|
| `lec=3(ACK)` | 帧发上总线但没人应答 | 对端没上电/没进 Normal/收发器没接——先看节点串口有没有 `[ND] ...` 在跑 |
| `lec=5(BIT0)` | 自己发显性位，总线读回隐性 | **本侧收发器没驱动总线**：VP230 的 RS 脚必须拉低（有的模块是跳线帽），VCC 接本板 3.3V，TXD/RXD 四根线逐根核对，CANH/CANL 是否真接到总线 |
| `lec=4(BIT1)` | 总线被压在显性 | CANL 是否碰地短路；逐个下电排查是哪块板把总线压死 |
| `lec=1(STUFF)`/`2(FORM)` | 位流不合法 | 波特率两端不一致或接线松动；先确认两侧 BTR 指纹 |
| `lec=6(CRC)` | 校验错 | 长线/劣质接触带来的畸变；CANH/L 拧双绞、缩短，别跨面包板 |
| tec=128+ / 255↔0 循环 | 错误被动→总线关闭→自动恢复 | 就是"持续无 ACK"的表现，回到上面 ACK/BIT0 两行查 |

物理层先过这 5 项再上电（万用表，来自 `00-hardware-wiring.md` §6）：

1. 断电 CAN_H–CAN_L ≈ 60Ω（40=三个终端全开，120=只开一个，都不对）
2. 三块板 GND 两两通
3. 每板 3.3V 正常
4. CANH/L 用整根杜邦线直连，不跨面包板
5. 电机电源不参与本测试

---

## 5. 故障注入（现在就能做的破坏性测试）

| 操作 | 预期 |
|---|---|
| 升级中拔掉 CANH | 网关 5s 内 `[LINK] FAIL live window ...` + `[HINT]`；节点 LED 转慢闪 |
| 插回 CANH | 网关 `[LINK] traffic recovered, restarting round` → 自动重新 `[LINK] PASS` |
| 断电节点 A | 网关 `[LINK] FAIL ... lec=3(ACK)`，tec 循环爬升 |
| 恢复节点供电 | 自动重跑并通过 |
| 按任一板复位 | 该板从 `[LOOP]` 完整重跑，另一板 5s 内 FAIL→恢复 |

这四条覆盖了后续 OTA 协议最关心的"断线检测 + 恢复重试"行为，W5 断点续传直接复用这套状态机思路。

---

## 6. 边界与下一步

1. 节点 B（`node_b_app_f103`）还没配 CAN 外设，本测试暂不涉及；链路稳定后把同样的 USER CODE 移植过去即可变成 L6 三节点。
2. 若怀疑线路质量影响 500k，可把**两端**预分频同乘 4（F407 P=28、F103 P=36 → 125kbps）验证——只作为诊断手段，验完改回 500k（`docs/00` §9 参数表）。
3. L3/L5 双 PASS 之后才进入 `01-项目计划` 的 W2（应用层协议 + 心跳）。
