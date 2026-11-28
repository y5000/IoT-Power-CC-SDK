# 原厂 DLL 通用状态 getter 的 CC 实测

日期：2026-11-28。设备：`CC-1A5D66A20`（类别 `4`）；DLL：`IOTPower3.0.0.0/iot_parser.dll`，SHA256 `B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562`。本记录研究用户指定的 11 个通用 getter；此前 [PPS getter 与调节记录](CC-PD-DLL-Test.md)单独保存。

## 实测方法

用户确认 CC 的 PPS 页面当前设定为 **5 V / 3 A**，输入接入上一轮报告 `3.3–21 V`、`0.1–3 A` PPS 范围的电源。通过原厂 DLL 打开 USB、发送 `iot_uart_send_initial()` 并等待 `iot_parse=4`，再发送 `iot_uart_send_pps()` 并等待 `iot_parse=8`。随后请求 `12 V / 1 A`，等待 `iot_parse=6`，再次请求初始化并等待状态回复；最后以相同步骤设回用户确认的 `5 V / 3 A`。两次设置均调用 `iot_uart_send_set(电流毫安,0,电压毫伏,1)`，没有发送关闭输出请求。每个阶段均读取全部 11 个 getter，并采样 CC 电压。结束后用户手动切换到另一纯显示页面，另开 USB 连接，只读查询一次这些 getter。

第一次尝试在初始化回复后尚未读到设备类别 `4`，因此**未发送设置请求**；只读重试取得类别 `4` 后才进行调节测试。一次更早的只读查询曾得到 `pps_voltage/current=2000/5000`，与用户确认的屏幕设定不符；后续查询恢复为 `5000/3000`。因此本次恢复设定以用户确认的屏幕值和实测约 5 V 基线为依据，没有把异常的一组 PPS getter 当作原始设定。

## 结果

请求前 CC 末 10 个采样包首点电压中位数约 **5.018 V**；请求 `12 V / 1 A` 后约 **11.975 V**；设回 `5 V / 3 A` 后约 **5.006 V**。PPS 查询字段随之从 `5000/3000` 变为 `12000/1000`，再回到 `5000/3000`。这证明本轮输出/设定确实发生变化，可用于检验通用 getter 是否同步变化。

| Getter | 5 V / 3 A 基线 | 12 V / 1 A 后 | 设回 5 V / 3 A | 可得结论 |
| --- | ---: | ---: | ---: | --- |
| `iot_get_current_uint` | 0 | 0 | 0 | [旧版动态库说明](https://gitee.com/dingjg8944/iot-power/blob/master/dynamic_library/readme.md)把 `0/1` 描述为设备输出电流的 mA/A 单位；本轮没有制造单位切换，只能确认当前值为 0。 |
| `iot_get_set_current` | 0 | 0 | 0 | 未反映本次 CC 的 PPS 电流设定 `3000 → 1000 → 3000 mA`。 |
| `iot_get_set_voltage` | 0 | 0 | 0 | 未反映本次 CC 的 PPS 电压设定 `5000 → 12000 → 5000 mV`。 |
| `iot_get_set_current_u32` | 0 | 0 | 0 | 未反映本次 PPS 电流设定；仅凭名称和零值无法确认适用设备或单位。 |
| `iot_get_set_voltage_u32` | 0 | 0 | 0 | 未反映本次 PPS 电压设定；仅凭名称和零值无法确认适用设备或单位。 |
| `iot_get_power_on` | 0 | 0 | 0 | CC 实际持续测到约 5 V / 12 V，故 `0` **不能用于判断当前 CC 的 PPS 输出已关闭**。 |
| `iot_get_show_mode` | 0 | 0 | 0 | 用户切换到另一纯显示页面后的只读查询仍为 0；未观察到页面映射。 |
| `iot_get_cursor` | 0 | 0 | 0 | 页面切换后仍为 0；未观察到光标/选择项映射。 |
| `iot_get_set_mode` | 0 | 0 | 0 | 页面切换后仍为 0；未观察到设置模式映射。 |
| `iot_get_power_show_mode` | 0 | 0 | 0 | 页面切换后仍为 0；未观察到功率显示模式映射。 |
| `iot_get_charge_status` | 0 | 0 | 0 | 页面切换后仍为 0；本轮没有制造或核对不同充电状态，无法解释状态编码。 |

两次设置后，分别在设置回复 `6`、再次初始化状态回复 `4` 以及 PPS 回复 `8` 后检查过全部字段，结果保持为 0。页面切换后另一次只读查询也取得状态回复 `4`、PPS 回复 `8`，五个显示/状态字段仍为 0。**这只能证明这些字段在当前 DLL、CC 类别 4、固件和测试状态下未提供可辨认的 PPS 设定或页面状态，不能证明它们在其它设备型号或状态下永远为零。**

## 接口使用建议

- 当前 CC 的 PPS 设定与范围应通过 `iot_uart_send_pps()` 收到 `iot_parse=8` 后的 `iot_get_pps_voltage/current/min_*/max_*` 读取，并结合 CC 电压采样验收。
- `iot_get_set_current`、`iot_get_set_voltage`、两个 `_u32` getter 和 `iot_get_power_on` 在本机 CC 上均不能作为 PPS 输出设定或开关状态来源。
- `show_mode`、`cursor`、`set_mode`、`power_show_mode`、`charge_status` 的完整语义尚未验证；本次页面切换与空载条件未产生非零值，不能按名字推断具体 UI 或充电状态。
