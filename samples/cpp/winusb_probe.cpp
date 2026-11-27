#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <setupapi.h>
#include <winusb.h>
#include <array>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Independent, read-only transport probe. It never sends a vendor command.
namespace {
constexpr GUID kUsbDeviceInterface =
    {0xa5dcbf10, 0x6530, 0x11d2, {0x90, 0x1f, 0x00, 0xc0, 0x4f, 0xb9, 0x51, 0xed}};

std::vector<std::wstring> DevicePaths() {
    HDEVINFO devices = SetupDiGetClassDevsW(&kUsbDeviceInterface, nullptr, nullptr,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE) throw std::runtime_error("SetupDiGetClassDevs failed");
    std::vector<std::wstring> paths;
    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA data{};
        data.cbSize = sizeof(data);
        if (!SetupDiEnumDeviceInterfaces(devices, nullptr, &kUsbDeviceInterface, index, &data)) {
            if (GetLastError() != ERROR_NO_MORE_ITEMS)
                std::cerr << "SetupDiEnumDeviceInterfaces error=" << GetLastError() << '\n';
            break;
        }
        DWORD bytes = 0;
        SetupDiGetDeviceInterfaceDetailW(devices, &data, nullptr, 0, &bytes, nullptr);
        if (!bytes) continue;
        std::vector<std::uint8_t> storage(bytes);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(devices, &data, detail, bytes, nullptr, nullptr))
            continue;
        std::wstring path = detail->DevicePath;
        std::wstring lower = path;
        for (wchar_t& ch : lower) if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
        if (lower.find(L"vid_1209") != std::wstring::npos &&
            lower.find(L"pid_7301") != std::wstring::npos) paths.push_back(path);
    }
    SetupDiDestroyDeviceInfoList(devices);
    return paths;
}

class Connection {
    HANDLE file_ = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE usb_ = nullptr;
public:
    explicit Connection(const std::wstring& path) {
        file_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (file_ == INVALID_HANDLE_VALUE)
            throw std::runtime_error("CreateFile error=" + std::to_string(GetLastError()));
        if (!WinUsb_Initialize(file_, &usb_)) {
            DWORD error = GetLastError();
            CloseHandle(file_);
            file_ = INVALID_HANDLE_VALUE;
            throw std::runtime_error("WinUsb_Initialize error=" + std::to_string(error));
        }
    }
    ~Connection() {
        if (usb_) WinUsb_Free(usb_);
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    WINUSB_INTERFACE_HANDLE Usb() const { return usb_; }
    HANDLE File() const { return file_; }
};

void ReadRaw(Connection& connection, UCHAR pipeId) {
    char temp[MAX_PATH]{};
    DWORD tempLength = GetTempPathA(MAX_PATH, temp);
    if (!tempLength || tempLength >= MAX_PATH) throw std::runtime_error("TEMP path unavailable");
    const std::string outputPath = std::string(temp) + "iotcc-winusb-raw.bin";
    std::ofstream output(outputPath, std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("Cannot create raw capture");
    std::array<UCHAR, 4096> buffer{};
    std::uint64_t total = 0;
    for (int index = 0; index < 16; ++index) {
        OVERLAPPED pending{};
        pending.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!pending.hEvent) throw std::runtime_error("CreateEvent failed");
        ULONG transferred = 0;
        BOOL ok = WinUsb_ReadPipe(connection.Usb(), pipeId, buffer.data(),
            static_cast<ULONG>(buffer.size()), &transferred, &pending);
        DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && error == ERROR_IO_PENDING) {
            DWORD wait = WaitForSingleObject(pending.hEvent, 1000);
            if (wait == WAIT_OBJECT_0)
                ok = WinUsb_GetOverlappedResult(connection.Usb(), &pending, &transferred, FALSE);
            else {
                CancelIoEx(connection.File(), &pending);
                WinUsb_GetOverlappedResult(connection.Usb(), &pending, &transferred, TRUE);
                CloseHandle(pending.hEvent);
                std::cout << "Read timeout or wait error=" << wait << '\n';
                break;
            }
            error = ok ? ERROR_SUCCESS : GetLastError();
        }
        CloseHandle(pending.hEvent);
        if (!ok) {
            std::cout << "WinUsb_ReadPipe error=" << error << '\n';
            break;
        }
        output.write(reinterpret_cast<const char*>(buffer.data()), transferred);
        total += transferred;
        std::cout << "Read " << index + 1 << ": " << transferred << " bytes; first 64:";
        for (ULONG byte = 0; byte < transferred && byte < 64; ++byte)
            std::cout << ' ' << std::hex << std::setw(2) << std::setfill('0')
                      << static_cast<unsigned>(buffer[byte]);
        std::cout << std::dec << '\n';
        if (!transferred) break;
    }
    std::cout << "Total raw bytes=" << total << " (" << outputPath << ")\n";
}

void SendStatusQuery(Connection& connection, UCHAR pipeId) {
    std::array<UCHAR, 64> query{};
    query[0] = 0x55;
    query[1] = 0xaa;
    query[2] = 0x40;
    query[3] = 0x04;
    query[62] = 0x0a;
    query[63] = 0x0d;
    OVERLAPPED pending{};
    pending.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!pending.hEvent) throw std::runtime_error("CreateEvent failed");
    ULONG transferred = 0;
    BOOL ok = WinUsb_WritePipe(connection.Usb(), pipeId, query.data(),
        static_cast<ULONG>(query.size()), &transferred, &pending);
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    if (!ok && error == ERROR_IO_PENDING) {
        DWORD wait = WaitForSingleObject(pending.hEvent, 1000);
        if (wait == WAIT_OBJECT_0)
            ok = WinUsb_GetOverlappedResult(connection.Usb(), &pending, &transferred, FALSE);
        else {
            CancelIoEx(connection.File(), &pending);
            WinUsb_GetOverlappedResult(connection.Usb(), &pending, &transferred, TRUE);
            CloseHandle(pending.hEvent);
            throw std::runtime_error("Status query timeout");
        }
        error = ok ? ERROR_SUCCESS : GetLastError();
    }
    CloseHandle(pending.hEvent);
    if (!ok || transferred != query.size())
        throw std::runtime_error("Status query write error=" + std::to_string(error));
    std::cout << "Sent read-only status query 55 aa 40 04 (64 bytes)\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        const bool read = argc == 2 && (std::string(argv[1]) == "--read" ||
            std::string(argv[1]) == "--read-status");
        const bool status = argc == 2 && std::string(argv[1]) == "--read-status";
        if (argc > 1 && !read) {
            std::cerr << "Usage: IoTPowerWinUsbProbe [--read|--read-status]\n";
            return 2;
        }
        auto paths = DevicePaths();
        if (paths.empty()) {
            std::cout << "No present VID_1209 PID_7301 USB interface\n";
            return 1;
        }
        for (const auto& path : paths) {
            std::wcout << L"Interface path: " << path << L'\n';
            Connection connection(path);
            USB_INTERFACE_DESCRIPTOR descriptor{};
            if (!WinUsb_QueryInterfaceSettings(connection.Usb(), 0, &descriptor))
                throw std::runtime_error("WinUsb_QueryInterfaceSettings failed");
            std::cout << "Interface=" << static_cast<int>(descriptor.bInterfaceNumber)
                      << " alternate=0 endpoints=" << static_cast<int>(descriptor.bNumEndpoints) << '\n';
            UCHAR bulkIn = 0, bulkOut = 0;
            for (UCHAR index = 0; index < descriptor.bNumEndpoints; ++index) {
                WINUSB_PIPE_INFORMATION pipe{};
                if (!WinUsb_QueryPipe(connection.Usb(), 0, index, &pipe))
                    throw std::runtime_error("WinUsb_QueryPipe failed");
                std::cout << "Pipe address=0x" << std::hex << static_cast<int>(pipe.PipeId)
                          << std::dec << " type=" << static_cast<int>(pipe.PipeType)
                          << " max_packet=" << pipe.MaximumPacketSize << '\n';
                if (pipe.PipeType == UsbdPipeTypeBulk && (pipe.PipeId & 0x80)) bulkIn = pipe.PipeId;
                if (pipe.PipeType == UsbdPipeTypeBulk && !(pipe.PipeId & 0x80)) bulkOut = pipe.PipeId;
            }
            if (read) {
                if (!bulkIn) throw std::runtime_error("No Bulk IN endpoint");
                if (status) {
                    if (!bulkOut) throw std::runtime_error("No Bulk OUT endpoint");
                    SendStatusQuery(connection, bulkOut);
                }
                ReadRaw(connection, bulkIn);
            }
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
