#pragma once
#include <windows.h>
#include <winusb.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

// IoT Power CC (VID 1209, PID 7301), independently implemented over WinUSB.
// The only application command sent is the read-only 0x04 status query.
class Device {
public:
    Device() = default;
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    std::vector<std::wstring> Devices() const;
    void OpenConnection(const std::wstring& id);
    void CloseConnection();
    std::uint8_t ParseNext(); // 1: 800 samples, 0: no complete frame, 255: disconnected
    std::uint32_t PacketId() const { return packetId_; }
    double Voltage(int index) const { return voltage_.at(index); }
    double Current(int index) const { return current_.at(index); } // A

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE usb_ = nullptr;
    UCHAR bulkIn_ = 0, bulkOut_ = 0;
    bool calibrated_ = false;
    std::array<float, 8> calibration_{};
    std::array<double, 800> voltage_{}, current_{};
    std::uint32_t packetId_ = 0;
    std::vector<std::uint8_t> pending_;

    void SendStatusQuery();
    bool Receive();
    bool ConsumeFrame();
};
