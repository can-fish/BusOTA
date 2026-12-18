# W1 CAN 调试记录

## T5 突发情况：Silent Loopback 启动失败

### 现象 → 原因 → 处理

```text
现象：Silent Loopback 下 HAL_CAN_Start 超时，INAK 一直为 1
原因：未接收发器时 CAN_RX 悬空，无法检测连续隐性位
处理：为 CAN_RX 提供稳定的隐性电平，或接入 CAN 收发器后再进行回环验证
```

### 复盘备注

该问题出现在 T5 的首次回环验证阶段，属于未接收发器时 CAN_RX 输入悬空导致的启动条件问题。处理后 Silent Loopback 测试通过，最终结果为：

```text
[LOOP] done tx=1000 rx=1000 bad=0 drop=0 err=0 lec=0 tec=0 rec=0 t=1019ms
[LOOP] PASS
```

W1 结束复盘时，需要将该问题与最终通过结果一起检查，确认硬件输入状态、CAN 启动行为和回环测试条件之间的关系。
