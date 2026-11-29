#define UNICODE
#define _UNICODE
#define NOMINMAX
#include "winusb_device.h"
#include <setupapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace {
constexpr GUID kUsbDeviceInterface =
    {0xa5dcbf10, 0x6530, 0x11d2, {0x90, 0x1f, 0x00, 0xc0, 0x4f, 0xb9, 0x51, 0xed}};

std::wstring Lower(std::wstring text) {
    for (wchar_t& ch : text) if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
    return text;
}

std::wstring DeviceId(const std::wstring& path) {
    const std::wstring lower = Lower(path);
    if (lower.find(L"vid_1209") == std::wstring::npos ||
        lower.find(L"pid_7301") == std::wstring::npos) return {};
    const std::size_t first = path.find(L'#');
    const std::size_t second = first == std::wstring::npos ? first : path.find(L'#', first + 1);
    const std::size_t third = second == std::wstring::npos ? second : path.find(L'#', second + 1);
    if (second == std::wstring::npos || third == std::wstring::npos) return {};
    std::wstring id = path.substr(second + 1, third - second - 1);
    for (wchar_t& ch : id) if (ch >= L'a' && ch <= L'z') ch -= L'a' - L'A';
    return id;
}

std::vector<std::wstring> DevicePaths() {
    HDEVINFO set = SetupDiGetClassDevsW(&kUsbDeviceInterface, nullptr, nullptr,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        throw std::runtime_error("SetupDiGetClassDevs error=" + std::to_string(GetLastError()));
    std::vector<std::wstring> paths;
    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA item{};
        item.cbSize = sizeof(item);
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &kUsbDeviceInterface, index, &item)) {
            if (GetLastError() != ERROR_NO_MORE_ITEMS) {
                DWORD error = GetLastError();
                SetupDiDestroyDeviceInfoList(set);
                throw std::runtime_error("SetupDiEnumDeviceInterfaces error=" + std::to_string(error));
            }
            break;
        }
        DWORD bytes = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &item, nullptr, 0, &bytes, nullptr);
        if (!bytes) continue;
        std::vector<std::uint8_t> storage(bytes);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &item, detail, bytes, nullptr, nullptr)) continue;
        if (!DeviceId(detail->DevicePath).empty()) paths.emplace_back(detail->DevicePath);
    }
    SetupDiDestroyDeviceInfoList(set);
    return paths;
}

std::uint16_t Read16(const std::uint8_t* data) {
    return static_cast<std::uint16_t>(data[0] | (static_cast<unsigned>(data[1]) << 8));
}
std::uint32_t Read32(const std::uint8_t* data) {
    return static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8) |
        (static_cast<std::uint32_t>(data[2]) << 16) | (static_cast<std::uint32_t>(data[3]) << 24);
}
} // namespace

Device::~Device() { CloseConnection(); }

std::vector<std::wstring> Device::Devices() const {
    std::vector<std::wstring> ids;
    for (const auto& path : DevicePaths()) ids.push_back(DeviceId(path));
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

void Device::OpenConnection(const std::wstring& id) {
    CloseConnection();
    std::wstring path;
    for (const auto& candidate : DevicePaths())
        if (DeviceId(candidate) == id) { path = candidate; break; }
    if (path.empty()) throw std::runtime_error("USB device not found");
    try {
        file_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED, nullptr);
        if (file_ == INVALID_HANDLE_VALUE)
            throw std::runtime_error("CreateFile error=" + std::to_string(GetLastError()));
        if (!WinUsb_Initialize(file_, &usb_))
            throw std::runtime_error("WinUsb_Initialize error=" + std::to_string(GetLastError()));
        USB_INTERFACE_DESCRIPTOR descriptor{};
        if (!WinUsb_QueryInterfaceSettings(usb_, 0, &descriptor))
            throw std::runtime_error("WinUsb_QueryInterfaceSettings failed");
        for (UCHAR index = 0; index < descriptor.bNumEndpoints; ++index) {
            WINUSB_PIPE_INFORMATION pipe{};
            if (!WinUsb_QueryPipe(usb_, 0, index, &pipe))
                throw std::runtime_error("WinUsb_QueryPipe failed");
            if (pipe.PipeType == UsbdPipeTypeBulk) {
                if (pipe.PipeId & 0x80) bulkIn_ = pipe.PipeId;
                else bulkOut_ = pipe.PipeId;
            }
        }
        if (!bulkIn_ || !bulkOut_) throw std::runtime_error("Bulk IN/OUT endpoint missing");
        ULONG readTimeoutMs = 500;
        if (!WinUsb_SetPipePolicy(usb_, bulkIn_, PIPE_TRANSFER_TIMEOUT,
            sizeof(readTimeoutMs), &readTimeoutMs))
            throw std::runtime_error("WinUsb_SetPipePolicy timeout failed");
        SendStatusQuery();
    } catch (...) { CloseConnection(); throw; }
}

void Device::CloseConnection() {
    if (usb_) { WinUsb_Free(usb_); usb_ = nullptr; }
    if (file_ != INVALID_HANDLE_VALUE) { CloseHandle(file_); file_ = INVALID_HANDLE_VALUE; }
    bulkIn_ = bulkOut_ = 0;
    calibrated_ = false;
    pps_ = {};
    pending_.clear();
}

void Device::SendStatusQuery() {
    std::array<UCHAR, 64> query{};
    query[0] = 0x55; query[1] = 0xaa; query[2] = 0x40; query[3] = 0x04;
    query[62] = 0x0a; query[63] = 0x0d;
    SendPacket(query);
}

void Device::QueryStatus() { SendStatusQuery(); }

void Device::QueryPps() {
    std::array<UCHAR, 64> query{};
    query[0] = 0x55; query[1] = 0xaa; query[2] = 0x40; query[3] = 0x08;
    query[62] = 0x0a; query[63] = 0x0d;
    SendPacket(query);
}

void Device::SetPps(std::uint16_t voltageMv, std::uint16_t currentMa) {
    SendSet(voltageMv, currentMa, true);
}

void Device::SetPdEnabled(bool enabled) {
    // Parameters match the vendor client's CC PD toggle. Caller must ensure
    // the downstream output is unloaded before changing PD state.
    SendSet(3300, 2000, enabled);
}

void Device::SendSet(std::uint16_t voltageMv, std::uint16_t currentMa, bool enabled) {
    // CC class 4: on, voltage and current as adjacent little-endian uint16.
    std::array<UCHAR, 64> query{};
    query[0] = 0x55; query[1] = 0xaa; query[2] = 0x40; query[3] = 0x06;
    query[4] = enabled ? 1 : 0;
    query[5] = static_cast<UCHAR>(voltageMv & 0xff);
    query[6] = static_cast<UCHAR>(voltageMv >> 8);
    query[7] = static_cast<UCHAR>(currentMa & 0xff);
    query[8] = static_cast<UCHAR>(currentMa >> 8);
    query[62] = 0x0a; query[63] = 0x0d;
    SendPacket(query);
}

void Device::SendPacket(const std::array<UCHAR, 64>& query) {
    auto bytes = query;
    OVERLAPPED pending{};
    pending.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!pending.hEvent) throw std::runtime_error("CreateEvent failed");
    ULONG transferred = 0;
    BOOL done = WinUsb_WritePipe(usb_, bulkOut_, bytes.data(),
        static_cast<ULONG>(bytes.size()), &transferred, &pending);
    DWORD error = done ? ERROR_SUCCESS : GetLastError();
    if (!done && error == ERROR_IO_PENDING) {
        DWORD wait = WaitForSingleObject(pending.hEvent, 1000);
        if (wait == WAIT_OBJECT_0) done = WinUsb_GetOverlappedResult(usb_, &pending, &transferred, FALSE);
        else {
            CancelIoEx(file_, &pending);
            WinUsb_GetOverlappedResult(usb_, &pending, &transferred, TRUE);
            CloseHandle(pending.hEvent);
            throw std::runtime_error("USB command timeout");
        }
        error = done ? ERROR_SUCCESS : GetLastError();
    }
    CloseHandle(pending.hEvent);
    if (!done || transferred != query.size())
        throw std::runtime_error("USB command error=" + std::to_string(error));
}

bool Device::Receive() {
    std::array<UCHAR, 4096> bytes{};
    OVERLAPPED pending{};
    pending.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!pending.hEvent) throw std::runtime_error("CreateEvent failed");
    ULONG transferred = 0;
    BOOL done = WinUsb_ReadPipe(usb_, bulkIn_, bytes.data(),
        static_cast<ULONG>(bytes.size()), &transferred, &pending);
    DWORD error = done ? ERROR_SUCCESS : GetLastError();
    if (!done && error == ERROR_IO_PENDING) {
        DWORD wait = WaitForSingleObject(pending.hEvent, 1000);
        if (wait == WAIT_OBJECT_0) done = WinUsb_GetOverlappedResult(usb_, &pending, &transferred, FALSE);
        else {
            WinUsb_AbortPipe(usb_, bulkIn_);
            CancelIoEx(file_, &pending);
            WinUsb_GetOverlappedResult(usb_, &pending, &transferred, TRUE);
            CloseHandle(pending.hEvent);
            if (wait == WAIT_TIMEOUT) return false;
            throw std::runtime_error("Bulk IN wait failed");
        }
        error = done ? ERROR_SUCCESS : GetLastError();
    }
    CloseHandle(pending.hEvent);
    if (!done) {
        if (error == ERROR_SEM_TIMEOUT || error == ERROR_TIMEOUT) return false;
        throw std::runtime_error("WinUsb_ReadPipe error=" + std::to_string(error));
    }
    if (transferred) pending_.insert(pending_.end(), bytes.begin(), bytes.begin() + transferred);
    return transferred != 0;
}

std::uint8_t Device::ConsumeFrame() {
    constexpr std::array<std::uint8_t, 2> markerBytes{0xaa, 0x55};
    while (pending_.size() >= 4) {
        auto marker = std::search(pending_.begin(), pending_.end(),
            markerBytes.begin(), markerBytes.end());
        if (marker != pending_.begin()) {
            if (marker == pending_.end()) {
                const bool lastAa = pending_.back() == 0xaa;
                pending_.clear();
                if (lastAa) pending_.push_back(0xaa);
                return 0;
            }
            pending_.erase(pending_.begin(), marker);
            if (pending_.size() < 4) return 0;
        }
        std::uint16_t size = Read16(pending_.data() + 2);
        if (size < 8 || size > 4096) { pending_.erase(pending_.begin()); continue; }
        if (pending_.size() < size) return 0;
        if (pending_[size - 2] != 0x0a || pending_[size - 1] != 0x0d) {
            pending_.erase(pending_.begin()); continue;
        }
        if (size == 64 && pending_[4] == 0x04 && pending_[5] == 0x04) {
            std::memcpy(calibration_.data(), pending_.data() + 6, sizeof(calibration_));
            for (float coefficient : calibration_)
                if (!std::isfinite(coefficient)) throw std::runtime_error("Invalid calibration value");
            if (calibration_[0] <= 0 || calibration_[2] <= 0 ||
                calibration_[4] <= 0 || calibration_[6] <= 0)
                throw std::runtime_error("Invalid calibration slope");
            calibrated_ = true;
            pending_.erase(pending_.begin(), pending_.begin() + size);
            return 4;
        }
        if (size == 64 && pending_[4] == 0x08 && pending_[5] == 0x04) {
            pps_.on = pending_[6] != 0;
            pps_.supported = pending_[7] != 0;
            pps_.voltageMv = Read16(pending_.data() + 8);
            pps_.currentMa = Read16(pending_.data() + 10);
            pps_.minVoltageMv = Read16(pending_.data() + 12);
            pps_.maxVoltageMv = Read16(pending_.data() + 14);
            pps_.minCurrentMa = Read16(pending_.data() + 16);
            pps_.maxCurrentMa = Read16(pending_.data() + 18);
            pending_.erase(pending_.begin(), pending_.begin() + size);
            return 8;
        }
        if (size == 64 && pending_[4] == 0x06 && pending_[5] == 0x04) {
            pending_.erase(pending_.begin(), pending_.begin() + size);
            return 6;
        }
        if (size == 3212 && pending_[4] == 0x01 && pending_[5] == 0x04 && calibrated_) {
            for (int index = 0; index < 800; ++index) {
                const auto* data = pending_.data() + 6 + index * 4;
                const std::uint16_t rawVoltage = Read16(data);
                const std::uint16_t rawCurrent = Read16(data + 2);
                const double voltage = rawVoltage * static_cast<double>(calibration_[0]) * 100.0 + calibration_[1];
                const unsigned range = rawCurrent >> 14;
                double currentMa = 0;
                if (range != 0) {
                    const unsigned code = rawCurrent & 0x0fff;
                    currentMa = (code * static_cast<double>(calibration_[range * 2]) * 100.0
                        - voltage + calibration_[range * 2 + 1]) / 1000.0;
                }
                if (!std::isfinite(voltage) || !std::isfinite(currentMa))
                    throw std::runtime_error("Non-finite sample value");
                voltage_[index] = voltage;
                current_[index] = currentMa / 1000.0;
            }
            packetId_ = Read32(pending_.data() + 3206);
            pending_.erase(pending_.begin(), pending_.begin() + size);
            return 1;
        }
        pending_.erase(pending_.begin(), pending_.begin() + size);
    }
    return 0;
}

std::uint8_t Device::ParseNext() {
    if (!usb_) return 255;
    try {
        // Return to the caller regularly so its stop flag remains responsive
        // even if a continuous stream contains no recognized frame.
        for (int reads = 0; reads < 8; ++reads) {
            std::uint8_t frame = ConsumeFrame();
            if (frame) return frame;
            if (!Receive()) return 0;
        }
        return 0;
    } catch (...) {
        CloseConnection();
        return 255;
    }
}
