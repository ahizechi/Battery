// unit: a switched-off source shows only as work not done; the device list is simulated, the poll order is real.
#include <windows.h>
#define EnumHid RealEnumHid
#include "../src/hid.cpp"
#undef EnumHid
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>

static int jieliPolls = 0, jblPolls = 0, jblStops = 0;
void PollLogitechG435Jieli(PollContext& ctx) { assert(ctx.colls.size() == 1); ++jieliPolls; }
void PollJblSpeaker(PollContext&) { ++jblPolls; }
void StopJblSpeaker() { ++jblStops; }

std::vector<HidColl> EnumHid() {
    HidColl c;  // the G435's Jieli receiver
    c.path = L"\\\\?\\hid#simulated";
    c.vid = 0x4C4A;
    c.pid = 0x4155;
    c.caps.UsagePage = 0xFF00;
    c.caps.Usage = 0x0001;
    return { c };
}

int main() {
    PollOptions off;
    off.bluetooth = off.xinput = false;
    for (const auto& s : PollDevices(off)) assert(s.vid != 0x4C4A);  // no other driver takes the receiver
    // The G435's level is read from Windows' Bluetooth data and the JBL thread reads over Bluetooth.
    assert(jieliPolls == 0 && jblPolls == 0 && jblStops == 1);
    std::puts("Device poll tests passed (Bluetooth off: not read).");
}
