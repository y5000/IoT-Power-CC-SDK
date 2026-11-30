# IoT Power CC SDK 与直接 WinUSB 采样研究

研究整理与自主样例开发：ChatGPT。原厂程序、DLL 及所引第三方项目的权利归各自权利人所有。

更新日期：2026-11-30。本文档汇总前次会话中的实机截图与本机文件复核结果。研究对象是本仓库根目录（`.`）中的现有文件，未把第三方程序当作本项目源代码。

## 下载与版本状态

[v0.2.0-beta.1 测试版与下载附件](https://github.com/y5000/IoT-Power-CC-SDK/releases/tag/v0.2.0-beta.1)：C++、Delphi 7、Go 包解压后可运行对应 EXE；Python 包是源码，需要 Python 3.10+。四种发布包和 .NET 源码均直接使用 WinUSB，不含原厂 DLL、客户端或第三方专有程序。目标电脑需有 CC 的 WinUSB 驱动。

| 版本 | 系统与界面 | 已实现能力 | 验证边界 |
| --- | --- | --- | --- |
| [C++](samples/cpp/README.md) | Windows x64，原生桌面窗口 | 直接 WinUSB 采样、曲线、读数平均、PD 开关、PPS 查询与设定 | 采样和空载 PD 开关已实测；PPS 调压已实测，限流精度未验证；红框控件闪烁修复已由用户确认 |
| [Delphi 7](samples/delphi7/README.md) | Windows x86，在 x64 Windows 上通过 WOW64 运行 | 直接 WinUSB 采样、曲线、读数平均、PD 开关、PPS 查询与设定 | 只读采样已实测；用户已确认 PPS 功能通过验收，PD 开关完整恢复尚无独立记录 |
| [Go](samples/go/README.md) | Windows x64，本地浏览器界面 | 直接 WinUSB 采样、曲线、PD 开关、PPS 查询与设定 | 构建、协议测试和实机只读采样通过；Go 控制按钮尚未独立实机切换验收 |
| [Python](dist/README-Python.md) | Windows x64，Tkinter 桌面窗口 | 直接 WinUSB 采样、曲线、PD 开关、PPS 查询与设定 | 实机采样与空载 PPS 6 V 设置、7 V 恢复通过；PD 开关控件尚未独立实机验收 |
| [.NET 10](samples/dotnet/README.md) | Windows x64，WinForms 源码，不打包 | 直接 WinUSB 采样、曲线、PD 开关、PPS 查询与设定 | 构建与实机只读采样通过；控制按钮尚未独立实机切换验收 |

五个当前样例均不加载 `iot_parser.dll`。Delphi 7 的 PPS 功能由用户确认通过验收，完整测试数值未提供；Go 和 .NET 的控制按钮仍需独立实机验收。详情见[直接 WinUSB PPS 与 PD 开关实测](references/CC-Direct-PPS.md)。

## 当前开发版本：C++

**当前主开发版本为 C++。** [C++ 直接 WinUSB 版本](samples/cpp/README.md)现已在本机设备上取得状态校准和 800 点采样帧，电压、电流、功率、曲线及 PPS 查询/调节均不依赖 `iot_parser.dll`。[采样协议](references/CC-Direct-WinUSB.md)和[PPS 调节实测](references/CC-Direct-PPS.md)记录帧布局与验证边界。其他语言作为功能对比样例。

双击 `start-cpp-sample.bat`，使用本机便携式 Clang 工具链构建并打开 Win32/GDI 桌面程序。无需开发工具可使用 [Windows x64 便携包](dist/IoTPowerCC-Cpp-Win64.zip)。连接后软件回读 PD 状态与 PPS 范围，提供 PD 开启/关闭按钮；切换前必须确认输出端空载。PPS 范围有效、PD 已开启时可输入 mV/mA 并应用，软件显示设备回复和实测电压；不发送 ResourceMonitor 的 `0xF0` 指令。

[Delphi 7 Win32 样例](samples/delphi7/README.md)与 C++ 样例现已互相补齐主要界面能力：两边都有六档读数平均、四档纵轴、10–60 秒时间窗口、每秒 1–20 帧刷新、PD 开关、PPS 查询与设定，以及启动无采样时的有限自动重连。C++ 的 PD/PPS 路径已有独立空载实测；Delphi PPS 功能已由用户确认验收，PD 开关完整恢复尚无独立记录，详见各自说明。两者都直接使用 WinUSB，不依赖原厂 DLL。

**Go 对比样例：**双击 `start-go-sample.bat`，在默认浏览器打开本机界面。它直接通过 WinUSB 读取采样数据，显示电压、电流、功率和双刻度曲线。范围与验证状态见 [Go 样例说明](samples/go/README.md)。

## Python 与 .NET 对比样例

`app.py` 是 Windows 桌面实时监测程序，使用 Python 3.10+ 自带的 Tkinter，无需安装第三方绘图库。当前 `device.py` 直接调用 Windows SetupAPI 与 WinUSB，原厂 DLL 只保留作研究对照，不纳入 Git。

在 Windows 中可双击 `start-iot-power-cc.bat` 启动；脚本会切换到项目目录并调用已安装的 Python。如果启动失败，窗口会保留错误信息。

在 PowerShell 中进入本目录后，运行这一条命令：

```powershell
python app.py
```

程序启动后选择 USB 设备并点击“连接”，可查看电压、电流共用的双刻度曲线和功率估算值；支持六档平均、四种纵轴模式、时间与刷新速度拖动条，以及 PD 开关和 PPS 查询/设定。每包读取 800 点，功率逐点按 `电压 × 电流` 求均值；功率不进入曲线。Python 空载 PPS 6 V/200 mA 设置与 7 V/200 mA 恢复的实测电压约为 6.20 V 与 7.26 V，紧接设定后的 PPS 查询值有滞后一轮的现象。

**.NET 对比样例：**双击 `start-dotnet-sample.bat`，在 [.NET 样例说明](samples/dotnet/README.md)中查看范围与证据边界。它也直接使用 WinUSB，不打包为 Release 二进制。**Delphi 7 样例：**双击 `start-delphi7-sample.bat`，范围和实测见 [Delphi 7 样例说明](samples/delphi7/README.md)。

**计量边界：**历史 DLL 测试中，用户在相同负载下对照官方客户端确认：DLL 电流原值约 `993.2572` 时，客户端显示约 `993 mA / 1 A`。当前五种直接 WinUSB 样例均使用设备状态回复中的校准系数，不再读取 DLL 原值。功率按逐点 `V × A` 计算；绝对精度仍未用已知负载校准。曲线时间轴按 10 kHz 推算，不代表独立时间戳测量。PPS 空载实测只验证电压变化，未验证限流值。

## 当前结论

- 已从 IOTPower 3.0.0.0 客户端获得 `iot_parser.dll`，位置为 `IOTPower3.0.0.0/iot_parser.dll`（相对仓库根目录），SHA256 为 `B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562`。该 DLL 的完整 1,006,592 字节在同目录 `IOTPower3.0.0.0.exe` 中从十进制偏移 `4,185,768` 开始逐字节匹配；这直接支持“从该客户端提取”的来源结论。DLL 自身没有可读取的 Windows 文件版本字段，`3.0.0.0` 指客户端版本。
- 前次会话实机测试中，DLL 成功枚举 USB 设备、打开连接、初始化并读取数据。一次读取了 800 个电压点和 800 个电流点。10 秒测试无断连；60 秒测试对已收到的包 ID 检查后，缺号、重复、倒序与断连均为 0。详见 [实验记录](docs/实验记录.md)。随后本机 C++ 版已直接通过 WinUSB 读取、校准和解码，连续 125 帧的包序号没有跳号；这是另一条独立实测路径。
- IOTPower 2.1.2.1 的 `iot_parser.dll` 与 3.0.0.0 不同：文件大小、SHA256、导出函数数量及名称均有差异。已有测试只证明 3.0.0.0 DLL 在当时的设备上可用，不能据此认定 2.1.2.1 可直接替换。
- LuatPower 3.0.5.0 和 3.0.6.0 目录目前只有客户端 EXE、录制工具 EXE 和随包格式说明，没有独立的 `iot_parser.dll`。客户端中能搜到相关名称，但尚未得到可比较的 DLL，也未验证与 IOTPower 3.0.0.0 的 ABI 兼容。

## 本机文件与校验值

下表 SHA256 在 2026-11-28 对现有文件重新计算。路径均相对本目录。

| 文件 | 字节数 | SHA256 |
| --- | ---: | --- |
| `IOTPower3.0.0.0/iot_parser.dll` | 1,006,592 | `B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562` |
| `IOTPower3.0.0.0/IOTPower3.0.0.0.exe` | 13,908,480 | `2A6F9564C0370D85F581EC14913C32721AE1392D60F74999E8404D47AAB23EC7` |
| `IOTPower2.1.2.1/iot_parser.dll` | 942,080 | `79365360FCF7FCB7BE4CA9EC1BD1AEC4C9CF5FCD9689DE1613A1F6FF16F53C1B` |
| `IOTPower2.1.2.1/IOTPower2.1.2.1.exe` | 12,163,072 | `A3133C159BBE6BED595AC84D66C8B76D3B909DBDB99384F11348E8742E5FBCD5` |
| `LuatPower3.0.5.0/LuatPower.exe` | 96,233,808 | `22E32FEF85E42DC3FAAE3B80116CE86BED042EAF0FD2331FDE6A6822D84A6219` |
| `LuatPower3.0.6.0/LuatPower.exe` | 96,233,879 | `CB5678A44F0451BB20B12AB908C01E49BAA168F600D94269E878BB7F996629BE` |
| 两版 `LuatPower*/iot_recoder-win-x64.exe` | 各 1,286,144 | `95F887D2C7F58E1D4DFDD63CB78ECC3FE58E85E50B2748BDB0BC56ECEE1E5A9E` |

两版 LuatPower 目录还各有一份 `iotpl格式说明.md`。这些都是用户已有文件，本次没有修改或删除。

## 文档索引

- [实验记录](docs/实验记录.md)：来源核对、USB 连接、800 点、10 秒与 60 秒采集结果及证据边界。
- [接口与兼容性](docs/接口与兼容性.md)：已观察到的 API、版本差异和 LuatPower 限制。
- [IOTPower 3.0.0.0 原始 DLL 能力研究](references/IOTPower-3.0.0.0-DLL-Capabilities.md)：58 个导出，以 🔴 标记已确认用途的 API，并汇总采样、版本、PPS 设置与未验证接口边界。
- [原厂 DLL 的 CC PD/PPS 设置实测](references/CC-PD-DLL-Test.md)：当前电源下的 PPS 查询、5 V/9 V 设置请求、回复与实际电压对照。
- [原厂客户端 PD 开关调用链与空载实测](references/CC-PD-DLL-Test.md#pd-开关实测2026-11-30)：按钮实际调用 `iot_uart_send_set(2000,0,3300,on)`；本机验证关闭、重新开启及恢复原先 7 V/200 mA 设定。C++ 界面现已提供 PD 开关与状态回读。
- [原厂 DLL 通用状态 getter 的 CC 实测](references/CC-DLL-Generic-Getters.md)：11 个状态/显示字段在 5 V、12 V、页面切换条件下的读数与适用边界。
- [ResourceMonitor WinUSB 通信研究](references/ResourceMonitor-USB-Protocol.md)：第三方源码中的枚举、端点查询及 64 字节发送帧，与本机 DLL 实测分开记录。
- [直接 WinUSB 采样协议](references/CC-Direct-WinUSB.md)：本机端点、状态回复、3212 字节采样帧、校准换算及 C++ 脱离 DLL 的验收范围。
- [直接 WinUSB PPS 与 PD 开关实测](references/CC-Direct-PPS.md)：PPS 查询、调压、越界请求，以及 C++ 不加载 DLL 的空载 PD 关闭/开启/恢复测试。
- [原厂 CC 校准脚本与写入协议研究](references/CC-Calibration-Research.md)：八点校准流程、`apiSetError` 调用链、静态定位的 `0x09` 写入帧，以及尚未实机验证的持久化与恢复边界。
- [原厂 Lua 脚本的其它能力](references/CC-Original-Lua-Scripts.md)：二极管自动扫描、电池模拟、旋律和电脑资源显示的源码证据、现有功能差额及实测边界。
- [CC 显示电脑资源信息的 `0xF0` 协议交叉研究](references/CC-Host-Monitor-Display.md)：原厂 DLL 与 ResourceMonitor 的 64 字节包；独立 WinUSB 探针使屏幕显示 CPU 10 / RAM 20 / GPU 30，ASCII `TEST` 未显示；断开 USB 后资源页保留，短按机身翻页键已恢复测量页。
- [后续待办](TODO.md)：尚需复测和核实的项目。

## Git 与分发边界

原厂 DLL、EXE、安装包及采样数据保留在本机，不纳入 Git 或 Release。仓库与自主构建的便携包同步至 GitHub；第三方程序的再分发授权尚未确认。
