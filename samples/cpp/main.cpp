#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include "winusb_device.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr wchar_t kClassName[] = L"IoTPowerCppSampleWindow";
constexpr int kDevice = 101, kRefresh = 102, kConnect = 103, kDisconnect = 104;
constexpr int kPpsQuery = 106, kPpsApply = 107, kPpsVoltage = 108, kPpsCurrent = 109;
constexpr int kPdOn = 111, kPdOff = 112;
constexpr int kDisplay = 113, kAxis = 114, kAxisApply = 115;
constexpr int kWindowSlider = 116, kRefreshSlider = 117;
constexpr int kIMin = 118, kIMax = 119, kVMin = 120, kVMax = 121;
constexpr int kSidebar = 300;
constexpr COLORREF kBlue = RGB(0, 105, 170), kGreen = RGB(0, 145, 95);

std::wstring Widen(const std::string& text) {
    if (text.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), len);
    return result;
}

struct Bucket {
    double seconds, voltage, voltageMin, voltageMax, current, currentMin, currentMax;
    double voltagePositiveMin, currentPositiveMin;
};
struct Mean { double seconds, voltage, current, power; };
struct Snapshot {
    std::vector<Bucket> history;
    std::vector<Mean> means;
    double voltage = 0, current = 0, power = 0;
    uint64_t packets = 0, missing = 0, duplicate = 0, reverse = 0;
    std::wstring status = L"等待连接";
    PpsInfo pps{};
    bool ppsValid = false;
    std::wstring ppsStatus = L"连接后查询 PPS 能力";
    std::wstring pdStatus = L"PD 状态待查询";
    double peakVMin = INFINITY, peakVMax = -INFINITY;
    double peakIMin = INFINITY, peakIMax = -INFINITY;
};

std::wstring Number(double value, int decimals = 2);

class Sampler {
    Device device_;
    std::thread worker_;
    std::mutex mutex_;
    std::deque<Bucket> history_;
    std::deque<Mean> means_;
    Snapshot values_;
    std::atomic<bool> stop_{false}, running_{false};
    std::atomic<bool> setInFlight_{false};
    std::mutex commandMutex_;
    int pendingCommand_ = 0;
    std::uint16_t pendingVoltage_ = 0, pendingCurrent_ = 0;
public:
    ~Sampler() { Stop(); if (worker_.joinable()) worker_.join(); }
    bool Running() const { return running_.load(); }
    bool ControlBusy() const { return setInFlight_.load(); }
    void Stop() { stop_.store(true); }
    std::vector<std::wstring> Devices() { return device_.Devices(); }
    void NoteStatus(const std::wstring& value) { SetStatus(value); }
    bool QueryPps() { return Queue(1, 0, 0); }
    bool SetPps(std::uint16_t mv, std::uint16_t ma) { return Queue(2, mv, ma); }
    bool SetPdEnabled(bool on) { return Queue(on ? 3 : 4, 0, 0); }
    Snapshot Read() {
        std::lock_guard<std::mutex> lock(mutex_);
        Snapshot copy = values_;
        copy.history.assign(history_.begin(), history_.end());
        copy.means.assign(means_.begin(), means_.end());
        return copy;
    }
    void Start(const std::wstring& id) {
        if (Running()) return;
        if (worker_.joinable()) worker_.join();
        stop_.store(false);
        setInFlight_.store(false);
        { std::lock_guard<std::mutex> lock(commandMutex_); pendingCommand_ = 0; }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            history_.clear();
            means_.clear();
            values_ = {};
            values_.status = L"正在连接 " + id;
        }
        running_.store(true);
        worker_ = std::thread([this, id] { Capture(id); });
    }
private:
    bool Queue(int command, std::uint16_t mv, std::uint16_t ma) {
        if (!Running()) return false;
        std::lock_guard<std::mutex> lock(commandMutex_);
        if (pendingCommand_ || setInFlight_.load()) return false;
        if (command != 1) setInFlight_.store(true);
        pendingCommand_ = command;
        pendingVoltage_ = mv;
        pendingCurrent_ = ma;
        return true;
    }
    void SetStatus(const std::wstring& value) {
        std::lock_guard<std::mutex> lock(mutex_);
        values_.status = value;
    }
    void Capture(const std::wstring& id) {
        bool hasPrevious = false;
        uint32_t previous = 0;
        uint64_t sampleOffset = 0;
        try {
            device_.OpenConnection(id);
            SetStatus(L"已连接，等待设备数据 " + id);
            ULONGLONG connectedAt = GetTickCount64();
            ULONGLONG lastInitialRetry = connectedAt;
            bool receivedSample = false;
            bool receivedStatus = false;
            bool queriedPpsAfterStatus = false;
            int reconnects = 0;
            bool waitingSetReply = false;
            bool gotSetReply = false;
            std::uint16_t targetVoltage = 0;
            ULONGLONG setAt = 0;
            bool waitingPd = false, pdQuerySent = false, targetPdOn = false;
            ULONGLONG pdAt = 0, lastPdQuery = connectedAt;
            while (!stop_.load()) {
                int command = 0;
                std::uint16_t mv = 0, ma = 0;
                {
                    std::lock_guard<std::mutex> lock(commandMutex_);
                    command = pendingCommand_;
                    mv = pendingVoltage_; ma = pendingCurrent_;
                    pendingCommand_ = 0;
                }
                if (command == 1) {
                    device_.QueryPps();
                    std::lock_guard<std::mutex> lock(mutex_);
                    values_.ppsStatus = L"正在查询 PPS 能力…";
                } else if (command == 2) {
                    PpsInfo p;
                    bool valid;
                    { std::lock_guard<std::mutex> lock(mutex_); p = values_.pps; valid = values_.ppsValid; }
                    if (!valid || !p.supported || mv < p.minVoltageMv || mv > p.maxVoltageMv ||
                        ma < p.minCurrentMa || ma > p.maxCurrentMa) {
                        setInFlight_.store(false);
                        std::lock_guard<std::mutex> lock(mutex_);
                        values_.ppsStatus = L"请求超出设备报告范围";
                    } else {
                        device_.SetPps(mv, ma);
                        targetVoltage = mv;
                        setAt = GetTickCount64();
                        waitingSetReply = true;
                        gotSetReply = false;
                        std::lock_guard<std::mutex> lock(mutex_);
                        values_.ppsStatus = L"已发送 " + Number(mv / 1000.0) + L" V / " +
                            Number(ma / 1000.0) + L" A；等待设备回复";
                    }
                } else if (command == 3 || command == 4) {
                    bool valid;
                    { std::lock_guard<std::mutex> lock(mutex_); valid = values_.ppsValid; }
                    if (!valid) {
                        setInFlight_.store(false);
                        std::lock_guard<std::mutex> lock(mutex_);
                        values_.pdStatus = L"尚未读到 PD 状态，请重新查询";
                    } else {
                        targetPdOn = command == 3;
                        device_.SetPdEnabled(targetPdOn);
                        waitingPd = true;
                        pdQuerySent = false;
                        pdAt = GetTickCount64();
                        std::lock_guard<std::mutex> lock(mutex_);
                        values_.pdStatus = targetPdOn ? L"已请求开启 PD，正在回读" : L"已请求关闭 PD，正在回读";
                    }
                }
                uint8_t result = device_.ParseNext();
                if (result == 255) throw std::runtime_error("WinUSB device disconnected or read failed");
                if (result == 4) {
                    receivedStatus = true;
                    if (!queriedPpsAfterStatus) {
                        device_.QueryPps();
                        queriedPpsAfterStatus = true;
                        lastPdQuery = GetTickCount64();
                    }
                }
                if (result == 1 && !receivedSample) {
                    receivedSample = true;
                    SetStatus(L"正在采集 " + id + (reconnects ?
                        L"（自动重连 " + std::to_wstring(reconnects) + L" 次）" : L""));
                }
                if (!receivedSample && GetTickCount64() - lastInitialRetry >= 3000 &&
                    GetTickCount64() - connectedAt < 9000) {
                    device_.QueryStatus();
                    lastInitialRetry = GetTickCount64();
                }
                if (!receivedSample && GetTickCount64() - connectedAt >= 9000 && reconnects < 2) {
                    ++reconnects;
                    SetStatus(L"采样未启动，自动重连 " + std::to_wstring(reconnects) + L"/2");
                    device_.CloseConnection();
                    Sleep(200);
                    if (stop_.load()) break;
                    device_.OpenConnection(id);
                    connectedAt = GetTickCount64();
                    lastInitialRetry = connectedAt;
                    lastPdQuery = connectedAt;
                    receivedStatus = false;
                    queriedPpsAfterStatus = false;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        values_.ppsValid = false;
                        values_.pdStatus = L"PD 状态待重新查询";
                    }
                    continue;
                }
                if (!receivedSample && GetTickCount64() - connectedAt >= 9000)
                    throw std::runtime_error(receivedStatus ?
                        "USB connected, status received, but no samples after 3 attempts" :
                        "USB connected, but no status or samples after 3 attempts; check CC power and USB link");
                if (result == 8) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    values_.pps = device_.Pps();
                    values_.ppsValid = true;
                    if (waitingPd && pdQuerySent) {
                        bool matched = values_.pps.on == targetPdOn;
                        if (matched) {
                            values_.pdStatus = targetPdOn ? L"PD 已开启（设备回读）" : L"PD 已关闭（设备回读）";
                            waitingPd = false;
                            setInFlight_.store(false);
                        } else {
                            values_.pdStatus = L"设备尚未到达请求状态，继续等待";
                        }
                    } else if (!waitingPd) {
                        values_.pdStatus = values_.pps.on ? L"PD 已开启（设备回读）" : L"PD 已关闭（设备回读）";
                    }
                    if (!waitingSetReply && values_.ppsStatus.rfind(L"设备已回复", 0) != 0 &&
                        values_.ppsStatus.rfind(L"设备未回复", 0) != 0)
                        values_.ppsStatus = values_.pps.supported ?
                            L"已读取 PPS 能力" : L"当前电源未报告 PPS 支持";
                    continue;
                }
                if (result == 6) {
                    if (waitingPd && !pdQuerySent) {
                        device_.QueryPps();
                        pdQuerySent = true;
                        lastPdQuery = GetTickCount64();
                    }
                    if (waitingSetReply) {
                        gotSetReply = true;
                        std::lock_guard<std::mutex> lock(mutex_);
                        values_.ppsStatus = L"收到设置回复；正在核对实测电压…";
                    }
                    continue;
                }
                if (waitingPd && !pdQuerySent && GetTickCount64() - pdAt >= 700) {
                    device_.QueryPps();
                    pdQuerySent = true;
                    lastPdQuery = GetTickCount64();
                }
                if (waitingPd && pdQuerySent && GetTickCount64() - lastPdQuery >= 1000 &&
                    GetTickCount64() - pdAt < 4000) {
                    device_.QueryPps();
                    lastPdQuery = GetTickCount64();
                }
                if (waitingPd && GetTickCount64() - pdAt >= 4000) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    values_.pdStatus = L"PD 回读超时，状态未确认";
                    waitingPd = false;
                    setInFlight_.store(false);
                }
                if (receivedSample && !waitingPd && !setInFlight_.load() &&
                    GetTickCount64() - lastPdQuery >= 5000) {
                    device_.QueryPps();
                    lastPdQuery = GetTickCount64();
                }
                if (result != 1) { Sleep(2); continue; }
                uint32_t packetId = device_.PacketId();
                uint64_t gap = 0;
                bool duplicate = false, reverse = false;
                if (hasPrevious) {
                    uint32_t delta = packetId - previous; // Unsigned wrap is intentional.
                    if (delta == 0) duplicate = true;
                    else if (delta < 0x80000000u) gap = delta - 1;
                    else reverse = true;
                }
                hasPrevious = true;
                previous = packetId;
                std::array<Bucket, 8> buckets{};
                double voltageSum = 0, currentSum = 0, powerSum = 0;
                uint64_t offset = sampleOffset + std::min<uint64_t>(gap, 1000) * 800;
                for (int b = 0; b < 8; ++b) {
                    double vs = 0, is = 0;
                    double vMin = std::numeric_limits<double>::infinity();
                    double iMin = vMin, vMax = -vMin, iMax = -vMin;
                    double vpMin = INFINITY, ipMin = INFINITY;
                    for (int n = 0; n < 100; ++n) {
                        int index = b * 100 + n;
                        double v = device_.Voltage(index), i = device_.Current(index);
                        if (!std::isfinite(v) || !std::isfinite(i))
                            throw std::runtime_error("Non-finite sample value");
                        vs += v; is += i; powerSum += v * i;
                        vMin = std::min(vMin, v); vMax = std::max(vMax, v);
                        iMin = std::min(iMin, i); iMax = std::max(iMax, i);
                        if (v > 0) vpMin = std::min(vpMin, v);
                        if (i > 0) ipMin = std::min(ipMin, i);
                    }
                    buckets[b] = {(offset + b * 100 + 50) / 10000.0,
                        vs / 100, vMin, vMax, is / 100, iMin, iMax, vpMin, ipMin};
                    voltageSum += vs; currentSum += is;
                }
                sampleOffset = offset + 800;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    for (const auto& bucket : buckets) history_.push_back(bucket);
                    for (const auto& bucket : buckets) {
                        values_.peakVMin = std::min(values_.peakVMin, bucket.voltageMin);
                        values_.peakVMax = std::max(values_.peakVMax, bucket.voltageMax);
                        values_.peakIMin = std::min(values_.peakIMin, bucket.currentMin);
                        values_.peakIMax = std::max(values_.peakIMax, bucket.currentMax);
                    }
                    while (history_.size() > 6200) history_.pop_front();
                    means_.push_back({(sampleOffset - 400) / 10000.0,
                        voltageSum / 800, currentSum / 800, powerSum / 800});
                    while (means_.size() > 1000) means_.pop_front();
                    values_.voltage = voltageSum / 800;
                    values_.current = currentSum / 800;
                    values_.power = powerSum / 800;
                    values_.packets++;
                    values_.missing += gap;
                    if (duplicate) values_.duplicate++;
                    if (reverse) values_.reverse++;
                    if (waitingSetReply && GetTickCount64() - setAt >= 1200) {
                        const double target = targetVoltage / 1000.0;
                        const double measured = values_.voltage;
                        const bool reached = std::abs(measured - target) <= std::max(0.5, target * 0.08);
                        values_.ppsStatus = (gotSetReply ? L"设备已回复；" : L"设备未回复；") +
                            std::wstring(reached ? L"实测接近目标 " : L"未达到目标，实测 ") +
                            Number(measured) + L" V";
                        waitingSetReply = false;
                        setInFlight_.store(false);
                    }
                }
                if (setAt && !waitingSetReply && GetTickCount64() - setAt >= 1200) {
                    device_.QueryPps();
                    setAt = 0;
                }
            }
        } catch (const std::exception& ex) {
            SetStatus(L"错误：" + Widen(ex.what()));
        }
        try { device_.CloseConnection(); }
        catch (...) { SetStatus(L"关闭连接失败"); }
        setInFlight_.store(false);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (values_.status.rfind(L"错误：", 0) != 0 && values_.status != L"关闭连接失败")
                values_.status = L"已断开";
        }
        running_.store(false);
    }
};

class UnitScale {
    std::wstring symbol_;
    int index_;
    static constexpr std::array<double, 6> factors{1e-9, 1e-6, 1e-3, 1, 1e3, 1e6};
    static constexpr std::array<const wchar_t*, 6> prefixes{L"n", L"µ", L"m", L"", L"k", L"M"};
public:
    UnitScale(std::wstring symbol, int initial = 3) : symbol_(std::move(symbol)), index_(initial) {}
    void Update(double value) {
        double magnitude = std::abs(value);
        if (magnitude == 0) return;
        while (index_ < 5 && magnitude / factors[index_] > 1200) ++index_;
        while (index_ > 0 && magnitude / factors[index_] < 0.98) --index_;
    }
    double Convert(double value) const { return value / factors[index_]; }
    std::wstring Label() const { return std::wstring(prefixes[index_]) + symbol_; }
    std::wstring Format(double value, int precision = 4) const {
        std::wostringstream out;
        out << std::fixed << std::setprecision(precision) << Convert(value) << L' ' << Label();
        return out.str();
    }
};

void Text(HDC dc, HFONT font, COLORREF color, int x, int y, const std::wstring& text) {
    SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, x, y, text.c_str(), static_cast<int>(text.size()));
}
std::wstring Number(double value, int decimals) {
    std::wostringstream out;
    out << std::fixed << std::setprecision(decimals) << value;
    return out.str();
}
void Expand(double& low, double& high) {
    double pad = std::max((high - low) * 0.1, std::max(std::abs(low), std::abs(high)) * 0.01);
    pad = std::max(pad, 1e-9);
    low -= pad; high += pad;
}
int Y(double value, double low, double high, const RECT& box) {
    return box.bottom - static_cast<int>((value - low) / (high - low) * (box.bottom - box.top));
}

class App {
    HINSTANCE instance_;
    HWND window_ = nullptr, deviceBox_ = nullptr, refresh_ = nullptr;
    HWND connect_ = nullptr, disconnect_ = nullptr;
    HWND ppsQuery_ = nullptr, ppsApply_ = nullptr, ppsVoltage_ = nullptr;
    HWND ppsCurrent_ = nullptr, pdOn_ = nullptr, pdOff_ = nullptr;
    HWND displayBox_ = nullptr, axisBox_ = nullptr, axisApply_ = nullptr;
    HWND windowSlider_ = nullptr, refreshSlider_ = nullptr;
    HWND iMinEdit_ = nullptr, iMaxEdit_ = nullptr, vMinEdit_ = nullptr, vMaxEdit_ = nullptr;
    HFONT regular_ = nullptr, large_ = nullptr, bold_ = nullptr;
    Sampler sampler_;
    Snapshot current_;
    UnitScale voltageUnit_{L"V"}, currentUnit_{L"A", 2}, powerUnit_{L"W"};
    int seconds_ = 60, refreshHz_ = 10, displaySeconds_ = 0, axisMode_ = 0;
    double shownVoltage_ = 0, shownCurrent_ = 0, shownPower_ = 0;
    double manualIMin_ = 0, manualIMax_ = 2, manualVMin_ = 0, manualVMax_ = 6;
    double lastIMin_ = 0, lastIMax_ = 1, lastVMin_ = 0, lastVMax_ = 1;
    bool closing_ = false;
    uint64_t drawnPackets_ = UINT64_MAX;
    std::wstring drawnStatus_, drawnPdStatus_, drawnPpsStatus_;
public:
    explicit App(HINSTANCE instance) : instance_(instance) {
        regular_ = CreateFontW(-17, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
        large_ = CreateFontW(-29, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        bold_ = CreateFontW(-20, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    }
    ~App() { if (regular_) DeleteObject(regular_); if (large_) DeleteObject(large_); if (bold_) DeleteObject(bold_); }
    HWND Create(bool visible = true) {
        WNDCLASSW klass{};
        klass.lpfnWndProc = WindowProc;
        klass.hInstance = instance_;
        klass.lpszClassName = kClassName;
        klass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        klass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        if (!RegisterClassW(&klass)) throw std::runtime_error("Window class registration failed");
        // The live graph repaints often; keep the parent DC off native controls.
        window_ = CreateWindowExW(0, kClassName, L"IoT Power CC · C++ 样例",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT, 1280, 900, nullptr, nullptr, instance_, this);
        if (!window_) throw std::runtime_error("Window creation failed");
        if (visible) { ShowWindow(window_, SW_SHOW); UpdateWindow(window_); }
        return window_;
    }
private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
        App* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            auto create = reinterpret_cast<CREATESTRUCTW*>(lparam);
            app = static_cast<App*>(create->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
        return app ? app->Handle(hwnd, message, wparam, lparam) : DefWindowProcW(hwnd, message, wparam, lparam);
    }
    HWND Control(const wchar_t* klass, const wchar_t* title, DWORD style, int id) {
        HWND control = CreateWindowExW(0, klass, title, WS_CHILD | WS_VISIBLE | style,
            0, 0, 10, 10, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(regular_), TRUE);
        return control;
    }
    void PlaceControls() {
        if (!deviceBox_) return;
        RECT client{}; GetClientRect(window_, &client);
        int left = kSidebar + 78;
        MoveWindow(deviceBox_, 15, 368, 270, 240, TRUE);
        MoveWindow(refresh_, 15, 407, 72, 30, TRUE);
        MoveWindow(connect_, 95, 407, 72, 30, TRUE);
        MoveWindow(disconnect_, 175, 407, 70, 30, TRUE);
        MoveWindow(pdOn_, 15, 633, 128, 30, TRUE);
        MoveWindow(pdOff_, 157, 633, 128, 30, TRUE);
        MoveWindow(ppsVoltage_, 86, 699, 100, 26, TRUE);
        MoveWindow(ppsCurrent_, 86, 730, 100, 26, TRUE);
        MoveWindow(ppsQuery_, 15, 762, 115, 30, TRUE);
        MoveWindow(ppsApply_, 140, 762, 145, 30, TRUE);
        MoveWindow(displayBox_, left, 45, 170, 180, TRUE);
        MoveWindow(axisBox_, left + 184, 45, 190, 150, TRUE);
        MoveWindow(axisApply_, left + 387, 44, 110, 28, TRUE);
        MoveWindow(iMinEdit_, left, 100, 76, 25, TRUE);
        MoveWindow(iMaxEdit_, left + 115, 100, 76, 25, TRUE);
        MoveWindow(vMinEdit_, left + 230, 100, 76, 25, TRUE);
        MoveWindow(vMaxEdit_, left + 345, 100, 76, 25, TRUE);
        int sliderWidth = std::max(100, static_cast<int>(client.right) - left - 190);
        MoveWindow(windowSlider_, left + 150, client.bottom - 98, sliderWidth, 34, TRUE);
        MoveWindow(refreshSlider_, left + 150, client.bottom - 50, sliderWidth, 34, TRUE);
    }
    void InvalidateLiveData() {
        RECT client{};
        GetClientRect(window_, &client);
        const RECT readings{0, 50, kSidebar, 325};
        const RECT deviceStatus{0, 500, kSidebar, 630};
        const RECT ppsStatus{0, 792, kSidebar, client.bottom};
        const RECT plot{kSidebar, 130, client.right, client.bottom - 108};
        InvalidateRect(window_, &readings, FALSE);
        InvalidateRect(window_, &deviceStatus, FALSE);
        InvalidateRect(window_, &ppsStatus, FALSE);
        InvalidateRect(window_, &plot, FALSE);
    }
    void UpdatePpsControls() {
        auto enable = [](HWND control, bool value) {
            if (IsWindowEnabled(control) != static_cast<BOOL>(value)) EnableWindow(control, value);
        };
        bool connected = sampler_.Running();
        bool available = connected && current_.packets > 0 && current_.ppsValid && current_.pps.supported &&
            current_.pps.minVoltageMv > 0 && current_.pps.minVoltageMv <= current_.pps.maxVoltageMv &&
            current_.pps.minCurrentMa > 0 && current_.pps.minCurrentMa <= current_.pps.maxCurrentMa;
        bool busy = sampler_.ControlBusy();
        enable(pdOn_, connected && current_.packets > 0 && current_.ppsValid && !current_.pps.on && !busy);
        enable(pdOff_, connected && current_.packets > 0 && current_.ppsValid && current_.pps.on && !busy);
        enable(ppsQuery_, connected && !busy);
        bool ready = available && current_.pps.on && !busy;
        enable(ppsVoltage_, ready);
        enable(ppsCurrent_, ready);
        enable(ppsApply_, ready);
    }
    static bool ParseInput(HWND edit, unsigned& value) {
        wchar_t input[32]{};
        GetWindowTextW(edit, input, 32);
        if (!input[0]) return false;
        unsigned result = 0;
        for (const wchar_t* ch = input; *ch; ++ch) {
            if (*ch < L'0' || *ch > L'9' || result > 6553) return false;
            result = result * 10 + static_cast<unsigned>(*ch - L'0');
        }
        if (result > 65535) return false;
        value = result;
        return true;
    }
    static bool ParseReal(HWND edit, double& value) {
        wchar_t input[64]{};
        GetWindowTextW(edit, input, 64);
        wchar_t* end = nullptr;
        value = wcstod(input, &end);
        return input[0] && end && !*end && std::isfinite(value);
    }
    void ApplyManualAxis() {
        double il, ih, vl, vh;
        if (!ParseReal(iMinEdit_, il) || !ParseReal(iMaxEdit_, ih) ||
            !ParseReal(vMinEdit_, vl) || !ParseReal(vMaxEdit_, vh) ||
            il >= ih || vl >= vh) {
            MessageBoxW(window_, L"请输入有效的电流 A、电压 V 最小值和最大值。",
                L"纵轴范围", MB_OK | MB_ICONWARNING);
            return;
        }
        manualIMin_ = il; manualIMax_ = ih;
        manualVMin_ = vl; manualVMax_ = vh;
        InvalidateRect(window_, nullptr, FALSE);
    }
    void RefreshDevices() {
        try {
            SendMessageW(deviceBox_, CB_RESETCONTENT, 0, 0);
            auto ids = sampler_.Devices();
            for (const auto& id : ids) SendMessageW(deviceBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(id.c_str()));
            if (!ids.empty()) SendMessageW(deviceBox_, CB_SETCURSEL, 0, 0);
            current_.status = ids.empty() ? L"未找到设备" : L"等待连接";
        } catch (const std::exception& ex) { current_.status = L"枚举失败：" + Widen(ex.what()); }
        sampler_.NoteStatus(current_.status);
        InvalidateRect(window_, nullptr, FALSE);
    }
    void OnCommand(int id) {
        if (id == kRefresh && !sampler_.Running()) RefreshDevices();
        else if (id == kConnect && !sampler_.Running()) {
            int selected = static_cast<int>(SendMessageW(deviceBox_, CB_GETCURSEL, 0, 0));
            if (selected == CB_ERR) return;
            wchar_t name[256]{};
            SendMessageW(deviceBox_, CB_GETLBTEXT, selected, reinterpret_cast<LPARAM>(name));
            sampler_.Start(name);
            EnableWindow(deviceBox_, FALSE);
            EnableWindow(refresh_, FALSE);
            EnableWindow(connect_, FALSE);
            EnableWindow(disconnect_, TRUE);
        } else if (id == kDisconnect) {
            sampler_.Stop();
            EnableWindow(disconnect_, FALSE);
        } else if (id == kDisplay) {
            static constexpr int lengths[]{0, 1, 60, 5, 10, 30};
            int index = static_cast<int>(SendMessageW(displayBox_, CB_GETCURSEL, 0, 0));
            if (index >= 0 && index < 6) displaySeconds_ = lengths[index];
            InvalidateRect(window_, nullptr, FALSE);
        } else if (id == kAxis) {
            axisMode_ = static_cast<int>(SendMessageW(axisBox_, CB_GETCURSEL, 0, 0));
            EnableWindow(axisApply_, axisMode_ == 3);
            for (HWND edit : {iMinEdit_, iMaxEdit_, vMinEdit_, vMaxEdit_})
                EnableWindow(edit, axisMode_ == 3);
            InvalidateRect(window_, nullptr, FALSE);
        } else if (id == kAxisApply) {
            ApplyManualAxis();
        } else if (id == kPpsQuery) {
            if (sampler_.QueryPps()) current_.ppsStatus = L"正在查询 PPS 能力…";
        } else if (id == kPdOn || id == kPdOff) {
            bool on = id == kPdOn;
            const wchar_t* warning = on ?
                L"开启 PD 前请断开输出端所有设备。开启后输出电压可能改变。确认继续？" :
                L"关闭 PD 会中断输出。请确认输出端没有连接设备。确认继续？";
            if (MessageBoxW(window_, warning, on ? L"确认开启 PD" : L"确认关闭 PD",
                MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
            if (sampler_.SetPdEnabled(on)) {
                current_.pdStatus = on ? L"开启请求已排队" : L"关闭请求已排队";
                UpdatePpsControls();
                InvalidateRect(window_, nullptr, FALSE);
            }
        } else if (id == kPpsApply) {
            unsigned mv = 0, ma = 0;
            const PpsInfo& p = current_.pps;
            if (!ParseInput(ppsVoltage_, mv) || !ParseInput(ppsCurrent_, ma) ||
                mv < p.minVoltageMv || mv > p.maxVoltageMv ||
                ma < p.minCurrentMa || ma > p.maxCurrentMa) {
                MessageBoxW(window_, L"请输入设备报告范围内的整数 mV 和 mA。", L"PPS 范围", MB_OK | MB_ICONWARNING);
                return;
            }
            std::wstring message = L"向 CC 请求 " + Number(mv / 1000.0) + L" V / " + Number(ma / 1000.0) +
                L" A，保持输出开启。请确认 CC 当前位于 PPS 页面，输出端设备可承受该电压；电流限值需负载验证。";
            if (MessageBoxW(window_, message.c_str(), L"确认 PPS 调节", MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
            if (sampler_.SetPps(static_cast<std::uint16_t>(mv), static_cast<std::uint16_t>(ma)))
                current_.ppsStatus = L"设置请求已排队";
        }
    }
    void OnTimer() {
        bool running = sampler_.Running();
        current_ = sampler_.Read();
        UpdatePpsControls();
        shownVoltage_ = current_.voltage;
        shownCurrent_ = current_.current;
        shownPower_ = current_.power;
        if (displaySeconds_ > 0 && !current_.means.empty()) {
            const double latest = current_.means.back().seconds;
            double vs = 0, is = 0, ps = 0;
            int count = 0;
            for (auto it = current_.means.rbegin(); it != current_.means.rend(); ++it) {
                if (latest - it->seconds > displaySeconds_) break;
                vs += it->voltage; is += it->current; ps += it->power;
                ++count;
            }
            if (count) {
                shownVoltage_ = vs / count;
                shownCurrent_ = is / count;
                shownPower_ = ps / count;
            }
        }
        if (current_.packets) {
            voltageUnit_.Update(shownVoltage_);
            currentUnit_.Update(shownCurrent_);
            powerUnit_.Update(shownPower_);
        }
        if (!running && !IsWindowEnabled(connect_) && !closing_) {
            EnableWindow(deviceBox_, TRUE);
            EnableWindow(refresh_, TRUE);
            EnableWindow(connect_, TRUE);
            EnableWindow(disconnect_, FALSE);
        }
        if (closing_ && !running) { DestroyWindow(window_); return; }
        if (drawnPackets_ != current_.packets || drawnStatus_ != current_.status ||
            drawnPdStatus_ != current_.pdStatus || drawnPpsStatus_ != current_.ppsStatus) {
            drawnPackets_ = current_.packets;
            drawnStatus_ = current_.status;
            drawnPdStatus_ = current_.pdStatus;
            drawnPpsStatus_ = current_.ppsStatus;
            InvalidateLiveData();
        }
    }
    void DrawPlot(HDC dc, const RECT& client) {
        RECT box{kSidebar + 78, 145, client.right - 70, client.bottom - 145};
        if (box.right - box.left < 100 || box.bottom - box.top < 100) return;
        Text(dc, bold_, RGB(30, 45, 60), box.left, 16, L"电压 / 电流实时曲线");
        Text(dc, regular_, RGB(70, 80, 90), box.left, 76, L"I 最小 A       I 最大 A       V 最小 V       V 最大 V");
        Text(dc, regular_, RGB(70, 80, 90), box.left, client.bottom - 98,
            L"时间窗口 " + std::to_wstring(seconds_) + L" 秒");
        Text(dc, regular_, RGB(70, 80, 90), box.left, client.bottom - 50,
            L"图表刷新 " + std::to_wstring(refreshHz_) + L" 帧/秒");
        HPEN grid = CreatePen(PS_SOLID, 1, RGB(224, 228, 232));
        HPEN axis = CreatePen(PS_SOLID, 1, RGB(100, 115, 125));
        HPEN voltPen = CreatePen(PS_SOLID, 2, kBlue);
        HPEN currPen = CreatePen(PS_SOLID, 2, kGreen);
        auto line = [&](int x1, int y1, int x2, int y2) { MoveToEx(dc, x1, y1, nullptr); LineTo(dc, x2, y2); };
        double vLow = 0, vHigh = 1, iLow = 0, iHigh = 1;
        double vpLow = INFINITY, ipLow = INFINITY;
        size_t first = 0;
        double start = 0;
        if (!current_.history.empty()) {
            start = std::max(0.0, current_.history.back().seconds - seconds_);
            while (first < current_.history.size() && current_.history[first].seconds < start) ++first;
            vLow = iLow = std::numeric_limits<double>::infinity();
            vHigh = iHigh = -vLow;
            for (size_t n = first; n < current_.history.size(); ++n) {
                const auto& b = current_.history[n];
                vLow = std::min(vLow, b.voltageMin); vHigh = std::max(vHigh, b.voltageMax);
                iLow = std::min(iLow, b.currentMin); iHigh = std::max(iHigh, b.currentMax);
                vpLow = std::min(vpLow, b.voltagePositiveMin);
                ipLow = std::min(ipLow, b.currentPositiveMin);
            }
            if (first == current_.history.size()) { vLow = iLow = 0; vHigh = iHigh = 1; }
        }
        if (axisMode_ == 1 && std::isfinite(current_.peakVMin) &&
            std::isfinite(current_.peakIMin)) {
            vLow = current_.peakVMin; vHigh = current_.peakVMax;
            iLow = current_.peakIMin; iHigh = current_.peakIMax;
        } else if (axisMode_ == 3) {
            vLow = manualVMin_; vHigh = manualVMax_;
            iLow = manualIMin_; iHigh = manualIMax_;
        }
        const bool logarithmic = axisMode_ == 2;
        if (logarithmic) {
            vLow = std::isfinite(vpLow) ? std::log10(vpLow) : -3;
            iLow = std::isfinite(ipLow) ? std::log10(ipLow) : -3;
            vHigh = std::log10(std::max(vHigh, std::isfinite(vpLow) ? vpLow * 1.1 : 1.0));
            iHigh = std::log10(std::max(iHigh, std::isfinite(ipLow) ? ipLow * 1.1 : 1.0));
        }
        if (axisMode_ != 3) { Expand(vLow, vHigh); Expand(iLow, iHigh); }
        if (!logarithmic) {
            lastVMin_ = vLow; lastVMax_ = vHigh;
            lastIMin_ = iLow; lastIMax_ = iHigh;
        }
        auto vY = [&](double value) { return Y(logarithmic ? std::log10(value) : value, vLow, vHigh, box); };
        auto iY = [&](double value) { return Y(logarithmic ? std::log10(value) : value, iLow, iHigh, box); };
        SelectObject(dc, grid);
        for (int t = 0; t <= 5; ++t) {
            int y = box.top + t * (box.bottom - box.top) / 5;
            line(box.left, y, box.right, y);
            double iTick = iHigh - t * (iHigh - iLow) / 5;
            double vTick = vHigh - t * (vHigh - vLow) / 5;
            Text(dc, regular_, kGreen, box.left - 72, y - 9,
                Number(currentUnit_.Convert(logarithmic ? std::pow(10.0, iTick) : iTick)));
            Text(dc, regular_, kBlue, box.right + 6, y - 9,
                Number(voltageUnit_.Convert(logarithmic ? std::pow(10.0, vTick) : vTick)));
        }
        SelectObject(dc, axis);
        SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Rectangle(dc, box.left, box.top, box.right, box.bottom);
        Text(dc, regular_, kGreen, box.left - 72, box.bottom + 12, L"电流 " + currentUnit_.Label());
        Text(dc, regular_, kBlue, box.right - 80, box.bottom + 12, L"电压 " + voltageUnit_.Label());
        Text(dc, regular_, RGB(75, 85, 95), box.left + (box.right - box.left) / 2 - 35,
            box.bottom + 12, L"-" + std::to_wstring(seconds_) + L" 秒");
        if (current_.history.empty()) {
            Text(dc, bold_, RGB(90, 100, 110), box.left + 24, box.top + 25, L"等待采样数据");
        } else {
            struct Column { int x; double vs = 0, is = 0, vmin = INFINITY, vmax = -INFINITY,
                imin = INFINITY, imax = -INFINITY, vpmin = INFINITY, ipmin = INFINITY; int count = 0; };
            Column col{-1};
            int lastVx = -1, lastVy = 0, lastIx = -1, lastIy = 0;
            auto flush = [&] {
                if (!col.count) return;
                bool validV = !logarithmic || (std::isfinite(col.vpmin) && col.vmax > 0);
                bool validI = !logarithmic || (std::isfinite(col.ipmin) && col.imax > 0);
                SelectObject(dc, voltPen);
                if (validV) {
                    int vy = vY(logarithmic && col.vs <= 0 ? col.vpmin : col.vs / col.count);
                    line(col.x, vY(logarithmic ? col.vpmin : col.vmin), col.x, vY(col.vmax));
                    if (lastVx >= 0) line(lastVx, lastVy, col.x, vy);
                    lastVx = col.x; lastVy = vy;
                } else lastVx = -1;
                SelectObject(dc, currPen);
                if (validI) {
                    int iy = iY(logarithmic && col.is <= 0 ? col.ipmin : col.is / col.count);
                    line(col.x, iY(logarithmic ? col.ipmin : col.imin), col.x, iY(col.imax));
                    if (lastIx >= 0) line(lastIx, lastIy, col.x, iy);
                    lastIx = col.x; lastIy = iy;
                } else lastIx = -1;
            };
            for (size_t n = first; n < current_.history.size(); ++n) {
                const auto& b = current_.history[n];
                int x = box.left + static_cast<int>(std::clamp((b.seconds - start) / seconds_, 0.0, 1.0) * (box.right - box.left));
                if (x != col.x) { flush(); col = Column{x}; }
                col.vs += b.voltage; col.is += b.current; ++col.count;
                col.vmin = std::min(col.vmin, b.voltageMin); col.vmax = std::max(col.vmax, b.voltageMax);
                col.imin = std::min(col.imin, b.currentMin); col.imax = std::max(col.imax, b.currentMax);
                col.vpmin = std::min(col.vpmin, b.voltagePositiveMin);
                col.ipmin = std::min(col.ipmin, b.currentPositiveMin);
            }
            flush();
        }
        SelectObject(dc, GetStockObject(BLACK_PEN));
        DeleteObject(grid); DeleteObject(axis); DeleteObject(voltPen); DeleteObject(currPen);
    }
    void Paint(HWND hwnd) {
        PAINTSTRUCT paint{};
        HDC screen = BeginPaint(hwnd, &paint);
        RECT client{}; GetClientRect(hwnd, &client);
        HDC memory = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, std::max<LONG>(1, client.right), std::max<LONG>(1, client.bottom));
        HGDIOBJ previous = SelectObject(memory, bitmap);
        HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));
        HBRUSH sidebar = CreateSolidBrush(RGB(242, 243, 245));
        FillRect(memory, &client, white);
        RECT left{0, 0, kSidebar, client.bottom};
        FillRect(memory, &left, sidebar);
        Text(memory, bold_, RGB(25, 45, 65), 15, 15, L"IoT Power CC · C++");
        const wchar_t* readingMode[] = {L"瞬时值", L"1 秒平均", L"1 分钟平均", L"5 秒平均", L"10 秒平均", L"30 秒平均"};
        std::wstring suffix = L"（" + std::wstring(readingMode[static_cast<size_t>(std::clamp(
            static_cast<int>(SendMessageW(displayBox_, CB_GETCURSEL, 0, 0)), 0, 5))]) + L"）";
        Text(memory, regular_, RGB(65, 75, 85), 15, 54, L"电压" + suffix);
        Text(memory, large_, kBlue, 20, 82, current_.packets ? voltageUnit_.Format(shownVoltage_) : L"—");
        Text(memory, regular_, RGB(65, 75, 85), 15, 153, L"电流" + suffix);
        Text(memory, large_, kGreen, 20, 181, current_.packets ? currentUnit_.Format(shownCurrent_) : L"—");
        Text(memory, regular_, RGB(65, 75, 85), 15, 253, L"功率" + suffix + L"，估算");
        Text(memory, large_, RGB(170, 100, 0), 20, 281, current_.packets ? powerUnit_.Format(shownPower_) : L"—");
        Text(memory, regular_, RGB(75, 85, 95), 15, 333, L"功率不进入曲线图");
        Text(memory, regular_, RGB(55, 65, 75), 15, 348, L"设备");
        Text(memory, regular_, RGB(55, 65, 75), 15, 453, L"时间和刷新速度见图表下方");
        Text(memory, regular_, RGB(40, 65, 85), 15, 513, current_.status);
        Text(memory, regular_, RGB(70, 80, 90), 15, 543, L"包 " + std::to_wstring(current_.packets) +
            L"  ·  缺号 " + std::to_wstring(current_.missing));
        Text(memory, regular_, RGB(70, 80, 90), 15, 570, L"重复 " + std::to_wstring(current_.duplicate) +
            L"  ·  倒序 " + std::to_wstring(current_.reverse));
        Text(memory, bold_, RGB(30, 45, 60), 15, 585, L"PD 开关");
        Text(memory, regular_, RGB(55, 65, 75), 15, 609, current_.pdStatus);
        Text(memory, bold_, RGB(30, 45, 60), 15, 671, L"PPS 调节");
        Text(memory, regular_, RGB(55, 65, 75), 15, 700, L"电压 mV");
        Text(memory, regular_, RGB(55, 65, 75), 15, 731, L"电流 mA");
        std::wstring range = current_.ppsValid && current_.pps.supported ?
            L"范围 " + std::to_wstring(current_.pps.minVoltageMv) + L"–" +
                std::to_wstring(current_.pps.maxVoltageMv) + L" mV / " +
                std::to_wstring(current_.pps.minCurrentMa) + L"–" +
                std::to_wstring(current_.pps.maxCurrentMa) + L" mA" : L"尚未获得 PPS 可设范围";
        Text(memory, regular_, RGB(55, 65, 75), 15, 795, range);
        RECT statusBox{15, 817, kSidebar - 10, 858};
        SelectObject(memory, regular_);
        SetTextColor(memory, RGB(55, 65, 75));
        SetBkMode(memory, TRANSPARENT);
        DrawTextW(memory, current_.ppsStatus.c_str(), -1, &statusBox, DT_WORDBREAK | DT_NOPREFIX);
        DrawPlot(memory, client);
        BitBlt(screen, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, previous);
        DeleteObject(bitmap); DeleteDC(memory);
        DeleteObject(white); DeleteObject(sidebar);
        EndPaint(hwnd, &paint);
    }
    LRESULT Handle(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
        switch (message) {
        case WM_CREATE:
            window_ = hwnd;
            deviceBox_ = Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, kDevice);
            refresh_ = Control(L"BUTTON", L"刷新", BS_PUSHBUTTON, kRefresh);
            connect_ = Control(L"BUTTON", L"连接", BS_PUSHBUTTON, kConnect);
            disconnect_ = Control(L"BUTTON", L"断开", BS_PUSHBUTTON, kDisconnect);
            displayBox_ = Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST, kDisplay);
            axisBox_ = Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST, kAxis);
            axisApply_ = Control(L"BUTTON", L"应用范围", BS_PUSHBUTTON, kAxisApply);
            iMinEdit_ = Control(L"EDIT", L"0", WS_BORDER | ES_AUTOHSCROLL, kIMin);
            iMaxEdit_ = Control(L"EDIT", L"2", WS_BORDER | ES_AUTOHSCROLL, kIMax);
            vMinEdit_ = Control(L"EDIT", L"0", WS_BORDER | ES_AUTOHSCROLL, kVMin);
            vMaxEdit_ = Control(L"EDIT", L"6", WS_BORDER | ES_AUTOHSCROLL, kVMax);
            windowSlider_ = Control(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS, kWindowSlider);
            refreshSlider_ = Control(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS, kRefreshSlider);
            pdOn_ = Control(L"BUTTON", L"开启 PD", BS_PUSHBUTTON, kPdOn);
            pdOff_ = Control(L"BUTTON", L"关闭 PD", BS_PUSHBUTTON, kPdOff);
            ppsVoltage_ = Control(L"EDIT", L"5000", WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL, kPpsVoltage);
            ppsCurrent_ = Control(L"EDIT", L"200", WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL, kPpsCurrent);
            ppsQuery_ = Control(L"BUTTON", L"查询 PPS", BS_PUSHBUTTON, kPpsQuery);
            ppsApply_ = Control(L"BUTTON", L"应用 PPS 设定", BS_PUSHBUTTON, kPpsApply);
            EnableWindow(disconnect_, FALSE);
            for (const wchar_t* name : {L"瞬时值", L"1 秒平均", L"1 分钟平均",
                L"5 秒平均", L"10 秒平均", L"30 秒平均"})
                SendMessageW(displayBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
            SendMessageW(displayBox_, CB_SETCURSEL, 0, 0);
            for (const wchar_t* name : {L"自适应", L"连接峰值", L"对数坐标", L"手动固定"})
                SendMessageW(axisBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
            SendMessageW(axisBox_, CB_SETCURSEL, 0, 0);
            SendMessageW(windowSlider_, TBM_SETRANGE, TRUE, MAKELONG(10, 60));
            SendMessageW(windowSlider_, TBM_SETPOS, TRUE, 60);
            SendMessageW(refreshSlider_, TBM_SETRANGE, TRUE, MAKELONG(1, 20));
            SendMessageW(refreshSlider_, TBM_SETPOS, TRUE, 10);
            EnableWindow(axisApply_, FALSE);
            for (HWND edit : {iMinEdit_, iMaxEdit_, vMinEdit_, vMaxEdit_}) EnableWindow(edit, FALSE);
            PlaceControls();
            UpdatePpsControls();
            SetTimer(hwnd, 1, 100, nullptr);
            RefreshDevices();
            return 0;
        case WM_SIZE: PlaceControls(); InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_COMMAND:
            if (HIWORD(wparam) == BN_CLICKED || HIWORD(wparam) == CBN_SELCHANGE)
                OnCommand(LOWORD(wparam));
            return 0;
        case WM_TIMER: OnTimer(); return 0;
        case WM_HSCROLL:
            if (reinterpret_cast<HWND>(lparam) == windowSlider_) {
                seconds_ = static_cast<int>(SendMessageW(windowSlider_, TBM_GETPOS, 0, 0));
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (reinterpret_cast<HWND>(lparam) == refreshSlider_) {
                refreshHz_ = static_cast<int>(SendMessageW(refreshSlider_, TBM_GETPOS, 0, 0));
                SetTimer(hwnd, 1, std::max(50, 1000 / std::max(1, refreshHz_)), nullptr);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
            ScreenToClient(hwnd, &point);
            RECT client{}; GetClientRect(hwnd, &client);
            RECT plot{kSidebar + 78, 145, client.right - 70, client.bottom - 145};
            if (!PtInRect(&plot, point)) return DefWindowProcW(hwnd, message, wparam, lparam);
            int direction = GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? 1 : -1;
            if (GetKeyState('X') < 0) {
                seconds_ = std::clamp(seconds_ - direction, 10, 60);
                SendMessageW(windowSlider_, TBM_SETPOS, TRUE, seconds_);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (GetKeyState('Z') < 0 && !current_.history.empty() && axisMode_ != 2) {
                if (axisMode_ != 3) {
                    manualIMin_ = lastIMin_; manualIMax_ = lastIMax_;
                    manualVMin_ = lastVMin_; manualVMax_ = lastVMax_;
                }
                double factor = direction > 0 ? 0.8 : 1.25;
                auto zoom = [&](double& low, double& high) {
                    double middle = (low + high) / 2;
                    double half = (high - low) * factor / 2;
                    low = middle - half; high = middle + half;
                };
                zoom(manualIMin_, manualIMax_);
                zoom(manualVMin_, manualVMax_);
                SetWindowTextW(iMinEdit_, Number(manualIMin_, 6).c_str());
                SetWindowTextW(iMaxEdit_, Number(manualIMax_, 6).c_str());
                SetWindowTextW(vMinEdit_, Number(manualVMin_, 6).c_str());
                SetWindowTextW(vMaxEdit_, Number(manualVMax_, 6).c_str());
                axisMode_ = 3;
                SendMessageW(axisBox_, CB_SETCURSEL, 3, 0);
                EnableWindow(axisApply_, TRUE);
                for (HWND edit : {iMinEdit_, iMaxEdit_, vMinEdit_, vMaxEdit_}) EnableWindow(edit, TRUE);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            return DefWindowProcW(hwnd, message, wparam, lparam);
        }
        case WM_PAINT: Paint(hwnd); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = {1020, 900}; return 0;
        case WM_CLOSE:
            if (sampler_.Running()) { closing_ = true; sampler_.Stop(); return 0; }
            DestroyWindow(hwnd); return 0;
        case WM_DESTROY: KillTimer(hwnd, 1); PostQuitMessage(0); return 0;
        default: return DefWindowProcW(hwnd, message, wparam, lparam);
        }
    }
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    std::wstring command = GetCommandLineW();
    bool selfTest = command.find(L"--self-test") != std::wstring::npos;
    bool uiSelfTest = command.find(L"--ui-self-test") != std::wstring::npos;
    bool deviceSelfTest = command.find(L"--device-self-test") != std::wstring::npos;
    try {
        INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX), ICC_BAR_CLASSES};
        InitCommonControlsEx(&controls);
        if (deviceSelfTest) {
            Sampler sampler;
            auto devices = sampler.Devices();
            if (devices.empty()) return 5;
            sampler.Start(devices.front());
            Snapshot result;
            ULONGLONG deadline = GetTickCount64() + 6000;
            do {
                Sleep(100);
                result = sampler.Read();
            } while (result.packets < 20 && sampler.Running() && GetTickCount64() < deadline);
            sampler.Stop();
            return result.packets >= 20 && result.missing == 0 &&
                result.duplicate == 0 && result.reverse == 0 &&
                std::isfinite(result.voltage) && std::isfinite(result.current) &&
                result.voltage > 0 ? 0 : 6;
        }
        if (selfTest) {
            Device device;
            UnitScale current(L"A", 2);
            current.Update(0.9932572);
            if (current.Label() != L"mA" || std::abs(current.Convert(0.9932572) - 993.2572) > 1e-6 ||
                std::abs(4.8438 * 0.9932572 - 4.811139) > 1e-5)
                return 2;
            current.Update(1.201);
            if (current.Label() != L"A") return 3;
            current.Update(0.979);
            return current.Label() == L"mA" ? 0 : 4;
        }
        SetProcessDPIAware();
        App app(instance);
        HWND window = app.Create(!uiSelfTest);
        if (uiSelfTest) PostMessageW(window, WM_CLOSE, 0, 0);
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return static_cast<int>(message.wParam);
    } catch (const std::exception& ex) {
        if (!selfTest && !uiSelfTest) {
            std::wstring error = Widen(ex.what());
            MessageBoxW(nullptr, error.c_str(), L"IoT Power CC · C++ 样例", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}
