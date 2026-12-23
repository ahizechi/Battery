// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Steam Controllers with a simulated HID transport and clock: a silent receiver must not hold the poll, and
// the device key must survive another USB port.
#include <windows.h>
static ULONGLONG now = 1000;  // moves only while a read waits
#define GetTickCount64() now
#include "../src/drivers/steam_controller.cpp"
#undef GetTickCount64

#include <cassert>
#include <cstdio>

namespace {
std::vector<BYTE> report;      // what the controller sends
ULONGLONG everyMs = 0;         // how long after the previous one; 0 = never

HidColl Collection(USHORT pid, const wchar_t* path) {
    HidColl c;
    c.path = path;
    c.vid = 0x28DE;
    c.pid = pid;
    c.caps.UsagePage = 0xFF00;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = 65;
    return c;
}
PollContext Poll(std::vector<HidColl> colls) {
    PollContext ctx;
    ctx.colls = std::move(colls);
    PollSteamController(ctx);
    return ctx;
}
std::vector<BYTE> Battery2026(BYTE percent, BYTE state) {
    std::vector<BYTE> r(64, 0);
    r[0] = 0x43; r[1] = state; r[2] = percent;
    return r;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; return true; }
void HidDev::Close() {}
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    if (!everyMs || everyMs > (ULONGLONG)timeoutMs) { now += timeoutMs; return -1; }
    now += everyMs;
    out = report;
    return (int)out.size();
}
std::wstring HidProduct(const HidColl&) { return L"Steam Controller"; }
std::wstring Hex4(USHORT v) { wchar_t t[8]; swprintf(t, 8, L"%04X", v); return t; }

int main() {
    // Nothing plugged in behind them: the 2026 receivers and links give up quickly.
    for (USHORT pid : { 0x1302, 0x1303, 0x1304, 0x1305 }) {
        const ULONGLONG start = now;
        assert(Poll({ Collection(pid, L"a") }).out.empty());
        assert(now - start <= 300);
    }
    // The 2015 receiver sends its battery with the idle message, so it is given time, within the 4 s limit.
    ULONGLONG start = now;
    assert(Poll({ Collection(0x1142, L"a") }).out.empty());
    assert(now - start > 1000 && now - start <= 4000);

    // Same key on another USB port; a second controller behind the same kind of receiver gets its own.
    report = Battery2026(64, 2);
    everyMs = 10;
    auto ctx = Poll({ Collection(0x1305, L"port-1") });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 64 && ctx.out[0].charging);
    const std::wstring key = ctx.out[0].key;
    assert(Poll({ Collection(0x1305, L"port-2") }).out[0].key == key);
    ctx = Poll({ Collection(0x1305, L"port-1"), Collection(0x1305, L"port-2") });
    assert(ctx.out.size() == 2 && ctx.out[0].key == key && ctx.out[1].key == key + L"#2");
    std::puts("Steam Controller tests passed (silent receivers, stable key).");
}
