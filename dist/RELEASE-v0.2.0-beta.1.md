# IoT Power CC 多语言测试版 v0.2.0-beta.1

研究整理与自主样例开发：ChatGPT。

本次在原测试版中同步 C++、Delphi 7、Go、Python 四个直接 WinUSB 样例，以及 .NET 10 源码和研究文档。请从下方 Assets 下载对应 ZIP。C++、Delphi 7、Go 包解压后运行 EXE；Python 包需要另装 Python 3.10+。.NET 不打包，源码见仓库。所有包均不含原厂 DLL、客户端或其他第三方专有二进制。

| 资产 | 系统与界面 | 当前功能与验证状态 |
| --- | --- | --- |
| `IoTPowerCC-Cpp-Win64.zip` | Windows x64 原生桌面 | 800 点采样、双刻度曲线、平均值、PD 开关、PPS 查询/设定。采样、空载 PD 开关和 PPS 调压已实测；限流精度未验证。下拉框、状态区与拖动条闪烁修复经用户确认。 |
| `IoTPowerCC-Delphi7-Win32.zip` | Windows 32 位；64 位系统通过 WOW64 | 直接 WinUSB 采样和曲线，含 PD 开关、PPS 查询/设定。只读采样已实测；用户已确认 PPS 功能通过验收，但未提供该次测试数值。PD 开关完整恢复尚无独立记录。 |
| `IoTPowerCC-Go-Win64.zip` | Windows x64，本地浏览器界面 | 直接采样、曲线、PD 开关、PPS 查询/设定。构建、协议测试及实机只读采样通过；控制按钮尚未独立实机切换验收。 |
| `IoTPowerCC-Python-Source.zip` | Windows x64，Tkinter 桌面界面 | 直接采样、曲线、PD 开关、PPS 查询/设定。实机读取 800 点采样；空载 PPS 6 V 设置及 7 V 恢复实测通过，PD 开关按钮尚未独立验收。 |

此更新沿用 `v0.2.0-beta.1` 标签，不新增版本号；原 `v0.1.0-beta.1` 测试版仍保留。各 ZIP 的 SHA256 见 `SHA256SUMS-v0.2.0-beta.1.txt`。.NET 10 源码已更新为直接 WinUSB，构建及实机只读采样通过，控制按钮尚未独立实机切换验收。协议证据及实测边界见仓库 README 和 `references/` 文档。

已知问题：设备有时能建立 USB 连接却暂时没有采样；样例做了有限自动重连，但故障根因和恢复成功率尚未确定。PPS 设定后立即读取的设定值可能滞后一轮，应对照实际电压与 CC 屏幕。PD 开关仅在确认 CC 输出端空载后使用；PPS 设定前请核对 CC 页面和输出设备可承受的电压。此 Release 的自动生成源码归档仍对应原标签提交；最新源码请查看仓库主分支，下载附件为本次更新后的构建。
