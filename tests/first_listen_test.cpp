// unit: the devices are reached only through HID; a simulated transport and clock replay their reports.
// Receivers that only push their level (Xenta, EWEADN X23, Glorious Model I 2, Rapoo): no poll waits for a report. The
// first one asks for an early second poll instead, until the mouse has had its time.
#include "../src/drivers/drivers.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>

static ULONGLONG fakeNow = 1000000;
#define GetTickCount64() fakeNow
#include "../src/drivers/misc_mice.cpp"
#include "../src/drivers/fnatic_eweadn_x23.cpp"
#include "../src/drivers/glorious_model_i2.cpp"
#include "../src/drivers/rapoo.cpp"
#undef GetTickCount64

namespace {
bool dead = false;  // the open handle was cut off by a receiver reset: reads fail at once until it is opened again
int opens = 0;
std::deque<std::vector<BYTE>> queued;  // reports that have arrived and not been read

struct Case {
    const char* name;
    void (*poll)(PollContext&);
    HidColl coll;
    std::vector<BYTE> report;
    int level;
    unsigned firstReportMs;  // how long the device can take for enough reports
};

HidColl Coll(USHORT vid, USHORT pid, int iface, USHORT page, USHORT usage, USHORT in) {
    HidColl c;
    c.vid = vid;
    c.pid = pid;
    c.iface = iface;
    c.caps.UsagePage = page;
    c.caps.Usage = usage;
    c.caps.InputReportByteLength = in;
    c.path = L"test#" + Hex4(vid) + Hex4(pid);
    return c;
}
PollContext Poll(const Case& t, bool plugged = true, bool early = false) {
    PollContext ctx;
    ctx.early = early;
    if (plugged) ctx.colls = { t.coll };
    t.poll(ctx);
    return ctx;
}
}  // namespace

std::vector<HidColl> EnumHid() { return {}; }
bool HidDev::Open(const HidColl& c) { c_ = c; dead = false; opens++; return true; }
bool HidDev::OpenReadOnly(const HidColl& c) { return Open(c); }
bool HidDev::OpenFeatureOnly(const HidColl& c) { return Open(c); }
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>&, int) { assert(false && "listen only"); return false; }
int HidDev::Read(std::vector<BYTE>& buf, int timeout) {
    if (dead) return -1;
    if (queued.empty()) {
        fakeNow += timeout;
        return -1;
    }
    buf = queued.front();
    queued.pop_front();
    return (int)buf.size();
}
bool HidDev::SetFeature(const std::vector<BYTE>&) { return false; }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { return false; }
std::wstring HidProduct(const HidColl&) { return L"Receiver"; }
std::wstring Hex4(USHORT v) {
    wchar_t text[8];
    swprintf(text, 8, L"%04X", v);
    return text;
}
int Clamp100(int v) { return std::clamp(v, 0, 100); }

int main() {
    const Case cases[] = {
        { "Xenta", PollMiscMice, Coll(0x1D57, 0xFA60, 2, 0x000A, 0, 5), { 0x03, 0x50, 0x40, 0x01, 0x45 }, 69, 5000 },
        { "X23", PollEweadnX23, Coll(0x04F3, 0x026F, 1, 0x000A, 0, 32), { 0x04, 0x01, 0x02, 0x02, 0x2A }, 42, 6000 },
        { "Model I 2", PollGloriousModelI2, Coll(0x093A, 0x821D, 1, 0xFF00, 0xFF00, 8), { 0x06, 0xFB, 0x37, 0, 0, 0, 0, 0 }, 55, 45000 },
        { "Rapoo", PollRapoo, Coll(0x24AE, 0x1233, 1, 0xFF00, 2, 7), { 0xBB, 0xB0, 0x71, 0x84, 3, 1, 88 }, 88, 10000 },
    };
    for (const Case& t : cases) {
        std::printf("%s\n", t.name);
        std::fflush(stdout);
        // Nothing heard yet: no waiting, nothing said about the mouse, and an early second poll.
        ULONGLONG began = fakeNow;
        auto ctx = Poll(t);
        assert(fakeNow - began < 200);
        assert(ctx.out.empty() && ctx.againMs > 0 && ctx.againMs <= t.firstReportMs);

        // By then the reports have queued on the open handle.
        fakeNow += ctx.againMs;
        queued = { t.report, t.report };
        ctx = Poll(t, true, true);
        assert(ctx.out.size() == 1 && ctx.out[0].percent == t.level && ctx.againMs == 0);

        // A mouse that is off: the early polls end once it has had its time, and regular polls never ask again.
        Poll(t, false);
        began = fakeNow;
        int polls = 0;
        for (ctx = Poll(t); ctx.againMs; ctx = Poll(t, true, true)) {
            fakeNow += ctx.againMs;
            assert(++polls <= 3);
        }
        assert(polls >= 1 && fakeNow - began < t.firstReportMs + 1000);
        fakeNow += 60000;
        began = fakeNow;
        ctx = Poll(t);
        assert(fakeNow - began < 200);
        assert(ctx.againMs == 0 && (ctx.out.empty() || ctx.out[0].percent < 0));
        Poll(t, false);
    }

    // A Rapoo receiver that was reset: opened again once per regular poll, and the early polls still end.
    const Case& rapoo = cases[3];
    queued = { rapoo.report };
    assert(Poll(rapoo).out.size() == 1);
    dead = true;
    opens = 0;
    auto ctx = Poll(rapoo);
    assert(opens == 1 && ctx.out.empty() && ctx.againMs > 0);
    int polls = 0;
    for (; ctx.againMs; ctx = Poll(rapoo, true, true)) {
        dead = true;
        fakeNow += ctx.againMs;
        assert(++polls <= 3);
    }
    assert(opens == 1);
    std::puts("first_listen_test: ok");
}
