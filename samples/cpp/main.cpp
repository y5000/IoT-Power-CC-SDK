#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace {

constexpr wchar_t kClassName[] = L"IoTPowerCppSampleWindow";
constexpr wchar_t kExpectedHash[] = L"B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562";
constexpr int kDevice = 101, kRefresh = 102, kConnect = 103, kDisconnect = 104, kWindow = 105;
constexpr int kSidebar = 260;
constexpr COLORREF kBlue = RGB(0, 105, 170), kGreen = RGB(0, 145, 95);

std::wstring Widen(const std::string& text) {
    if (text.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), len);
    return result;
}

std::string NarrowAscii(const std::wstring& text) {
    std::string result;
    result.reserve(text.size());
    for (wchar_t ch : text) {
        if (ch == 0 || ch > 127) throw std::runtime_error("Device ID is not ASCII");
        result.push_back(static_cast<char>(ch));
    }
    return result;
}

std::wstring Sha256(const fs::path& path) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::vector<BYTE> object, digest;
    auto cleanup = [&] {
        if (hash) BCryptDestroyHash(hash);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    };
    try {
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
            throw std::runtime_error("SHA256 provider unavailable");
        DWORD objectLength = 0, digestLength = 0, read = 0;
        if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
                sizeof(objectLength), &read, 0) < 0 ||
            BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&digestLength),
                sizeof(digestLength), &read, 0) < 0)
            throw std::runtime_error("SHA256 properties unavailable");
        object.resize(objectLength);
        digest.resize(digestLength);
        if (BCryptCreateHash(algorithm, &hash, object.data(), objectLength, nullptr, 0, 0) < 0)
            throw std::runtime_error("SHA256 initialization failed");
        std::ifstream file(path, std::ios::binary);
        if (!file) throw std::runtime_error("Cannot read iot_parser.dll");
        std::array<char, 65536> buffer{};
        while (file.read(buffer.data(), buffer.size()) || file.gcount() > 0) {
            if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()),
                    static_cast<ULONG>(file.gcount()), 0) < 0)
                throw std::runtime_error("SHA256 update failed");
        }
        if (file.bad() || BCryptFinishHash(hash, digest.data(), digestLength, 0) < 0)
            throw std::runtime_error("SHA256 file read failed");
        std::wostringstream out;
        out << std::uppercase << std::hex << std::setfill(L'0');
        for (BYTE byte : digest) out << std::setw(2) << static_cast<int>(byte);
        cleanup();
        return out.str();
    } catch (...) { cleanup(); throw; }
}

fs::path FindDll() {
    wchar_t exe[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) throw std::runtime_error("Cannot locate executable");
    for (fs::path dir : {fs::current_path(), fs::path(exe).parent_path()}) {
        while (!dir.empty()) {
            fs::path candidate = dir / L"IOTPower3.0.0.0" / L"iot_parser.dll";
            if (fs::exists(candidate)) return fs::absolute(candidate);
            fs::path parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }
    throw std::runtime_error("IOTPower3.0.0.0/iot_parser.dll not found under project root");
}

class Device {
    using List = const char* (*)();
    using Open = uint8_t (*)(const char*, size_t);
    using Initial = void (*)();
    using Parse = uint8_t (*)();
    using Sample = double (*)(int32_t);
    using PackId = uint32_t (*)();
    using Close = void (*)();
    HMODULE library_ = nullptr;
    List list_ = nullptr;
    Open open_ = nullptr;
    Initial initial_ = nullptr;
    Parse parse_ = nullptr;
    Sample voltage_ = nullptr, current_ = nullptr;
    PackId packId_ = nullptr;
    Close close_ = nullptr;
    bool opened_ = false;

    template<class T> T Bind(const char* name) {
        auto symbol = GetProcAddress(library_, name);
        if (!symbol) throw std::runtime_error(std::string("DLL export missing: ") + name);
        return reinterpret_cast<T>(symbol);
    }
public:
    Device() {
        fs::path path = FindDll();
        if (Sha256(path) != kExpectedHash) throw std::runtime_error("iot_parser.dll SHA256 mismatch");
        library_ = LoadLibraryExW(path.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!library_) throw std::runtime_error("Cannot load verified iot_parser.dll");
        try {
            list_ = Bind<List>("iot_usb_get_devices");
            open_ = Bind<Open>("iot_uart_open_usb");
            initial_ = Bind<Initial>("iot_uart_send_initial");
            parse_ = Bind<Parse>("iot_parse");
            voltage_ = Bind<Sample>("iot_get_voltage");
            current_ = Bind<Sample>("iot_get_current");
            packId_ = Bind<PackId>("iot_get_pack_id");
            close_ = Bind<Close>("iot_uart_request_close");
        } catch (...) { FreeLibrary(library_); throw; }
    }
    ~Device() { if (opened_) CloseConnection(); if (library_) FreeLibrary(library_); }
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    std::vector<std::wstring> Devices() {
        const char* source = list_();
        std::vector<std::wstring> result;
        if (!source) return result;
        std::stringstream input(source);
        std::string part;
        while (std::getline(input, part, ',')) {
            auto first = part.find_first_not_of(" \t\r\n");
            auto last = part.find_last_not_of(" \t\r\n");
            if (first != std::string::npos) result.push_back(Widen(part.substr(first, last - first + 1)));
        }
        // The 3.0.0.0 DLL does not export a matching function to free source.
        return result;
    }
    void OpenConnection(const std::wstring& id) {
        std::string ascii = NarrowAscii(id);
        if (ascii.empty() || open_(ascii.data(), ascii.size()) != 1)
            throw std::runtime_error("USB open failed");
        opened_ = true;
        initial_();
    }
    uint8_t ParseNext() { return parse_(); }
    uint32_t PacketId() { return packId_(); }
    double Voltage(int index) { return voltage_(index); }
    double Current(int index) { return current_(index) / 1000.0; } // Tested CC DLL value is mA.
    void CloseConnection() { if (opened_) { close_(); opened_ = false; } }
};

struct Bucket {
    double seconds, voltage, voltageMin, voltageMax, current, currentMin, currentMax;
};
struct Snapshot {
    std::vector<Bucket> history;
    double voltage = 0, current = 0, power = 0;
    uint64_t packets = 0, missing = 0, duplicate = 0, reverse = 0;
    std::wstring status = L"等待连接";
};

class Sampler {
    Device device_;
    std::thread worker_;
    std::mutex mutex_;
    std::deque<Bucket> history_;
    Snapshot values_;
    std::atomic<bool> stop_{false}, running_{false};
public:
    ~Sampler() { Stop(); if (worker_.joinable()) worker_.join(); }
    bool Running() const { return running_.load(); }
    void Stop() { stop_.store(true); }
    std::vector<std::wstring> Devices() { return device_.Devices(); }
    void NoteStatus(const std::wstring& value) { SetStatus(value); }
    Snapshot Read() {
        std::lock_guard<std::mutex> lock(mutex_);
        Snapshot copy = values_;
        copy.history.assign(history_.begin(), history_.end());
        return copy;
    }
    void Start(const std::wstring& id) {
        if (Running()) return;
        if (worker_.joinable()) worker_.join();
        stop_.store(false);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            history_.clear();
            values_ = {};
            values_.status = L"正在连接 " + id;
        }
        running_.store(true);
        worker_ = std::thread([this, id] { Capture(id); });
    }
private:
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
            SetStatus(L"正在采集 " + id);
            while (!stop_.load()) {
                uint8_t result = device_.ParseNext();
                if (result == 255) throw std::runtime_error("Device disconnected (iot_parse=255)");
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
                    for (int n = 0; n < 100; ++n) {
                        int index = b * 100 + n;
                        double v = device_.Voltage(index), i = device_.Current(index);
                        if (!std::isfinite(v) || !std::isfinite(i))
                            throw std::runtime_error("Non-finite sample value");
                        vs += v; is += i; powerSum += v * i;
                        vMin = std::min(vMin, v); vMax = std::max(vMax, v);
                        iMin = std::min(iMin, i); iMax = std::max(iMax, i);
                    }
                    buckets[b] = {(offset + b * 100 + 50) / 10000.0,
                        vs / 100, vMin, vMax, is / 100, iMin, iMax};
                    voltageSum += vs; currentSum += is;
                }
                sampleOffset = offset + 800;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    for (const auto& bucket : buckets) history_.push_back(bucket);
                    while (history_.size() > 6200) history_.pop_front();
                    values_.voltage = voltageSum / 800;
                    values_.current = currentSum / 800;
                    values_.power = powerSum / 800;
                    values_.packets++;
                    values_.missing += gap;
                    if (duplicate) values_.duplicate++;
                    if (reverse) values_.reverse++;
                }
            }
        } catch (const std::exception& ex) {
            SetStatus(L"错误：" + Widen(ex.what()));
        }
        try { device_.CloseConnection(); }
        catch (...) { SetStatus(L"关闭连接失败"); }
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
std::wstring Number(double value, int decimals = 2) {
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
    HWND connect_ = nullptr, disconnect_ = nullptr, timeBox_ = nullptr;
    HFONT regular_ = nullptr, large_ = nullptr, bold_ = nullptr;
    Sampler sampler_;
    Snapshot current_;
    UnitScale voltageUnit_{L"V"}, currentUnit_{L"A", 2}, powerUnit_{L"W"};
    int seconds_ = 10;
    bool closing_ = false;
    uint64_t drawnPackets_ = UINT64_MAX;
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
        window_ = CreateWindowExW(0, kClassName, L"IoT Power CC · C++ 样例", WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT, CW_USEDEFAULT, 1180, 730, nullptr, nullptr, instance_, this);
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
        MoveWindow(deviceBox_, 15, 368, 230, 240, TRUE);
        MoveWindow(refresh_, 15, 407, 72, 30, TRUE);
        MoveWindow(connect_, 95, 407, 72, 30, TRUE);
        MoveWindow(disconnect_, 175, 407, 70, 30, TRUE);
        MoveWindow(timeBox_, 15, 477, 230, 120, TRUE);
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
        } else if (id == kWindow) {
            int index = static_cast<int>(SendMessageW(timeBox_, CB_GETCURSEL, 0, 0));
            seconds_ = index == 1 ? 30 : index == 2 ? 60 : 10;
            InvalidateRect(window_, nullptr, FALSE);
        }
    }
    void OnTimer() {
        bool running = sampler_.Running();
        current_ = sampler_.Read();
        if (current_.packets) {
            voltageUnit_.Update(current_.voltage);
            currentUnit_.Update(current_.current);
            powerUnit_.Update(current_.power);
        }
        if (!running && !IsWindowEnabled(connect_) && !closing_) {
            EnableWindow(deviceBox_, TRUE);
            EnableWindow(refresh_, TRUE);
            EnableWindow(connect_, TRUE);
            EnableWindow(disconnect_, FALSE);
        }
        if (closing_ && !running) { DestroyWindow(window_); return; }
        if (drawnPackets_ != current_.packets || !running) {
            drawnPackets_ = current_.packets;
            InvalidateRect(window_, nullptr, FALSE);
        }
    }
    void DrawPlot(HDC dc, const RECT& client) {
        RECT box{kSidebar + 78, 68, client.right - 70, client.bottom - 76};
        if (box.right - box.left < 100 || box.bottom - box.top < 100) return;
        Text(dc, bold_, RGB(30, 45, 60), box.left, 16, L"电压 / 电流实时曲线");
        HPEN grid = CreatePen(PS_SOLID, 1, RGB(224, 228, 232));
        HPEN axis = CreatePen(PS_SOLID, 1, RGB(100, 115, 125));
        HPEN voltPen = CreatePen(PS_SOLID, 2, kBlue);
        HPEN currPen = CreatePen(PS_SOLID, 2, kGreen);
        auto line = [&](int x1, int y1, int x2, int y2) { MoveToEx(dc, x1, y1, nullptr); LineTo(dc, x2, y2); };
        double vLow = 0, vHigh = 1, iLow = 0, iHigh = 1;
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
            }
            if (first == current_.history.size()) { vLow = iLow = 0; vHigh = iHigh = 1; }
        }
        Expand(vLow, vHigh); Expand(iLow, iHigh);
        SelectObject(dc, grid);
        for (int t = 0; t <= 5; ++t) {
            int y = box.top + t * (box.bottom - box.top) / 5;
            line(box.left, y, box.right, y);
            Text(dc, regular_, kGreen, box.left - 72, y - 9,
                Number(currentUnit_.Convert(iHigh - t * (iHigh - iLow) / 5)));
            Text(dc, regular_, kBlue, box.right + 6, y - 9,
                Number(voltageUnit_.Convert(vHigh - t * (vHigh - vLow) / 5)));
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
                imin = INFINITY, imax = -INFINITY; int count = 0; };
            Column col{-1};
            int lastVx = -1, lastVy = 0, lastIx = -1, lastIy = 0;
            auto flush = [&] {
                if (!col.count) return;
                int vy = Y(col.vs / col.count, vLow, vHigh, box);
                int iy = Y(col.is / col.count, iLow, iHigh, box);
                SelectObject(dc, voltPen);
                line(col.x, Y(col.vmin, vLow, vHigh, box), col.x, Y(col.vmax, vLow, vHigh, box));
                if (lastVx >= 0) line(lastVx, lastVy, col.x, vy);
                SelectObject(dc, currPen);
                line(col.x, Y(col.imin, iLow, iHigh, box), col.x, Y(col.imax, iLow, iHigh, box));
                if (lastIx >= 0) line(lastIx, lastIy, col.x, iy);
                lastVx = lastIx = col.x; lastVy = vy; lastIy = iy;
            };
            for (size_t n = first; n < current_.history.size(); ++n) {
                const auto& b = current_.history[n];
                int x = box.left + static_cast<int>(std::clamp((b.seconds - start) / seconds_, 0.0, 1.0) * (box.right - box.left));
                if (x != col.x) { flush(); col = Column{x}; }
                col.vs += b.voltage; col.is += b.current; ++col.count;
                col.vmin = std::min(col.vmin, b.voltageMin); col.vmax = std::max(col.vmax, b.voltageMax);
                col.imin = std::min(col.imin, b.currentMin); col.imax = std::max(col.imax, b.currentMax);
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
        Text(memory, regular_, RGB(65, 75, 85), 15, 54, L"电压（包均值）");
        Text(memory, large_, kBlue, 20, 82, current_.packets ? voltageUnit_.Format(current_.voltage) : L"—");
        Text(memory, regular_, RGB(65, 75, 85), 15, 153, L"电流（包均值）");
        Text(memory, large_, kGreen, 20, 181, current_.packets ? currentUnit_.Format(current_.current) : L"—");
        Text(memory, regular_, RGB(65, 75, 85), 15, 253, L"功率（包均值，估算）");
        Text(memory, large_, RGB(170, 100, 0), 20, 281, current_.packets ? powerUnit_.Format(current_.power) : L"—");
        Text(memory, regular_, RGB(75, 85, 95), 15, 333, L"功率不进入曲线图");
        Text(memory, regular_, RGB(55, 65, 75), 15, 348, L"设备");
        Text(memory, regular_, RGB(55, 65, 75), 15, 453, L"时间窗口");
        Text(memory, regular_, RGB(40, 65, 85), 15, 513, current_.status);
        Text(memory, regular_, RGB(70, 80, 90), 15, 543, L"包 " + std::to_wstring(current_.packets) +
            L"  ·  缺号 " + std::to_wstring(current_.missing));
        Text(memory, regular_, RGB(70, 80, 90), 15, 570, L"重复 " + std::to_wstring(current_.duplicate) +
            L"  ·  倒序 " + std::to_wstring(current_.reverse));
        Text(memory, regular_, RGB(90, 95, 100), 15, 608, L"单位按 980 / 1200 自动切换");
        Text(memory, regular_, RGB(90, 95, 100), 15, 633, L"DLL 电流原值按 mA 处理");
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
            timeBox_ = Control(L"COMBOBOX", L"", CBS_DROPDOWNLIST, kWindow);
            EnableWindow(disconnect_, FALSE);
            for (const wchar_t* text : {L"10 秒", L"30 秒", L"60 秒"})
                SendMessageW(timeBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
            SendMessageW(timeBox_, CB_SETCURSEL, 0, 0);
            PlaceControls();
            SetTimer(hwnd, 1, 100, nullptr);
            RefreshDevices();
            return 0;
        case WM_SIZE: InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_COMMAND:
            if (HIWORD(wparam) == BN_CLICKED || HIWORD(wparam) == CBN_SELCHANGE)
                OnCommand(LOWORD(wparam));
            return 0;
        case WM_TIMER: OnTimer(); return 0;
        case WM_PAINT: Paint(hwnd); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = {900, 560}; return 0;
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
    try {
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
