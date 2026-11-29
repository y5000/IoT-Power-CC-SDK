# .NET 10 桌面样例

双击项目根目录的 `start-dotnet-sample.bat`。需要 Windows x64、.NET 10 SDK 和 CC 的 WinUSB 驱动。此版不打包成 Release 附件；源码在仓库 `samples/dotnet/`。

此版已改为 C# P/Invoke 直接访问 SetupAPI / WinUSB，不加载 `iot_parser.dll`。功能包括设备枚举与连接、800 点采样、双刻度电压电流曲线、功率读数、六档读数平均、四种纵轴范围、10–60 秒窗口、每秒 1–20 帧刷新、PD 开关和 PPS 查询/设定。启动后若无采样会有限自动重连。PD 开关前须确认输出端空载；PPS 设定前须确认 CC 页面并遵守设备报告范围。

本机 `dotnet build -c Release` 构建通过；直接 USB 自检读取了 5 包采样，电压约 7.26 V。**.NET 的 PD 开关和 PPS 设定控件尚未独立进行实机切换验收**。原厂 DLL 电流原值与官方客户端的约 993 mA 对照属于旧 DLL 版研究记录，不代表这个直接 WinUSB 版本重新使用 DLL。绝对计量精度及限流精度仍未校准。
