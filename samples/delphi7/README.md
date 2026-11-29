# Delphi 7 Win32 直接 WinUSB 样例

双击项目根目录的 `start-delphi7-sample.bat`，用本机 Delphi 7 编译并打开原生 VCL 窗口。构建产物在 `samples/delphi7/build`，不进入 Git。也可直接运行已编译的 `build/IoTPowerDelphi7.exe`。

此程序是 **32 位 Win32 EXE**，在 64 位 Windows 上通过 WOW64 运行，调用系统的 32 位 `winusb.dll` / `setupapi.dll`，**不加载原厂 `iot_parser.dll`**。目标电脑仍需为 CC 安装 WinUSB 驱动。它只发送 `0x04` 状态查询，读取校准值和 800 点采样帧；没有 PPS 设置、输出开关或 `0xF0` 指令。

窗口显示每包平均电压、电流和逐点计算的功率。电压、电流共用一张曲线图且分别有刻度轴；功率只显示读数。采样位于后台线程，窗口每 100 ms 绘制一次，10 / 30 / 60 秒窗口可切换。小量程的显示单位按 0.98 / 1.2 阈值切换。曲线时间轴按 10 kHz 估算。

## 本机验证

- Delphi 7 `dcc32.exe` 成功构建 32 位探针和 VCL 窗口；窗口能启动并保持运行。后台触发 GUI“连接”后，界面显示 `Sampling CC-1A5D66A20`，约 3 秒内计数到 38 帧，缺号、重复和倒序均为 0。复用绘图缓冲区后，自动调整窗口宽度数次，包数从 12 增至 31，程序仍在运行；这不等于已测得拖动帧率。
- 对 `CC-1A5D66A20` 实机探针成功打开 WinUSB、连续收到 20 帧。第一次核对的包 ID 为 `4704–4706`，修正端点结构布局后复核的前三包为 `6197–6199`；当前输入条件下电压约 `0.013–0.016 V`、电流接近 0 A。此读数不用于证明绝对精度。
- `IoTPowerDelphi7.exe` 为 418,304 字节。检查 PE 导入表包含 Windows 系统 DLL `winusb.dll`、`setupapi.dll`，没有原厂 DLL。

**尚未验收：**GUI 曲线的人工视觉效果与拖动流畅度、长时间运行、拔插恢复、不同固件和已知负载下的计量准确度。短时间采样成功不等于这些项目已验证。

需要从 PowerShell 单独重建时，先切到 `samples/delphi7`，然后执行下面一条命令：

```powershell
& 'D:\Program Files\Borland\Delphi7\Bin\dcc32.exe' -B -Q -Ebuild -Nbuild IoTPowerDelphi7.dpr
```

同目录的 `Probe.dpr` 是控制台实机探针，连接时也只发送状态查询；不要在其他客户端占用设备时运行。
