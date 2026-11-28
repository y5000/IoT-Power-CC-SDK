# IOTPower 3.0.0.0 原始 DLL 能力研究

日期：2026-11-28。对象：`IOTPower3.0.0.0/iot_parser.dll`，SHA256 `B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562`，x64，1,006,592 字节。测试设备：`CC-1A5D66A20`，设备类别 `4`。这里的 `3.0.0.0` 是客户端发行版本；DLL 读取到的设备固件版本为 `1.3.0`，用户已在设备上确认，两者不能混用。

## 证据与测试边界

- 直接检查**原始 DLL** 的 PE 导出表；用解包副本反汇编核对 getter 的缓存访问、索引上界及 CC 的 PPS 查询/设置帧，没有改动原始 DLL。
- 首轮通过 `ctypes` 完成枚举、打开 USB、初始化、采样、版本查询和关闭；当时只读且输入测量为零。后续在用户逐次确认电源与设备状态后，又通过同一**原始 DLL** 实测 PPS 查询、范围读取、设置请求，以及通用状态 getter 对照。直接 WinUSB 的独立结果另见[直接 PPS 记录](CC-Direct-PPS.md)，不能混作 DLL 调用证据。
- 首轮零输入时，索引 `0/399/799` 电压、电流均为 `0.0`；后续非零电压、约 993 mA 单位对照及 10 秒/60 秒采样结果分别见[PPS 实测](CC-PD-DLL-Test.md)和[实验记录](../docs/实验记录.md)。
- 仅在当前 CC、该 DLL 和本次输入电源上实测。getter 返回零表示**当时 DLL 缓存中的值为零**，不等同于设备不支持功能；没有观察到非零变化的字段不能按名称解释。

## 实测结果

| API / 字段 | 当前实测 | 解释范围 |
| --- | --- | --- |
| `iot_usb_get_devices` | 返回 `CC-1A5D66A20` | 返回 `char*`，复制内容后调用同 DLL 的 `free_s(ptr)`，本机成功完成；不得交给其它分配器释放。 |
| `iot_uart_open_usb` | 返回 `1` | 当前 USB 设备打开成功。 |
| `iot_parse` | 收到 `1`、`4`、`3`、`8`、`6` | 分别对应采样、状态、版本、PPS 查询、设置回复；`0` 为无完整回复。`6` 不代表设置已生效。 |
| `iot_get_class()` | 打开后先为 `0`；收到采样后为 `4` | 设备类别的当前缓存值。 |
| `iot_get_pack_id()` | 打开后 `0`；采样后非零且变化（如 `36830`） | 包号可用于序列检查；本次没有做长时间丢包测试。 |
| `iot_get_voltage(i)` / `iot_get_current(i)` | 索引 `0..799`；非零输入时电压约 5 V、电流约 993 mA | 返回 `double`。用户在相同负载下用官方客户端对照电流数量级，当前组合的 DLL 电流原值按 mA 解释；绝对精度未独立校准。 |
| `iot_get_current_uint()`、`iot_get_set_current()`、`iot_get_set_voltage()`、`iot_get_power_on()` 及两个 `_u32` 版本 | PPS 5 V / 3 A → 12 V / 1 A → 5 V / 3 A 时均为 `0` | 这些字段未反映当前 CC 的 PPS 设定或实际输出；不能将 `power_on=0` 解释为输出关闭。详见[通用 getter 对照](CC-DLL-Generic-Getters.md)。 |
| `iot_uart_send_pps()` → 八个 `iot_get_pps_*` | 收到 `8`；两种输入电源分别报告 `3300–11000 mV / 100–2000 mA`、`3300–21000 mV / 100–3000 mA` | `is_support=1` 时四个范围 getter 与 CC 屏幕相符。`is_on=1` 在固定档位页面也出现；`voltage/current` 当前值有时为 `2000/15000` 或 `0/0`，不能始终当作当前设定。 |
| `iot_uart_send_set(current,0,voltage,1)` | 在 PPS 条件下，7 V/0.5 A 和 12 V/1 A 等请求收到 `6`，CC 采样电压随请求改变 | 电流单位 mA、电压单位 mV，最后参数 `1` 保持输出开启。原厂 DLL 9 V → 7 V → 9 V 复测约 `9.22 → 7.31 → 9.32 V`；空载未验证限流。设置回复全零不能单独证明生效。 |
| `iot_get_charge_status()` | 接入约 1.46 A 负载、重新插入手机约 57–179 mA 后仍为 `0` | 不能用 `0` 判断无负载；完整状态编码未知。 |
| `iot_uart_send_get_version()` → `iot_get_ver(0..5)` | 解析回复 `3`；字节 `49,46,51,46,48,0`，ASCII `1.3.0` | 这是设备版本回复字段，不是 DLL 文件版本。反汇编显示 `iot_get_ver` 需要 `int32` 索引且有效范围 `0..5`。 |
| `iot_uart_request_close()` | 正常返回 | 本次连接按请求关闭。 |

首轮只读时，`iot_get_show_mode`、`iot_get_cursor`、`iot_get_set_mode`、`iot_get_charge_status`、`iot_get_power_show_mode`、`iot_get_total_wattage`、四个 `iot_get_out_res_current_*`、`iot_get_out_data_range` 及所有 PPS getter 曾为零；**后续 PPS 查询已取得非零支持和范围字段**，不得再沿用“所有 PPS getter 全零”的首轮结论。索引型 `iot_get_id(0..15)`、`iot_get_out_data(0..31)`、`iot_get_reg_cmd(0..1)` 首轮也均为零。`total_wattage` 和 `out_res_current_*` 从缓存读取 `float32`，但 W/Wh 或校准语义未证实。

## 按导出名称整理的能力范围

原始 PE 导出表共 **58 项**，包括 `free_s` 和 57 个 `iot_*`。下表中带 <span style="color:#c62828">🔴 红色标记</span> 的名称，表示已在当前 CC 上实测并确认其**所标明的用途**；未标红的名称可能已经读取过零值，但功能语义仍未确认。红色标记不代表跨型号兼容或计量精度认证。

| 范围 | 导出名称 | 当前证据 |
| --- | --- | --- |
| 设备发现与连接 | <span style="color:#c62828">🔴 `iot_usb_get_devices`</span>、<span style="color:#c62828">🔴 `free_s`</span>、<span style="color:#c62828">🔴 `iot_uart_open_usb`</span>、<span style="color:#c62828">🔴 `iot_uart_request_close`</span> | 枚举、打开及关闭当前 CC 已实测；`free_s` 释放同 DLL 分配的枚举字符串。`iot_uart_open`、`iot_uart_open_s`、`iot_uart_open_tcp`、`iot_uart_is_open` 串口/TCP 路径未测试。 |
| 解析与样本 | <span style="color:#c62828">🔴 `iot_parse`</span>、<span style="color:#c62828">🔴 `iot_get_voltage`</span>、<span style="color:#c62828">🔴 `iot_get_current`</span>、<span style="color:#c62828">🔴 `iot_get_pack_id`</span>、<span style="color:#c62828">🔴 `iot_get_class`</span> | 当前 CC 的包类型、800 点取样、包号和类别已实测。 |
| 状态与显示字段 | `iot_get_current_uint`、`iot_get_set_current`、`iot_get_set_voltage`、`iot_get_set_current_u32`、`iot_get_set_voltage_u32`、`iot_get_power_on`、`iot_get_show_mode`、`iot_get_cursor`、`iot_get_set_mode`、`iot_get_power_show_mode`、`iot_get_charge_status` | Getter 当前值已读；仅旧文档明确说明部分字段。其它名称暗示显示/设置状态，实际语义未验证。 |
| 版本与设备标识 | <span style="color:#c62828">🔴 `iot_uart_send_get_version`</span>、<span style="color:#c62828">🔴 `iot_get_ver`</span>、`iot_get_id` | 版本请求/回复实测；`iot_get_id` 为 16 字节索引 getter，但当前全零，来源和编码未知。 |
| 其它测量或输出缓存 | `iot_get_total_wattage`、`iot_get_out_data_range`、`iot_get_out_data`、`iot_get_out_res_current_200ua`、`iot_get_out_res_current_2ma`、`iot_get_out_res_current_200ma`、`iot_get_out_res_current_2a`、`iot_get_reg_cmd` | getter 当前值已读，全部为零；名称提示输出档位、累计量或寄存器，未证实含义及单位。`out_data` 反汇编显示 32 个 `uint16` 槽。 |
| PPS | `iot_get_pps_is_on`、<span style="color:#c62828">🔴 `iot_get_pps_is_support`</span>、`iot_get_pps_voltage`、`iot_get_pps_current`、<span style="color:#c62828">🔴 `iot_get_pps_min_voltage`</span>、<span style="color:#c62828">🔴 `iot_get_pps_max_voltage`</span>、<span style="color:#c62828">🔴 `iot_get_pps_min_current`</span>、<span style="color:#c62828">🔴 `iot_get_pps_max_current`</span>、<span style="color:#c62828">🔴 `iot_uart_send_pps`</span> | 查询与支持/范围已和两种输入电源、CC 屏幕对照。`is_on` 在固定档位页面也为 1；`voltage/current` 当前值有异常，暂不标红。 |
| 回复/诊断 | `iot_get_update_msg`、`iot_get_set_reply`、`iot_get_test_reply`、`iot_check_device`、`iot_check_power_test` | `iot_get_set_reply(0..5)` 在已收到设置回复 `6` 后读到全零，含义未解；其它接口未完成实测，不能从名称推断安全性或返回码。 |
| 发送/控制 | `iot_uart_send`、<span style="color:#c62828">🔴 `iot_uart_send_initial`</span>、<span style="color:#c62828">🔴 `iot_uart_send_get_version`</span>、`iot_uart_send_update`、<span style="color:#c62828">🔴 `iot_uart_send_set`</span>、`iot_uart_send_set_fix`、`iot_uart_send_test`、`iot_uart_send_battery_voltages`、`iot_uart_send_monitor_data`、`iot_uart_send_other` | 初始化、版本查询和 CC PPS 范围内设置已实测。`iot_uart_send_set` 的电压变化经采样对照；限流尚未负载验证。其它发送接口未调用。 |

## ABI 与兼容性注意

- 反汇编显示 `iot_get_voltage/current(int32)` 读取 800 个 `double` 槽；`iot_get_ver(int32)` 读取 6 字节；`iot_get_id(int32)` 读取 16 字节；`iot_get_out_data(int32)` 读取 32 个 `uint16` 槽。越界路径可能触发运行时异常，**不要用越界调用探测长度**。
- `free_s` 在**原始** 3.0.0.0 DLL 导出序号 1，调用 `iot_usb_get_devices` 的程序应在复制字符串后用它释放指针。本次已同步修正 Python 和 .NET 样例的枚举路径。
- 旧[动态库说明](https://gitee.com/dingjg8944/iot-power/blob/master/dynamic_library/readme.md)写采样 16 点，与本 DLL/本 CC 的 800 点实测不同；不可将旧文档的所有字段单位或语义直接套到当前组合。
- 2.1.2.1 DLL 与 LuatPower 客户端兼容性仍以[接口与兼容性](../docs/接口与兼容性.md)的限制为准；当前 DLL 导出多不等于当前 CC 全部功能可用。

## 下一步

在有可控非零输入和明确设备状态的条件下，对照官方客户端逐项核对 `total_wattage`、输出档位字段和模式字段的单位及变化；用合适负载验证 PPS 电流限值。其它设置、测试、升级类 API 尚未完成实测，不能按名称推断效果。当前 C++ 直接 WinUSB 的越界请求对照、PPS 页面切换对照及输出保持情况见[独立实测](CC-Direct-PPS.md)，不纳入本 DLL 的 API 功能验收。
