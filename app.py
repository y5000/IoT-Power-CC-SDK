"""First graphical monitor for IoT Power CC (IOTPower 3.0.0.0)."""

from __future__ import annotations

import queue
import threading
import time
import tkinter as tk
from collections import deque
from tkinter import ttk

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
        self.root.title("IoT Power CC · Python 首版")
        self.root.geometry("1120x830")
        self.root.minsize(850, 700)
        self.root.configure(bg=BG)

        self.device = IoTPowerDevice()
        self.events: queue.SimpleQueue[tuple] = queue.SimpleQueue()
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

        self.device_var = tk.StringVar()
        self.window_var = tk.StringVar(value="10 秒")
        self.status_var = tk.StringVar(value="正在查找 USB 设备…")
        self.info_var = tk.StringVar(value="等待连接")
        self.voltage_var = tk.StringVar(value="—")
        self.current_var = tk.StringVar(value="—")
        self.power_var = tk.StringVar(value="—")

        self._build_ui()
        self.refresh_devices()
        self.root.after(80, self._drain_events)
        self.root.after(200, self._redraw)
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)

    def _build_ui(self) -> None:
        header = tk.Frame(self.root, bg=BG, padx=20, pady=16)
        header.pack(fill="x")
        tk.Label(header, text="IoT Power CC", bg=BG, fg=TEXT,
                 font=("Microsoft YaHei UI", 20, "bold")).pack(side="left")
        tk.Label(header, text="实时监测 · v0.1", bg=BG, fg=MUTED,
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
        tk.Label(controls, text="时间窗口", bg=PANEL, fg=MUTED,
                 font=("Microsoft YaHei UI", 10)).pack(side="right", padx=(8, 0))
        self.window_box = ttk.Combobox(controls, textvariable=self.window_var,
                                       values=("10 秒", "30 秒", "60 秒"),
                                       width=7, state="readonly")
        self.window_box.pack(side="right", padx=(0, 8))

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
        self.canvases: dict[str, tk.Canvas] = {}
        for metric in ("voltage", "current", "power"):
            canvas = tk.Canvas(plots, bg=PANEL, highlightthickness=0, height=170)
            canvas.pack(fill="both", expand=True, pady=(0, 7))
            self.canvases[metric] = canvas

        footer = tk.Frame(self.root, bg=BG, padx=22, pady=8)
        footer.pack(fill="x")
        tk.Label(footer, text="每包 800 点；曲线按 10 kHz 推算时间，显示 10 ms 分桶均值及峰谷。",
                 bg=BG, fg=MUTED, font=("Microsoft YaHei UI", 9)).pack(anchor="w")
        tk.Label(footer, text="当前 CC 的 DLL 电流原值按 mA 处理；功率逐点按 V × A 计算，绝对精度待校准。",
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
        tk.Label(row, text=unit, bg=PANEL, fg=MUTED,
                 font=("Segoe UI", 12)).pack(side="left", padx=(7, 0), pady=(13, 0))
        return frame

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
            while not self.stop_event.is_set():
                result = self.device.parse()
                if result == 255:
                    raise DeviceError("设备已断开（iot_parse 返回 255）")
                if result == 0:
                    time.sleep(0.002)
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
                self.voltage_var.set(f"{packet.voltage:.4f}")
                self.current_var.set(f"{packet.current * 1000:.3f}")
                self.power_var.set(f"{packet.power * 1000:.3f}")
                self.info_var.set(
                    f"包 {self.packet_count} · 缺号 {self.missing_ids} · 重复 {self.duplicate_ids} · 倒序 {self.reverse_ids}"
                )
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

    def _redraw(self) -> None:
        try:
            window = int(self.window_var.get().split()[0])
        except (ValueError, IndexError):
            window = 10
        data = tuple(self.buckets)
        self._draw_plot(self.canvases["voltage"], data, "voltage", "电压", "V", 1.0, window)
        self._draw_plot(self.canvases["current"], data, "current", "电流", "mA", 1000.0, window)
        self._draw_plot(self.canvases["power"], data, "power", "功率估算", "mW", 1000.0, window)
        if not self.closing:
            self.root.after(200, self._redraw)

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
