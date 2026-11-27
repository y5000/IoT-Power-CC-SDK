# C++ x64 桌面样例

双击项目根目录的 `start-cpp-sample.bat`，脚本会使用本机已部署的 Clang + CMake + Ninja 构建并启动 Win32 桌面样例。生成文件在 `samples/cpp/build`，已被 Git 忽略。也可在当前 PowerShell 会话先执行环境脚本，再用 CMake 单独构建。

## 对比范围

- 沿用已验证的 `IOTPower3.0.0.0/iot_parser.dll` 导出函数和 SHA256；启动时校验 DLL，不修改或提交第三方 DLL。
- USB 设备枚举、连接、断开；后台读取每包 800 点，按 100 点一桶保留均值和峰谷。10、30、60 秒窗口；电压和电流同图、独立刻度，功率仅显示数值。
- 电流 DLL 原值在当前设备上按 mA 解释，内部换成 A 后逐点计算功率 W。三项读数分别按 980 / 1200 阈值自动切换前缀。
- 界面每 100 ms 从后台采样线程取快照，用 GDI 双缓冲绘图，并按屏幕列聚合曲线。用于与 Python、.NET 对照拖动流畅度；没有输出设置和 `0xF0` 指令发送功能。

已通过 x64 编译、DLL 校验/加载检查和不连接设备的界面启动/退出检查。用户随后反馈 C++ 版与 .NET 版的流畅度差不多；这是主观使用观察，尚无帧率或延迟测量。**尚未保存 C++ 样例的设备连接、连续采样与包 ID 统计记录**。当前 C++ 版本是独立实现，不能仅凭 .NET / Python 已有结果推断它的采样稳定性。

## 已部署的本机工具

本机 Windows PowerShell 会话中执行一行：

```powershell
& 'E:\Downloads\Programs\IoTPowerSDK\samples\cpp\env.ps1'
```

脚本只修改当前 PowerShell 进程的 `PATH`，并设置 `IOTCC_CPP_COMPILER`；不修改系统或用户的永久环境变量。工具安装在 `D:\DevTools`，不进入本项目 Git：

| 工具 | 版本 | 路径 |
| --- | --- | --- |
| LLVM-MinGW / Clang x64（UCRT） | 20261117 / Clang 23.1.6 | `D:\DevTools\llvm-mingw-20261117-ucrt-x86_64` |
| CMake | 4.5.1 | `D:\DevTools\cmake-4.5.1-windows-x86_64` |
| Ninja | 1.13.2 | `D:\DevTools\ninja-1.13.2` |

安装包来自各项目官方 GitHub Release，解压前用发布资产的 SHA256 校验。Clang 可编译包含 `windows.h`、`winusb.h` 的 x64 程序；环境部署时的独立最小程序通过了 Clang 直接编译、CMake + Ninja 构建和本机运行检查。默认动态链接的 C++ 程序运行时需要工具链 `bin` 在 `PATH` 中；本样例使用 `-static` 链接。样例的 `--self-test` 仅校验并加载 DLL、检查单位换算，不连接设备；`--ui-self-test` 只检查无设备连接时的窗口启动与退出。

曾尝试安装微软 Visual Studio 2022 C++ Build Tools，但系统策略禁止其依赖的 MSI 包（安装器返回 `1625`，整体返回 `1603`），因此当前测试环境是 LLVM-MinGW，不是 MSVC。
