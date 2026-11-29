"""IoT Power CC direct WinUSB reader; no vendor parser DLL."""
from __future__ import annotations

import ctypes as C
from ctypes import wintypes as W
from dataclasses import dataclass
import math
import struct

SAMPLES_PER_PACKET = 800
SAMPLE_RATE_HZ = 10_000
BUCKET_SIZE = 100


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


class GUID(C.Structure):
    _fields_ = [('Data1', W.DWORD), ('Data2', W.WORD), ('Data3', W.WORD),
                ('Data4', C.c_ubyte * 8)]


class InterfaceData(C.Structure):
    _fields_ = [('cbSize', W.DWORD), ('InterfaceClassGuid', GUID),
                ('Flags', W.DWORD), ('Reserved', C.c_void_p)]


class PipeInfo(C.Structure):
    _fields_ = [('PipeType', W.DWORD), ('PipeId', C.c_ubyte),
                ('MaximumPacketSize', W.WORD), ('Interval', C.c_ubyte)]


class Overlapped(C.Structure):
    _fields_ = [('Internal', C.c_size_t), ('InternalHigh', C.c_size_t),
                ('Offset', W.DWORD), ('OffsetHigh', W.DWORD), ('hEvent', C.c_void_p)]


def _failure(name: str) -> DeviceError:
    return DeviceError(f'{name}: {C.WinError(C.get_last_error())}')


class IoTPowerDevice:
    def __init__(self) -> None:
        if not hasattr(C, 'WinDLL'):
            raise DeviceError('需要 Windows WinUSB')
        self.setup = C.WinDLL('setupapi', use_last_error=True)
        self.usbapi = C.WinDLL('winusb', use_last_error=True)
        self.kernel = C.WinDLL('kernel32', use_last_error=True)
        self._bind()
        self.guid = GUID(0xa5dcbf10, 0x6530, 0x11d2,
                         (C.c_ubyte * 8).from_buffer_copy(bytes.fromhex('901f00c04fb951ed')))
        self.file: int | None = None
        self.usb: int | None = None
        self.bulk_in = self.bulk_out = 0
        self.pending = bytearray()
        self.calibration: tuple[float, ...] | None = None
        self.pps: dict[str, int | bool] | None = None
        self.last: tuple[tuple[float, ...], tuple[float, ...]] | None = None
        self.packet_id = 0
        self.reply_kind = 0

    def _bind(self) -> None:
        p = C.c_void_p
        d = W.DWORD
        dp = C.POINTER(d)
        s = self.setup
        s.SetupDiGetClassDevsW.argtypes = [C.POINTER(GUID), p, p, d]
        s.SetupDiGetClassDevsW.restype = p
        s.SetupDiEnumDeviceInterfaces.argtypes = [p, p, C.POINTER(GUID), d, C.POINTER(InterfaceData)]
        s.SetupDiEnumDeviceInterfaces.restype = W.BOOL
        s.SetupDiGetDeviceInterfaceDetailW.argtypes = [p, C.POINTER(InterfaceData), p, d, dp, p]
        s.SetupDiGetDeviceInterfaceDetailW.restype = W.BOOL
        s.SetupDiDestroyDeviceInfoList.argtypes = [p]
        s.SetupDiDestroyDeviceInfoList.restype = W.BOOL
        k = self.kernel
        k.CreateFileW.argtypes = [W.LPCWSTR, d, d, p, d, d, p]
        k.CreateFileW.restype = p
        k.CloseHandle.argtypes = [p]
        k.CloseHandle.restype = W.BOOL
        k.CreateEventW.argtypes = [p, W.BOOL, W.BOOL, W.LPCWSTR]
        k.CreateEventW.restype = p
        k.WaitForSingleObject.argtypes = [p, d]
        k.WaitForSingleObject.restype = d
        k.CancelIoEx.argtypes = [p, C.POINTER(Overlapped)]
        k.CancelIoEx.restype = W.BOOL
        u = self.usbapi
        for name, args in {
            'WinUsb_Initialize': [p, C.POINTER(p)],
            'WinUsb_Free': [p],
            'WinUsb_QueryInterfaceSettings': [p, C.c_ubyte, p],
            'WinUsb_QueryPipe': [p, C.c_ubyte, C.c_ubyte, C.POINTER(PipeInfo)],
            'WinUsb_SetPipePolicy': [p, C.c_ubyte, d, d, p],
            'WinUsb_ReadPipe': [p, C.c_ubyte, p, d, dp, p],
            'WinUsb_WritePipe': [p, C.c_ubyte, p, d, dp, p],
            'WinUsb_GetOverlappedResult': [p, C.POINTER(Overlapped), dp, W.BOOL],
        }.items():
            fn = getattr(u, name)
            fn.argtypes = args
            fn.restype = W.BOOL

    def _paths(self) -> list[tuple[str, str]]:
        handle = self.setup.SetupDiGetClassDevsW(C.byref(self.guid), None, None, 0x12)
        if handle == C.c_void_p(-1).value:
            raise _failure('SetupDiGetClassDevsW')
        paths: list[tuple[str, str]] = []
        try:
            index = 0
            while True:
                item = InterfaceData()
                item.cbSize = C.sizeof(item)
                if not self.setup.SetupDiEnumDeviceInterfaces(handle, None, C.byref(self.guid), index, C.byref(item)):
                    if C.get_last_error() == 259:
                        break
                    raise _failure('SetupDiEnumDeviceInterfaces')
                needed = W.DWORD()
                self.setup.SetupDiGetDeviceInterfaceDetailW(handle, C.byref(item), None, 0, C.byref(needed), None)
                if not 10 <= needed.value <= 65536:
                    raise DeviceError('USB 接口路径长度异常')
                data = C.create_string_buffer(needed.value)
                C.cast(data, C.POINTER(W.DWORD))[0] = 8 if C.sizeof(C.c_void_p) == 8 else 6
                if not self.setup.SetupDiGetDeviceInterfaceDetailW(handle, C.byref(item), data, needed, None, None):
                    raise _failure('SetupDiGetDeviceInterfaceDetailW')
                path = C.wstring_at(C.addressof(data) + 4)
                parts = path.split('#')
                if 'vid_1209' in path.lower() and 'pid_7301' in path.lower() and len(parts) >= 4:
                    paths.append((parts[2].upper(), path))
                index += 1
        finally:
            self.setup.SetupDiDestroyDeviceInfoList(handle)
        return paths

    def list_usb_devices(self) -> list[str]:
        return list(dict.fromkeys(device_id for device_id, _ in self._paths()))

    def open_usb(self, device_id: str) -> None:
        if self.usb is not None:
            raise DeviceError('已经连接')
        path = next((path for found, path in self._paths() if found == device_id.upper()), None)
        if path is None:
            raise DeviceError(f'找不到设备：{device_id}')
        handle = self.kernel.CreateFileW(path, 0xc0000000, 3, None, 3, 0x40000000, None)
        if handle == C.c_void_p(-1).value:
            raise _failure('CreateFileW')
        self.file = handle
        try:
            usb = C.c_void_p()
            if not self.usbapi.WinUsb_Initialize(handle, C.byref(usb)):
                raise _failure('WinUsb_Initialize')
            self.usb = usb.value
            descriptor = C.create_string_buffer(9)
            if not self.usbapi.WinUsb_QueryInterfaceSettings(self.usb, 0, descriptor):
                raise _failure('WinUsb_QueryInterfaceSettings')
            for index in range(descriptor.raw[4]):
                pipe = PipeInfo()
                if not self.usbapi.WinUsb_QueryPipe(self.usb, 0, index, C.byref(pipe)):
                    raise _failure('WinUsb_QueryPipe')
                if pipe.PipeType == 2:
                    if pipe.PipeId & 0x80:
                        self.bulk_in = pipe.PipeId
                    else:
                        self.bulk_out = pipe.PipeId
            if not self.bulk_in or not self.bulk_out:
                raise DeviceError('缺少 Bulk IN/OUT 端点')
            timeout = W.DWORD(500)
            if not self.usbapi.WinUsb_SetPipePolicy(self.usb, self.bulk_in, 3, 4, C.byref(timeout)):
                raise _failure('WinUsb_SetPipePolicy')
            self.pending.clear()
            self.calibration = self.last = self.pps = None
            self.send(4)
        except Exception:
            self.close()
            raise

    def send(self, command: int, voltage: int = 0, current: int = 0, enabled: bool = True) -> None:
        if self.usb is None:
            raise DeviceError('设备未连接')
        data = bytearray(64)
        data[:4] = bytes((0x55, 0xaa, 0x40, command))
        if command == 6:
            struct.pack_into('<BHH', data, 4, int(enabled), voltage, current)
        data[-2:] = b'\x0a\x0d'
        written = self._transfer(False, bytes(data))
        if written != 64:
            raise DeviceError('USB 命令发送不完整')

    def _transfer(self, read: bool, payload: bytes | int) -> bytes | int | None:
        event = self.kernel.CreateEventW(None, True, False, None)
        if not event:
            raise _failure('CreateEventW')
        overlap = Overlapped()
        overlap.hEvent = event
        size = payload if isinstance(payload, int) else len(payload)
        buffer = C.create_string_buffer(size if read else payload)
        count = W.DWORD()
        pipe = self.bulk_in if read else self.bulk_out
        function = self.usbapi.WinUsb_ReadPipe if read else self.usbapi.WinUsb_WritePipe
        try:
            done = function(self.usb, pipe, buffer, size, C.byref(count), C.byref(overlap))
            if not done and C.get_last_error() == 997:  # ERROR_IO_PENDING
                wait = self.kernel.WaitForSingleObject(event, 1000)
                if wait == 0:
                    done = self.usbapi.WinUsb_GetOverlappedResult(self.usb, C.byref(overlap), C.byref(count), False)
                else:
                    self.kernel.CancelIoEx(self.file, C.byref(overlap))
                    self.usbapi.WinUsb_GetOverlappedResult(self.usb, C.byref(overlap), C.byref(count), True)
                    if read and wait == 258:
                        return None
                    raise DeviceError('USB 传输等待失败')
            if not done:
                if read and C.get_last_error() in (121, 1460):
                    return None
                raise _failure('WinUsb_ReadPipe' if read else 'WinUsb_WritePipe')
            return buffer.raw[:count.value] if read else count.value
        finally:
            self.kernel.CloseHandle(event)

    def _next_frame(self) -> int:
        while len(self.pending) >= 4:
            at = self.pending.find(b'\xaa\x55')
            if at < 0:
                self.pending[:] = b'\xaa' if self.pending[-1] == 0xaa else b''
                return 0
            if at:
                del self.pending[:at]
            if len(self.pending) < 4:
                return 0
            size = int.from_bytes(self.pending[2:4], 'little')
            if not 8 <= size <= 4096:
                del self.pending[0]
                continue
            if len(self.pending) < size:
                return 0
            if self.pending[size-2:size] != b'\x0a\x0d':
                del self.pending[0]
                continue
            frame = bytes(self.pending[:size])
            del self.pending[:size]
            if size == 64 and frame[4:6] == b'\x04\x04':
                calibration = struct.unpack_from('<8f', frame, 6)
                if not all(map(math.isfinite, calibration)) or any(calibration[i] <= 0 for i in (0, 2, 4, 6)):
                    raise DeviceError('设备校准值无效')
                self.calibration = calibration
                return 4
            if size == 64 and frame[4:6] == b'\x08\x04':
                values = struct.unpack_from('<6H', frame, 8)
                self.pps = dict(on=bool(frame[6]), supported=bool(frame[7]), voltage=values[0], current=values[1],
                                min_voltage=values[2], max_voltage=values[3], min_current=values[4], max_current=values[5])
                return 8
            if size == 64 and frame[4:6] == b'\x06\x04':
                self.reply_kind = 6
                return 6
            if size == 3212 and frame[4:6] == b'\x01\x04' and self.calibration is not None:
                voltage, current = [], []
                c = self.calibration
                for raw_v, raw_i in struct.iter_unpack('<HH', frame[6:3206]):
                    v = raw_v * c[0] * 100 + c[1]
                    band = raw_i >> 14
                    ma = ((raw_i & 0x0fff) * c[2*band] * 100 - v + c[2*band+1]) / 1000 if band else 0
                    if not math.isfinite(v) or not math.isfinite(ma):
                        raise DeviceError('采样值无效')
                    voltage.append(v)
                    current.append(ma / 1000)
                self.last = (tuple(voltage), tuple(current))
                self.packet_id = struct.unpack_from('<I', frame, 3206)[0]
                return 1
        return 0

    def parse(self) -> int:
        if self.usb is None:
            raise DeviceError('设备未连接')
        for _ in range(8):
            result = self._next_frame()
            if result:
                return result
            chunk = self._transfer(True, 4096)
            if chunk is None:
                return 0
            self.pending.extend(chunk)
            if len(self.pending) > 65536:
                raise DeviceError('USB 帧缓冲区超过限制')
        return 0

    def get_packet_id(self) -> int:
        return self.packet_id

    def read_packet(self, sample_offset: int, packet_id: int) -> Packet:
        if self.last is None or packet_id != self.packet_id:
            raise DeviceError('没有可读取的采样包')
        voltage, current = self.last
        powers = tuple(v*i for v, i in zip(voltage, current))
        buckets = []
        for start in range(0, 800, 100):
            v, i, p = (values[start:start+100] for values in (voltage, current, powers))
            buckets.append(Bucket((sample_offset+start+50)/SAMPLE_RATE_HZ,
                                  sum(v)/100, min(v), max(v), sum(i)/100, min(i), max(i), sum(p)/100, min(p), max(p)))
        return Packet(packet_id, tuple(buckets), sum(voltage)/800, sum(current)/800, sum(powers)/800)

    def close(self) -> None:
        if self.usb is not None:
            self.usbapi.WinUsb_Free(self.usb)
            self.usb = None
        if self.file is not None:
            self.kernel.CloseHandle(self.file)
            self.file = None
        self.bulk_in = self.bulk_out = 0
