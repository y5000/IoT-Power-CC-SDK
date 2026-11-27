# IOTPower 3.0.0.0 原始 DLL 能力研究

日期：2026-11-28。对象：`IOTPower3.0.0.0/iot_parser.dll`，SHA256 `B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562`，x64，1,006,592 字节。测试设备：`CC-1A5D66A20`，设备类别 `4`。这里的 `3.0.0.0` 是客户端发行版本；本次设备版本查询返回 `1.3.0`，两者不能混用。

## 证据与测试边界

- 直接检查**原始 DLL** 的 PE 导出表；用解包副本反汇编，只判断 getter 的读内存方式、索引上界和返回寄存器，没有改动原始 DLL。
- 使用 `ctypes` 按已知接口连接本机 CC：枚举 → `iot_uart_open_usb` → `iot_uart_send_initial` → `iot_parse` → getter → `iot_uart_send_get_version` → `iot_parse` → getter → `iot_uart_request_close`。初始化请求和版本查询是本次仅有的发往设备的请求；没有调用输出设置、PPS 设置、测试、更新、通用发送等函数。
- 本次设备测量输入为零，采样索引 `0/399/799` 的电压、电流均为 `0.0`。因此本次只能证明取数路径和字段访问可用，不能重新验证非零值精度。此前约 5.1 V、约 993 mA 及 10 秒/60 秒采样结果继续以[实验记录](../docs/实验记录.md)为准。
- 本次只在当前 CC 和这份 DLL 上实测。getter 返回零表示**此时 DLL 缓存中的值为零**，不等同于设备不支持该功能，也不等同于字段单位或物理意义已经确认。

## 实测结果

| API / 字段 | 当前实测 | 解释范围 |
| --- | --- | --- |
| `iot_usb_get_devices` | 返回 `CC-1A5D66A20` | 返回 `char*`，复制内容后调用同 DLL 的 `free_s(ptr)`，本机成功完成；不得交给其它分配器释放。 |
| `iot_uart_open_usb` | 返回 `1` | 当前 USB 设备打开成功。 |
| `iot_parse` | 收到 `1`、`4`；版本查询后收到 `3` | 当前 DLL 分别将它们用作采样、状态、版本回复；`0` 也多次出现。其它返回码未实测。 |
| `iot_get_class()` | 打开后先为 `0`；收到采样后为 `4` | 设备类别的当前缓存值。 |
| `iot_get_pack_id()` | 打开后 `0`；采样后非零且变化（如 `36830`） | 包号可用于序列检查；本次没有做长时间丢包测试。 |
| `iot_get_voltage(i)` / `iot_get_current(i)` | `i=0,399,799` 均为 `0.0` | 反汇编显示有效索引 `0..799`，返回 `double`。本次无非零输入。此前当前 CC 的电流原值与官方客户端 mA 读数一致。 |
| `iot_get_current_uint()`、`iot_get_set_current()`、`iot_get_set_voltage()`、`iot_get_power_on()` | 在状态回复 `4` 后均为 `0` | 是 DLL 缓存状态的实测读数；设置值和开关值为零不表示已经改变输出。旧[动态库说明](https://gitee.com/dingjg8944/iot-power/blob/master/dynamic_library/readme.md)给出这些字段含义，但文档版本较旧。 |
| `iot_uart_send_get_version()` → `iot_get_ver(0..5)` | 解析回复 `3`；字节 `49,46,51,46,48,0`，ASCII `1.3.0` | 这是设备版本回复字段，不是 DLL 文件版本。反汇编显示 `iot_get_ver` 需要 `int32` 索引且有效范围 `0..5`。 |
| `iot_uart_request_close()` | 正常返回 | 本次连接按请求关闭。 |

另外，`iot_get_show_mode`、`iot_get_cursor`、`iot_get_set_mode`、`iot_get_charge_status`、`iot_get_power_show_mode`、`iot_get_set_current_u32`、`iot_get_set_voltage_u32`、`iot_get_total_wattage`、四个 `iot_get_out_res_current_*`、所有 `iot_get_pps_*`、`iot_get_out_data_range` 在状态回复后均读到零。索引型 `iot_get_id(0..15)`、`iot_get_out_data(0..31)`、`iot_get_reg_cmd(0..1)` 也均为零。这些仅是**字段访问和当前值**的实测；没有相应非零状态或独立资料核对单位，不能据此确认物理定义。`iot_get_total_wattage` 和 `iot_get_out_res_current_*` 在反汇编中从缓存读取 `float32`，这也不说明其值是 W、Wh 或校准系数。

## 按导出名称整理的能力范围

原始 PE 导出表共 **58 项**，包括 `free_s` 和 57 个 `iot_*`。下表中“名称提示”只用于定位研究方向，不代表在当前 CC 上通过功能验收。

| 范围 | 导出名称 | 当前证据 |
| --- | --- | --- |
| 设备发现与连接 | `iot_usb_get_devices`、`free_s`、`iot_uart_open_usb`、`iot_uart_request_close` | 当前 CC 实测。`iot_uart_open`、`iot_uart_open_s`、`iot_uart_open_tcp`、`iot_uart_is_open` 另有导出，串口/TCP 未测试。 |
| 解析与样本 | `iot_parse`、`iot_get_voltage`、`iot_get_current`、`iot_get_pack_id`、`iot_get_class` | 当前 CC 实测；800 点有效索引由反汇编及此前非零采样支持。 |
| 状态与显示字段 | `iot_get_current_uint`、`iot_get_set_current`、`iot_get_set_voltage`、`iot_get_set_current_u32`、`iot_get_set_voltage_u32`、`iot_get_power_on`、`iot_get_show_mode`、`iot_get_cursor`、`iot_get_set_mode`、`iot_get_power_show_mode`、`iot_get_charge_status` | Getter 当前值已读；仅旧文档明确说明部分字段。其它名称暗示显示/设置状态，实际语义未验证。 |
| 版本与设备标识 | `iot_uart_send_get_version`、`iot_get_ver`、`iot_get_id` | 版本请求/回复实测；`iot_get_id` 为 16 字节索引 getter，但当前全零，来源和编码未知。 |
| 其它测量或输出缓存 | `iot_get_total_wattage`、`iot_get_out_data_range`、`iot_get_out_data`、`iot_get_out_res_current_200ua`、`iot_get_out_res_current_2ma`、`iot_get_out_res_current_200ma`、`iot_get_out_res_current_2a`、`iot_get_reg_cmd` | getter 当前值已读，全部为零；名称提示输出档位、累计量或寄存器，未证实含义及单位。`out_data` 反汇编显示 32 个 `uint16` 槽。 |
| PPS | `iot_get_pps_is_on`、`iot_get_pps_is_support`、`iot_get_pps_voltage`、`iot_get_pps_current`、`iot_get_pps_min_voltage`、`iot_get_pps_max_voltage`、`iot_get_pps_min_current`、`iot_get_pps_max_current`、`iot_uart_send_pps` | getter 当前全零；未发送 PPS 指令，不能认定当前 CC 支持或不支持 PPS。 |
| 回复/诊断 | `iot_get_update_msg`、`iot_get_set_reply`、`iot_get_test_reply`、`iot_check_device`、`iot_check_power_test` | 仅导出表和部分反汇编；未调用。不能从名称推断安全性或返回码。 |
| 发送/控制 | `iot_uart_send`、`iot_uart_send_initial`、`iot_uart_send_get_version`、`iot_uart_send_update`、`iot_uart_send_set`、`iot_uart_send_set_fix`、`iot_uart_send_test`、`iot_uart_send_battery_voltages`、`iot_uart_send_monitor_data`、`iot_uart_send_other` | 只有初始化和版本查询实测。其它发送函数可能改变设备输出、测试模式或固件，本次未调用。 |

## ABI 与兼容性注意

- 反汇编显示 `iot_get_voltage/current(int32)` 读取 800 个 `double` 槽；`iot_get_ver(int32)` 读取 6 字节；`iot_get_id(int32)` 读取 16 字节；`iot_get_out_data(int32)` 读取 32 个 `uint16` 槽。越界路径可能触发运行时异常，**不要用越界调用探测长度**。
- `free_s` 在**原始** 3.0.0.0 DLL 导出序号 1，调用 `iot_usb_get_devices` 的程序应在复制字符串后用它释放指针。本次已同步修正 Python 和 .NET 样例的枚举路径。
- 旧[动态库说明](https://gitee.com/dingjg8944/iot-power/blob/master/dynamic_library/readme.md)写采样 16 点，与本 DLL/本 CC 的 800 点实测不同；不可将旧文档的所有字段单位或语义直接套到当前组合。
- 2.1.2.1 DLL 与 LuatPower 客户端兼容性仍以[接口与兼容性](../docs/接口与兼容性.md)的限制为准；当前 DLL 导出多不等于当前 CC 全部功能可用。

## 下一步

在有可控非零输入和明确设备状态的条件下，对照官方客户端逐项核对 `total_wattage`、输出档位字段和模式字段的单位及变化。若要研究设置/升级类 API，应先取得参数定义与设备状态恢复方案，再单独设计实测；本记录不把名称推测写成已验证功能。
