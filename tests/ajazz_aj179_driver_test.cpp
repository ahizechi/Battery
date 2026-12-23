// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the AJAZZ AJ179 branch of PollMiscMice: command 10, 33-byte summed reports on interface 2.
#include "../src/drivers/drivers.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <deque>

namespace {
std::deque<std::vector<BYTE>> replies;
int opens, writes;

// 32-byte reply (report id already dropped): model code at 4..7, charging at 12, level at 13, link at 14.
std::vector<BYTE> Reply(BYTE charging, BYTE percent, BYTE linked) {
    std::vector<BYTE> r = { 0x10, 0x00, 0x01, 0x0B, 'M', '1', '7', '9', 0x01, 0x16, 0x11, 0xAA, charging, percent, linked };
    r.resize(32, 0);
    unsigned sum = 0;
    for (int i = 4; i <= 30; ++i) sum += r[i];
    r[31] = (BYTE)sum;
    return r;
}

HidColl Coll(USHORT vid, int iface = 2, USHORT length = 33) {
    HidColl c;
    c.vid = vid;
    c.pid = 0x5C2F;
    c.iface = iface;
    c.caps.UsagePage = 0xFF02;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = length;
    return c;
}

PollContext Poll(HidColl coll, std::deque<std::vector<BYTE>> input) {
    replies = input;
    opens = writes = 0;
    PollContext ctx;
    ctx.colls = { coll };
    PollMiscMice(ctx);
    return ctx;
}
}  // namespace

std::vector<HidColl> EnumHid() { return {}; }
bool HidDev::Open(const HidColl& c) { c_ = c; ++opens; return true; }
bool HidDev::OpenReadOnly(const HidColl& c) { return Open(c); }
bool HidDev::OpenFeatureOnly(const HidColl& c) { return Open(c); }
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    assert((data == std::vector<BYTE>{ 0x00, 0x10 }));  // only the read-only device-info request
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
std::wstring HidProduct(const HidColl&) { return L"Wireless-Receiver"; }
std::wstring Hex4(USHORT v) {
    wchar_t text[8];
    swprintf(text, 8, L"%04X", v);
    return text;
}
int Clamp100(int v) { return std::clamp(v, 0, 100); }

int main() {
    // On its receiver, on battery.
    auto ctx = Poll(Coll(0x249A), { Reply(0, 64, 1) });
    assert(ctx.out.size() == 1 && writes == 1 && ctx.IsClaimed(0x249A, 0x5C2F));
    assert(ctx.out[0].percent == 64 && !ctx.out[0].charging && ctx.out[0].connected);
    assert(ctx.out[0].name == L"Ajazz AJ179" && ctx.out[0].key == L"ajazz:249A:5C2F");
    assert(ctx.out[0].kind == DeviceKind::Mouse && ctx.out[0].via == L"2.4 GHz receiver");

    // On its cable: the link flag does not matter there.
    ctx = Poll(Coll(0x248A), { Reply(1, 80, 0) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 80 && ctx.out[0].charging && ctx.out[0].connected);
    assert(ctx.out[0].via == L"USB cable");

    // No mouse behind the receiver: listed as switched off, never with a level.
    ctx = Poll(Coll(0x249A), { Reply(0, 64, 0) });
    assert(ctx.out.size() == 1 && !ctx.out[0].connected && ctx.out[0].percent == -1);

    // The request echoed back with an empty payload has a valid sum of 0: never a level.
    std::vector<BYTE> echo(32, 0);
    echo[0] = 0x10;
    ctx = Poll(Coll(0x249A), { echo });
    assert(ctx.out.size() == 1 && !ctx.out[0].connected && ctx.out[0].percent == -1);
    ctx = Poll(Coll(0x248A), { echo });  // the cable has no link flag that would catch it
    assert(ctx.out.empty());

    // Replies to other commands and damaged ones are skipped until a good one arrives.
    auto damaged = Reply(0, 50, 1);
    damaged[31] ^= 0xFF;
    auto foreign = Reply(0, 50, 1);
    foreign[0] = 0x30;
    ctx = Poll(Coll(0x249A), { foreign, damaged, Reply(0, 42, 1) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 42);
    ctx = Poll(Coll(0x249A), { damaged });
    assert(ctx.out.empty());

    // A level above 100 is refused, and so is a receiver that says nothing.
    ctx = Poll(Coll(0x249A), { Reply(0, 101, 1) });
    assert(ctx.out.empty());
    ctx = Poll(Coll(0x249A), {});
    assert(ctx.out.empty() && writes == 1);

    // Another interface or report length is not this collection: nothing is opened.
    for (const HidColl& other : { Coll(0x249A, 1), Coll(0x249A, 2, 65) }) {
        ctx = Poll(other, { Reply(0, 64, 1) });
        assert(ctx.out.empty() && opens == 0 && writes == 0);
    }

    std::puts("ajazz_aj179_driver_test: ok");
}
