// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the ATK 8K Nano dongle branch of PollAtkBitmouse (373B:1178, GetConfigData as a feature report).
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>
#include <deque>

namespace {
std::deque<std::vector<BYTE>> responses;  // what the dongle sends after the request
std::deque<std::vector<BYTE>> pending;    // reports waiting for the next Read
std::vector<std::vector<BYTE>> requests;
int opens;

HidColl Collection() {
    HidColl c;
    c.path = L"nano8k";
    c.vid = 0x373B;
    c.pid = 0x1178;
    c.caps.UsagePage = 0xFF10;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 65;
    c.caps.FeatureReportByteLength = 9;
    return c;
}

// [82][rate][dpi][light][brightness][speed][color][reserved][battery, bit 7 charging][link]...
std::vector<BYTE> Reply(BYTE battery, BYTE link) {
    std::vector<BYTE> r(65, 0);
    r[0] = 0x82;
    r[8] = battery;
    r[9] = link;
    return r;
}

// A DPI or rate notification; the driver must skip it.
std::vector<BYTE> Notification() {
    std::vector<BYTE> r(65, 0);
    r[0] = 0x12;
    r[8] = 33;
    r[9] = 1;
    return r;
}

PollContext Poll(std::deque<std::vector<BYTE>> input, HidColl c = Collection()) {
    responses = input;
    pending.clear();
    requests.clear();
    opens = 0;
    PollContext ctx;
    ctx.colls = { c };
    PollAtkBitmouse(ctx);
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; ++opens; return true; }
void HidDev::Close() {}
void HidDev::Flush() { pending.clear(); }
bool HidDev::SetFeature(const std::vector<BYTE>& data) {
    requests.push_back(data);
    pending = responses;  // the dongle answers only after the request
    return true;
}
bool HidDev::Write(const std::vector<BYTE>&, int) { assert(false); return false; }  // this dongle is never written to
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 700);
    if (pending.empty()) return -1;
    out = pending.front();
    pending.pop_front();
    return (int)out.size();
}
std::wstring HidProduct(const HidColl&) { return L""; }
std::wstring Hex4(USHORT value) {
    wchar_t text[5];
    swprintf(text, 5, L"%04X", value);
    return text;
}

int main() {
    // 64 % and charging, behind a notification: the charging bit must not leak into the level.
    auto ctx = Poll({ Notification(), Reply(0x40 | 0x80, 1) });
    assert(ctx.out.size() == 1 && ctx.IsClaimed(0x373B, 0x1178));
    assert(ctx.out[0].percent == 64 && ctx.out[0].charging);
    assert(ctx.out[0].key == L"atknano8k:1178" && ctx.out[0].kind == DeviceKind::Mouse);
    assert((requests == std::vector<std::vector<BYTE>>{ { 0x00, 0x82 } }));

    ctx = Poll({ Reply(46, 1) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 46 && !ctx.out[0].charging);

    // No mouse linked, or a level outside 1..100: nothing is listed, and the dongle is claimed so the
    // Kysona driver does not send it its own frames.
    for (const auto& reply : { Reply(0, 0), Reply(50, 0), Reply(0, 1), Reply(101, 1) }) {
        ctx = Poll({ reply });
        assert(ctx.out.empty() && ctx.IsClaimed(0x373B, 0x1178));
    }

    // No reply to this request: another driver may try the dongle.
    ctx = Poll({ Notification() });
    assert(ctx.out.empty() && !ctx.IsClaimed(0x373B, 0x1178));

    // Another collection of the dongle is left alone.
    auto other = Collection();
    other.caps.UsagePage = 0xFF11;
    ctx = Poll({ Reply(46, 1) }, other);
    assert(ctx.out.empty() && opens == 0 && requests.empty());

    puts("ATK 8K Nano driver tests passed");
}
