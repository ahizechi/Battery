// unit: needs devices that fall silent, are full or are hidden; no such device can be attached to a test run.
// From a poll's results to the panel's rows, through the app's own OnResults and pages.
#include <windows.h>
#include <shellapi.h>
static ULONGLONG now = 1000000;
static BOOL FakeNotifyIcon(DWORD, NOTIFYICONDATAW*) { return TRUE; }
#define GetTickCount64() now
#define Shell_NotifyIconW FakeNotifyIcon
#define PollDevices FakePoll
static DWORD FakeWait(DWORD, const HANDLE*, BOOL, DWORD ms);
#define WaitForMultipleObjects FakeWait
static void FakeSleep(DWORD ms) { now += ms; }
#define Sleep FakeSleep
#define wWinMain AppMain
#include "../src/main.cpp"
#undef wWinMain
#undef GetTickCount64
#undef WaitForMultipleObjects
#undef Sleep

#include <cassert>
#include <cstdio>

namespace {
std::vector<DeviceStatus> attached;      // what a poll finds, except what it is told to skip
std::vector<unsigned> again;             // how soon each poll in turn asks to be repeated
std::vector<unsigned> nextPoll;          // what each poll was told about the next one
std::vector<bool> early;                 // and about itself
std::vector<DWORD> waits;                // the worker's waits between polls
void (*duringPoll)() = nullptr;          // what the user does while the poll runs
}  // namespace

std::vector<DeviceStatus> FakePoll(const PollOptions& options, unsigned* againMs) {
    if (againMs) *againMs = nextPoll.size() < again.size() ? again[nextPoll.size()] : 0;
    nextPoll.push_back(options.nextPollMs);
    early.push_back(options.early);
    std::vector<DeviceStatus> found;
    for (const auto& s : attached)
        if (std::find(options.skip.begin(), options.skip.end(), std::make_pair(s.vid, s.pid)) == options.skip.end()) found.push_back(s);
    if (duringPoll) duringPoll();
    return found;
}
static size_t pollsToRun = 1;
static DWORD FakeWait(DWORD, const HANDLE*, BOOL, DWORD ms) {
    waits.push_back(ms);
    return waits.size() >= pollsToRun ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
}

namespace {
const std::wstring kScratch = L"Software\\BatteryHubTest" + std::to_wstring(GetCurrentProcessId());

DeviceStatus Mouse(int percent) {
    DeviceStatus s;
    s.key = L"test:mouse";
    s.name = L"Example Mouse";
    s.kind = DeviceKind::Mouse;
    s.via = L"2.4 GHz receiver";
    s.graceSec = 1800;
    s.percent = percent;
    return s;
}
flyout::Row Row(DeviceStatus s) {
    std::vector<DeviceStatus> results{ std::move(s) };
    OnResults(results, {});
    return HomePage().rows.at(0);
}
// The app's worker and window: `polls` polls in a row, then their results handled as the message loop does.
void RunWorker(size_t polls) {
    waits.clear();
    nextPoll.clear();
    early.clear();
    pollsToRun = polls;
    Worker(nullptr);
    MSG m;
    while (PeekMessageW(&m, g_hwnd, WM_RESULTS, WM_RESULTS, PM_REMOVE)) DispatchMessageW(&m);
}
std::wstring PageText() {  // everything the device's own page says
    std::wstring all;
    for (const auto& r : DevicePage(L"test:mouse").rows) all += r.text + L"|" + r.detail + L"|";
    return all;
}
}  // namespace

int main() {
    HKEY key;  // stands in for HKCU: the installed app's settings are neither read nor written
    assert(RegCreateKeyExW(HKEY_CURRENT_USER, kScratch.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, nullptr) == ERROR_SUCCESS);
    assert(RegOverridePredefKey(HKEY_CURRENT_USER, key) == ERROR_SUCCESS);
    g_useWidget = true;

    // How a device is connected is on its own page; its row has a second line only when there is a state to tell.
    auto row = Row(Mouse(64));
    assert(row.value == L"64%" && row.detail.empty() && !row.charging && !row.dim);
    assert(PageText().find(L"2.4 GHz receiver") != std::wstring::npos);
    DeviceStatus s = Mouse(64);
    s.charging = true;
    row = Row(s);
    assert(row.detail == L"Charging" && row.charging);
    s = Mouse(100);
    s.full = true;
    row = Row(s);
    assert(row.detail == L"Fully charged" && row.charging);  // green, as on the taskbar

    // No answer from behind the receiver: the last level, dimmed, for the device's grace period; then off.
    Row(Mouse(64));
    s = Mouse(-1);
    s.connected = false;
    s.silent = true;
    now += 60 * 1000;
    row = Row(s);
    assert(row.value == L"64%" && row.dim && row.detail == L"Asleep");
    now += 1700 * 1000;
    assert(Row(s).detail == L"Asleep");  // each silent poll must not extend the period
    now += 60 * 1000;
    row = Row(s);
    assert(row.percent < 0 && row.dim && row.detail == L"Off / not connected");
    row = Row(Mouse(63));
    assert(row.value == L"63%" && !row.dim);
    // The device said it is off: no grace.
    s.silent = false;
    assert(Row(s).detail == L"Off / not connected");

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.lpszClassName = L"BatteryHubTestWnd";
    assert(RegisterClassW(&wc));
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    assert(g_hwnd);

    // A device hidden for hours is not read. Shown again while a poll that skips it is running, it stays listed.
    s = Mouse(63);
    s.vid = 0x1234;
    s.pid = 0x5678;
    attached = { s };
    RunWorker(1);
    ToggleHidden(s.key);
    now += 3 * 3600 * 1000;
    RunWorker(1);
    assert(g_entries.count(s.key));
    duringPoll = [] { ToggleHidden(L"test:mouse"); };
    RunWorker(1);
    duringPoll = nullptr;
    assert(!IsHidden(s.key) && g_entries.count(s.key));
    RunWorker(1);
    assert(HomePage().rows.at(0).value == L"63%");
    attached.clear();  // unplugged: a poll that did look for it lets it go, after its grace period
    now += 3 * 3600 * 1000;
    RunWorker(1);
    assert(!g_entries.count(s.key));

    // Any program can post this message: what it carries is not used.
    SendMessageW(g_hwnd, WM_RESULTS, 0, 1);

    // "Check every hour": a level that is on its way brings the next poll forward, once per request.
    g_pollIntervalMs = 3600 * 1000;
    again = { 0, 0, 0, 4000, 0, 0 };
    RunWorker(6);
    assert((waits == std::vector<DWORD>{ 3000, 7000, 15000, 4000, 3600000, 3600000 }));
    assert((nextPoll == std::vector<unsigned>{ 3000, 7000, 15000, 3600000, 3600000, 3600000 }));

    assert((early == std::vector<bool>{ false, false, false, false, true, false }));

    // --json has no next poll, so it waits a little for that level and looks again.
    nextPoll.clear();
    early.clear();
    again = { 45000, 45000 };
    const ULONGLONG began = now;
    ListJson();
    assert((nextPoll == std::vector<unsigned>{ ~0u, ~0u }) && now - began <= 6000);
    assert((early == std::vector<bool>{ false, true }));
    nextPoll.clear();
    again.clear();
    ListJson();
    assert(nextPoll.size() == 1);

    // One name for one thing: "Refresh" is the button, "Check every" the interval.
    assert(HardwareRatePage().title == L"Check every" && HardwarePage().rows.back().text == L"Check every");
    assert(HomePage().footer.at(0).text == L"Refresh");

    RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
    RegCloseKey(key);
    RegDeleteTreeW(HKEY_CURRENT_USER, kScratch.c_str());
    std::puts("App device tests passed (grace, rows, names).");
}
