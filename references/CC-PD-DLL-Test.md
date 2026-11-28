# 原厂 DLL 的 CC PD/PPS 设置实测

**最新结论（同日重新测试）：用户说明首次测试时 PD 功能没有开启。开启后，DLL 查询到 PPS 支持，9 V 设置请求使 CC 持续测得约 9.18–9.38 V；测试脚本发送关闭请求后曾测得接近 0 V，但重新打开 USB、未发送开启请求时又测得约 5.18 V。以下保留首次测试作为条件对照。**

日期：2026-11-28。对象：`IOTPower3.0.0.0/iot_parser.dll`，SHA256 `B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562`；CC `CC-1A5D66A20`，设备类别 `4`，设备版本回复 `1.3.0`。用户已接入带 PD 功能的电源，CC 下游未连接用电设备；首次测试时用户确认 CC 本机 PD 页面显示“**PD 固定档位**”。本次通过**原厂 DLL** 调用，不使用项目的直接 WinUSB 后端发送设置。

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

## 首次测试结论（PD 未开启）

这份原厂 DLL 已实测具备 **PPS 状态查询路径**（`0x08`/回复 `8`）和 **CC 设置请求路径**（`0x06`/回复 `6`）。在当前电源和连接状态下，`get_pps_is_support=0`，两次设置请求均未使 DLL 状态字段变为目标值，也未得到持续的目标输出电压。`iot_parse=6` 只证明收到相应回复，**不能单独证明 PD/PPS 协商或输出设置生效**。

用户确认 CC 本机显示“PD 固定档位”；结合当时的 `get_pps_is_support=0` 和[合宙 FAQ 的 PC 仅支持设置 PPS 数值](https://wiki.luatos.org/iotpower/cc/question.html)，首次测试只能说明**当时 PD 未开启的连接条件下设置未生效**。后续已确认开启 PD 后相同 DLL 可以使输出电压变化，不能再把首次失败归因于 DLL 没有设置能力。`iot_uart_send_set_fix` 反汇编显示接收八个 `double` 参数，不能凭名称把它当成“固定 PD 档位设置”接口并尝试调用。

## 重新测试：开启 PD 后

用户指出首次测试时 PD 功能没有开启。原始 DLL、CC 和电源连接未更换；本轮先查询能力，再请求一个落在返回范围内的档位。后续沟通确认“关闭了”是指脚本结束时关闭输出，并非设备无法再次开启；7 V 非固定档位测试**尚未执行**。

| 步骤 | DLL 回复/字段 | CC 采样结果 |
| --- | --- | --- |
| PPS 查询 | `iot_uart_send_pps()` 后 `iot_parse=8`；`get_pps_is_support=1`、`get_pps_is_on=1`；最小/最大电压 `3300/11000`，最小/最大电流 `100/2000` | 数值与 mV/mA 量级相符，字段单位仍需核对。 |
| 请求前 | `get_class=4`，`get_set_voltage=0`，`get_set_current=0`，`get_power_on=0` | 首点电压约 `5.122 V`，空载电流接近零。 |
| `iot_uart_send_set(200,0,9000,1)` | `iot_parse=6`；`get_set_reply(0..5)` 全零；随后状态查询仍显示 `get_set_voltage/current/power_on=0` | 随后首点电压约 `9.371 V`；约 2 秒内连续 25 个采样包的首点电压在 `9.182–9.377 V`，证明输出电压持续变化。 |
| 测试脚本发送 `0,0,0,0` 关闭请求 | `iot_parse=6`，再次状态查询返回 `4`，设定字段仍为零 | 当时首点电压约 `0.006 V`；随后关闭 USB 连接。 |
| 再次打开 USB，仅查询、不发送设置 | `get_pps_is_support=1`，报告范围仍为 `3300–11000` / `100–2000` | 首点电压约 `5.183 V`；因为已不是接近零的状态，没有发送计划中的 5 V 开启请求。 |

**复测结论：**在 PD 已开启、DLL 报告 PPS 支持的当前连接条件下，原厂 DLL 的设置请求能够使 CC 测量电压从约 5.12 V 持续转为约 9.2–9.4 V。关闭请求后曾测得接近零，但再次打开 USB、未发送开启请求时已测得约 5.18 V；尚不能据此确定输出为何恢复到约 5 V。`iot_get_set_voltage/current/power_on` 在整个过程中仍为零，**不能用这些通用状态 getter 判断当前 PPS 输出是否生效，也不能据此认定测试前的输出原本关闭**。此前脚本把 `get_power_on=0` 当作“原本关闭”并尝试恢复到关闭状态，这一恢复逻辑有误。这次是空载测量，`200 mA` 只证明设置参数被发送，不证明电流限制或负载能力；电压读数来自 CC 自身，精度尚需独立电压表核对。7 V 连续调压能力尚未实测。

## 5 V / 9 V 切换且保持 PD/PPS 开启

用户说明输入电源有 5 V 与 9 V 两个档位，并手动开启 PD。本轮只通过原厂 DLL 查询与发送 `iot_uart_send_set(200,0,目标毫伏,1)`，**两次设置的 `on` 参数均为 `1`，没有发送 `on=0` 的关闭请求，也没有调用退出 PD/PPS 的函数**。结束时仅关闭电脑侧 USB 通信连接，再次打开连接做只读复查。

| 阶段 | DLL / CC 结果 |
| --- | --- |
| 切换前 | `iot_get_pps_is_on=1`、`iot_get_pps_is_support=1`；范围字段仍是电压 `3300–11000`、电流 `100–2000`。约 1.8 秒 23 包中，末 10 包首点电压中位数 `5.198 V`，范围 `5.128–5.256 V`。 |
| 请求 9 V | `iot_uart_send_set(200,0,9000,1)` 收到 `iot_parse=6` 回复；随后约 1.8 秒 23 包中，末 10 包首点电压中位数 `9.307 V`，范围 `9.255–9.365 V`。 |
| 请求 5 V | `iot_uart_send_set(200,0,5000,1)` 收到 `iot_parse=6` 回复；随后约 1.8 秒 23 包中，末 10 包首点电压中位数 `5.122 V`，范围 `5.067–5.171 V`。 |
| 切换后与重新连接复查 | 结束前 `iot_get_pps_is_on=1`、`iot_get_pps_is_support=1`，`get_pps_voltage=5000`、`get_pps_current=200`；关闭并重新打开电脑侧 USB 连接后，查询仍返回 `is_on=1`、`is_support=1`、`voltage=5000`、`current=200`。 |

**可确认：**在本次 CC 报告 PPS 可用的条件下，原厂 DLL 能请求 9 V 与 5 V，并由 CC 自身采样看到相应的持续电压变化；最后停在约 5 V，重新连接电脑后查询仍返回 `is_on=1`。**不能确认：**DLL 已读出充电器的两个固定 PD PDO 档位。当前导出的 PPS getter 提供状态、范围和一组电压/电流值，没有独立的 5 V、9 V 档位列表；`3300–11000` 也不能被解释为这两个固定档位。按[合宙 FAQ](https://wiki.luatos.org/iotpower/cc/question.html)的说明，PC 端仅支持设置 PPS 数值，因此本轮电压切换也不能单凭读数证明走的是“固定 PD 档位切换”而不是 PPS 请求。空载电压精度和电流限制仍未用独立仪表、负载验证。后续固定档位模式对照表明 `is_on=1` 不能单独判定当前模式是 PPS。

## PPS 中间设定：7 V / 0.5 A

用户随后在 CC 屏幕手动切到 PPS 模式，屏幕显示可设电压 `3.3–11 V`、电流 `0.1–2 A`。本轮通过相同原厂 DLL 测试范围内的中间值，并在结束前设回原先查询到的 `5 V / 0.2 A`。所有设置请求的 `on` 参数均为 `1`，没有发送关闭输出或退出 PD/PPS 的请求。

| 阶段 | 设置请求与 PPS 查询 | CC 电压采样 |
| --- | --- | --- |
| 基线 | `is_on=1`、`is_support=1`、`pps_voltage=5000`、`pps_current=200`；范围字段电压 `3300–11000`、电流 `100–2000` | 约 1.8 秒 23 包，末 10 包首点电压中位数 `5.125 V`，范围 `5.067–5.189 V`。 |
| 中间设定 | `iot_uart_send_set(500,0,7000,1)` 收到 `iot_parse=6`；再查 `is_on=1`、`is_support=1`、`pps_voltage=7000`、`pps_current=500` | 约 1.8 秒 23 包，末 10 包首点电压中位数 `7.299 V`，范围 `7.204–7.332 V`。 |
| 设回基线 | `iot_uart_send_set(200,0,5000,1)` 收到 `iot_parse=6`；再查 `is_on=1`、`is_support=1`、`pps_voltage=5000`、`pps_current=200` | 约 1.8 秒 23 包，末 10 包首点电压中位数 `5.140 V`，范围 `5.079–5.183 V`。 |
| 关闭并重新打开电脑侧 USB 连接 | 只读查询仍返回 `is_on=1`、`is_support=1`、`pps_voltage=5000`、`pps_current=200` | 未另外做独立仪表测量。 |

**结论与边界：**DLL 能在设备已进入 PPS 模式后请求中间电压与电流设定值；CC 自身采样证实电压变化，设备 PPS 查询字段也回报请求的 `7000/500`，然后回报恢复的 `5000/200`。空载下没有足够电流来触发限流，**尚不能证明 0.5 A 限流实际生效**。`7.299 V` 是 CC 自身读数，目标值与读数的差异尚未用独立电压表核对。

### PPS 范围 getter 的只读核对

在用户确认 CC 屏幕显示 `3.3–11 V`、`0.1–2 A` 后，重新打开 USB，仅发送初始化、版本和 PPS 查询，没有发送设置请求。`iot_uart_send_pps()` 收到 `iot_parse=8` 回复后，各 getter 返回：

| Getter | 原始值 | 按屏幕及前述设置测试解释 |
| --- | ---: | --- |
| `iot_get_pps_min_voltage` | `3300` | 3.3 V 下限 |
| `iot_get_pps_max_voltage` | `11000` | 11 V 上限 |
| `iot_get_pps_min_current` | `100` | 0.1 A 下限 |
| `iot_get_pps_max_current` | `2000` | 2 A 上限 |
| `iot_get_pps_voltage` | `5000` | 当前设定 5 V，**不是**范围 |
| `iot_get_pps_current` | `200` | 当前设定 0.2 A，**不是**范围 |

`iot_get_pps_is_on=1`、`iot_get_pps_is_support=1`。打开 DLL 后但尚未收到 `iot_parse=8` 回复时，这些 PPS getter 读到的是零缓存，不能把它当成电源能力。返回的四个上下限与 CC 屏幕一致，可用于读取本次设备报告的 **PPS 可设范围**；它们不构成充电器全部固定 PD PDO 档位列表。

### 手动切到固定档位模式后的对照

用户确认已在 CC 屏幕重新切到固定档位。本轮没有发送任何设置请求，仅重新打开电脑侧 USB 连接并发送初始化、版本、PPS 查询；连续两次独立运行都收到 `iot_parse=8`，结果相同：`iot_get_pps_is_on=1`、`iot_get_pps_is_support=1`、`iot_get_pps_voltage=5000`、`iot_get_pps_current=200`、`iot_get_pps_min_voltage=3300`、`iot_get_pps_max_voltage=11000`、`iot_get_pps_min_current=100`、`iot_get_pps_max_current=2000`。

**对比结论：**用户切换到固定档位后，这些 DLL 字段与前述 PPS 模式值**没有变化**。因此它们仍能读到本次电源/CC 报告的 PPS 范围，但不能用来识别当前屏幕选的是固定档位还是 PPS，也不能据此读出 5 V、9 V 固定 PDO 列表。`is_on=1` 在固定档位模式也出现；此前把它直接解释为“当前处于 PPS 模式”是不严谨的。未通过这些字段证明设备没有切换模式，也没有对固定档位发送设置命令。

### 更换输入电源后的范围与调节

用户更换输入电源后，仍使用相同 CC 和原厂 DLL。只读 PPS 查询收到 `iot_parse=8`，返回 `is_on=1`、`is_support=1`、`pps_min_voltage=3300`、`pps_max_voltage=21000`、`pps_min_current=100`、`pps_max_current=3000`，当前设定 `pps_voltage=5000`、`pps_current=3000`。与前一电源报告的 `3300–11000`、`100–2000` 相比，上限分别变为 **21 V、3 A**。这说明四个上下限 getter 能反映本次设备所报告的不同 PPS 范围；不代表已逐点验证整个范围。

在确认新返回范围包含测试值、基线电压约 5 V 后，通过 `iot_uart_send_set(1000,0,12000,1)` 请求 **12 V / 1 A**，收到 `iot_parse=6`；再次查询返回 `pps_voltage=12000`、`pps_current=1000`、`is_on=1`。约 1.8 秒内 23 个采样包的末 10 包首点电压中位数由基线 **5.043 V** 变为 **11.929 V**（范围 `11.838–12.045 V`）。随后 `iot_uart_send_set(3000,0,5000,1)` 设回先前的 **5 V / 3 A**，同样收到 `iot_parse=6`；查询返回 `5000/3000`、`is_on=1`，末 10 包电压中位数 **4.927 V**（范围 `4.860–5.073 V`）。两次设置的 `on` 参数始终为 `1`，没有发送关闭输出或退出 PD/PPS 请求。关闭并重新打开电脑侧 USB 通信连接后的只读查询仍返回新范围、`5000/3000`、`is_on=1`。

**边界：**12 V 是本轮唯一实测的高于旧电源 11 V 上限的设定点；21 V 极值和 3 A 限流尚未实测。电压读数来自 CC 自身，未用独立仪表核对。当前电流设定值能由 DLL 回读，但空载测试不能证明实际限流能力。
