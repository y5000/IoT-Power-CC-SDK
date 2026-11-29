# Go x64 直接 WinUSB 采样样例

双击项目根目录的 `start-go-sample.bat`，脚本会构建并启动本机 Go 程序，然后在默认浏览器打开界面。可在 10、30、60 秒窗口查看电压、电流和功率读数，以及同一张图上的电压、电流曲线（独立刻度）；功率只显示数值。关闭启动命令窗口会结束本地服务。

本样例只使用 Go 标准库和 Windows 系统 API，不依赖 `iot_parser.dll` 或 C++ 运行库。`build/IoTPowerGoSample.exe` 是 Windows x64 单文件程序；界面由该 EXE 在 `127.0.0.1` 的随机端口提供，使用系统默认浏览器显示。设备需已安装 WinUSB 驱动。

## 采集范围

- 根据 `VID_1209/PID_7301` 枚举设备，连接 WinUSB，查询 Bulk IN/OUT 端点。
- 仅发送已研究的 `0x04` 状态查询，读取校准值和 3212 字节采样帧，每帧解码 800 组电压、电流，按逐点乘积求功率均值。
- 采样在后台 goroutine 执行；浏览器每 100 ms 获取一次增量快照，曲线按像素列聚合并保留峰谷，以免窗口拖动被大量采样点阻塞。
- 显示包数、缺失序号、重复序号和倒退序号。时间轴按 10 kHz 估算，不代表设备提供了独立时间戳。

此版只用于比较 Go 的采样与界面流畅度；**没有 PPS 调节、输出开关或其他设备设置功能**，不会发送 ResourceMonitor 的 `0xF0` 指令。Go 版尚未在实机上完成连接和读数验收，不能把 C++ 的实测结论直接算作 Go 版实测。

## 构建与验证

本机已在 `D:\DevTools\go\bin` 部署 Go 1.27.4。脚本先尝试 `PATH` 中的 Go，再尝试这个本机位置。若在 PowerShell 中手动构建，请先切到 `samples/go`，每次执行一条命令：

```powershell
& 'D:\DevTools\go\bin\go.exe' test ./...
```

```powershell
& 'D:\DevTools\go\bin\go.exe' build -o build/IoTPowerGoSample.exe .
```

Go 程序启动时会打印本地界面地址。需要只验证服务、不自动打开浏览器时，可运行 `build/IoTPowerGoSample.exe --no-browser`。
