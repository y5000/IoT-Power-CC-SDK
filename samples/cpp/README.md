# C++ x64 直接 WinUSB 桌面程序

双击项目根目录的 `start-cpp-sample.bat`，脚本会使用本机已部署的 Clang + CMake + Ninja 构建并启动 Win32 桌面程序。生成文件在 `samples/cpp/build`，已被 Git 忽略。也可在当前 PowerShell 会话先执行环境脚本，再用 CMake 单独构建。

无需开发工具时，可解压项目 `dist/IoTPowerCC-Cpp-Win64.zip`，直接运行其中的 `IoTPowerCppSample.exe`。该包仅包含本项目构建的 EXE、使用说明和 SHA256 校验文件，不包含 `iot_parser.dll` 或原厂客户端。需要 Windows x64 和已安装 WinUSB 驱动的 IoT Power CC。

## 当前能力

- 使用 Windows SetupAPI 枚举 `VID_1209/PID_7301` 设备，用 WinUSB 连接并查询 Bulk IN/OUT 端点；发送 `0x04` 状态查询以获取设备校准系数，然后直接读取 3212 字节采样帧，逐点解码电压、电流并计算功率。**主程序不加载 `iot_parser.dll`。**
- 后台读取每包 800 点，按 100 点一桶保留均值和峰谷。10、30、60 秒窗口；电压和电流同图、独立刻度，功率仅显示数值。三项读数按既定 980 / 1200 阈值自动切换单位前缀。
- 界面每 100 ms 从后台采样线程取快照，用 GDI 双缓冲绘图，并按屏幕列聚合曲线。连接后自动查询并显示 PD 开关状态和 PPS 支持/范围；界面提供“开启 PD”“关闭 PD”，发送前要求确认输出端空载，发送后重新查询设备状态。PPS 设定仅在设备回报 PD 已开启且 PPS 范围有效时启用，输入目标 mV/mA 后点击“应用 PPS 设定”。操作时还需确认 CC 当前位于 PPS 页面。程序不发送 ResourceMonitor 的 `0xF0` 指令。PPS 设置后显示设备回复与约 1.2 秒后的实测电压；空载下电流限值没有得到验证。
- USB 打开后界面先显示“已连接，等待设备数据”；若 3 秒仍无采样，会重发一次状态/PPS 查询；持续 9 秒没有采样时显示超时错误并允许重新连接。枚举成功和 WinUSB 打开成功都不等于设备已开始回传采样。

原有采样能力已通过 x64 编译、窗口启动/退出和真实设备检查；独立直接采样曾连续收到 125 帧、包 ID 跳号为 0。C++ `Device` PPS 路径已在空载实机上完成 9 V → 7 V → 9 V 验证，详情见 [直接 PPS 研究](../../references/CC-Direct-PPS.md)。新增 PD 按钮的底层 WinUSB 命令已在空载下验证关闭、开启，设备回读 `is_on` 由 1→0→1，电压中位数约 5.18→0.06→5.18 V；GUI 按钮交互仍待人工验收。快速重复连接时，设备自检有时无法在 6 秒内取得 20 个采样包，尚未定位原因。不同固件、断线恢复和长期稳定性尚未覆盖。用户此前反馈 C++ 版与 .NET 版的流畅度差不多；这是使用观察，尚无帧率或延迟测量。

## 独立 PD 开关探针

**要打开图形窗口，请运行 `IoTPowerCppSample.exe`；`IoTPowerPdProbe.exe` 不会显示窗口。**探针是单独的 C++ 命令行测试程序，不加载原厂 DLL。无参数运行只连接设备，查询 PD/PPS 状态和采样电压，然后退出。只有在输出端确认空载后，显式传入 `--cycle` 才会依次关闭、开启 PD，并恢复测试前的有效电压/电流设定；初始状态异常时会拒绝切换。`--cycle-5v` 用于设定值字段异常、但实测初始电压为 4.5–5.6 V 的情况；只验证重新开启后电压回到初始 5 V 附近，不用异常字段重设 PPS 电压/电流。异常退出时会尝试恢复开启状态。探针仅针对已实测设备编号 `CC-1A5D66A20`。

若探针提示 `USB opened, but no status or samples were returned`，表示 USB 枚举及连接成功，但设备在等待时间内没有返回状态或采样；程序会在发送 PD 切换命令前退出。2026-11-30 曾在本机复现这一状态，直接 WinUSB 只读探针和原厂 DLL 的只读采样/PPS 查询同样没有收到数据；当时未确定设备不回传的原因。

本机空载实测：关闭后 `is_on=0`、电压中位数约 `0.13 V`；开启并等待稳定后 `is_on=1`、约 `5.12 V`；恢复原先 7 V/200 mA 后重新连接只读复查约 `7.30 V`，状态仍开启。帧与边界见[直接 WinUSB PD 开关实测](../../references/CC-Direct-PPS.md)。带载切换尚未验证。

## 已部署的本机工具

在项目根目录的 Windows PowerShell 会话中执行一行：

```powershell
& '.\samples\cpp\env.ps1'
```

脚本只修改当前 PowerShell 进程的 `PATH`，并设置 `IOTCC_CPP_COMPILER`；不修改系统或用户的永久环境变量。工具安装在 `D:\DevTools`，不进入本项目 Git：

| 工具 | 版本 | 路径 |
| --- | --- | --- |
| LLVM-MinGW / Clang x64（UCRT） | 20261117 / Clang 23.1.6 | `D:\DevTools\llvm-mingw-20261117-ucrt-x86_64` |
| CMake | 4.5.1 | `D:\DevTools\cmake-4.5.1-windows-x86_64` |
| Ninja | 1.13.2 | `D:\DevTools\ninja-1.13.2` |

安装包来自各项目官方 GitHub Release，解压前用发布资产的 SHA256 校验。Clang 可编译包含 `windows.h`、`winusb.h` 的 x64 程序；环境部署时的独立最小程序通过了 Clang 直接编译、CMake + Ninja 构建和本机运行检查。默认动态链接的 C++ 程序运行时需要工具链 `bin` 在 `PATH` 中；本程序使用 `-static` 链接。`--self-test` 检查单位换算，不连接设备；`--ui-self-test` 检查无设备连接时的窗口启动与退出；`--device-self-test` 在真实 CC 上连接、读取和检查数据，**会发送 `0x04` 状态查询**。

曾尝试安装微软 Visual Studio 2022 C++ Build Tools，但系统策略禁止其依赖的 MSI 包（安装器返回 `1625`，整体返回 `1603`），因此当前测试环境是 LLVM-MinGW，不是 MSVC。
