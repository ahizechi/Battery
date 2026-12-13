// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the WLMouse 0x83 status query with replies an owner captured on the 1K receiver (A882) and the
// Beast X Mini Pro cable (A869), issue #342.
#include "../src/drivers/drivers.h"

#include <algorithm>
#include <cassert>
#include <cstdio>

namespace {
std::vector<BYTE> reply;  // what every GET_FEATURE returns

HidColl Vendor(USHORT pid) {
    HidColl c;
    c.vid = 0x36A7;
    c.pid = pid;
    c.caps.UsagePage = 0xFFFF;
    c.caps.Usage = 0;
    c.caps.FeatureReportByteLength = 65;
    return c;
}

PollContext Poll(std::vector<HidColl> colls, std::vector<BYTE> r) {
    reply = r;
    reply.resize(65, 0x00);
    PollContext ctx;
    ctx.colls = colls;
    PollWlmouse(ctx);
    return ctx;
}
}  // namespace

bool HidDev::OpenFeatureOnly(const HidColl&) { return true; }
void HidDev::Close() {}
bool HidDev::SetFeature(const std::vector<BYTE>& data) {
    assert(data.size() == 65 && data[0] == 0 && data[3] == 0x02 && data[4] == 0x02 && data[6] == 0x83);
    return true;
}
bool HidDev::GetFeature(BYTE reportId, std::vector<BYTE>& out) {
    assert(reportId == 0x00);
    out = reply;
    return true;
}
std::wstring Hex4(USHORT v) {
    wchar_t text[8];
    swprintf(text, 8, L"%04X", v);
    return text;
}

int main() {
    // 1K receiver, discharging: 00-A1-00-02-02-00-83-00-60 -> 96%.
    auto ctx = Poll({ Vendor(0xA882) }, { 0x00, 0xA1, 0x00, 0x02, 0x02, 0x00, 0x83, 0x00, 0x60 });
    assert(ctx.out.size() == 1);
    assert(ctx.out[0].key == L"wlmouse:A882" && ctx.out[0].name == L"WLMouse mouse");
    assert(ctx.out[0].percent == 96 && !ctx.out[0].charging && ctx.out[0].via == L"2.4 GHz receiver");

    // 1K receiver, charging: 00-A1-00-02-02-00-83-01-5F -> 95%, charging.
    ctx = Poll({ Vendor(0xA882) }, { 0x00, 0xA1, 0x00, 0x02, 0x02, 0x00, 0x83, 0x01, 0x5F });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 95 && ctx.out[0].charging);

    // Mouse paired to the 8K receiver: the 1K receiver only echoes the request and is not listed.
    ctx = Poll({ Vendor(0xA882) }, { 0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x83 });
    assert(ctx.out.empty());

    // Beast X Mini Pro on its cable with the 8K receiver also plugged in: listed once, via the cable.
    ctx = Poll({ Vendor(0xA868), Vendor(0xA869) }, { 0x00, 0xA1, 0x00, 0x02, 0x02, 0x00, 0x83, 0x01, 0x61 });
    assert(ctx.out.size() == 1);
    // The cable shares its receiver's key, so the mouse keeps one identity wired or wireless.
    assert(ctx.out[0].key == L"wlmouse:A868" && ctx.out[0].name == L"WLMouse Beast X Mini Pro");
    assert(ctx.out[0].percent == 97 && ctx.out[0].charging && ctx.out[0].via == L"USB cable");
    assert(ctx.IsClaimed(0x36A7, 0xA868));

    // A charging byte other than 1 still means charging (HaloBattery reads any non-zero value).
    ctx = Poll({ Vendor(0xA880) }, { 0x00, 0xA2, 0x00, 0x02, 0x02, 0x00, 0x83, 0x02, 0x40 });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 64 && ctx.out[0].charging && !ctx.out[0].full);

    // Beast MAX on its cable, charge finished: the byte reads 0 but the mouse is on power, so it is fully
    // charged rather than shown as running on battery.
    ctx = Poll({ Vendor(0xA881) }, { 0x00, 0xA1, 0x00, 0x02, 0x02, 0x00, 0x83, 0x00, 0x64 });
    assert(ctx.out.size() == 1 && ctx.out[0].key == L"wlmouse:A880" && ctx.out[0].via == L"USB cable");
    assert(ctx.out[0].percent == 100 && ctx.out[0].full);

    // On the cable below 100% with the byte at 0: still on power, so charging.
    ctx = Poll({ Vendor(0xA881) }, { 0x00, 0xA1, 0x00, 0x02, 0x02, 0x00, 0x83, 0x00, 0x5A });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 90 && ctx.out[0].charging && !ctx.out[0].full);

    // Over the receiver at 100% with the byte at 0: running on battery, not on power.
    ctx = Poll({ Vendor(0xA880) }, { 0x00, 0xA1, 0x00, 0x02, 0x02, 0x00, 0x83, 0x00, 0x64 });
    assert(ctx.out.size() == 1 && !ctx.out[0].charging && !ctx.out[0].full);
    puts("WLMouse driver tests passed");
}
