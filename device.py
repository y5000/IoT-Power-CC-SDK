"""Small, version-pinned bridge to the local IOTPower 3.0.0.0 DLL."""

from __future__ import annotations

import ctypes
import hashlib
import math
from dataclasses import dataclass
from pathlib import Path


SAMPLES_PER_PACKET = 800
SAMPLE_RATE_HZ = 10_000  # Display timebase only; device clock is not verified.
BUCKET_SIZE = 100
EXPECTED_SHA256 = "b8feef285c137529edbee899d753f9bfb565daf2343718eb48dbf018e256e562"
DLL_PATH = Path(__file__).resolve().parent / "IOTPower3.0.0.0" / "iot_parser.dll"


@dataclass(frozen=True)
class Bucket:
    seconds: float
    voltage: float
    voltage_min: float
    voltage_max: float
    current: float
    current_min: float
    current_max: float
    power: float
    power_min: float
    power_max: float


@dataclass(frozen=True)
class Packet:
    packet_id: int
    buckets: tuple[Bucket, ...]
    voltage: float
    current: float
    power: float


class DeviceError(RuntimeError):
    pass


class IoTPowerDevice:
    def __init__(self, dll_path: Path = DLL_PATH):
        if not dll_path.is_file():
            raise DeviceError(f"找不到 DLL：{dll_path}")
        digest = hashlib.sha256(dll_path.read_bytes()).hexdigest()
        if digest != EXPECTED_SHA256:
            raise DeviceError("DLL 的 SHA256 与已验证的 IOTPower 3.0.0.0 版本不一致")
        try:
            self._dll = ctypes.CDLL(str(dll_path))
        except OSError as exc:
            raise DeviceError(f"无法加载 DLL：{exc}") from exc

        self._bind("iot_usb_get_devices", [], ctypes.c_void_p)
        self._bind("iot_uart_open_usb", [ctypes.c_char_p, ctypes.c_size_t], ctypes.c_uint8)
        self._bind("iot_uart_send_initial", [], None)
        self._bind("iot_parse", [], ctypes.c_uint8)
        self._bind("iot_get_voltage", [ctypes.c_int32], ctypes.c_double)
        self._bind("iot_get_current", [ctypes.c_int32], ctypes.c_double)
        self._bind("iot_get_pack_id", [], ctypes.c_uint32)
        self._bind("iot_uart_request_close", [], None)
        self._opened = False

    def _bind(self, name: str, args: list, result: object) -> None:
        function = getattr(self._dll, name)
        function.argtypes = args
        function.restype = result

    def list_usb_devices(self) -> list[str]:
        # This DLL does not export the old free_s function. Enumerate only on
        # user request; do not attempt to free a pointer with another allocator.
        pointer = self._dll.iot_usb_get_devices()
        if not pointer:
            return []
        raw = ctypes.string_at(pointer).decode("ascii", errors="replace")
        return [name.strip() for name in raw.split(",") if name.strip()]

    def open_usb(self, device_id: str) -> None:
        if self._opened:
            raise DeviceError("设备已连接")
        try:
            encoded = device_id.encode("ascii")
        except UnicodeEncodeError as exc:
            raise DeviceError("USB 设备标识必须为 ASCII 字符") from exc
        if not encoded or self._dll.iot_uart_open_usb(encoded, len(encoded)) != 1:
            raise DeviceError(f"USB 连接失败：{device_id}")
        self._opened = True
        self._dll.iot_uart_send_initial()

    def parse(self) -> int:
        return int(self._dll.iot_parse())

    def get_packet_id(self) -> int:
        return int(self._dll.iot_get_pack_id())

    def read_packet(self, sample_offset: int, packet_id: int) -> Packet:
        buckets: list[Bucket] = []
        voltage_sum = current_sum = power_sum = 0.0
        for start in range(0, SAMPLES_PER_PACKET, BUCKET_SIZE):
            voltages: list[float] = []
            currents: list[float] = []
            powers: list[float] = []
            for index in range(start, start + BUCKET_SIZE):
                voltage = float(self._dll.iot_get_voltage(index))
                # The tested CC's DLL number matches the official client's mA reading.
                # Normalize internally to A so voltage * current yields W.
                current = float(self._dll.iot_get_current(index)) / 1000.0
                if not math.isfinite(voltage) or not math.isfinite(current):
                    raise DeviceError(f"第 {packet_id} 包的采样值不是有限数")
                power = voltage * current
                voltages.append(voltage)
                currents.append(current)
                powers.append(power)
            voltage_sum += sum(voltages)
            current_sum += sum(currents)
            power_sum += sum(powers)
            buckets.append(
                Bucket(
                    seconds=(sample_offset + start + BUCKET_SIZE / 2) / SAMPLE_RATE_HZ,
                    voltage=sum(voltages) / BUCKET_SIZE,
                    voltage_min=min(voltages),
                    voltage_max=max(voltages),
                    current=sum(currents) / BUCKET_SIZE,
                    current_min=min(currents),
                    current_max=max(currents),
                    power=sum(powers) / BUCKET_SIZE,
                    power_min=min(powers),
                    power_max=max(powers),
                )
            )
        return Packet(
            packet_id=packet_id,
            buckets=tuple(buckets),
            voltage=voltage_sum / SAMPLES_PER_PACKET,
            current=current_sum / SAMPLES_PER_PACKET,
            power=power_sum / SAMPLES_PER_PACKET,
        )

    def close(self) -> None:
        if self._opened:
            self._dll.iot_uart_request_close()
            self._opened = False
