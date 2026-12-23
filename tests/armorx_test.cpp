// unit: the controller is reached only over Bluetooth LE; the adverts, the level read and USB are simulated.
// Armor X Pro: its dongle shares 045E:0B12 with a real Xbox pad, so the id is only claimed while an Armor X is about.
#include <windows.h>
#include <cfgmgr32.h>
#include <atomic>
static std::atomic<ULONGLONG> clockMs{ 1000 };
static const wchar_t* usb = L"USB\\VID_045E&PID_0B12\\1";
static CONFIGRET FakeSize(ULONG* len, const wchar_t*, ULONG) { *len = (ULONG)wcslen(usb) + 1; return CR_SUCCESS; }
static CONFIGRET FakeList(const wchar_t*, wchar_t* out, ULONG, ULONG) { wcscpy(out, usb); return CR_SUCCESS; }
#undef CM_Get_Device_ID_List_Size
#undef CM_Get_Device_ID_List
#define CM_Get_Device_ID_List_SizeW FakeSize
#define CM_Get_Device_ID_ListW FakeList
#define GetTickCount64() clockMs.load()
#include "../src/drivers/armorx.cpp"
#undef GetTickCount64

#include <cassert>
#include <cstdio>

namespace {
std::atomic<int> level{ -1 }, reads{ 0 };
bool Claimed() {
    PollContext ctx;
    PollArmorX(ctx);
    return ctx.IsClaimed(0x045E, 0x0B12);
}
void WaitForReads(int n) {
    for (int i = 0; i < 300 && reads < n; ++i) Sleep(10);
    assert(reads == n);
    Sleep(50);  // the thread stores the reading right after the read
}
}  // namespace

int ReadLeBatteryLevel(UINT64 address, bool randomAddress, bool) {
    assert(address == 0xA1);
    const int value = level;
    if (value >= 0 || !randomAddress) ++reads;
    return value;
}
void BleWantActiveScan() {}
bool EnsureBleWatcher() { return true; }

int main() {
    assert(!Claimed());  // an Xbox pad: nothing heard
    ArmorXOnAdvert(0xA1);
    level = 64;
    assert(Claimed());
    WaitForReads(1);

    clockMs += 9 * 60 * 1000;
    assert(Claimed());  // the level read kept it known
    WaitForReads(2);
    level = -1;
    clockMs += 9 * 60 * 1000;
    assert(Claimed());
    WaitForReads(3);
    clockMs += 2 * 60 * 1000;
    assert(!Claimed());  // neither heard nor read for ten minutes

    ArmorXOnAdvert(0xA1);
    assert(Claimed());
    WaitForReads(4);
    usb = L"USB\\VID_0000&PID_0000\\1";
    assert(!Claimed());
    usb = L"USB\\VID_045E&PID_0B12\\2";
    assert(!Claimed());  // back on: it may be an Xbox pad this time
    std::puts("Armor X Pro tests passed (claims the dongle only while the controller is about).");
}
