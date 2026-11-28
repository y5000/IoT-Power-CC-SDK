IoT Power CC C++ x64 便携版
研究整理与自主样例开发：ChatGPT

双击 IoTPowerCppSample.exe 运行。需要 Windows x64 和已安装 WinUSB 驱动的 IoT Power CC (VID 1209, PID 7301)。本程序不需要 iot_parser.dll，也不包含原厂客户端。

连接设备后可查看电压、电流、功率和曲线。PPS 设置前，请先在 CC 上开启 PD/PPS，确认输出端设备可以承受目标电压。程序按设备报告范围检查输入；空载测试尚未验证电流限值。

已通过无设备单位检查和窗口启动检查。快速重复连接时，设备采样自检有时未在 6 秒内取得 20 包；请以实际连接状态为准。
