#include "winusb_device.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

bool WaitFor(Device& device, std::uint8_t expected, int milliseconds = 2000) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(milliseconds);
    while (Clock::now() < deadline) {
        const auto code = device.ParseNext();
        if (code == expected) return true;
        if (code == 255) throw std::runtime_error("USB read failed");
        if (code == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

PpsInfo Query(Device& device, const char* label) {
    device.QueryPps();
    if (!WaitFor(device, 8)) throw std::runtime_error(std::string(label) + ": no PPS reply");
    const auto value = device.Pps();
    std::cout << label << " on=" << value.on << " supported=" << value.supported
              << " set=" << value.voltageMv << "mV/" << value.currentMa << "mA"
              << " range=" << value.minVoltageMv << "-" << value.maxVoltageMv
              << "mV/" << value.minCurrentMa << "-" << value.maxCurrentMa << "mA\n";
    return value;
}

double SampleVoltage(Device& device, const char* label, int seconds = 1) {
    std::vector<double> values;
    int statusReplies = 0;
    const auto deadline = Clock::now() + std::chrono::seconds(seconds);
    while (Clock::now() < deadline) {
        const auto code = device.ParseNext();
        if (code == 255) throw std::runtime_error("USB read failed while sampling");
        if (code == 1) values.push_back(device.Voltage(0));
        if (code == 4) ++statusReplies;
        if (code == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (values.empty()) {
        if (statusReplies == 0)
            throw std::runtime_error(std::string(label) + ": USB opened, but no status or samples "
                "were returned within " + std::to_string(seconds) +
                " seconds. No PD toggle was sent. Check CC screen/power, USB connection, "
                "and other clients; then reconnect the device.");
        throw std::runtime_error(std::string(label) + ": status reply received, but no "
            "sample packets within " + std::to_string(seconds) + " seconds. No PD toggle was sent.");
    }
    std::sort(values.begin(), values.end());
    const auto median = values[values.size() / 2];
    std::cout << label << " packets=" << values.size() << " voltage_median="
              << std::fixed << std::setprecision(4) << median << "V range="
              << values.front() << "-" << values.back() << "V\n";
    return median;
}

void SetAndWait(Device& device, bool on) {
    std::cout << "REQUEST PD " << (on ? "ON" : "OFF")
              << " frame=55 AA 40 06 " << (on ? "01" : "00") << " E4 0C D0 07 ... 0A 0D\n";
    device.SetPdEnabled(on);
    if (!WaitFor(device, 6)) throw std::runtime_error("No PD set reply");
    std::cout << "SET_REPLY=6\n";
}
} // namespace

int main(int argc, char** argv) {
    const bool cycle = argc == 2 && std::string(argv[1]) == "--cycle";
    const bool cycleFive = argc == 2 && std::string(argv[1]) == "--cycle-5v";
    if (argc == 2 && std::string(argv[1]) == "--help") {
        std::cout << "IoTPowerPdProbe is a console diagnostic, not a GUI.\n"
                  << "No arguments: read-only status and voltage.\n"
                  << "--cycle: toggle PD off/on and restore the original setpoint; "
                     "use only with the CC output unloaded.\n"
                  << "--cycle-5v: for a measured 5 V baseline with invalid setpoint fields; "
                     "toggle off/on and verify the measured voltage returns to 5 V.\n";
        return 0;
    }
    if (argc > 2 || (argc == 2 && !cycle && !cycleFive)) {
        std::cerr << "Usage: IoTPowerPdProbe [--cycle|--cycle-5v]\n";
        return 2;
    }
    try {
        Device device;
        const auto names = device.Devices();
        const std::wstring target = L"CC-1A5D66A20";
        if (std::find(names.begin(), names.end(), target) == names.end())
            throw std::runtime_error("Expected CC device not present");
        device.OpenConnection(target);
        const auto baselineV = SampleVoltage(device, "baseline", 3);
        const auto baseline = Query(device, "baseline");
        if (!cycle && !cycleFive) return 0;
        const bool validSetpoint = baseline.voltageMv >= baseline.minVoltageMv &&
            baseline.voltageMv <= baseline.maxVoltageMv &&
            baseline.currentMa >= baseline.minCurrentMa && baseline.currentMa <= baseline.maxCurrentMa &&
            std::abs(baselineV - baseline.voltageMv / 1000.0) <= 1.0;
        if (!baseline.on || !baseline.supported ||
            (cycle && !validSetpoint) ||
            (cycleFive && (baselineV < 4.5 || baselineV > 5.6)))
            throw std::runtime_error("Baseline state/setpoint invalid; refusing PD cycle");

        bool mayHaveChangedOutput = false;
        try {
            mayHaveChangedOutput = true;
            SetAndWait(device, false);
            const auto offV = SampleVoltage(device, "after_off");
            const auto off = Query(device, "after_off");
            if (off.on || offV > 1.0) std::cerr << "WARNING: off state not fully confirmed\n";

            SetAndWait(device, true);
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const auto onV = SampleVoltage(device, "after_on");
            const auto on = Query(device, "after_on");
            if (!on.on || onV < 2.0)
                throw std::runtime_error("On state not confirmed by query and voltage");

            if (cycle) {
                std::cout << "RESTORE " << baseline.voltageMv << "mV/" << baseline.currentMa << "mA\n";
                device.SetPps(baseline.voltageMv, baseline.currentMa);
                if (!WaitFor(device, 6)) throw std::runtime_error("No restore set reply");
            }
            const auto restoredV = SampleVoltage(device, "restored");
            const auto restored = Query(device, "restored");
            if (!restored.on || (cycle && (restored.voltageMv != baseline.voltageMv ||
                restored.currentMa != baseline.currentMa)) || std::abs(restoredV - baselineV) > 1.0)
                throw std::runtime_error("Restored state/setpoint could not be confirmed");
            mayHaveChangedOutput = false;
            std::cout << "RESTORE_CONFIRMED\n";
        } catch (...) {
            if (mayHaveChangedOutput) {
                std::cerr << "Attempting to restore initial ON state and setpoint\n";
                try {
                    SetAndWait(device, true);
                    if (cycle) {
                        device.SetPps(baseline.voltageMv, baseline.currentMa);
                        WaitFor(device, 6);
                    }
                    SampleVoltage(device, "recovery");
                    Query(device, "recovery");
                } catch (const std::exception& error) {
                    std::cerr << "RESTORE_FAILED: " << error.what() << '\n';
                }
            }
            throw;
        }
    } catch (const std::exception& error) {
        std::cerr << "ERROR: " << error.what() << '\n';
        return 1;
    }
}
