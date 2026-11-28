# 原厂 DLL 的 CC PD/PPS 设置实测

日期：2026-11-28。对象：`IOTPower3.0.0.0/iot_parser.dll`，SHA256 `B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562`；CC `CC-1A5D66A20`，设备类别 `4`，设备版本回复 `1.3.0`。用户已接入带 PD 功能的电源，CC 下游未连接用电设备；用户随后确认 CC 本机 PD 页面显示“**PD 固定档位**”。本次通过**原厂 DLL** 调用，不使用项目的直接 WinUSB 后端发送设置。

## 依据与接口

- [合宙 CC 使用说明](https://wiki.luatos.org/iotpower/cc/usage.html)说明 CC 能诱骗 PD/PPS 并在本机设置目标电压、电流；更改电压时输出可能暂时回到 5 V。[合宙 FAQ](https://wiki.luatos.org/iotpower/cc/question.html)明确写到 PC 端只支持设置 PPS 数值；充电器仅提供 PD 固定档位时，不能据此认为 PC 可以设置任意电压。
- DLL 导出 `iot_uart_send_pps()`、`iot_get_pps_is_support()`、`iot_get_pps_is_on()`、`iot_get_pps_voltage/current()` 及上下限 getter。反汇编显示 `iot_uart_send_pps()` 无参数、发送 `55 AA 40 08` 开头的 64 字节查询帧。
- [旧版动态库说明](https://gitee.com/dingjg8944/iot-power/blob/master/dynamic_library/readme.md)给出 `iot_uart_send_set(current, unit, voltage, on)` 的 CC 参数顺序：电流 mA、单位固定 0、电压 mV、输出开关。当前 DLL 的 CC 分支反汇编显示它发送 `55 AA 40 06` 开头的设置帧，后续字段与这四个参数一致。旧文档没有覆盖当前 DLL/固件的完整 PD/PPS 行为，因此以实测状态和测量电压为验收依据。

## 实测过程与结果

| 步骤 | DLL 回复/字段 | 实际测量与判断 |
| --- | --- | --- |
| 初始化与基线 | `iot_parse` 返回 `4` 状态包和 `1` 采样包；`get_class=4`，`get_set_voltage=0`，`get_set_current=0`，`get_power_on=0` | 采样电压约 `0.006 V`，电流接近零。 |
| PPS 能力查询 | `iot_uart_send_pps()` 后 `iot_parse=8`；重复查询 `get_pps_is_support=0`、`get_pps_is_on=0`。一次稳定回复中 `get_pps_voltage=2000`、`get_pps_current=15000`、`get_pps_min_current=100`，其它上下限为 0 | 字段名称与数值的物理单位/映射尚未核对；不能把 `2000/15000` 直接写成可用 PPS 电压、电流范围。首次查询中的部分字段为零，后续查询出现上述数值。 |
| 请求 5 V / 100 mA / 开 | `iot_uart_send_set(100,0,5000,1)` 后 `iot_parse=6`；`iot_get_set_reply(0..5)` 全零。再次查询状态：设定电压、电流和开关仍为 0 | 请求后测量仍接近零。恢复关闭状态后曾有**单个**采样点约 `5.085 V`，后续只读采样又接近零，因此不能把该单点归因于设置成功。 |
| 请求 9 V / 200 mA / 开 | `iot_uart_send_set(200,0,9000,1)` 后 `iot_parse=6`；回复字节全零。再次查询状态：设定值和开关仍为 0 | 随后的约 2 秒中取得 24 个采样包的首点电压，范围约 `0–0.018 V`，没有出现持续 9 V。 |
| 恢复原状态 | 两次测试均在 `finally` 中发送原始 `current=0, unit=0, voltage=0, on=0`，均收到 `iot_parse=6`，随后状态查询返回 `4` | `get_power_on=0`，设定值保持 0；9 V 测试结束测量约 `0.012 V`，USB 连接已关闭。 |

一次 9 V 测试尝试在 `iot_uart_open_usb` 阶段返回失败，**没有发送设置帧**。当时 Windows 设备管理器仍显示设备，DLL 枚举仍返回设备名；稍后重试成功。失败原因尚未确定，不能记作 PD 设置失败。

## 当前结论

这份原厂 DLL 已实测具备 **PPS 状态查询路径**（`0x08`/回复 `8`）和 **CC 设置请求路径**（`0x06`/回复 `6`）。在当前电源和连接状态下，`get_pps_is_support=0`，两次设置请求均未使 DLL 状态字段变为目标值，也未得到持续的目标输出电压。`iot_parse=6` 只证明收到相应回复，**不能单独证明 PD/PPS 协商或输出设置生效**。

用户确认 CC 本机显示“PD 固定档位”；结合 `get_pps_is_support=0` 和[合宙 FAQ 的 PC 仅支持设置 PPS 数值](https://wiki.luatos.org/iotpower/cc/question.html)，可判定**当前连接条件下不能用这条 DLL 设置路径设置固定 PD 档位**。这不等于充电器硬件一定不支持 PPS：线材、连接方式或设备设置也可能影响 PPS 识别；也不能断言 DLL 的设置函数在其它电源上无效。`iot_uart_send_set_fix` 反汇编显示接收八个 `double` 参数，不能凭名称把它当成“固定 PD 档位设置”接口并尝试调用。下一轮如要验证电脑设置 PPS，应使用 CC 本机明确显示 PPS 的电源/连接，对照独立电压表测试位于其标称范围内的档位。
