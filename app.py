"""Direct WinUSB graphical monitor for IoT Power CC."""

from __future__ import annotations

import queue
import math
import threading
import time
import tkinter as tk
from collections import deque
from tkinter import messagebox, ttk

from device import Bucket, DeviceError, IoTPowerDevice, SAMPLES_PER_PACKET


BG = "#101827"
PANEL = "#172238"
TEXT = "#eef4ff"
MUTED = "#91a1bb"
GRID = "#2b3a54"
COLORS = {"voltage": "#5bc0ff", "current": "#7be0a3", "power": "#ffbf73"}


class MonitorApp:
    def __init__(self, root: tk.Tk):
        self.root = root
        self.root.title("IoT Power CC · Python WinUSB")
        self.root.geometry("1120x830")
        self.root.minsize(850, 700)
        self.root.configure(bg=BG)

        self.device = IoTPowerDevice()
        self.events: queue.SimpleQueue[tuple] = queue.SimpleQueue()
        self.commands: queue.SimpleQueue[tuple] = queue.SimpleQueue()
        self.stop_event = threading.Event()
        self.worker: threading.Thread | None = None
        self.closing = False
        self.active = False
        self.last_error = False
        self.packet_count = 0
        self.missing_ids = 0
        self.duplicate_ids = 0
        self.reverse_ids = 0
        self.buckets: deque[Bucket] = deque(maxlen=6_500)
        self.readings: deque[tuple[float, float, float, float]] = deque(maxlen=1000)
        self.pps_info: dict | None = None
        self.unit_choice = {"voltage": "V", "current": "mA", "power": "mW"}

        self.device_var = tk.StringVar()
        self.window_var = tk.IntVar(value=10)
        self.refresh_var = tk.IntVar(value=10)
        self.average_var = tk.StringVar(value="瞬时值")
        self.axis_var = tk.StringVar(value="自适应")
        self.pd_var = tk.StringVar(value="PD 状态未知")
        self.pps_var = tk.StringVar(value="尚未查询 PPS 范围")
        self.set_voltage = tk.StringVar(value="5000")
        self.set_current = tk.StringVar(value="200")
        self.manual_current_min = tk.StringVar(value="0")
        self.manual_current_max = tk.StringVar(value="2")
        self.manual_voltage_min = tk.StringVar(value="0")
        self.manual_voltage_max = tk.StringVar(value="6")
        self.status_var = tk.StringVar(value="正在查找 USB 设备…")
        self.info_var = tk.StringVar(value="等待连接")
        self.voltage_var = tk.StringVar(value="—")
        self.current_var = tk.StringVar(value="—")
        self.power_var = tk.StringVar(value="—")

        self._build_ui()
        self.refresh_devices()
        self.root.after(80, self._drain_events)
        self.root.after(100, self._redraw)
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)

    def _build_ui(self) -> None:
        header = tk.Frame(self.root, bg=BG, padx=20, pady=16)
        header.pack(fill="x")
        tk.Label(header, text="IoT Power CC", bg=BG, fg=TEXT,
                 font=("Microsoft YaHei UI", 20, "bold")).pack(side="left")
        tk.Label(header, text="直接 WinUSB · 无原厂 DLL", bg=BG, fg=MUTED,
                 font=("Microsoft YaHei UI", 10)).pack(side="left", padx=16, pady=(8, 0))

        controls = tk.Frame(self.root, bg=PANEL, padx=18, pady=12)
        controls.pack(fill="x", padx=20)
        tk.Label(controls, text="USB 设备", bg=PANEL, fg=MUTED,
                 font=("Microsoft YaHei UI", 10)).pack(side="left", padx=(0, 10))
        self.device_box = ttk.Combobox(controls, textvariable=self.device_var, width=34)
        self.device_box.pack(side="left", padx=(0, 8))
        self.refresh_button = ttk.Button(controls, text="刷新", command=self.refresh_devices)
        self.refresh_button.pack(side="left", padx=(0, 8))
        self.connect_button = ttk.Button(controls, text="连接", command=self._connect)
        self.connect_button.pack(side="left", padx=(0, 8))
        self.stop_button = ttk.Button(controls, text="断开", command=self._disconnect, state="disabled")
        self.stop_button.pack(side="left")
        tk.Label(controls, text="当前显示", bg=PANEL, fg=MUTED).pack(side="right", padx=(8, 0))
        ttk.Combobox(controls, textvariable=self.average_var, width=10, state="readonly",
                     values=("瞬时值", "秒平均", "分平均", "5秒平均", "10秒平均", "30秒平均")).pack(side="right")

        settings = tk.Frame(self.root, bg=PANEL, padx=18, pady=7)
        settings.pack(fill="x", padx=20, pady=(5, 0))
        tk.Label(settings, text="纵轴", bg=PANEL, fg=MUTED).pack(side="left")
        ttk.Combobox(settings, textvariable=self.axis_var, width=12, state="readonly",
                     values=("自适应", "按最大值", "对数", "手动范围")).pack(side="left", padx=(5, 9))
        for label, variable in (("I最小A", self.manual_current_min), ("I最大A", self.manual_current_max),
                                ("V最小V", self.manual_voltage_min), ("V最大V", self.manual_voltage_max)):
            tk.Label(settings, text=label, bg=PANEL, fg=MUTED).pack(side="left")
            ttk.Entry(settings, textvariable=variable, width=5).pack(side="left", padx=(2, 7))

        pd = tk.Frame(self.root, bg=PANEL, padx=18, pady=7)
        pd.pack(fill="x", padx=20, pady=(5, 0))
        tk.Label(pd, textvariable=self.pd_var, bg=PANEL, fg=TEXT).pack(side="left", padx=(0, 12))
        ttk.Button(pd, text="开启 PD", command=lambda: self._pd_command(True)).pack(side="left", padx=3)
        ttk.Button(pd, text="关闭 PD", command=lambda: self._pd_command(False)).pack(side="left", padx=3)
        ttk.Button(pd, text="查询 PPS", command=self._query_pps).pack(side="left", padx=12)
        tk.Label(pd, text="mV", bg=PANEL, fg=MUTED).pack(side="left")
        ttk.Entry(pd, textvariable=self.set_voltage, width=7).pack(side="left", padx=3)
        tk.Label(pd, text="mA", bg=PANEL, fg=MUTED).pack(side="left")
        ttk.Entry(pd, textvariable=self.set_current, width=7).pack(side="left", padx=3)
        ttk.Button(pd, text="应用 PPS", command=self._apply_pps).pack(side="left", padx=10)
        tk.Label(pd, textvariable=self.pps_var, bg=PANEL, fg=MUTED).pack(side="left")

        status = tk.Frame(self.root, bg=BG, padx=22, pady=9)
        status.pack(fill="x")
        self.status_label = tk.Label(status, textvariable=self.status_var, bg=BG, fg=COLORS["current"],
                                     anchor="w", font=("Microsoft YaHei UI", 10))
        self.status_label.pack(side="left")
        tk.Label(status, textvariable=self.info_var, bg=BG, fg=MUTED,
                 anchor="e", font=("Microsoft YaHei UI", 10)).pack(side="right")

        cards = tk.Frame(self.root, bg=BG, padx=20)
        cards.pack(fill="x", pady=(0, 10))
        self._card(cards, "电压", self.voltage_var, "V", COLORS["voltage"]).pack(
            side="left", fill="x", expand=True, padx=(0, 8))
        self._card(cards, "电流", self.current_var, "mA", COLORS["current"]).pack(
            side="left", fill="x", expand=True, padx=4)
        self._card(cards, "功率估算", self.power_var, "mW", COLORS["power"]).pack(
            side="left", fill="x", expand=True, padx=(8, 0))

        plots = tk.Frame(self.root, bg=BG, padx=20)
        plots.pack(fill="both", expand=True)
        self.chart = tk.Canvas(plots, bg=PANEL, highlightthickness=0)
        self.chart.pack(fill="both", expand=True, pady=(0, 7))
        sliders = tk.Frame(self.root, bg=BG, padx=22)
        sliders.pack(fill="x")
        tk.Label(sliders, text="时间窗口 10–60 秒", bg=BG, fg=MUTED).grid(row=0, column=0, sticky="w")
        tk.Scale(sliders, from_=10, to=60, orient="horizontal", variable=self.window_var,
                 bg=BG, fg=TEXT, highlightthickness=0).grid(row=0, column=1, sticky="ew")
        tk.Label(sliders, text="刷新 1–20 帧/秒", bg=BG, fg=MUTED).grid(row=1, column=0, sticky="w")
        tk.Scale(sliders, from_=1, to=20, orient="horizontal", variable=self.refresh_var,
                 bg=BG, fg=TEXT, highlightthickness=0).grid(row=1, column=1, sticky="ew")
        sliders.columnconfigure(1, weight=1)

        footer = tk.Frame(self.root, bg=BG, padx=22, pady=8)
        footer.pack(fill="x")
        tk.Label(footer, text="每包 800 点；曲线按 10 kHz 推算时间，显示 10 ms 分桶均值及峰谷。",
                 bg=BG, fg=MUTED, font=("Microsoft YaHei UI", 9)).pack(anchor="w")
        tk.Label(footer, text="电压/电流同图双刻度；功率不入曲线。PD 切换前请确认输出空载。",
                 bg=BG, fg=MUTED, font=("Microsoft YaHei UI", 9)).pack(anchor="w")

    @staticmethod
    def _card(parent: tk.Widget, title: str, variable: tk.StringVar,
              unit: str, color: str) -> tk.Frame:
        frame = tk.Frame(parent, bg=PANEL, padx=18, pady=14)
        tk.Label(frame, text=title, bg=PANEL, fg=MUTED,
                 font=("Microsoft YaHei UI", 10)).pack(anchor="w")
        row = tk.Frame(frame, bg=PANEL)
        row.pack(anchor="w", pady=(4, 0))
        tk.Label(row, textvariable=variable, bg=PANEL, fg=color,
                 font=("Segoe UI", 27, "bold")).pack(side="left")
        return frame

    def _query_pps(self) -> None:
        if self.active:
            self.commands.put(("query",))

    def _pd_command(self, enabled: bool) -> None:
        if not self.active or self.packet_count == 0 or self.pps_info is None:
            self._set_status("需先连接并取得有效采样和 PD 状态", error=True)
            return
        action = "开启" if enabled else "关闭"
        if messagebox.askyesno("确认输出空载", f"{action} PD 前，请确认 CC 输出端没有连接手机或其他负载。继续？"):
            self.commands.put(("pd", enabled))

    def _apply_pps(self) -> None:
        p = self.pps_info
        if not self.active or self.packet_count == 0 or not p or not p["on"] or not p["supported"]:
            self._set_status("需先连接、取得采样并确认 PD/PPS 支持", error=True)
            return
        try:
            voltage, current = int(self.set_voltage.get()), int(self.set_current.get())
        except ValueError:
            self._set_status("PPS 设定需输入整数 mV/mA", error=True)
            return
        if not p["min_voltage"] <= voltage <= p["max_voltage"] or not p["min_current"] <= current <= p["max_current"]:
            self._set_status("PPS 设定超出设备回报范围", error=True)
            return
        if messagebox.askyesno("确认 PPS 设置", f"请确认 CC 处于 PPS 页面，输出设备可承受 {voltage} mV / {current} mA。继续？"):
            self.commands.put(("pps", voltage, current))

    def refresh_devices(self) -> None:
        if self.active:
            return
        try:
            devices = self.device.list_usb_devices()
        except Exception as exc:
            self._set_status(f"枚举失败：{exc}", error=True)
            return
        self.device_box["values"] = devices
        current = self.device_var.get().strip()
        if devices and current not in devices:
            self.device_var.set(devices[0])
        if devices:
            self._set_status(f"找到 {len(devices)} 个设备，等待连接")
        else:
            self._set_status("未找到设备；检查 USB 连接后刷新", error=True)

    def _connect(self) -> None:
        device_id = self.device_var.get().strip()
        if self.active or not device_id:
            if not device_id:
                self._set_status("请先选择 USB 设备", error=True)
            return
        self.active = True
        self.last_error = False
        self.stop_event.clear()
        self.packet_count = self.missing_ids = self.duplicate_ids = self.reverse_ids = 0
        self.buckets.clear()
        self.readings.clear()
        self.pps_info = None
        self.pd_var.set("PD 状态未知")
        self.pps_var.set("尚未查询 PPS 范围")
        self.voltage_var.set("—")
        self.current_var.set("—")
        self.power_var.set("—")
        self.info_var.set("等待首包")
        self.connect_button.configure(state="disabled")
        self.refresh_button.configure(state="disabled")
        self.device_box.configure(state="disabled")
        self.stop_button.configure(state="normal")
        self._set_status(f"正在连接 {device_id}…")
        self.worker = threading.Thread(target=self._capture, args=(device_id,), daemon=True)
        self.worker.start()

    def _disconnect(self) -> None:
        if self.active:
            self.stop_event.set()
            self.stop_button.configure(state="disabled")
            self._set_status("正在断开…")

    def _capture(self, device_id: str) -> None:
        previous_id: int | None = None
        sample_offset = 0
        try:
            self.device.open_usb(device_id)
            self.events.put(("connected", device_id))
            started = time.monotonic()
            last_query = started
            retries = 0
            pps_requested = False
            pending_set_reply = False
            while not self.stop_event.is_set():
                while not self.commands.empty():
                    command = self.commands.get_nowait()
                    if command[0] == "query":
                        self.device.send(8)
                    elif command[0] == "pd":
                        self.device.send(6, 3300, 2000, command[1])
                        pending_set_reply = True
                    elif command[0] == "pps":
                        self.device.send(6, command[1], command[2], True)
                        pending_set_reply = True
                    self.events.put(("command", command[0]))
                result = self.device.parse()
                now = time.monotonic()
                if result == 4 and not pps_requested:
                    self.device.send(8)
                    pps_requested = True
                if result == 8:
                    self.events.put(("pps", self.device.pps))
                if result == 6:
                    self.events.put(("reply",))
                    if pending_set_reply:
                        self.device.send(8)
                        pending_set_reply = False
                if self.packet_count == 0 and now - started >= 3 and now - last_query >= 3:
                    self.device.send(4)
                    last_query = now
                if self.packet_count == 0 and now - started >= 9:
                    if retries >= 2:
                        raise DeviceError("USB 已连接但 9 秒内没有采样，自动重连两次仍失败")
                    retries += 1
                    self.events.put(("reconnect", retries))
                    self.device.close()
                    self.device.open_usb(device_id)
                    started = last_query = time.monotonic()
                    pps_requested = False
                    continue
                if result == 0:
                    continue
                if result != 1:
                    continue
                packet_id = self.device.get_packet_id()
                missing = duplicate = reverse = 0
                if previous_id is not None:
                    delta = (packet_id - previous_id) & 0xFFFFFFFF
                    if delta == 0:
                        duplicate = 1
                    elif delta < 0x80000000:
                        missing = max(0, delta - 1)
                    else:
                        reverse = 1
                if missing:
                    sample_offset += min(missing, 1_000) * SAMPLES_PER_PACKET
                packet = self.device.read_packet(sample_offset, packet_id)
                sample_offset += SAMPLES_PER_PACKET
                previous_id = packet.packet_id
                self.events.put(("packet", packet, missing, duplicate, reverse))
        except Exception as exc:
            self.events.put(("error", str(exc)))
        finally:
            try:
                self.device.close()
            except Exception as exc:
                self.events.put(("error", f"关闭连接失败：{exc}"))
            self.events.put(("stopped",))

    def _drain_events(self) -> None:
        while not self.events.empty():
            event = self.events.get_nowait()
            kind = event[0]
            if kind == "connected":
                self._set_status(f"已连接 {event[1]}，正在采集")
            elif kind == "packet":
                _, packet, missing, duplicate, reverse = event
                self.packet_count += 1
                self.missing_ids += missing
                self.duplicate_ids += duplicate
                self.reverse_ids += reverse
                self.buckets.extend(packet.buckets)
                now = time.monotonic()
                self.readings.append((now, packet.voltage, packet.current, packet.power))
                self._update_readings()
                self.info_var.set(
                    f"包 {self.packet_count} · 缺号 {self.missing_ids} · 重复 {self.duplicate_ids} · 倒序 {self.reverse_ids}"
                )
            elif kind == "pps":
                self.pps_info = event[1]
                p = self.pps_info
                if p:
                    self.pd_var.set("PD 已开启" if p["on"] else "PD 已关闭")
                    self.pps_var.set(f"PPS {p['min_voltage']}–{p['max_voltage']} mV / {p['min_current']}–{p['max_current']} mA" if p["supported"] else "设备未报告 PPS 支持")
            elif kind == "reply":
                self._set_status("设备已回复设置命令；请核对 CC 屏幕和实际电压")
            elif kind == "command":
                self._set_status(f"已发送 {event[1]} 命令，等待设备回复")
            elif kind == "reconnect":
                self._set_status(f"无采样，正在自动重连第 {event[1]} 次")
            elif kind == "error":
                self.last_error = True
                self._set_status(event[1], error=True)
            elif kind == "stopped":
                self.active = False
                self.connect_button.configure(state="normal")
                self.refresh_button.configure(state="normal")
                self.device_box.configure(state="normal")
                self.stop_button.configure(state="disabled")
                if not self.last_error:
                    self._set_status("已断开；可以重新连接")
        if not self.closing:
            self.root.after(80, self._drain_events)

    def _set_status(self, message: str, error: bool = False) -> None:
        self.status_var.set(message)
        self.status_label.configure(fg="#ff8e91" if error else COLORS["current"])

    def _update_readings(self) -> None:
        if not self.readings:
            return
        duration = {"瞬时值": 0, "秒平均": 1, "分平均": 60,
                    "5秒平均": 5, "10秒平均": 10, "30秒平均": 30}[self.average_var.get()]
        now = self.readings[-1][0]
        rows = list(self.readings)[-1:] if duration == 0 else [r for r in self.readings if r[0] >= now - duration]
        for metric, variable, column in (("voltage", self.voltage_var, 1),
                                          ("current", self.current_var, 2), ("power", self.power_var, 3)):
            value = sum(r[column] for r in rows) / len(rows)
            current = self.unit_choice[metric]
            if metric == "current":
                if current == "mA" and abs(value) >= 1.2:
                    current = "A"
                elif current == "A" and abs(value) <= 0.98:
                    current = "mA"
                scaled = value * 1000 if current == "mA" else value
            else:
                normal, small = ("V", "mV") if metric == "voltage" else ("W", "mW")
                if current == normal and abs(value) < 0.98:
                    current = small
                elif current == small and abs(value) >= 1.2:
                    current = normal
                scaled = value * 1000 if current == small else value
            self.unit_choice[metric] = current
            variable.set(f"{scaled:.4f} {current}")

    def _redraw(self) -> None:
        self._update_readings()
        key = (self.packet_count, self.window_var.get(), self.axis_var.get(),
               self.chart.winfo_width(), self.chart.winfo_height(),
               self.manual_current_min.get(), self.manual_current_max.get(),
               self.manual_voltage_min.get(), self.manual_voltage_max.get())
        if key != getattr(self, "_last_plot_key", None):
            self._last_plot_key = key
            self._draw_combined()
        if not self.closing:
            self.root.after(max(50, 1000 // self.refresh_var.get()), self._redraw)

    def _draw_combined(self) -> None:
        canvas = self.chart
        canvas.delete("all")
        width, height = canvas.winfo_width(), canvas.winfo_height()
        if width < 200 or height < 150:
            return
        left, right, top, bottom = 75, width - 75, 32, height - 35
        window = self.window_var.get()
        data = tuple(self.buckets)
        end = data[-1].seconds if data else 0
        start = end - window
        visible = [b for b in data if b.seconds >= start]
        axis = self.axis_var.get()

        def bounds(metric: str) -> tuple[float, float]:
            source = data if axis == "按最大值" else visible
            if axis == "手动范围":
                try:
                    low = float(self.manual_current_min.get() if metric == "current" else self.manual_voltage_min.get())
                    high = float(self.manual_current_max.get() if metric == "current" else self.manual_voltage_max.get())
                    if low < high:
                        return low, high
                except ValueError:
                    pass
            if not source:
                return (0, 1) if metric == "current" else (0, 6)
            lows = [getattr(b, metric + "_min") for b in source]
            highs = [getattr(b, metric + "_max") for b in source]
            low, high = min(lows), max(highs)
            if axis == "对数":
                positive = [x for x in lows + highs if x > 0]
                return (min(positive), max(positive)) if len(positive) > 1 and min(positive) < max(positive) else (0.001, 1)
            pad = max((high - low) * 0.08, abs(high) * 0.01, 0.001)
            return low - pad, high + pad

        i_low, i_high = bounds("current")
        v_low, v_high = bounds("voltage")
        def y(value: float, low: float, high: float) -> float | None:
            if axis == "对数":
                if value <= 0:
                    return None
                value, low, high = math.log10(value), math.log10(low), math.log10(high)
            return bottom - (value - low) * (bottom - top) / (high - low)

        for fraction in (0, .25, .5, .75, 1):
            yy = top + (bottom - top) * fraction
            canvas.create_line(left, yy, right, yy, fill=GRID)
            def label(a: float, b: float) -> float:
                return 10 ** (math.log10(b) * (1-fraction) + math.log10(a) * fraction) if axis == "对数" else b - (b-a) * fraction
            canvas.create_text(left-6, yy, text=f"{label(i_low,i_high)*1000:.3g}", anchor="e", fill=COLORS["current"])
            canvas.create_text(right+6, yy, text=f"{label(v_low,v_high):.3g}", anchor="w", fill=COLORS["voltage"])
        canvas.create_text(left, 14, text="电流 (mA)", anchor="w", fill=COLORS["current"])
        canvas.create_text(right, 14, text="电压 (V)", anchor="e", fill=COLORS["voltage"])
        for fraction in (0, .25, .5, .75, 1):
            x = left + (right-left)*fraction
            canvas.create_line(x, top, x, bottom, fill=GRID)
            canvas.create_text(x, bottom+17, text=f"{start+window*fraction:.0f}s", fill=MUTED)
        if not visible:
            canvas.create_text((left+right)/2, (top+bottom)/2, text="等待采样数据", fill=MUTED)
            return
        grouped: dict[int, list[Bucket]] = {}
        for b in visible:
            x = round(left + (b.seconds-start)/window * (right-left))
            if left <= x <= right:
                grouped.setdefault(x, []).append(b)
        for metric, color, low, high in (("current", COLORS["current"], i_low, i_high),
                                         ("voltage", COLORS["voltage"], v_low, v_high)):
            points = []
            for x, rows in sorted(grouped.items()):
                avg = sum(getattr(r, metric) for r in rows) / len(rows)
                yy = y(avg, low, high)
                ymin = y(min(getattr(r, metric+"_min") for r in rows), low, high)
                ymax = y(max(getattr(r, metric+"_max") for r in rows), low, high)
                if ymin is not None and ymax is not None:
                    canvas.create_line(x, ymin, x, ymax, fill=color)
                if yy is not None:
                    points.extend((x, yy))
            if len(points) >= 4:
                canvas.create_line(*points, fill=color, width=2)

    @staticmethod
    def _draw_plot(canvas: tk.Canvas, data: tuple[Bucket, ...], metric: str,
                   title: str, unit: str, scale: float, window: int) -> None:
        canvas.delete("all")
        width, height = canvas.winfo_width(), canvas.winfo_height()
        if width < 150 or height < 100:
            return
        left, right, top, bottom = 68, width - 15, 28, height - 27
        canvas.create_text(12, 13, text=f"{title} ({unit})", anchor="w",
                           fill=TEXT, font=("Microsoft YaHei UI", 10, "bold"))
        latest = data[-1].seconds if data else 0.0
        start = max(0.0, latest - window)
        end = start + window
        grouped: dict[int, list[float]] = {}
        for bucket in data:
            if bucket.seconds < start:
                continue
            x = round(left + (bucket.seconds - start) * (right - left) / window)
            if x > right:
                continue
            value = getattr(bucket, metric) * scale
            low = getattr(bucket, metric + "_min") * scale
            high = getattr(bucket, metric + "_max") * scale
            if x in grouped:
                row = grouped[x]
                row[0] += value
                row[1] += 1
                row[2] = min(row[2], low)
                row[3] = max(row[3], high)
            else:
                grouped[x] = [value, 1, low, high]
        if grouped:
            low = min(row[2] for row in grouped.values())
            high = max(row[3] for row in grouped.values())
            span = high - low
            pad = max(span * 0.12, max(abs(low), abs(high)) * 0.01, 0.00001)
            low -= pad
            high += pad
        else:
            low, high = -1.0, 1.0
        def y(value: float) -> float:
            return bottom - (value - low) * (bottom - top) / (high - low)
        for fraction in (0.0, 0.5, 1.0):
            gy = top + fraction * (bottom - top)
            canvas.create_line(left, gy, right, gy, fill=GRID)
            canvas.create_text(left - 8, gy, text=f"{high - fraction * (high - low):.3g}",
                               anchor="e", fill=MUTED, font=("Segoe UI", 8))
        if low < 0 < high:
            canvas.create_line(left, y(0), right, y(0), fill="#4b5f7b", dash=(3, 4))
        color = COLORS[metric]
        coords: list[float] = []
        for x, row in sorted(grouped.items()):
            avg = row[0] / row[1]
            coords.extend((x, y(avg)))
            if abs(y(row[2]) - y(row[3])) >= 2:
                canvas.create_line(x, y(row[2]), x, y(row[3]), fill=color, width=1)
        if len(coords) >= 4:
            canvas.create_line(*coords, fill=color, width=2)
        elif len(coords) == 2:
            x, yy = coords
            canvas.create_oval(x - 2, yy - 2, x + 2, yy + 2, fill=color, outline="")
        for fraction, label in ((0.0, f"{start:.0f}s"), (0.5, f"{start + window / 2:.0f}s"),
                                (1.0, f"{end:.0f}s")):
            x = left + fraction * (right - left)
            canvas.create_text(x, height - 11, text=label, fill=MUTED,
                               font=("Segoe UI", 8))
        if not grouped:
            canvas.create_text((left + right) / 2, (top + bottom) / 2,
                               text="等待采样数据", fill=MUTED,
                               font=("Microsoft YaHei UI", 11))

    def _on_close(self) -> None:
        self.closing = True
        self.stop_event.set()
        self._wait_for_worker()

    def _wait_for_worker(self) -> None:
        if self.worker is not None and self.worker.is_alive():
            self.root.after(100, self._wait_for_worker)
        else:
            self.root.destroy()


def main() -> None:
    root = tk.Tk()
    try:
        MonitorApp(root)
    except DeviceError as exc:
        root.destroy()
        raise SystemExit(str(exc)) from exc
    root.mainloop()


if __name__ == "__main__":
    main()
