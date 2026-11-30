# CC 显示电脑资源信息：`0xF0` 主机发送协议

研究日期：2026-11-30。本页对照原厂 3.0.0.0 随包 Lua、原厂 `iot_parser.dll` 的静态反汇编，以及第三方 ResourceMonitor 源码。**本次没有向设备发送 `0xF0`，没有观察 CC 屏幕，也没有把 USB 写入成功等同于屏幕显示成功。**

## 三份证据如何对应

1. 原厂 `IOTPower3.0.0.0/IOTPower3.0.0.0.exe_config/scripts/cc_others.lua` 的第二段**注释示例**（本地文件 SHA256 `AA21FF7DF8E7F8ABD4BC2FF997968AD92F37D502F666C6B65D88C758B63F3FA9`）调用 `CS.IOT_Power.Models.Uart.iot_uart_send_monitor_data(cpu,ram,gpu,year,month,day,hour,minute)`；注释称 CC 固件 1.0.8 以上可“显示当前计算机占用”。示例原样运行时不会调用这个函数。
2. 对从 `IOTPower3.0.0.0/iot_parser.dll` 派生的**解包分析副本**作静态反汇编，导出函数 `iot_uart_send_monitor_data` 在 `0x18001f36d` 写入 `55 AA 40 F0`，接着依序写入 3 个资源百分比、年份低/高字节、月、日、时、分；`0x18001f510` 起填零至偏移 61，`0x18001f584` 起写 `0A 0D`，`0x18001f5bb` 调用共用 `iot_uart_send` 发送 64 字节。原始 DLL 的来源与 SHA256 见 [README](../README.md)。这是**原厂主机侧数据包格式的静态证据**，但不能说明设备如何处理。
3. 第三方 [ResourceMonitor 对话框源码](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L147-L155) 初始化相同的头尾，在[发送函数](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L515-L545)填写相同的字段并调用 `WinUsb_WritePipe`。截至本次查询，仓库 `master` 指向提交 `f200391553a9d524666c9fb40f9f31603a956ad1`；项目 README 将用途描述为把 CC 当电脑资源仪表。第三方代码受 AGPL-3.0 约束；本页只记录协议事实，不复制实现。

因此，原厂 DLL 与第三方源码**独立给出了相同的主机到设备 64 字节格式**。这比仅凭第三方源码推断更可靠，但仍不是屏幕回显的实机验收。

## 64 字节包

| 偏移 | 内容 | 已确认的主机侧含义 |
| --- | --- | --- |
| 0–3 | `55 AA 40 F0` | 帧头与电脑资源命令 |
| 4–6 | 3 个单字节 | CPU、内存、GPU 百分比，按顺序 |
| 7–8 | 2 字节，小端 | 年份 |
| 9–12 | 4 个单字节 | 月、日、时、分 |
| 13–61 | `00` | 两套发送实现均清零 |
| 62–63 | `0A 0D` | 帧尾 |

例如仅按 Lua 注释中的示例参数 `10,20,30,2023,11,4,5,14` 组包，前 13 字节应为 `55 AA 40 F0 0A 14 1E E7 07 0B 04 05 0E`。这是**静态计算样例**，不是本机发送记录。三个百分比在源代码中最后都会存为一个字节；合理的客户端应在发送前明确限制为 0–100，避免异常监控值溢出。源码没有秒、时区、校验和或设备回执字段的证据。

## 连接、发送节奏及“回显”的实际边界

ResourceMonitor 从 USB 设备接口路径筛选 `vid_1209`/`pid_7301`，通过 `CreateFile`、`WinUsb_Initialize` 打开设备，调用 `WinUsb_QueryInterfaceSettings`、`WinUsb_QueryPipe` 找 Bulk OUT，再[向该端点写 64 字节](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L354-L425)。它取得 Bulk IN 地址，但没有实现资源信息的 USB 回读或设备显示确认；程序所谓“显示”是**向 CC 发送主机数据供设备屏幕使用**，不是 CC 将数据显示内容回传给电脑。

源码提供 400、900、1400、1900 ms 四档线程休眠间隔，并在每次发送前调用 `GetLocalTime`；CPU 占用计算还会额外 `Sleep(100)`，所以实际两次发送间隔大于选定休眠值。[间隔声明](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.h#L65-L70)、[循环](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L727-L740)、[CPU 计算](https://github.com/PandaAdap/iot-power-cc-ResourceMonitor/blob/f200391553a9d524666c9fb40f9f31603a956ad1/iot-power-cc-ResourceMonitor/iot-power-cc-ResourceMonitorDlg.cpp#L592-L614)。发送成功最多表示 64 字节交给 WinUSB；没有证据证明 CC 当时处于相应显示页面、成功解析、显示了哪几个字段或返回了专门确认。

第三方实现还存在停止线程与释放 USB 句柄的竞态：休眠结束后没有再次检查连接状态就写入，断开时也没有等待发送线程退出。完整问题已记录在 [ResourceMonitor 研究](ResourceMonitor-USB-Protocol.md)。不应照搬其线程生命周期。

## 对本项目的意义与下一步

当前五种样例已脱离原厂 DLL 完成采样与 PD/PPS 的各自验证范围，但都没有 `0xF0` 电脑资源显示功能。[C++ 主样例](../samples/cpp/winusb_device.cpp)已具备同一 WinUSB 连接的 64 字节 Bulk OUT 发送路径；从**协议构造角度**看，增加 `0xF0` 包不需要原厂 DLL。实现时应由已有采样线程统一串行写入，先做可关闭的定时发送，再确认资源采集、百分比限幅、连接退出和写入失败处理。不能让第二个程序同时争用同一设备接口，也不应把 `0xF0` 当采样初始化或 PD/PPS 控制命令。

后续实机验收需要分别记录：发包前后的 CC 屏幕页面及所显示的 CPU/内存/GPU/时间值；是否需要手动切换页面；WinUSB 写入结果；同时采样的包序号与丢包情况；停止发送后显示是否保持或超时。只有屏幕观察与主机发送值逐项吻合，才能将“设备回显”标记为本机验证。现阶段没有进行这一步。
