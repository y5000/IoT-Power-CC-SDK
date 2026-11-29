# IoT Power CC 多语言测试版 v0.2.0-beta.1

研究整理与自主样例开发：ChatGPT。

本次同步当前 C++、Delphi 7、Go 三个不依赖原厂 `iot_parser.dll` 的 WinUSB 样例，以及更新后的研究文档。请从下方 Assets 下载对应 ZIP，解压后运行其中的 EXE。目标电脑须已安装 CC 的 WinUSB 驱动；三个包均不含原厂 DLL、客户端或其他第三方专有二进制。

| 资产 | 系统与界面 | 当前功能与验证状态 |
| --- | --- | --- |
| `IoTPowerCC-Cpp-Win64.zip` | Windows x64 原生桌面 | 800 点采样、双刻度曲线、平均值、PD 开关、PPS 查询/设定。采样、空载 PD 开关和 PPS 调压已实测；限流精度未验证。下拉框、状态区与拖动条闪烁修复经用户确认。 |
| `IoTPowerCC-Delphi7-Win32.zip` | Windows 32 位；64 位系统通过 WOW64 | 直接 WinUSB 采样和曲线，含 PD 开关、PPS 查询/设定控件。只读采样已实测；PD/PPS 完整切换和恢复尚未通过实机验收，请按实验功能对待。 |
| `IoTPowerCC-Go-Win64.zip` | Windows x64，本地浏览器界面 | 只读采样、曲线和功率读数。代码测试与构建通过，实机读数尚未验收。Go 版没有 PD/PPS 控制。 |

本次发布保留原 `v0.1.0-beta.1` 测试版；推荐下载此版本获取当前 C++ 修复与新增 Delphi、Go 样例。各 ZIP 的 SHA256 见 `SHA256SUMS-v0.2.0-beta.1.txt`。协议证据及实测边界见仓库 README 和 `references/` 文档。

已知问题：设备有时能建立 USB 连接却暂时没有采样；C++ 程序会有限自动重连，但故障根因和恢复成功率尚未确定。PD 开关仅在确认 CC 输出端空载后使用；PPS 设定前请核对 CC 页面和输出设备可承受的电压。
