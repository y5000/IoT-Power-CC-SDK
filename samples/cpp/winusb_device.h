#pragma once
#include <windows.h>
#include <winusb.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

// IoT Power CC (VID 1209, PID 7301), independently implemented over WinUSB.
// Commands are serialized by the sampling thread. PPS writes always keep output on.
struct PpsInfo {
    bool on = false, supported = false;
    std::uint16_t voltageMv = 0, currentMa = 0;
    std::uint16_t minVoltageMv = 0, maxVoltageMv = 0;
    std::uint16_t minCurrentMa = 0, maxCurrentMa = 0;
};

class Device {
public:
    Device() = default;
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    std::vector<std::wstring> Devices() const;
    void OpenConnection(const std::wstring& id);
    void CloseConnection();
    std::uint8_t ParseNext(); // 1 samples, 4 status, 6 set reply, 8 PPS, 0 none, 255 error
    void QueryStatus();
    void QueryPps();
    void SetPps(std::uint16_t voltageMv, std::uint16_t currentMa);
    void SetPdEnabled(bool enabled);
    PpsInfo Pps() const { return pps_; }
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
    PpsInfo pps_{};
    std::vector<std::uint8_t> pending_;

    void SendStatusQuery();
    void SendSet(std::uint16_t voltageMv, std::uint16_t currentMa, bool enabled);
    void SendPacket(const std::array<UCHAR, 64>& packet);
    bool Receive();
    std::uint8_t ConsumeFrame();
};
