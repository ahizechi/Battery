// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the MCHOSE GLW keyboard poller (3837:3033 receiver, Mix 87-III 3837:300D) without HID hardware.
#include "../src/drivers/drivers.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <deque>

namespace {
std::deque<std::vector<BYTE>> replies;
int writes;

// GLW func-config reply (command 05, offset 0, 56 bytes): AA 05 00 <sum> 38 00 00 00, payload from byte 8,
// payload[32] = battery (bit 7 charging). Sum = size + offset + payload bytes.
std::vector<BYTE> FuncConfig(BYTE battery) {
    std::vector<BYTE> r(64, 0);
    r[0] = 0xAA;
    r[1] = 0x05;
    r[4] = 56;
    r[8 + 32] = battery;
    int sum = 0;
    for (int i = 4; i < 8 + 56; i++) sum += r[i];
    r[3] = (BYTE)sum;
    return r;
}

HidColl Coll(USHORT pid, USHORT page = 0x0001, USHORT usage = 0x0000) {
    HidColl c;
    c.vid = 0x3837;
    c.pid = pid;
    c.iface = 1;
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
    PollMchoseKeyboard(ctx);
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; return true; }
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    // Only the read-only func-config read: 55 05 00 <sum> 38 00 00 00.
    const std::vector<BYTE> expected = { 0x00, 0x55, 0x05, 0x00, 56, 56, 0x00, 0x00, 0x00 };
    assert(data == expected);
    ++writes;
    return true;
}
int HidDev::Read(std::vector<BYTE>& buf, int) {
    if (replies.empty()) return -1;
    buf = replies.front();
    replies.pop_front();
    return (int)buf.size();
}
std::wstring HidProduct(const HidColl& c) { return c.pid == 0x3033 ? L"MCHOSE G75 V2 2.4G" : L""; }
std::wstring Hex4(USHORT v) {
    wchar_t text[8];
    swprintf(text, 8, L"%04X", v);
    return text;
}
int Clamp100(int v) { return std::clamp(v, 0, 100); }

int main() {
    // Mix 87-III: same 0001:0000 64-byte collection, same reply layout; 85 % discharging.
    auto ctx = Poll({ Coll(0x300D) }, { FuncConfig(85) });
    assert(writes == 1 && ctx.out.size() == 1 && ctx.IsClaimed(0x3837, 0x300D));
    assert(ctx.out[0].key == L"mchose:3837:300D" && ctx.out[0].name == L"MCHOSE Mix 87-III");
    assert(ctx.out[0].percent == 85 && !ctx.out[0].charging && ctx.out[0].kind == DeviceKind::Keyboard);

    // Between the 10-minute asks the last reading is shown without writing again.
    ctx = Poll({ Coll(0x300D) }, {});
    assert(writes == 0 && ctx.out.size() == 1 && ctx.out[0].percent == 85);

    // The 3033 receiver keeps its own state and name; bit 7 is charging.
    ctx = Poll({ Coll(0x3033) }, { FuncConfig(0x80 | 60) });
    assert(ctx.out.size() == 1 && ctx.out[0].key == L"mchose:3837:3033" && ctx.out[0].name == L"MCHOSE G75 V2");
    assert(ctx.out[0].percent == 60 && ctx.out[0].charging);

    // Unplugging forgets the reading; a replugged keyboard whose checksum is wrong stays hidden.
    assert(Poll({}, {}).out.empty());
    auto bad = FuncConfig(85);
    bad[3] ^= 1;
    ctx = Poll({ Coll(0x300D) }, { bad, bad });
    assert(writes == 2 && ctx.out.empty());

    // Other 3837 products and other collections are not asked.
    ctx = Poll({ Coll(0x300E), Coll(0x300D, 0xFF00, 0x0001) }, { FuncConfig(85) });
    assert(writes == 0 && ctx.out.empty());

    std::puts("mchose_keyboard_driver_test: ok");
}
