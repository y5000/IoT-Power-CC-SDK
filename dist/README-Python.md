# IoT Power CC Python 直连 WinUSB 样例

研究整理与自主样例开发：ChatGPT。本包包含 `app.py`、`device.py` 和启动脚本，不含 Python 解释器，也不含原厂 DLL。

在 Windows x64 安装 Python 3.10+，确认 CC 使用 WinUSB 驱动，然后双击 `start-iot-power-cc.bat`。只使用 Python 标准库；不加载 `iot_parser.dll`。

界面提供设备枚举、连接/断开、双刻度电压电流曲线、功率读数、六档读数平均、四种纵轴范围、10–60 秒窗口和每秒 1–20 帧刷新。PD 开关需确认输出端空载；PPS 查询与设定需确认 CC 页面，并受设备报告范围限制。功率只显示数值。

本机实测 Python 直连可读取 800 点采样；在输出空载条件下，将 PPS 从 7 V/200 mA 设置到 6 V/200 mA 后实测约 6.20 V，恢复到 7 V/200 mA 后实测约 7.26 V。设备 PPS 设定值查询可能滞后一轮，不能只凭紧接着的一次查询判断当前输出；限流精度未验证。使用前请核对输出设备可承受的电压。
