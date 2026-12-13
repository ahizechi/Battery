// BatteryHub - tray app showing the battery level of wireless mice, headsets and Bluetooth devices.
#include <windows.h>
#include <shellapi.h>
#include <dbt.h>
#include <initguid.h>
#include <hidclass.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "device_aliases.h"
#include "alert_rules.h"
#include "devices.h"
#include "hardware.h"
#include "hardware_model.h"
#include "i18n.h"
#include "json_output.h"
#include "labels.h"
#include "charge_level.h"
#include "flyout.h"
#include "widget.h"
#include "update_win.h"
#include "update_apply.h"

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_RESULTS = WM_APP + 2;
constexpr UINT WM_WIDGET_CLICK = WM_APP + 3;
constexpr UINT_PTR TIMER_DEBOUNCE = 1;
constexpr UINT_PTR TIMER_WIDGET = 2;
constexpr UINT_PTR TIMER_ALERT_ICON = 3;
constexpr UINT_PTR TIMER_HARDWARE = 4;
// "Refresh every" choices for the hardware readings, in seconds; the longest (cheapest) is the default.
constexpr UINT HARDWARE_SECONDS[] = { 1, 2, 5 };
constexpr UINT HARDWARE_DEFAULT_SECONDS = 5;
// GUID_CONSOLE_DISPLAY_STATE (winnt.h), spelled out so no import library is needed for it.
const GUID kDisplayStateGuid = { 0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 } };
// "Check battery every" choices in seconds; 60 is the default. A poll resets an awake device's sleep timer,
// so a device only sleeps if its timer is shorter than the interval.
constexpr DWORD POLL_SECONDS[] = { 30, 60, 120, 300, 600, 900, 1800, 3600 };
constexpr UINT PLACEHOLDER_ID = 1;
constexpr UINT ALERT_ICON_ID = 2;

const wchar_t* kAppName = L"BatteryHub";
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValue = L"WirelessBattery";

const wchar_t* kSettingsKey = L"Software\\WirelessBattery";

HINSTANCE g_inst;
HWND g_hwnd;
HANDLE g_refreshEvt, g_stopEvt, g_worker;
UINT g_taskbarCreatedMsg;
bool g_lightTaskbar;
bool g_wantWidget = true;      // user's choice: taskbar widget (default) or tray icons
bool g_useWidget = false;      // what is actually shown right now
bool g_hideLastKnown = false;  // hide (last known) / asleep devices from taskbar and tray
bool g_showDisconnectedDevices = false;  // opt-in, explicit driver-reported offline devices only
std::wstring g_widgetMonitor = L"all";  // which taskbars show the widget: "all", "main" or one monitor id
bool g_widgetBackground = false;  // draw a plate behind the taskbar text (transparent taskbar themes)
bool g_stacked = false;      // icon above the percentage (menu option)
bool g_brandColors = false;  // off by default; known brands get their color (Razer green, Logitech blue, ...)
bool g_showCharging = true;  // green level bar on the taskbar and the blue tray bar while charging (menu option)
unsigned g_hardwareMask = 0;  // hardware readings after the batteries (taskbar widget only); off by default
UINT g_hardwareSeconds = HARDWARE_DEFAULT_SECONDS;
bool g_displayOn = true;  // hardware readings pause while the display is off (Windows tells us)
hardware::Readings g_hardware;                     // latest values; -1 = not shown
bool g_hardwareTimer = false;
std::atomic<DWORD> g_pollIntervalMs{ 60 * 1000 };  // set from the menu, read by the worker thread

struct TrayEntry {
    UINT uid = 0;
    DeviceStatus st;
    int lastPct = -1;        // last known percentage, kept while the device sleeps
    ULONGLONG lastSeen = 0;
    bool added = false;
    bool lowWarned = false;
    HICON icon = nullptr;
};
std::map<std::wstring, TrayEntry> g_entries;
std::map<std::wstring, alerts::Latch> g_alertLatches;  // survive transient removal of a device
// Voltage-based devices only: kept after a device drops off (a headset that ran flat), so a charge
// after it starts from its last level on battery.
std::map<std::wstring, charge_level::State> g_chargeLevels;
bool g_alertIconAdded = false;  // short-lived tray icon for widget-mode notifications
bool g_placeholder = false;
HICON g_placeholderIcon = nullptr;

// User-supplied names are presentation-only, keyed by stable DeviceStatus.key.
// Driver identity, HID polling, brand detection and device diagnostics are unchanged.
aliases::AliasMap g_aliases;

std::wstring DisplayName(const TrayEntry& e) {
    return aliases::DisplayName(g_aliases, e.st.key, e.st.name);
}

void LoadAliases() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceAliases", RRF_RT_REG_MULTI_SZ,
                     nullptr, nullptr, &size) != ERROR_SUCCESS) return;
    if (size < 2 * sizeof(wchar_t) || size > 128 * 1024 || size % sizeof(wchar_t)) return;
    std::vector<wchar_t> data(size / sizeof(wchar_t), 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceAliases", RRF_RT_REG_MULTI_SZ,
                     nullptr, data.data(), &size) == ERROR_SUCCESS)
        g_aliases = aliases::Decode(data.data(), size / sizeof(wchar_t));
}

void SaveAliases() {
    auto data = aliases::Encode(g_aliases);
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceAliases", REG_MULTI_SZ,
                    data.data(), (DWORD)(data.size() * sizeof(wchar_t)));
}

// ---- helpers ----------------------------------------------------------------------------------

UINT StableId(const std::wstring& key) {
    UINT h = 2166136261u;
    for (wchar_t c : key) { h ^= c; h *= 16777619u; }
    return (h & 0x7FFFFFFF) | 0x100;
}

bool ReadLightTaskbar() {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
        return v != 0;
    return false;
}

// Dark or light common controls for the app (the strip's tooltip), following the taskbar.
void ApplyAppTheme(bool light) {
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static auto setMode = ux ? (SetPreferredAppModeFn)GetProcAddress(ux, MAKEINTRESOURCEA(135)) : nullptr;
    static auto flush = ux ? (FlushMenuThemesFn)GetProcAddress(ux, MAKEINTRESOURCEA(136)) : nullptr;
    if (setMode) setMode(light ? 3 : 2);
    if (flush) flush();
}

std::wstring ExePath() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return p;
}

// Devices the user chose to hide (by key), stored as a REG_MULTI_SZ.
std::set<std::wstring> g_hidden;

void LoadHidden() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) g_hidden.insert(p);
}

void SaveHidden() {
    std::wstring multi;
    for (const auto& k : g_hidden) { multi += k; multi.push_back(L'\0'); }
    multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", REG_MULTI_SZ, multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

bool IsHidden(const std::wstring& key) { return g_hidden.count(key) != 0; }

// A hidden HID device is not read at all: its USB ids go into PollOptions::skip, so no driver opens it.
// Its ids and name are kept (REG_MULTI_SZ "PausedDevices", "key\tVID:PID\tname" per line) so it stays in
// the menu, ready to be shown again, across restarts. A device that shares its receiver with a shown one
// (two devices on one Logitech receiver) is still read, since skipping the receiver would stop both.
struct PausedDevice {
    USHORT vid = 0, pid = 0;
    std::wstring name;
};
std::map<std::wstring, PausedDevice> g_paused;
std::set<std::wstring> g_skipped;  // keys of hidden devices the poll skips right now

void LoadPaused() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"PausedDevices", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"PausedDevices", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
        std::wstring line = p;
        size_t t1 = line.find(L'\t'), t2 = t1 == std::wstring::npos ? t1 : line.find(L'\t', t1 + 1);
        if (t2 == std::wstring::npos || t1 == 0) continue;
        PausedDevice d;
        d.vid = (USHORT)wcstoul(line.c_str() + t1 + 1, nullptr, 16);
        size_t colon = line.find(L':', t1 + 1);
        if (colon == std::wstring::npos || colon > t2) continue;
        d.pid = (USHORT)wcstoul(line.c_str() + colon + 1, nullptr, 16);
        d.name = line.substr(t2 + 1);
        std::wstring key = line.substr(0, t1);
        if (d.vid && d.pid && IsHidden(key)) g_paused[key] = d;
    }
}

void SavePaused() {
    std::wstring multi;
    for (const auto& [key, d] : g_paused) {
        wchar_t ids[16];
        swprintf(ids, 16, L"%04X:%04X", d.vid, d.pid);
        multi += key + L"\t" + ids + L"\t" + d.name;
        multi.push_back(L'\0');
    }
    multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"PausedDevices", REG_MULTI_SZ, multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

// Sources in Settings: a source that is off is never touched (see PollOptions).
bool g_readBluetooth = true, g_readXInput = true;
SRWLOCK g_optionsLock = SRWLOCK_INIT;
PollOptions g_pollOptions;  // guarded by g_optionsLock; copied by the worker before every poll

// The user's left-to-right order (device keys), stored as a REG_MULTI_SZ. Devices not in it follow
// in the default order (by type, then name).
std::vector<std::wstring> g_order;

void LoadOrder() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) g_order.push_back(p);
}

void SaveOrder() {
    if (g_order.size() > 64) g_order.resize(64);  // forget long-gone devices
    std::wstring multi;
    for (const auto& k : g_order) { multi += k; multi.push_back(L'\0'); }
    multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", REG_MULTI_SZ, multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

bool IsEntryHidden(const TrayEntry& e) {
    if (IsHidden(e.st.key)) return true;
    // An explicitly offline device is not just a stale battery reading.
    if (g_showDisconnectedDevices && !e.st.connected) return false;
    return g_hideLastKnown && (e.st.asleep || (e.st.percent < 0 && e.lastPct >= 0));
}

bool LoadBoolSetting(const wchar_t* name, bool defaultVal) {
    DWORD v = defaultVal ? 1 : 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v != 0;
}

// The sources switched on in the menu; --list and --json read only these too.
PollOptions SavedSources() {
    PollOptions o;
    o.bluetooth = LoadBoolSetting(L"ReadBluetooth", true);
    o.xinput = LoadBoolSetting(L"ReadXInput", true);
    return o;
}

void SaveBoolSetting(const wchar_t* name, bool on) {
    DWORD v = on ? 1 : 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_DWORD, &v, sizeof(v));
}

// A REG_MULTI_SZ with one "device-key<TAB>threshold" entry per override.
// Threshold -1 disables alerts; a missing key uses the default 15%.
std::map<std::wstring, int> g_alertOverrides;

void LoadAlertThresholds() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"AlertThresholds", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size < 2 * sizeof(wchar_t) || size > 128 * 1024) return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 2, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"AlertThresholds", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    size_t limit = size / sizeof(wchar_t);
    for (size_t i = 0; i < limit && buf[i];) {
        size_t end = i;
        while (end < limit && buf[end]) ++end;
        if (end == limit) break;
        std::wstring item(buf.data() + i, end - i);
        size_t sep = item.rfind(L'\t');
        if (sep != std::wstring::npos && sep != 0) {
            std::wstring value = item.substr(sep + 1);
            wchar_t* tail = nullptr;
            long n = std::wcstol(value.c_str(), &tail, 10);
            if (tail != value.c_str() && *tail == 0 && n >= -1 && n <= 40 && alerts::ValidOverride((int)n))
                g_alertOverrides[item.substr(0, sep)] = (int)n;
        }
        i = end + 1;
    }
}

void SaveAlertThresholds() {
    std::wstring multi;
    for (const auto& [key, threshold] : g_alertOverrides) {
        multi += key + L"\t" + std::to_wstring(threshold);
        multi.push_back(L'\0');
    }
    multi.push_back(L'\0');
    if (multi.size() == 1) multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"AlertThresholds", REG_MULTI_SZ,
                    multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

bool LoadWidgetMode() { return LoadBoolSetting(L"TaskbarWidget", true); }
void SaveWidgetMode(bool on) { SaveBoolSetting(L"TaskbarWidget", on); }
bool LoadHideLastKnown() { return LoadBoolSetting(L"HideLastKnownDevices", false); }
void SaveHideLastKnown(bool on) { SaveBoolSetting(L"HideLastKnownDevices", on); }
bool LoadShowDisconnectedDevices() { return LoadBoolSetting(L"ShowDisconnectedDevices", false); }
void SaveShowDisconnectedDevices(bool on) { SaveBoolSetting(L"ShowDisconnectedDevices", on); }
bool LoadWidgetBackground() { return LoadBoolSetting(L"WidgetBackground", false); }
void SaveWidgetBackground(bool on) { SaveBoolSetting(L"WidgetBackground", on); }
std::wstring LoadWidgetMonitor() {
    wchar_t buf[512] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"WidgetMonitor", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS && buf[0])
        return buf;
    return LoadBoolSetting(L"OtherTaskbars", true) ? L"all" : L"main";  // the earlier on/off toggle
}
void SaveWidgetMonitor(const std::wstring& v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"WidgetMonitor", REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}
void SetWidgetMonitor(const std::wstring& v) {
    g_widgetMonitor = v;
    SaveWidgetMonitor(v);
    widget::SetMonitorChoice(v);
}
bool LoadStacked() { return LoadBoolSetting(L"StackedLayout", false); }
void SaveStacked(bool on) { SaveBoolSetting(L"StackedLayout", on); }
bool LoadBrandColors() { return LoadBoolSetting(L"BrandColors", false); }
bool LoadShowCharging() { return LoadBoolSetting(L"ShowCharging", true); }
void SaveBrandColors(bool on) { SaveBoolSetting(L"BrandColors", on); }
unsigned LoadHardwareMask() {  // default: none, only batteries are shown
    DWORD v = 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"HardwareReadings", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v & hardware::kAllMetrics;
}
UINT LoadHardwareSeconds() {
    DWORD v = HARDWARE_DEFAULT_SECONDS, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"HardwareRefreshSeconds", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    for (UINT s : HARDWARE_SECONDS)
        if (s == v) return s;
    return HARDWARE_DEFAULT_SECONDS;
}
void SaveHardwareSeconds(UINT seconds) {
    DWORD v = seconds;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"HardwareRefreshSeconds", REG_DWORD, &v, sizeof(v));
}
void SaveHardwareMask(unsigned mask) {
    DWORD v = mask;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"HardwareReadings", REG_DWORD, &v, sizeof(v));
}
DWORD LoadPollSeconds() {
    DWORD v = 60, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"PollIntervalSeconds", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return std::clamp<DWORD>(v, 30, 24 * 60 * 60);
}
void SavePollSeconds(DWORD seconds) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"PollIntervalSeconds", REG_DWORD, &seconds, sizeof(seconds));
}

bool AutostartEnabled() {
    wchar_t buf[MAX_PATH * 2];
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) return false;
    return _wcsicmp(buf, (L"\"" + ExePath() + L"\"").c_str()) == 0;
}

void SetAutostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        std::wstring v = L"\"" + ExePath() + L"\"";
        RegSetValueExW(k, kRunValue, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, kRunValue);
    }
    RegCloseKey(k);
}

// ---- icon rendering ---------------------------------------------------------------------------
// Draws the percentage as large digits with a small level bar underneath. GDI text is rendered
// white-on-black into a scratch bitmap and its brightness is used as the alpha channel, which
// gives smooth edges on the transparent icon.

struct Rgb { BYTE r, g, b; };

HICON RenderIcon(const std::wstring& text, int barPct, Rgb textColor, Rgb barColor, bool dim) {
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    UINT dpi = taskbar ? GetDpiForWindow(taskbar) : 0;
    const int S = GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : GetDpiForSystem());
    const int barH = std::max(2, S / 8);
    const int textH = S - barH - 1;

    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    // scratch bitmap for the glyphs
    const int W = S * 3, H = S * 2;
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    void* sbits = nullptr;
    HBITMAP scratch = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &sbits, nullptr, 0);
    HGDIOBJ oldBmp = SelectObject(dc, scratch);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    auto* sp = static_cast<DWORD*>(sbits);

    // The largest font (up to twice the text height) whose ink fits the icon: one render at the largest size gives
    // the scale, then a step or two finds the exact size (hinting makes ink sizes not quite proportional).
    int bx0 = 0, by0 = 0, bx1 = -1, by1 = -1;
    auto draw = [&](int fh) {
        HFONT f = CreateFontW(-fh, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ oldF = SelectObject(dc, f);
        SetTextCharacterExtra(dc, text.size() >= 3 ? -1 : 0);
        memset(sbits, 0, (size_t)W * H * 4);
        TextOutW(dc, 2, 0, text.c_str(), (int)text.size());
        GdiFlush();
        SelectObject(dc, oldF);
        DeleteObject(f);
        bx0 = W; by0 = H; bx1 = -1; by1 = -1;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                if (sp[y * W + x] & 0xFF) { bx0 = std::min(bx0, x); bx1 = std::max(bx1, x); by0 = std::min(by0, y); by1 = std::max(by1, y); }
        return bx1 < 0 || (bx1 - bx0 + 1 <= S && by1 - by0 + 1 <= textH);  // fits (or draws nothing)
    };
    const int largest = textH * 2;
    if (!draw(largest) && bx1 >= 0) {
        const double scale = std::min((double)S / (bx1 - bx0 + 1), (double)textH / (by1 - by0 + 1));
        int fh = std::clamp((int)(largest * scale), 6, largest - 1);
        if (draw(fh))
            for (;;) {  // grow while a size still fits; one size may overflow where the next fits again
                if (fh + 1 < largest && draw(fh + 1)) fh++;
                else if (fh + 2 < largest && draw(fh + 2)) fh += 2;
                else break;
            }
        else
            while (fh > 6 && !draw(--fh)) {}
        draw(fh);  // leave the chosen size in the scratch bitmap
    }

    // final icon bitmap
    bi.bmiHeader.biWidth = S;
    bi.bmiHeader.biHeight = -S;
    void* ibits = nullptr;
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &ibits, nullptr, 0);
    auto* ip = static_cast<DWORD*>(ibits);
    memset(ip, 0, (size_t)S * S * 4);
    const int alphaScale = dim ? 140 : 255;
    auto put = [&](int x, int y, Rgb c, int a) {
        if (x < 0 || y < 0 || x >= S || y >= S || a <= 0) return;
        a = a * alphaScale / 255;
        ip[y * S + x] = ((DWORD)a << 24) | ((DWORD)c.r << 16) | ((DWORD)c.g << 8) | c.b;  // straight alpha
    };
    if (bx1 >= 0) {
        int gw = bx1 - bx0 + 1, gh = by1 - by0 + 1;
        int ox = (S - gw) / 2, oy = (textH - gh) / 2;
        for (int y = 0; y < gh; y++)
            for (int x = 0; x < gw; x++)
                put(ox + x, oy + y, textColor, sp[(by0 + y) * W + (bx0 + x)] & 0xFF);
    }
    // level bar: faint track + filled part
    int fill = barPct < 0 ? 0 : std::max(barPct > 0 ? 1 : 0, (barPct * S + 50) / 100);
    for (int y = S - barH; y < S; y++)
        for (int x = 0; x < S; x++) {
            if (x < fill) put(x, y, barColor, 255);
            else put(x, y, g_lightTaskbar ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 }, 70);
        }

    SelectObject(dc, oldBmp);
    DeleteObject(scratch);
    DeleteDC(dc);

    HBITMAP mask = CreateBitmap(S, S, 1, 1, nullptr);
    {
        HDC mdc = CreateCompatibleDC(nullptr);
        HGDIOBJ o = SelectObject(mdc, mask);
        PatBlt(mdc, 0, 0, S, S, BLACKNESS);
        SelectObject(mdc, o);
        DeleteDC(mdc);
    }
    ICONINFO ii{ TRUE, 0, 0, mask, color };
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

Rgb Foreground() { return g_lightTaskbar ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 }; }

Accent AccentFor(const DeviceStatus& s) { return g_brandColors ? BrandOf(s) : Accent::None; }

// `low`: the device's low level (alerts::LowThreshold), at or below which the icon turns red.
HICON IconFor(int pct, int low, bool charging, bool dim, Accent accent) {
    Rgb fg = Foreground();
    BrandColor bc = AccentColor(accent, g_lightTaskbar);
    Rgb bar = charging        ? Rgb{ 0, 170, 255 }
            : pct <= low      ? Rgb{ 232, 32, 48 }
            : pct <= 30       ? Rgb{ 255, 150, 0 }
            : accent != Accent::None ? Rgb{ bc.r, bc.g, bc.b }
                              : Rgb{ 30, 190, 90 };
    Rgb text = (!charging && pct >= 0 && pct <= low) ? Rgb{ 240, 50, 60 } : fg;
    std::wstring t = pct < 0 ? L"?" : std::to_wstring(pct);
    return RenderIcon(t, pct, text, bar, dim);
}

// ---- tray management --------------------------------------------------------------------------

void CopyTip(wchar_t* dst, size_t cap, const std::wstring& s) {
    wcsncpy(dst, s.c_str(), cap - 1);
    dst[cap - 1] = 0;
}

std::wstring StatusText(const TrayEntry& e) {
    const auto& s = e.st;
    if (!s.connected) return T(L"off / not connected");
    std::wstring t;
    if (!s.levelText.empty() && s.percent >= 0) t = T(s.levelText);
    else if (s.percent >= 0) t = std::to_wstring(s.percent) + L"%";
    else if (e.lastPct >= 0) t = TF(L"{percent}% (last known)", { { L"percent", std::to_wstring(e.lastPct) } });
    else t = T(L"unknown");
    if (!s.detail.empty() && s.percent >= 0) t += L" (" + s.detail + L")";
    if (s.full || (s.charging && s.percent >= 100)) t += std::wstring(L", ") + T(L"fully charged");
    else if (s.charging) t += std::wstring(L", ") + T(L"charging");
    if (s.asleep) t += std::wstring(L", ") + T(L"asleep");
    return t;
}

void TrayCall(DWORD msg, UINT uid, HICON icon, const std::wstring& tip, const wchar_t* infoTitle = nullptr,
              const std::wstring& info = L"") {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = uid;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = icon;
    CopyTip(nid.szTip, ARRAYSIZE(nid.szTip), tip);
    if (infoTitle) {
        nid.uFlags |= NIF_INFO;
        CopyTip(nid.szInfoTitle, ARRAYSIZE(nid.szInfoTitle), infoTitle);
        CopyTip(nid.szInfo, ARRAYSIZE(nid.szInfo), info);
        nid.dwInfoFlags = NIIF_WARNING;
    }
    Shell_NotifyIconW(msg, &nid);
    if (msg == NIM_ADD) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
}

void TrayDelete(UINT uid) {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = uid;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

void ShowBatteryAlert(TrayEntry& e) {
    const std::wstring title = T(L"Low battery");
    const std::wstring message = TF(L"{name} is at {percent}%",
                                   { { L"name", DisplayName(e) }, { L"percent", std::to_wstring(e.st.percent) } });
    if (!g_useWidget && e.added) {
        TrayCall(NIM_MODIFY, e.uid, e.icon, DisplayName(e) + L"\n" + StatusText(e), title.c_str(), message);
        return;
    }
    // Windows notification balloons need a tray icon. Keep a temporary one in widget mode
    // long enough for the shell to display the notification, then remove it.
    if (!g_placeholderIcon) g_placeholderIcon = RenderIcon(L"-", -1, Foreground(), Foreground(), true);
    TrayCall(g_alertIconAdded ? NIM_MODIFY : NIM_ADD, ALERT_ICON_ID, g_placeholderIcon,
             L"BatteryHub", title.c_str(), message);
    g_alertIconAdded = true;
    SetTimer(g_hwnd, TIMER_ALERT_ICON, 60 * 1000, nullptr);
}

void UpdatePlaceholder() {
    if (g_useWidget) {
        if (g_placeholder) { TrayDelete(PLACEHOLDER_ID); g_placeholder = false; }
        return;
    }
    bool any = false;
    for (auto& [k, e] : g_entries) any |= e.added;
    if (!any && !g_placeholder) {
        if (!g_placeholderIcon) g_placeholderIcon = RenderIcon(L"-", -1, Foreground(), Foreground(), true);
        TrayCall(NIM_ADD, PLACEHOLDER_ID, g_placeholderIcon, std::wstring(L"BatteryHub\n") + T(L"No devices with battery info found"));
        g_placeholder = true;
    } else if (any && g_placeholder) {
        TrayDelete(PLACEHOLDER_ID);
        g_placeholder = false;
    }
}

void ApplyEntry(TrayEntry& e) {
    const auto& s = e.st;
    bool visible = !g_useWidget && !IsEntryHidden(e) && (s.connected || g_showDisconnectedDevices);
    if (!visible) {
        if (e.added) { TrayDelete(e.uid); e.added = false; }
        return;
    }
    // Never display an old percentage as a live reading for an explicitly offline device.
    int shown = !s.connected ? -1 : (s.percent >= 0 ? s.percent : e.lastPct);
    bool dim = !s.connected || s.percent < 0;
    // Fully charged on power: the normal green bar instead of the blue charging one.
    bool charging = g_showCharging && s.connected && !s.asleep && s.charging && !s.full && shown < 100;
    // Drawn from the current state every time (a few small font renders); the shell keeps its own copy.
    HICON old = e.icon;
    e.icon = s.connected ? IconFor(shown, alerts::LowThreshold(g_alertOverrides, s.key), charging, dim, AccentFor(s))
                         : RenderIcon(L"\u00D7", -1, Foreground(), Foreground(), true);
    std::wstring tip = DisplayName(e) + L"\n" + StatusText(e);

    TrayCall(e.added ? NIM_MODIFY : NIM_ADD, e.uid, e.icon, tip);
    e.added = true;
    if (old) DestroyIcon(old);
}

int KindOrder(DeviceKind k) {  // default order: headset first, then mouse, ...
    switch (k) {
        case DeviceKind::Headset:  return 0;
        case DeviceKind::Mouse:    return 1;
        case DeviceKind::Keyboard: return 2;
        case DeviceKind::Gamepad:  return 3;
        case DeviceKind::Phone:    return 4;
        default:                   return 5;
    }
}

bool IsShown(const TrayEntry& e) { return (e.st.connected || g_showDisconnectedDevices) && !IsEntryHidden(e); }

// Entries in left-to-right order: the user's order first, then the rest by type and name. Works the
// same for every kind of device (receivers, Bluetooth, controllers) as it only uses
// the device key.
std::vector<TrayEntry*> OrderedEntries(bool shownOnly) {
    std::vector<TrayEntry*> list;
    for (auto& [k, e] : g_entries)
        if (!shownOnly || IsShown(e)) list.push_back(&e);
    auto rank = [](const TrayEntry* e) {
        auto it = std::find(g_order.begin(), g_order.end(), e->st.key);
        return it == g_order.end() ? INT_MAX : (int)(it - g_order.begin());
    };
    std::stable_sort(list.begin(), list.end(), [&](const TrayEntry* a, const TrayEntry* b) {
        int ra = rank(a), rb = rank(b);
        if (ra != rb) return ra < rb;
        int ka = KindOrder(a->st.kind), kb = KindOrder(b->st.kind);
        if (ka != kb) return ka < kb;
        return DisplayName(*a) != DisplayName(*b) ? DisplayName(*a) < DisplayName(*b) : a->st.key < b->st.key;  // same name: keep a fixed order
    });
    return list;
}

// ---- hardware readings (usage, temperatures, power, network speed) ------------------------------------

// Left to right on the taskbar; also the order in the menu.
constexpr hardware::Metric kHardwareOrder[] = { hardware::Cpu,     hardware::CpuPower, hardware::Gpu,
                                                hardware::GpuTemp, hardware::GpuPower, hardware::Vram,
                                                hardware::Ram,     hardware::Disk,     hardware::SsdTemp,
                                                hardware::NetDown, hardware::NetUp };

const wchar_t* HardwareName(hardware::Metric m) {  // menu item and tooltip line
    switch (m) {
        case hardware::Cpu:     return T(L"CPU usage");
        case hardware::Gpu:     return T(L"GPU usage");
        case hardware::GpuTemp: return T(L"GPU temperature");
        case hardware::Vram:    return T(L"Video memory usage");
        case hardware::Ram:     return T(L"RAM usage");
        case hardware::Disk:    return T(L"Disk activity");
        case hardware::NetDown: return T(L"Network download speed");
        case hardware::NetUp:   return T(L"Network upload speed");
        case hardware::CpuPower: return T(L"CPU power");
        case hardware::GpuPower: return T(L"GPU power");
        default:                return T(L"SSD temperature");
    }
}

const wchar_t* HardwareShortName(hardware::Metric m) {  // the panel's half-width check boxes
    switch (m) {
        case hardware::Cpu:     return T(L"CPU usage");
        case hardware::Gpu:     return T(L"GPU usage");
        case hardware::GpuTemp: return T(L"GPU temp");
        case hardware::Vram:    return T(L"Video memory");
        case hardware::Ram:     return T(L"RAM usage");
        case hardware::Disk:    return T(L"Disk activity");
        case hardware::NetDown: return T(L"Download");
        case hardware::NetUp:   return T(L"Upload");
        case hardware::CpuPower: return T(L"CPU power");
        case hardware::GpuPower: return T(L"GPU power");
        default:                return T(L"SSD temp");
    }
}

const wchar_t* HardwareTag(hardware::Metric m) {  // short text in place of a device icon
    switch (m) {
        case hardware::Cpu:
        case hardware::CpuPower: return L"CPU";
        case hardware::Gpu:
        case hardware::GpuTemp: return L"GPU";
        case hardware::GpuPower: return L"GPU PWR";
        case hardware::Vram:    return L"VRAM";
        case hardware::Ram:     return L"RAM";
        case hardware::Disk:    return L"DISK";
        case hardware::NetDown: return L"NET\u2193";  // arrows down / up
        case hardware::NetUp:   return L"NET\u2191";
        default:                return L"SSD";
    }
}

// Adds a widget item and a tooltip line for every switched-on reading that has a value.
void AppendHardware(std::vector<WidgetItem>& items, std::wstring& tip) {
    for (hardware::Metric m : kHardwareOrder) {
        int v = g_hardware.value[m];
        if (!(g_hardwareMask & hardware::Bit(m)) || v < 0) continue;
        bool temperature = m == hardware::GpuTemp || m == hardware::SsdTemp;
        bool watts = m == hardware::CpuPower;  // GPU power is a percent of its limit
        bool network = m == hardware::NetDown || m == hardware::NetUp;
        WidgetItem it;
        it.tag = HardwareTag(m);
        if (network) it.text = hardware_model::RateText(v);  // bytes per second: "1.2M"
        else it.text = std::to_wstring(v) + (temperature ? wchar_t(0x00B0) : watts ? L'W' : L'%');  // 0x00B0: degree sign
        if (temperature) {
            auto heat = m == hardware::GpuTemp ? hardware_model::GpuHeat(v) : hardware_model::SsdHeat(v);
            it.low = heat == hardware_model::Heat::Hot;    // red
            it.warm = heat == hardware_model::Heat::Warm;  // orange
        }
        items.push_back(it);
        tip += std::wstring(L"\n") + HardwareName(m) + L": " + it.text + (temperature ? L"C" : network ? L"B/s" : L"");
    }
}

void UpdateWidget() {
    if (!g_useWidget) return;
    std::vector<TrayEntry*> list = OrderedEntries(true);
    // Two devices of one kind share an icon: give each a tiny caption so they can be told apart.
    std::vector<LabelInput> labelIn;
    for (auto* e : list) labelIn.push_back({ e->st.kind, DisplayName(*e) });
    std::vector<std::wstring> labels = ShortLabels(labelIn, 3);
    std::vector<WidgetItem> items;
    std::wstring tip;
    for (auto* e : list) {
        WidgetItem it;
        it.kind = e->st.kind;
        bool offline = !e->st.connected;
        it.percent = offline ? -1 : (e->st.percent >= 0 ? e->st.percent : e->lastPct);
        if (offline) it.text = L"\u00D7";  // clear status, not a stale percentage
        else if (e->st.percent >= 0) it.text = T(e->st.levelText);
        it.charging = !offline && !e->st.asleep && e->st.charging;
        it.full = !offline && (e->st.full || (e->st.charging && it.percent >= 100));
        it.dim = offline || e->st.percent < 0;
        it.low = !offline && !it.charging && it.percent >= 0 &&
                 it.percent <= alerts::LowThreshold(g_alertOverrides, e->st.key);
        it.bluetooth = e->st.via == L"Bluetooth";
        it.label = labels[items.size()];
        it.accent = AccentFor(e->st);
        items.push_back(it);
        if (!tip.empty()) tip += L"\n";
        tip += DisplayName(*e) + L": " + StatusText(*e);
    }
    if (tip.empty()) tip = std::wstring(L"BatteryHub: ") + T(L"No devices with battery info found");
    AppendHardware(items, tip);
    widget::SetItems(items, tip);
}

// Hands the worker what the next poll may read: the sources switched on, minus hidden devices.
void UpdatePollOptions() {
    PollOptions o;
    o.bluetooth = g_readBluetooth;
    o.xinput = g_readXInput;
    std::set<std::pair<USHORT, USHORT>> shownIds;  // receivers a shown device still needs
    for (const auto& [key, e] : g_entries)
        if (!IsHidden(key) && e.st.pid) shownIds.insert({ e.st.vid, e.st.pid });
    g_skipped.clear();
    for (const auto& [key, d] : g_paused) {
        if (shownIds.count({ d.vid, d.pid })) continue;
        g_skipped.insert(key);
        if (std::find(o.skip.begin(), o.skip.end(), std::make_pair(d.vid, d.pid)) == o.skip.end()) o.skip.push_back({ d.vid, d.pid });
    }
    AcquireSRWLockExclusive(&g_optionsLock);
    g_pollOptions = std::move(o);
    ReleaseSRWLockExclusive(&g_optionsLock);
}

void OnResults(std::vector<DeviceStatus>& results) {
    std::map<std::wstring, bool> seen;
    bool pausedChanged = false;
    for (auto& s : results) {
        // A hidden device that was read (hidden before this build, or sharing a receiver): remember
        // its USB ids so later polls can skip it.
        if (IsHidden(s.key) && s.vid && s.pid) {
            auto& d = g_paused[s.key];
            if (d.vid != s.vid || d.pid != s.pid || d.name != s.name) {
                d = { s.vid, s.pid, s.name };
                pausedChanged = true;
            }
        }
        if (s.millivolts > 0 || g_chargeLevels.count(s.key))
            s.percent = charge_level::Next(g_chargeLevels[s.key], s.percent, s.charging, s.full, s.millivolts > 0,
                                           GetTickCount64() / 1000);
        auto& e = g_entries[s.key];
        if (!e.uid) e.uid = StableId(s.key);
        e.st = s;
        if (s.percent >= 0) e.lastPct = s.percent;
        e.lastSeen = GetTickCount64();
        seen[s.key] = true;
        // Evaluate even in widget mode: ApplyEntry only manages tray icons.
        // Alert latches are kept by stable device key even if the driver briefly stops reporting it.
        if (const auto it = g_alertLatches.find(s.key); it != g_alertLatches.end())
            e.lowWarned = it->second.warned;
        bool notify = !IsHidden(s.key) &&
                      alerts::ShouldNotify(s, alerts::EffectiveThreshold(g_alertOverrides, s.key), e.lowWarned);
        g_alertLatches[s.key] = { e.lowWarned, e.lastSeen };
        alerts::TrimLatches(g_alertLatches);
        ApplyEntry(e);
        if (notify) ShowBatteryAlert(e);
    }
    for (auto it = g_entries.begin(); it != g_entries.end();) {
        auto& e = it->second;
        // Some receivers drop sleeping devices from the link; keep showing the last value for a while
        // (at least two poll intervals).
        bool inGrace = !seen.count(it->first) && e.st.graceSec > 0 && e.st.connected &&
                       GetTickCount64() - e.lastSeen <
                           std::max<ULONGLONG>((ULONGLONG)e.st.graceSec * 1000, 2ULL * g_pollIntervalMs);
        if (inGrace) {
            e.st.percent = -1;
            e.st.asleep = true;
            ApplyEntry(e);
        }
        // Skipped (hidden) devices were not read on purpose: keep them so the menu can show them again.
        if (!seen.count(it->first) && !inGrace && !g_skipped.count(it->first)) {
            if (it->second.added) TrayDelete(it->second.uid);
            if (it->second.icon) DestroyIcon(it->second.icon);
            it = g_entries.erase(it);
        } else {
            ++it;
        }
    }
    if (pausedChanged) SavePaused();
    UpdatePollOptions();  // which receivers shown devices use may have changed
    UpdatePlaceholder();
    UpdateWidget();
    flyout::Refresh();
}

// Reads hardware only while the taskbar widget is showing and at least one reading is switched on,
// and samples only while the display is on (the sources stay open while it is off, nothing is read).
void ApplyHardware() {
    bool active = g_useWidget && g_hardwareMask != 0;
    hardware::Configure(active ? g_hardwareMask : 0);
    bool sampling = active && g_displayOn;
    if (sampling && !g_hardwareTimer) {  // values appear on the first tick, g_hardwareSeconds from now
        SetTimer(g_hwnd, TIMER_HARDWARE, g_hardwareSeconds * 1000, nullptr);
        g_hardwareTimer = true;
    } else if (!sampling && g_hardwareTimer) {
        KillTimer(g_hwnd, TIMER_HARDWARE);
        g_hardwareTimer = false;
    }
    if (!active) g_hardware = hardware::Readings{};
}

void SetHardwareSeconds(UINT seconds) {
    g_hardwareSeconds = seconds;
    SaveHardwareSeconds(seconds);
    if (g_hardwareTimer) SetTimer(g_hwnd, TIMER_HARDWARE, seconds * 1000, nullptr);  // replaces the old interval
}

void ToggleHardwareMetric(hardware::Metric m) {
    g_hardwareMask ^= hardware::Bit(m);
    SaveHardwareMask(g_hardwareMask);
    if (!(g_hardwareMask & hardware::Bit(m))) g_hardware.value[m] = -1;
    ApplyHardware();
    UpdateWidget();
}

// Makes the actual display match the chosen mode; falls back to tray icons if the taskbar
// widget cannot be created (e.g. Explorer not ready yet). Called once a second.
void Reconcile() {
    bool alive = g_wantWidget && widget::Alive();
    if (g_wantWidget && !alive) alive = widget::Create(g_inst, g_hwnd, WM_WIDGET_CLICK, g_lightTaskbar);
    if (!g_wantWidget) widget::Destroy();
    bool changed = alive != g_useWidget;
    g_useWidget = alive;
    if (changed) {
        for (auto& [k, e] : g_entries) ApplyEntry(e);
        UpdatePlaceholder();
        UpdateWidget();
    } else if (g_useWidget) {
        widget::Reposition();
    }
    ApplyHardware();
}

void SetMode(bool useWidget) {
    g_wantWidget = useWidget;
    SaveWidgetMode(useWidget);
    Reconcile();
}

void SetWidgetBackground(bool on) {
    g_widgetBackground = on;
    SaveWidgetBackground(on);
    widget::SetBackground(on);
}

void SetHideLastKnown(bool on) {
    g_hideLastKnown = on;
    SaveHideLastKnown(on);
    for (auto& [k, e] : g_entries) ApplyEntry(e);
    UpdatePlaceholder();
    UpdateWidget();
}

void SetShowDisconnectedDevices(bool on) {
    g_showDisconnectedDevices = on;
    SaveShowDisconnectedDevices(on);
    for (auto& [k, e] : g_entries) ApplyEntry(e);
    UpdatePlaceholder();
    UpdateWidget();
}

void ReAddAll() {
    g_placeholder = false;
    for (auto& [k, e] : g_entries) { e.added = false; ApplyEntry(e); }
    UpdatePlaceholder();
}

// Switches the UI language ("" = follow Windows) and redraws everything that shows text.
void SetLanguage(const std::wstring& code);

void RedrawAll() {
    if (g_alertIconAdded) {  // alert icon shares the placeholder's HICON
        KillTimer(g_hwnd, TIMER_ALERT_ICON);
        TrayDelete(ALERT_ICON_ID);
        g_alertIconAdded = false;
    }
    if (g_placeholderIcon) {
        DestroyIcon(g_placeholderIcon);
        g_placeholderIcon = nullptr;
        if (g_placeholder) { TrayDelete(PLACEHOLDER_ID); g_placeholder = false; }
    }
    for (auto& [k, e] : g_entries) ApplyEntry(e);
    UpdatePlaceholder();
}

void SetLanguage(const std::wstring& code) {
    i18n::SetChoice(code);
    RedrawAll();  // tray tooltips and the placeholder text
    UpdateWidget();
}

void SetStacked(bool on) {
    g_stacked = on;
    SaveStacked(on);
    widget::SetStacked(on);
}

void SetBrandColors(bool on) {
    g_brandColors = on;
    SaveBrandColors(on);
    RedrawAll();
    UpdateWidget();
}

void SetPollSeconds(DWORD seconds) {
    g_pollIntervalMs = seconds * 1000;
    SavePollSeconds(seconds);
    SetEvent(g_refreshEvt);  // poll now, so the new interval starts right away
}

void ToggleHidden(const std::wstring& key) {
    bool hide = !g_hidden.erase(key);
    if (hide) g_hidden.insert(key);
    SaveHidden();
    auto it = g_entries.find(key);
    if (hide && it != g_entries.end() && it->second.st.vid && it->second.st.pid) {
        g_paused[key] = { it->second.st.vid, it->second.st.pid, it->second.st.name };
        SavePaused();
    } else if (!hide && g_paused.erase(key)) {
        SavePaused();
    }
    UpdatePollOptions();
    if (!hide) SetEvent(g_refreshEvt);  // read it again right away
    if (it != g_entries.end()) ApplyEntry(it->second);
    UpdatePlaceholder();
    UpdateWidget();
}

void ToggleSource(bool& source, const wchar_t* setting) {
    source = !source;
    SaveBoolSetting(setting, source);
    UpdatePollOptions();
    SetEvent(g_refreshEvt);  // poll now: a source switched off disappears, one switched on shows up
}

void ResetDeviceName(const std::wstring& key) {
    if (!g_aliases.erase(key)) return;
    SaveAliases();
    auto it = g_entries.find(key);
    if (it != g_entries.end()) ApplyEntry(it->second);
    UpdateWidget();
}

void SetAlertOverride(const std::wstring& key, int threshold) {
    if (threshold == alerts::kUseDefault) g_alertOverrides.erase(key);
    else if (alerts::ValidOverride(threshold)) g_alertOverrides[key] = threshold;
    else return;
    SaveAlertThresholds();
    g_alertLatches.erase(key);
    auto it = g_entries.find(key);
    if (it != g_entries.end()) {
        it->second.lowWarned = false;
        ApplyEntry(it->second);  // the red "low" colour follows the new threshold straight away
    }
    UpdateWidget();
    SetEvent(g_refreshEvt);  // reconsider with a fresh reading; never alert from stale data
}

// Swaps a shown device with its neighbour (dir -1 = left, +1 = right) and remembers the new order.
void MoveEntry(const std::wstring& key, int dir) {
    std::vector<TrayEntry*> list = OrderedEntries(true);
    auto pos = std::find_if(list.begin(), list.end(), [&](const TrayEntry* e) { return e->st.key == key; });
    if (pos == list.end()) return;
    ptrdiff_t i = pos - list.begin(), j = i + dir;
    if (j < 0 || j >= (ptrdiff_t)list.size()) return;
    std::swap(list[i], list[j]);
    std::vector<std::wstring> order;
    for (auto* e : list) order.push_back(e->st.key);
    for (auto& k : g_order)  // keep the places of devices that are not shown right now
        if (std::find(order.begin(), order.end(), k) == order.end()) order.push_back(k);
    g_order = order;
    SaveOrder();
    UpdateWidget();
}

// ---- the click panel (flyout.h) ---------------------------------------------------------------

// "Rename device..." -> "Rename device": the panel opens pages, so no command needs a trailing ellipsis.
std::wstring Plain(std::wstring s) {
    while (!s.empty() && (s.back() == L'.' || s.back() == 0x2026 || s.back() == L' ')) s.pop_back();
    return s;
}

std::wstring Capital(std::wstring s) {
    if (!s.empty()) s[0] = (wchar_t)towupper(s[0]);
    return s;
}

const wchar_t* kDot = L"  ·  ";  // between parts of a status line

std::wstring Join(const std::vector<std::wstring>& parts) {
    std::wstring out;
    for (const auto& p : parts)
        if (!p.empty()) out += (out.empty() ? L"" : kDot) + p;
    return out;
}

// The panel's status line for a device: how it is connected and what it is doing.
std::wstring StatusLine(const TrayEntry& e, bool withLevel) {
    const auto& s = e.st;
    std::vector<std::wstring> parts;
    if (!s.via.empty()) parts.push_back(T(s.via));
    if (g_skipped.count(s.key)) parts.push_back(Capital(T(L"not read while hidden")));
    else if (!s.connected) parts.push_back(Capital(T(L"off / not connected")));
    else {
        if (withLevel && s.percent >= 0) parts.push_back(s.levelText.empty() ? std::to_wstring(s.percent) + L"%" : T(s.levelText));
        if (s.percent < 0 && e.lastPct >= 0)
            parts.push_back(TF(L"{percent}% (last known)", { { L"percent", std::to_wstring(e.lastPct) } }));
        if (s.full || (s.charging && s.percent >= 100)) parts.push_back(Capital(T(L"fully charged")));
        else if (s.charging) parts.push_back(Capital(T(L"charging")));
        if (s.asleep) parts.push_back(Capital(T(L"asleep")));
        if (!s.detail.empty() && s.percent >= 0) parts.push_back(s.detail);
    }
    return Join(parts);
}

flyout::Page DevicePage(const std::wstring& key);

flyout::Row DeviceRow(const TrayEntry& e) {
    const auto& s = e.st;
    flyout::Row r;
    r.type = flyout::RowType::Device;
    r.text = DisplayName(e);
    r.detail = IsHidden(s.key) && !g_skipped.count(s.key) ? Join({ T(L"Hidden"), StatusLine(e, false) }) : StatusLine(e, false);
    r.glyph = widget::GlyphFor(s.kind, s.via == L"Bluetooth");
    bool live = s.connected && s.percent >= 0 && !g_skipped.count(s.key);
    int shown = !s.connected ? -1 : (s.percent >= 0 ? s.percent : e.lastPct);
    r.percent = g_skipped.count(s.key) ? -1 : shown;
    r.value = !live ? (shown >= 0 ? std::to_wstring(shown) + L"%" : L"–")
                    : (s.levelText.empty() ? std::to_wstring(s.percent) + L"%" : T(s.levelText));
    r.dim = !live || IsHidden(s.key) || s.asleep;
    r.charging = live && s.charging && !s.full;
    r.low = live && !r.charging && s.percent <= alerts::LowThreshold(g_alertOverrides, s.key);
    std::wstring key = s.key;
    r.open = [key] { return DevicePage(key); };
    return r;
}

flyout::Row Check(const std::wstring& text, bool on, std::function<void()> act, bool enabled = true) {
    flyout::Row r;
    r.type = flyout::RowType::Check;
    r.text = text;
    r.on = on;
    r.enabled = enabled;
    r.act = std::move(act);
    return r;
}

flyout::Row Action(const std::wstring& text, std::function<void()> act, bool enabled = true) {
    flyout::Row r;
    r.type = flyout::RowType::Action;
    r.text = text;
    r.enabled = enabled;
    r.act = std::move(act);
    return r;
}

flyout::Row Picker(const std::wstring& text, const std::wstring& value, flyout::Builder open, bool enabled = true) {
    flyout::Row r;
    r.type = flyout::RowType::Picker;
    r.text = text;
    r.detail = value;
    r.enabled = enabled;
    r.open = std::move(open);
    return r;
}

flyout::Row Choice(const std::wstring& text, bool on, std::function<void()> act) {
    flyout::Row r;
    r.type = flyout::RowType::Choice;
    r.text = text;
    r.on = on;
    r.act = std::move(act);
    r.back = true;  // picking returns to the page with the picker
    return r;
}

// A choice shown as one of a block of buttons, `columns` to a line, for short labels such as "15%" or "5 min".
flyout::Row Chip(const std::wstring& text, bool on, std::function<void()> act, int columns) {
    flyout::Row r = Choice(text, on, std::move(act));
    r.chip = true;
    r.columns = columns;
    return r;
}

flyout::Row Note(const std::wstring& text) {
    flyout::Row r;
    r.type = flyout::RowType::Note;
    r.text = text;
    return r;
}

std::wstring AlertValue(int threshold) {
    if (threshold == alerts::kUseDefault) return T(L"Default");
    if (threshold == alerts::kDisabled) return T(L"Off");
    return std::to_wstring(threshold) + L"%";
}

flyout::Page AlertPage(const std::wstring& key) {
    flyout::Page p;
    p.title = T(L"Battery alerts");
    int selected = alerts::OverrideFor(g_alertOverrides, key);
    p.rows.push_back(Choice(T(L"Use default (15%)"), selected == alerts::kUseDefault, [key] { SetAlertOverride(key, alerts::kUseDefault); }));
    p.rows.push_back(Choice(T(L"Disable notifications"), selected == alerts::kDisabled, [key] { SetAlertOverride(key, alerts::kDisabled); }));
    for (int level : alerts::kThresholds)
        p.rows.push_back(Chip(std::to_wstring(level) + L"%", selected == level, [key, level] { SetAlertOverride(key, level); }, 4));
    return p;
}

flyout::Page RenamePage(const std::wstring& key) {
    flyout::Page p;
    auto it = g_entries.find(key);
    if (it == g_entries.end()) {
        p.gone = true;
        return p;
    }
    p.title = Plain(T(L"Rename device..."));
    flyout::Row field;
    field.type = flyout::RowType::Edit;
    field.text = DisplayName(it->second);
    field.maxLength = 64;
    field.commit = [key](const std::wstring& typed) {
        std::wstring name = typed;
        while (!name.empty() && iswspace(name.back())) name.pop_back();
        while (!name.empty() && iswspace(name.front())) name.erase(name.begin());
        auto e = g_entries.find(key);
        if (name.empty() || name.size() > 64 || e == g_entries.end()) return false;
        if (name == e->second.st.name) g_aliases.erase(key);
        else if (g_aliases.count(key) || g_aliases.size() < aliases::kMaxAliases) g_aliases[key] = name;
        else return false;  // bounded registry value; never drop another device's name
        SaveAliases();
        ApplyEntry(e->second);
        UpdateWidget();
        return true;
    };
    p.rows.push_back(field);
    flyout::Row save = Action(T(L"Save"), nullptr);
    save.submit = true;
    p.rows.push_back(save);
    flyout::Row reset = Action(T(L"Reset to original name"), [key] { ResetDeviceName(key); }, g_aliases.count(key) != 0);
    reset.back = true;
    p.rows.push_back(reset);
    return p;
}

flyout::Page DevicePage(const std::wstring& key) {
    flyout::Page p;
    auto it = g_entries.find(key);
    if (it == g_entries.end()) {
        p.gone = true;
        return p;
    }
    TrayEntry& e = it->second;
    p.title = DisplayName(e);
    std::wstring status = StatusLine(e, true);
    if (!status.empty()) p.rows.push_back(Note(status));
    p.rows.push_back(Check(g_wantWidget ? T(L"Show on the taskbar") : T(L"Show in the tray"), !IsHidden(key), [key] { ToggleHidden(key); }));
    std::vector<TrayEntry*> shown = OrderedEntries(true);
    auto pos = std::find(shown.begin(), shown.end(), &e);
    bool canLeft = pos != shown.end() && pos != shown.begin();
    bool canRight = pos != shown.end() && pos + 1 != shown.end();
    if (pos != shown.end() && shown.size() > 1) {
        // Side by side, as a pair of buttons.
        flyout::Row before = Action(g_wantWidget ? T(L"Move left") : T(L"Move up"), [key] { MoveEntry(key, -1); }, canLeft);
        flyout::Row after = Action(g_wantWidget ? T(L"Move right") : T(L"Move down"), [key] { MoveEntry(key, +1); }, canRight);
        before.chip = after.chip = true;
        before.columns = after.columns = 2;
        p.rows.push_back(before);
        p.rows.push_back(after);
    }
    flyout::Row rename = Action(Plain(T(L"Rename device...")), nullptr);
    rename.open = [key] { return RenamePage(key); };
    p.rows.push_back(rename);
    p.rows.push_back(Picker(T(L"Battery alerts"), AlertValue(alerts::OverrideFor(g_alertOverrides, key)), [key] { return AlertPage(key); }));
    return p;
}

std::wstring PollLabel(DWORD s) {
    return s < 60 ? TF(L"{seconds} s", { { L"seconds", std::to_wstring(s) } })
                  : TF(L"{minutes} min", { { L"minutes", std::to_wstring(s / 60) } });
}

flyout::Page PollPage() {
    flyout::Page p;
    p.title = T(L"Check battery every");
    for (DWORD s : POLL_SECONDS) p.rows.push_back(Chip(PollLabel(s), s * 1000 == g_pollIntervalMs, [s] { SetPollSeconds(s); }, 4));
    return p;
}

flyout::Page ModePage() {
    flyout::Page p;
    p.title = T(L"Show as");
    p.rows.push_back(Choice(T(L"Show on the taskbar"), g_wantWidget, [] { SetMode(true); }));
    p.rows.push_back(Choice(T(L"Show as tray icons"), !g_wantWidget, [] { SetMode(false); }));
    return p;
}

flyout::Page MonitorPage() {
    flyout::Page p;
    p.title = T(L"Show the widget on");
    auto monitors = widget::OtherMonitors();
    bool found = g_widgetMonitor == L"all" || g_widgetMonitor == L"main";
    p.rows.push_back(Choice(T(L"All monitors"), g_widgetMonitor == L"all", [] { SetWidgetMonitor(L"all"); }));
    p.rows.push_back(Choice(T(L"Main monitor only"), g_widgetMonitor == L"main", [] { SetWidgetMonitor(L"main"); }));
    for (const auto& m : monitors) {
        found |= m.id == g_widgetMonitor;
        std::wstring id = m.id;
        p.rows.push_back(Choice(TF(L"{monitor} only", { { L"monitor", m.label } }), m.id == g_widgetMonitor, [id] { SetWidgetMonitor(id); }));
    }
    if (!found) p.rows.push_back(Note(T(L"Chosen monitor (not connected, shown on main)")));
    return p;
}

std::wstring MonitorValue() {
    if (g_widgetMonitor == L"all") return T(L"All monitors");
    if (g_widgetMonitor == L"main") return T(L"Main monitor only");
    for (const auto& m : widget::OtherMonitors())
        if (m.id == g_widgetMonitor) return m.label;
    return T(L"Main monitor only");
}

flyout::Page HardwareRatePage() {
    flyout::Page p;
    p.title = T(L"Refresh every");
    for (UINT s : HARDWARE_SECONDS)
        p.rows.push_back(Chip(TF(L"{seconds} s", { { L"seconds", std::to_wstring(s) } }), s == g_hardwareSeconds, [s] { SetHardwareSeconds(s); }, 3));
    return p;
}

flyout::Page HardwarePage() {
    flyout::Page p;
    p.title = T(L"Hardware on the taskbar");
    for (hardware::Metric m : kHardwareOrder) {  // two to a line, with the short names
        flyout::Row r = Check(HardwareShortName(m), (g_hardwareMask & hardware::Bit(m)) != 0, [m] { ToggleHardwareMetric(m); }, g_wantWidget);
        r.columns = 2;
        p.rows.push_back(std::move(r));
    }
    p.rows.push_back(Picker(T(L"Refresh every"), TF(L"{seconds} s", { { L"seconds", std::to_wstring(g_hardwareSeconds) } }), HardwareRatePage,
                            g_wantWidget && g_hardwareMask != 0));
    return p;
}

flyout::Page LanguagePage() {
    flyout::Page p;
    p.title = T(L"Language");
    i18n::Init();  // picks up language files added since the last time
    bool wasRtl = i18n::Rtl();
    auto pick = [wasRtl](const std::wstring& code) {
        SetLanguage(code);
        if (i18n::Rtl() != wasRtl) flyout::Close();  // the panel is laid out for one direction
    };
    auto choice = [&p](const std::wstring& text, bool on, std::function<void()> act) {  // two to a line
        flyout::Row r = Choice(text, on, std::move(act));
        r.columns = 2;
        p.rows.push_back(std::move(r));
    };
    choice(T(L"Automatic"), i18n::Choice().empty(), [pick] { pick(L""); });
    for (const auto& lang : i18n::Available()) {
        bool on = !i18n::Choice().empty() && _wcsicmp(lang.code.c_str(), i18n::Choice().c_str()) == 0;
        std::wstring code = lang.code;
        choice(lang.name, on, [pick, code] { pick(code); });
    }
    flyout::Row add = Action(Plain(T(L"Add your own language...")), [] { i18n::OpenUserFolder(); });
    add.closes = true;
    p.rows.push_back(add);
    return p;
}

std::wstring LanguageValue() {
    if (i18n::Choice().empty()) return T(L"Automatic");
    for (const auto& lang : i18n::Available())
        if (_wcsicmp(lang.code.c_str(), i18n::Choice().c_str()) == 0) return lang.name;
    return T(L"Automatic");
}

void ToggleShowCharging() {
    g_showCharging = !g_showCharging;
    SaveBoolSetting(L"ShowCharging", g_showCharging);
    widget::SetShowCharging(g_showCharging);
    RedrawAll();  // tray icons drop or regain the blue charging bar
    UpdateWidget();
}

flyout::Page SettingsPage() {
    flyout::Page p;
    p.title = T(L"Settings");
    const bool w = g_wantWidget;
    flyout::Row tabs;
    tabs.type = flyout::RowType::Tabs;
    tabs.options = { T(L"Taskbar"), T(L"Devices"), T(L"App") };
    p.rows.push_back(tabs);
    auto add = [&p](int tab, flyout::Row r) {
        r.tab = tab;
        p.rows.push_back(std::move(r));
    };

    add(0, Picker(T(L"Show as"), w ? T(L"Taskbar") : T(L"Tray icons"), ModePage));
    add(0, Check(T(L"Background behind taskbar text"), g_widgetBackground, [] { SetWidgetBackground(!g_widgetBackground); }, w));
    add(0, Check(T(L"Icons above percentages"), g_stacked, [] { SetStacked(!g_stacked); }, w));
    add(0, Check(T(L"Brand colors"), g_brandColors, [] { SetBrandColors(!g_brandColors); }));
    add(0, Check(T(L"Show charging"), g_showCharging, ToggleShowCharging));
    if (!widget::OtherMonitors().empty()) add(0, Picker(T(L"Show the widget on"), MonitorValue(), MonitorPage, w));
    unsigned on = 0;
    for (hardware::Metric m : kHardwareOrder) on += (g_hardwareMask & hardware::Bit(m)) ? 1 : 0;
    add(0, Picker(T(L"Hardware on the taskbar"), on ? std::to_wstring(on) : T(L"Off"), HardwarePage, w));

    add(1, Check(T(L"Hide last known / asleep devices"), g_hideLastKnown, [] { SetHideLastKnown(!g_hideLastKnown); }));
    add(1, Check(T(L"Show disconnected devices"), g_showDisconnectedDevices,
                 [] { SetShowDisconnectedDevices(!g_showDisconnectedDevices); }));
    add(1, Check(T(L"Bluetooth devices and earbuds"), g_readBluetooth, [] { ToggleSource(g_readBluetooth, L"ReadBluetooth"); }));
    add(1, Check(T(L"Xbox controllers"), g_readXInput, [] { ToggleSource(g_readXInput, L"ReadXInput"); }));
    add(1, Picker(T(L"Check battery every"), PollLabel(g_pollIntervalMs / 1000), PollPage));

    add(2, Picker(T(L"Language"), LanguageValue(), LanguagePage));
    add(2, Check(T(L"Start with Windows"), AutostartEnabled(), [] { SetAutostart(!AutostartEnabled()); }));
    if (updates::Supported()) {
        add(2, Check(T(L"Automatically check for updates"), updates::AutomaticEnabled(), [] { updates::ToggleAutomatic(); }));
        flyout::Row update = Action(Plain(updates::MenuLabel()), [] { updates::Activate(g_hwnd); }, !updates::Busy());
        update.closes = true;
        add(2, update);
    } else {  // a build from source updates itself only by being rebuilt
        add(2, Note(T(L"Development build: updates come with official releases.")));
    }
    flyout::Row support = Action(Plain(T(L"Support the project...")), [] {
        ShellExecuteW(nullptr, L"open", L"https://www.paypal.com/paypalme/krisgfx", nullptr, nullptr, SW_SHOWNORMAL);
    });
    support.closes = true;
    add(2, support);
    return p;
}

flyout::Page HomePage() {
    flyout::Page p;
    p.title = kAppName;
    std::vector<TrayEntry*> all = OrderedEntries(false);
    if (all.empty()) p.rows.push_back(Note(T(L"No devices with battery info found")));
    for (TrayEntry* e : all) p.rows.push_back(DeviceRow(*e));
    p.footer.push_back(Action(T(L"Refresh now"), [] { SetEvent(g_refreshEvt); }));
    flyout::Row settings = Action(T(L"Settings"), nullptr);
    settings.open = SettingsPage;
    p.footer.push_back(settings);
    flyout::Row exit = Action(T(L"Exit"), [] { DestroyWindow(g_hwnd); });
    exit.closes = true;
    p.footer.push_back(exit);
    return p;
}

// Opens the panel by the pointer (the strip or tray icon that was clicked), or closes it.
void TogglePanel() {
    POINT pt;
    GetCursorPos(&pt);
    flyout::Toggle(g_inst, g_hwnd, pt, g_lightTaskbar, i18n::Rtl(), HomePage);
}

// ---- worker thread ----------------------------------------------------------------------------

// `--demo`: one sample device of every brand instead of real ones, for screenshots and for checking the
// brand colors without owning the hardware. Keys, vendor ids and names are mixed on purpose, so every way
// of recognising a brand gets used.
bool g_demo = false;

std::vector<DeviceStatus> DemoDevices() {
    auto make = [](const wchar_t* key, const wchar_t* name, DeviceKind kind, int pct, unsigned short vid, bool charging) {
        DeviceStatus s;
        s.key = key;
        s.name = name;
        s.kind = kind;
        s.percent = pct;
        s.vid = vid;
        s.charging = charging;
        s.via = L"demo";
        return s;
    };
    std::vector<DeviceStatus> devices = {
        make(L"razer:demo", L"Razer DeathAdder V3 Pro", DeviceKind::Mouse, 78, 0x1532, false),
        make(L"demo:logi", L"Logitech G PRO X 2 LIGHTSPEED", DeviceKind::Headset, 64, 0x046D, false),
        make(L"steelseries:demo", L"SteelSeries Arctis Nova 7", DeviceKind::Headset, 55, 0, false),
        make(L"hsc:1b1c:0a6b", L"Corsair HS80 RGB Wireless", DeviceKind::Headset, 81, 0x1B1C, false),
        make(L"hyperx:demo", L"HyperX Cloud III Wireless", DeviceKind::Headset, 47, 0, false),
        make(L"rog:demo", L"ROG Harpe Ace", DeviceKind::Mouse, 90, 0, false),
        make(L"zowie:demo", L"ZOWIE EC2-CW", DeviceKind::Mouse, 66, 0x04A5, false),
        make(L"bt:demo-ps", L"Wireless Controller", DeviceKind::Gamepad, 38, 0x054C, false),
        make(L"xbox:demo", L"Xbox Wireless Controller", DeviceKind::Gamepad, 72, 0x045E, false),
        make(L"bt:demo-buds", L"Galaxy Buds3 Pro", DeviceKind::Headset, 59, 0, false),
        make(L"airpods:demo", L"AirPods Pro", DeviceKind::Headset, 85, 0, false),
        make(L"jabra:demo", L"Jabra Evolve2 65", DeviceKind::Headset, 23, 0x0B0E, false),
        make(L"jbl:demo", L"JBL Quantum 910", DeviceKind::Headset, 70, 0x0ECB, false),
        make(L"coolermaster:demo", L"Cooler Master MM712", DeviceKind::Mouse, 12, 0x2516, false),
        make(L"steam:demo", L"Steam Controller", DeviceKind::Gamepad, 50, 0x28DE, true),
        make(L"bt:demo-plain", L"Bluetooth Headphones", DeviceKind::Headset, 100, 0, true),  // charging at 100%: fully charged
    };
    DeviceStatus offline = make(L"demo:offline-receiver", L"Offline wireless headset", DeviceKind::Headset, -1, 0, false);
    offline.via = L"2.4 GHz receiver";
    offline.connected = false;
    devices.push_back(offline);  // hidden by default, shown when the opt-in setting is enabled
    return devices;
}

DWORD WINAPI Worker(LPVOID) {
    // At sign-in a USB receiver may enumerate before its wireless link is ready.
    constexpr DWORD startupPollDelays[] = { 3000, 7000, 15000 };
    size_t startupPoll = 0;
    HANDLE events[2] = { g_stopEvt, g_refreshEvt };
    for (;;) {
        AcquireSRWLockShared(&g_optionsLock);
        PollOptions options = g_pollOptions;
        ReleaseSRWLockShared(&g_optionsLock);
        auto* v = new std::vector<DeviceStatus>(g_demo ? DemoDevices() : PollDevices(options));
        if (!PostMessageW(g_hwnd, WM_RESULTS, 0, (LPARAM)v)) delete v;
        DWORD delay = g_pollIntervalMs;
        if (startupPoll < ARRAYSIZE(startupPollDelays)) delay = startupPollDelays[startupPoll++];
        if (WaitForMultipleObjects(2, events, FALSE, delay) == WAIT_OBJECT_0) return 0;
    }
}

void RefreshSoon(UINT ms) { SetTimer(g_hwnd, TIMER_DEBOUNCE, ms, nullptr); }

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreatedMsg && msg != 0) {  // Explorer restarted
        widget::Destroy();
        g_useWidget = false;
        g_alertIconAdded = false;
        KillTimer(g_hwnd, TIMER_ALERT_ICON);
        ReAddAll();
        Reconcile();
        return 0;
    }
    switch (msg) {
        case WM_RESULTS: {
            auto* v = reinterpret_cast<std::vector<DeviceStatus>*>(lp);
            OnResults(*v);
            delete v;
            return 0;
        }
        case WM_TRAY:
            switch (LOWORD(lp)) {
                case WM_CONTEXTMENU:
                case NIN_SELECT:
                case NIN_KEYSELECT: TogglePanel(); break;
            }
            return 0;
        case WM_WIDGET_CLICK:
            TogglePanel();
            return 0;
        case WM_ENDSESSION:  // sign-out / shutdown / installer restart manager
            if (wp) DestroyWindow(h);
            return 0;
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) RefreshSoon(2500);
            return TRUE;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC) RefreshSoon(5000);
            if (wp == PBT_POWERSETTINGCHANGE && lp) {
                auto* s = reinterpret_cast<const POWERBROADCAST_SETTING*>(lp);
                if (IsEqualGUID(s->PowerSetting, kDisplayStateGuid) && s->DataLength >= sizeof(DWORD)) {
                    DWORD state = *reinterpret_cast<const DWORD*>(s->Data);  // 0 off, 1 on, 2 dimmed
                    g_displayOn = state != 0;
                    ApplyHardware();
                }
            }
            return TRUE;
        case WM_TIMER:
            if (wp == TIMER_DEBOUNCE) { KillTimer(h, TIMER_DEBOUNCE); SetEvent(g_refreshEvt); }
            if (wp == TIMER_WIDGET) { Reconcile(); updates::Tick(h); }
            if (wp == TIMER_HARDWARE && hardware::Sample(g_hardware)) UpdateWidget();
            if (wp == TIMER_ALERT_ICON) {
                KillTimer(h, TIMER_ALERT_ICON);
                if (g_alertIconAdded) { TrayDelete(ALERT_ICON_ID); g_alertIconAdded = false; }
            }
            return 0;
        case WM_SETTINGCHANGE:
            if (lp && !lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet")) {
                bool light = ReadLightTaskbar();
                if (light != g_lightTaskbar) {
                    g_lightTaskbar = light;
                    ApplyAppTheme(light);
                    RedrawAll();
                    widget::SetLightTheme(light);
                    flyout::SetLight(light);
                }
            }
            return 0;
        case WM_DESTROY:
            flyout::Close();
            updates::Shutdown();
            KillTimer(h, TIMER_WIDGET);
            KillTimer(h, TIMER_ALERT_ICON);
            KillTimer(h, TIMER_HARDWARE);
            g_hardwareTimer = false;
            hardware::Shutdown();
            if (g_alertIconAdded) { TrayDelete(ALERT_ICON_ID); g_alertIconAdded = false; }
            widget::Destroy();
            SetEvent(g_stopEvt);
            if (g_worker) WaitForSingleObject(g_worker, 5000);
            for (auto& [k, e] : g_entries) {
                if (e.added) TrayDelete(e.uid);
                if (e.icon) DestroyIcon(e.icon);
            }
            if (g_placeholder) TrayDelete(PLACEHOLDER_ID);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// `BatteryHub.exe --list` prints what it finds, `--dump` every HID collection.
int ListToConsole(bool dump) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    auto write = [&](const std::wstring& s) {
        int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string u(n, 0);
        WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u.data(), n, nullptr, nullptr);
        DWORD w;
        WriteFile(out, u.data(), (DWORD)u.size(), &w, nullptr);
    };
    if (dump) {
        // Also saved to a file: PowerShell does not wait for this windowed exe, so console output can end up
        // after the prompt or get lost, and a double-click has no console at all.
        std::wstring text = DumpHidCollections();
        wchar_t path[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, path);
        wcscat_s(path, L"BatteryHub-dump.txt");
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            std::wstring crlf;
            for (wchar_t ch : text) crlf += ch == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, ch);
            int n = WideCharToMultiByte(CP_UTF8, 0, crlf.c_str(), (int)crlf.size(), nullptr, 0, nullptr, nullptr);
            std::string u = "\xEF\xBB\xBF" + std::string(n, 0);  // UTF-8 byte order mark, so Notepad shows it right
            WideCharToMultiByte(CP_UTF8, 0, crlf.c_str(), (int)crlf.size(), u.data() + 3, n, nullptr, nullptr);
            DWORD w;
            WriteFile(f, u.data(), (DWORD)u.size(), &w, nullptr);
            CloseHandle(f);
        }
        if (out && out != INVALID_HANDLE_VALUE) {
            write(text);
            write(std::wstring(L"\nAlso saved to ") + path + L"\n");
        } else {
            ShellExecuteW(nullptr, L"open", path, nullptr, nullptr, SW_SHOWNORMAL);  // no console: show the file
        }
        return 0;
    }
    auto list = PollDevices(SavedSources());
    if (list.empty()) write(L"No devices with battery info found.\n");
    for (auto& s : list) {
        Accent accent = BrandOf(s);
        std::wstring line = s.name + L"  [" + s.via + L"]  " +
                            (accent != Accent::None ? L"{" + std::wstring(StyleOf(accent).name) + L"}  " : L"");
        if (!s.connected) line += L"off / not connected";
        else if (s.asleep) line += L"asleep";
        else if (!s.levelText.empty()) line += s.levelText;
        else if (s.percent >= 0) line += std::to_wstring(s.percent) + L"%";
        else line += L"unknown";
        if (!s.detail.empty()) line += L" (" + s.detail + L")";
        if (s.full || (s.charging && s.percent >= 100)) line += L", fully charged";
        else if (s.charging) line += L", charging";
        if (s.millivolts) line += L", " + std::to_wstring(s.millivolts) + L" mV";
        write(line + L"   (" + s.key + L")\n");
    }
    return 0;
}

// Machine-readable device list, shared with the Linux entry point (src/json_output.h).
int ListJson() {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS))
            out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    std::string text = DevicesToJson(PollDevices(SavedSources()));  // UTF-8
    if (out && out != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(out, text.data(), (DWORD)text.size(), &written, nullptr);
    }
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    if (cmdLine && wcsstr(cmdLine, L"--json")) return ListJson();
    if (cmdLine && wcsstr(cmdLine, L"--help")) {
        MessageBoxW(nullptr,
                    L"BatteryHub options:\n\n"
                    L"--list   Print devices and battery levels\n"
                    L"--json   Print a JSON array of devices and battery levels\n"
                    L"--dump   Print every HID collection and device\n"
                    L"--demo   Show sample devices\n"
                    L"--quit   Quit a running instance",
                    L"BatteryHub", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int applyResult = argv ? updates::RunApplyMode(argc, argv) : -1;
    if (argv) LocalFree(argv);
    if (applyResult >= 0) return applyResult;
    if (cmdLine && wcsstr(cmdLine, L"--list")) return ListToConsole(false);
    if (cmdLine && wcsstr(cmdLine, L"--dump")) return ListToConsole(true);
    if (cmdLine && wcsstr(cmdLine, L"--quit")) {  // used by the installer before upgrading/uninstalling
        if (HWND w = FindWindowW(L"WirelessBatteryWnd", nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            HANDLE running = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
            if (!running) return 1;
            PostMessageW(w, WM_CLOSE, 0, 0);
            DWORD exited = WaitForSingleObject(running, 30000);
            CloseHandle(running);
            if (exited != WAIT_OBJECT_0) return 1;
        }
        return 0;
    }
    g_inst = inst;
    g_demo = cmdLine && wcsstr(cmdLine, L"--demo");

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\WirelessBatteryTray");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    updates::Initialize();

    g_lightTaskbar = ReadLightTaskbar();
    ApplyAppTheme(g_lightTaskbar);
    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"WirelessBatteryWnd";
    RegisterClassExW(&wc);
    // A hidden top-level window (not message-only) so it receives the TaskbarCreated broadcast.
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_hwnd) return 1;

    DEV_BROADCAST_DEVICEINTERFACE_W filter{ sizeof(filter) };
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = GUID_DEVINTERFACE_HID;
    HDEVNOTIFY notify = RegisterDeviceNotificationW(g_hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    // Display on / off, so the hardware readings pause while nobody can see them.
    HPOWERNOTIFY displayNotify = RegisterPowerSettingNotification(g_hwnd, &kDisplayStateGuid, DEVICE_NOTIFY_WINDOW_HANDLE);

    g_refreshEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_stopEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_wantWidget = LoadWidgetMode();
    g_hideLastKnown = LoadHideLastKnown();
    g_showDisconnectedDevices = LoadShowDisconnectedDevices();
    g_widgetBackground = LoadWidgetBackground();
    g_brandColors = LoadBrandColors();
    g_showCharging = LoadShowCharging();
    widget::SetShowCharging(g_showCharging);
    g_stacked = LoadStacked();
    g_hardwareMask = LoadHardwareMask();
    g_hardwareSeconds = LoadHardwareSeconds();
    g_pollIntervalMs = LoadPollSeconds() * 1000;
    widget::SetStacked(g_stacked);
    widget::SetBackground(g_widgetBackground);  // remembered by the widget across re-creation
    i18n::Init();
    g_widgetMonitor = LoadWidgetMonitor();
    widget::SetMonitorChoice(g_widgetMonitor);
    LoadHidden();
    LoadPaused();
    for (const auto& [key, d] : g_paused) {  // listed in the menu without being read
        auto& e = g_entries[key];
        e.uid = StableId(key);
        e.st.key = key;
        e.st.name = d.name;
        e.st.vid = d.vid;
        e.st.pid = d.pid;
    }
    const PollOptions saved = SavedSources();
    g_readBluetooth = saved.bluetooth;
    g_readXInput = saved.xinput;
    UpdatePollOptions();  // before the worker's first poll
    LoadOrder();
    LoadAliases();
    LoadAlertThresholds();
    Reconcile();
    UpdatePlaceholder();  // something to click on until the first poll finishes
    SetTimer(g_hwnd, TIMER_WIDGET, 1000, nullptr);
    g_worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    // drain results posted after shutdown started
    while (PeekMessageW(&m, nullptr, WM_RESULTS, WM_RESULTS, PM_REMOVE)) delete reinterpret_cast<std::vector<DeviceStatus>*>(m.lParam);
    if (notify) UnregisterDeviceNotification(notify);
    if (displayNotify) UnregisterPowerSettingNotification(displayNotify);
    if (g_worker) CloseHandle(g_worker);
    ReleaseMutex(mutex);
    return 0;
}
