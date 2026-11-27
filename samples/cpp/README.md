# C++ x64 环境（样例待开发）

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

安装包来自各项目官方 GitHub Release，解压前用发布资产的 SHA256 校验。Clang 可编译包含 `windows.h`、`winusb.h` 的 x64 程序；已通过 Clang 直接编译、CMake + Ninja 构建和本机运行测试。默认动态链接的 C++ 程序运行时需要工具链 `bin` 在 `PATH` 中；测试程序采用 `-static` 链接后可独立运行。上述测试程序未连接 IoT Power CC，也未加载 `iot_parser.dll`。

曾尝试安装微软 Visual Studio 2022 C++ Build Tools，但系统策略禁止其依赖的 MSI 包（安装器返回 `1625`，整体返回 `1603`），因此当前测试环境是 LLVM-MinGW，不是 MSVC。下一阶段的 C++ 界面样例需单独实现并与 Python、.NET 在相同条件下比较。
