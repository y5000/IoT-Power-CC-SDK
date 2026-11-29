# Go x64 直接 WinUSB 样例

双击项目根目录的 `start-go-sample.bat` 构建并运行；预构建便携包直接运行 EXE。程序在 `127.0.0.1` 的随机端口提供浏览器界面。需安装 CC 的 WinUSB 驱动；不依赖 `iot_parser.dll` 或 C++ 运行库。

界面提供设备枚举、连接/断开、六档读数平均、双刻度电压电流曲线、功率读数、四种纵轴范围、10–60 秒窗口、每秒 1–20 帧刷新、PD 开关与 PPS 查询/设定。PD 开关前须确认输出端空载；PPS 设置前须确认 CC 页面，程序检查设备回报的范围。没有发送 ResourceMonitor 的 `0xF0` 帧。

本机完成 Go 构建和协议单元测试，且已直接连接 CC 读取采样约 39 包，电压约 7.26 V，并取得 PPS 范围 3300–11000 mV / 100–2000 mA。**Go 版的 PD 开关及 PPS 设定控件尚未独立进行实机切换验收**；不能将 C++/Python 的调压结果视为 Go 版调压实测。时间轴按 10 kHz 估算，并非设备独立时间戳。

本机 Go 工具链位于 `D:\DevTools\go\bin`。PowerShell 中进入 `samples/go` 后可分别运行：

```powershell
& 'D:\DevTools\go\bin\go.exe' test ./...
```

```powershell
& 'D:\DevTools\go\bin\go.exe' build -o build/IoTPowerGoSample.exe .
```
