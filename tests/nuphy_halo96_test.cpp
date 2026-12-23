// unit: the devices are reached only through HID; a simulated transport replays their replies.
// NuPhy Halo96 V2: the device key must survive another USB port. Frames: docs/nuphy-halo96-v2.md.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>
#include <iterator>

namespace {
HidColl Receiver(const wchar_t* path) {
    HidColl c;
    c.path = path;
    c.vid = 0x19F5;
    c.pid = 0x3247;
    c.iface = 1;
    c.caps.UsagePage = 0x000C;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = 3;
    return c;
}
// Each receiver is read on a thread of its own, so the first polls come before its burst.
std::vector<DeviceStatus> Poll(const std::vector<HidColl>& colls) {
    for (int tries = 0; tries < 200; ++tries, Sleep(10)) {
        PollContext ctx;
        ctx.colls = colls;
        PollNuphyHalo96(ctx);
        if (ctx.out.size() == colls.size()) return ctx.out;
    }
    return {};
}
}  // namespace

bool HidDev::OpenReadOnly(const HidColl& c) { c_ = c; h_ = (HANDLE)1; return true; }
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    static const BYTE usages[] = { 0x07, 0x0C, 0x10, 0x00 };  // start, 4, 0, release: 0x40 = 64 %
    static thread_local size_t next = 0;
    if (next == std::size(usages)) { Sleep(timeoutMs); return -1; }
    out = { 0x03, usages[next++], 0x00 };
    return 3;
}
std::wstring HidProduct(const HidColl&) { return L"NuPhy Halo96 V2 Dongle"; }

int main() {
    auto first = Poll({ Receiver(L"port-1") });
    assert(first.size() == 1 && first[0].percent == 64 && !first[0].charging);
    const std::wstring key = first[0].key;
    auto moved = Poll({ Receiver(L"port-2") });
    assert(moved.size() == 1 && moved[0].key == key);
    auto two = Poll({ Receiver(L"port-1"), Receiver(L"port-2") });
    assert(two.size() == 2 && two[0].key == key && two[1].key == key + L"#2");
    std::puts("NuPhy Halo96 V2 tests passed (stable key).");
}
