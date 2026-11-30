# ResourceMonitor 的 IoT Power CC WinUSB 通信研究

记录日期：2026-11-28。本文是对第三方源码的静态阅读，不是本机直接 USB 协议实测。没有编译或运行 ResourceMonitor，没有向 CC 发送数据，也没有修改驱动、固件、输出状态或现有 `iot_parser.dll`。

后续独立开展的本机直接 WinUSB 实验见 [CC 采样协议与 C++ 实现](CC-Direct-WinUSB.md)；该结果不来自 ResourceMonitor 的采样代码。

2026-11-30 补充：对原厂 3.0.0.0 DLL 导出 `iot_uart_send_monitor_data` 的静态反汇编确认，它构造的 `0xF0` 64 字节主机发送包与本页第三方代码一致。随后直接 WinUSB 探针发送同格式包，用户在 CC 屏幕看到资源数值，但没有看到放在保留区的 ASCII `TEST`。过程与边界见 [CC 显示电脑资源信息的交叉研究](CC-Host-Monitor-Display.md)。这不证明支持任意文字或逐像素绘图，也未验证专门回执。

## 来源与许可

- 项目：[PandaAdap/iot-power-cc-ResourceMonitor](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor)，本次阅读固定在提交 [`f200391553a9d524666c9fb40f9f31603a956ad1`](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/tree/f200391553a9d524666c9fb40f9f31603a956ad1)。其 README 描述的用途是把 IoT Power CC 用作电脑资源仪表。
- 相关源码：[对话框实现 `.cpp`](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp)、[声明 `.h`](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.h)、[许可证 `LICENSE.txt`](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/LICENSE.txt)。仓库标示及许可证文件均为 **AGPL-3.0**。本文只记录必要的协议事实和分析，不复制其实现代码；以后若复用源码，需另行审查许可义务。
- 阅读范围限于上述 USB 通信代码及与其直接相关的线程/GPU 使用逻辑；未分析附带的 Process Hacker 等大量第三方源码。

## 硬件识别与 WinUSB 路径

本机既有设备实例标识为 `USB\VID_1209&PID_7301\CC-1A5D66A20`，设备编号 `CC-1A5D66A20`；Windows 驱动为 WinUSB。这些是本项目既有实机记录和本次用户确认的信息，不是 ResourceMonitor 在本机运行所得。[本项目实验记录](../docs/实验记录.md)保留了 DLL 采样证据。

第三方源码中的连接顺序如下：

1. `SetupDiGetClassDevs` 使用 `GUID_DEVINTERFACE_USB_DEVICE` 和 `DIGCF_PRESENT | DIGCF_DEVICEINTERFACE` 获取当前 USB 设备信息集；`SetupDiEnumDeviceInfo` 遍历设备，`SetupDiGetDeviceRegistryProperty` 读取描述，再由 `SetupDiEnumDeviceInterfaces`、`SetupDiGetDeviceInterfaceDetail` 取设备接口路径。代码把路径转为小写后寻找 `vid_1209` 和 `pid_7301`；这是**路径字符串筛选**，不是单独解析 USB 描述符中的 VID/PID。结束时调用 `SetupDiDestroyDeviceInfoList`。[源码位置](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L271-L332)
2. 用户选中设备后，`CreateFile` 以读写权限打开接口路径（含 `FILE_FLAG_OVERLAPPED`），再以文件句柄调用 `WinUsb_Initialize` 获取 WinUSB 接口句柄。[源码位置](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L354-L363)、[连接位置](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L453-L485)
3. `WinUsb_QueryInterfaceSettings` 查询接口 0 的备用设置 0 及端点数；逐个调用 `WinUsb_QueryPipe`，仅当端点类型为 `UsbdPipeTypeBulk` 时按方向记录 `PipeInId` 和 `PipeOutId`。头文件确有这两个字段。源码**没有写死端点地址**，也没有实际调用 `WinUsb_ReadPipe`；取得 Bulk IN ID 不等于已证实采样读取。[源码位置](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L365-L425)、[头文件位置](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.h#L39-L44)
4. 发送时调用 `WinUsb_WritePipe`，目标是已查得的 Bulk OUT ID，缓冲区长度固定为 64 字节；函数以实际发送字节数是否为 64 判定成功。停止连接时调用 `WinUsb_Free` 与 `CloseHandle`。[发送位置](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L515-L545)、[释放位置](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L428-L451)

## 源码构造的 64 字节 Bulk OUT 包

头文件将 `pDataSend[64]` 初始化为全零。对话框初始化时写入固定头尾，发送前更新电脑负载和本地时间。下表只描述**该第三方程序的发送缓冲区**，不代表官方完整协议，也不证明 CC 已接收或解释这些字节。[初始化代码](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L147-L155)、[字段赋值与发送](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L519-L537)、[数组声明](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.h#L65-L70)

| 字节偏移 | 源码写入值 | 备注 |
| --- | --- | --- |
| 0–3 | `55 AA 40 F0` | 固定包头；`F0` 的设备端含义未验证 |
| 4 | CPU 使用率 | `getCpuUsage() * 100`，赋给单字节 |
| 5 | 内存使用率 | `getMemoryRate()`，赋给单字节 |
| 6 | GPU 使用率 | `UpdateGpuUtilization()`，赋给单字节 |
| 7–8 | 年份 | 本地年份低字节在前、高字节在后 |
| 9–12 | 月、日、时、分 | 来自主机 `GetLocalTime` |
| 13–61 | `00` | 数组初始为零；所读代码中无后续改写 |
| 62–63 | `0A 0D` | 固定尾字节 |

因此可以说“该源码尝试向 Bulk OUT 写入上述 64 字节”；不能说“本机已发送成功”“设备已接受 `0xF0` 指令”或“这是采样数据包格式”。

## 与现有 DLL SDK 的证据对照

| 能力 | 本项目 `IOTPower3.0.0.0/iot_parser.dll` | ResourceMonitor 源码 |
| --- | --- | --- |
| 设备连接 | 本机已枚举、打开并初始化；已确认设备类别 `4` | 源码实现设备路径筛选、`CreateFile` 与 `WinUsb_Initialize`；本机未运行该程序 |
| 电压、电流采样 | 已从约 5.1 V 的输入状态读到每包各 800 点；10 秒 126 包、估算 10,072.1 点/秒；60 秒 751 包、估算 10,013.2 点/秒，收到的包 ID 缺号、重复、倒序及断连均为 0 | 无完整 10 kHz 采样接收、解析或数值换算实现；只保存 Bulk IN 端点 ID |
| 主机到设备的数据 | 原厂 DLL 已静态确认构造同格式的 `F0` 包；一次独立直接 WinUSB 探针发送后，用户看到 CC 显示资源数值；五种正式客户端尚未加入此功能 | 源码构造电脑 CPU/内存/GPU 与日期时间的 64 字节 OUT 包并调用 `WinUsb_WritePipe` |
| 实测边界 | DLL 路径、SHA256、版本差异和 LuatPower 限制见 [README](../README.md) 与 [接口文档](../docs/接口与兼容性.md)；用户确认屏幕显示 `CPU 10 / RAM 20 / GPU 30`，`TEST` 未显示；断开 USB 后资源页面仍保留，短按机身翻页键已恢复测量页。详见[本项目显示探针](CC-Host-Monitor-Display.md) | 第三方源码本身未在本机运行；屏幕观察来自本项目独立探针 |

10 秒试验没有逐包核对全部包 ID，不能称其已证明“全程无缺包”；60 秒的零缺号仅针对收到的包 ID 序列，详见[实验记录](../docs/实验记录.md)。

## 待验证事项与直接 Bulk IN 研究方向

- 先只读核对本机 USB 接口描述符：WinUSB 接口、实际 Bulk IN/OUT 地址、最大包长和可能的备用设置。第三方代码只提供查询方法，没有在文档中留下本机端点值。
- 如以后获准开展直接读取实验，应先在**无写入**条件下研究 Bulk IN 原始数据的帧边界、长度、包序号、采样编码、单位和校验，并对照同一输入状态下 DLL 的 800 点输出；记录原始字节、时间与错误。是否必须先执行未知初始化命令仍是开放问题，不能把第三方 `F0` 包当成采样初始化指令。
- 在复现前检查错误路径：`QueryDeviceEndpoints` 返回的是最后一次查询状态，未显式确认 IN 和 OUT 都找到；`WinUsb_Initialize` 或端点查询失败后函数直接返回，已打开句柄可能未释放。[端点查询](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L381-L425)、[连接错误路径](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L463-L485)
- 线程退出存在竞态风险：连接时先启动发送线程、后置 `isConnected = true`；断开时先清标志再释放 WinUSB/文件句柄，却没有等待发送线程退出。线程循环在 `Sleep` 后没有重新检查标志就调用发送函数，可能触碰已释放句柄。`WinUsb_WritePipe` 的返回布尔值也没有单独检查，发送失败仅以字节数判断。[启动/断开](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L428-L512)、[线程循环](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L727-L740)
- GPU 空列表需单独处理和测试：现有 `UpdateGpuUtilization` 的自动模式计算位于遍历 GPU 的循环内，所以列表为空时该循环不执行、函数返回初始值 `0`；本次阅读**不能**据此声称会在空列表上解引用 `max_element` 或除以零。仍需确认空列表时 UI 与发送值是否符合预期，及未来调整代码时的边界。[GPU 分支](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L669-L725)

本页没有开展任何会改变设备状态的步骤；直接 USB 读写及协议解码都属于后续独立研究。
