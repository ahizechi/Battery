// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the AJAZZ AJ139 MC branch of PollMiscMice with a fake A8A5 dongle (no HID hardware).
#include "../src/drivers/drivers.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <deque>

namespace {
std::deque<std::vector<BYTE>> replies;
int writes;

// Battery reply as documented for the AJ139 V2 MC: AA 30 header, byte 8 = percent, byte 9 = USB power.
std::vector<BYTE> Reply(BYTE percent, BYTE usb) {
    std::vector<BYTE> r(64, 0);
    r[0] = 0xAA;
    r[1] = 0x30;
    r[8] = percent;
    r[9] = usb;
    return r;
}

HidColl Coll(USHORT vid, USHORT pid, USHORT page = 0xFF01, USHORT usage = 0x0010) {
    HidColl c;
    c.vid = vid;
    c.pid = pid;
    c.caps.UsagePage = page;
    c.caps.Usage = usage;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 65;
    return c;
}

PollContext Poll(std::vector<HidColl> colls, std::deque<std::vector<BYTE>> input) {
    replies = input;
    writes = 0;
    PollContext ctx;
    ctx.colls = colls;
    PollMiscMice(ctx);
    return ctx;
}
}  // namespace

std::vector<HidColl> EnumHid() { return {}; }
bool HidDev::Open(const HidColl& c) { c_ = c; return true; }
bool HidDev::OpenReadOnly(const HidColl& c) { c_ = c; return true; }
bool HidDev::OpenFeatureOnly(const HidColl& c) { c_ = c; return true; }
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    // Only the read-only battery query (55 30 A5 ...) may reach the dongle.
    assert(data.size() >= 4 && data[0] == 0x00 && data[1] == 0x55 && data[2] == 0x30 && data[3] == 0xA5);
    ++writes;
    return true;
}
int HidDev::Read(std::vector<BYTE>& buf, int) {
    if (replies.empty()) return -1;
    buf = replies.front();
    replies.pop_front();
    return (int)buf.size();
}
bool HidDev::SetFeature(const std::vector<BYTE>&) { return false; }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { return false; }
std::wstring HidProduct(const HidColl&) { return L"2.4G Wireless Receiver"; }
std::wstring Hex4(USHORT v) {
    wchar_t text[8];
    swprintf(text, 8, L"%04X", v);
    return text;
}
int Clamp100(int v) { return std::clamp(v, 0, 100); }

int main() {
    // AJ139 V3 MC dongle (A8A5:2266): same FF01:0010 65/65 collection as the V2 MC.
    auto ctx = Poll({ Coll(0xA8A5, 0x2266) }, { Reply(76, 0) });
    assert(ctx.out.size() == 1 && writes == 1);
    assert(ctx.out[0].key == L"ajazz139:A8A5:2266" && ctx.out[0].percent == 76 && !ctx.out[0].charging);
    assert(ctx.out[0].via == L"2.4 GHz receiver" && ctx.out[0].kind == DeviceKind::Mouse);
    assert(ctx.IsClaimed(0xA8A5, 0x2266));

    // Charging on USB power; a 0 from the dongle means the mouse is off.
    ctx = Poll({ Coll(0xA8A5, 0x2266) }, { Reply(55, 1) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 55 && ctx.out[0].charging);
    ctx = Poll({ Coll(0xA8A5, 0x2266) }, { Reply(0, 0) });
    assert(ctx.out.size() == 1 && !ctx.out[0].connected && ctx.out[0].percent < 0);

    // Unrelated AA FA pushes are skipped until the battery reply.
    auto push = Reply(0, 0);
    push[1] = 0xFA;
    ctx = Poll({ Coll(0xA8A5, 0x2266) }, { push, Reply(42, 0) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 42);

    // The V2 MC id keeps working.
    ctx = Poll({ Coll(0xA8A5, 0x2255) }, { Reply(90, 0) });
    assert(ctx.out.size() == 1 && ctx.out[0].key == L"ajazz139:A8A5:2255" && ctx.out[0].percent == 90);

    // Its other vendor collections (FF06:0002 64/64) are never written to, and no cable id is assumed for 2266.
    auto other = Coll(0xA8A5, 0x2266, 0xFF06, 0x0002);
    other.caps.InputReportByteLength = other.caps.OutputReportByteLength = 64;
    ctx = Poll({ other, Coll(0xA8A4, 0x2266) }, { Reply(76, 0) });
    assert(ctx.out.empty() && writes == 0);

    std::puts("ajazz_aj139_driver_test: ok");
}
