// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the NZXT Lift Elite driver with a simulated HID transport; no hardware access.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>

namespace {
std::vector<std::vector<BYTE>> writes, pending;
bool answer = true;

HidColl Collection(USHORT pid, USHORT len) {
    HidColl c;
    c.path = L"nzxt";
    c.vid = 0x1E71;
    c.pid = pid;
    c.caps.UsagePage = 0xFFCA;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = len;
    c.caps.OutputReportByteLength = len;
    return c;
}

// Telemetry reply as Read() hands it over (report id 4E kept): 87 %, 3950 mV, on the cable.
std::vector<BYTE> Telemetry() {
    std::vector<BYTE> r(64, 0);
    r[0] = 0x4E; r[1] = 0x02; r[2] = 0x97;
    r[8] = 0x0F; r[9] = 0x6E;
    r[17] = 87;
    r[22] = 0x01;
    return r;
}

PollContext Poll(const HidColl& c) {
    writes.clear();
    pending.clear();
    PollContext ctx;
    ctx.colls = { c };
    PollNzxt(ctx);
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; h_ = reinterpret_cast<HANDLE>(1); overlapped_ = true; return true; }
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
void HidDev::Flush() { pending.clear(); }
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    writes.push_back(data);
    // The real Write pads or cuts to the output report length; the request must already fit it exactly.
    if (data.size() != c_.outLen()) return false;
    if (answer) {
        std::vector<BYTE> ack(64, 0);
        ack[0] = 0x4E; ack[1] = 0xE5;
        pending.push_back(ack);
        pending.push_back(Telemetry());
    }
    return true;
}
int HidDev::Read(std::vector<BYTE>& out, int) {
    if (pending.empty()) return -1;
    out = pending.front();
    pending.erase(pending.begin());
    return (int)out.size();
}

int main() {
    // Numbered report 4E (64-byte output report): exactly 4E 02 81 00 B0 and 59 zeros, no 00 in front.
    auto ctx = Poll(Collection(0x2101, 64));
    std::vector<BYTE> want = { 0x4E, 0x02, 0x81, 0x00, 0xB0 };
    want.resize(64, 0);
    assert(writes.size() == 1 && writes[0] == want);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 87 && ctx.out[0].charging);
    assert(ctx.out[0].millivolts == 3950 && !ctx.out[0].asleep);

    // An unnumbered 65-byte collection gets report id 00 before the same packet.
    ctx = Poll(Collection(0x2129, 65));
    want.insert(want.begin(), 0x00);
    want.resize(65);
    assert(writes.size() == 1 && writes[0] == want);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 87);

    // No answer: kept as asleep.
    answer = false;
    ctx = Poll(Collection(0x2101, 64));
    assert(ctx.out.size() == 1 && ctx.out[0].asleep && ctx.out[0].percent < 0);
    std::puts("NZXT driver tests passed (64-byte numbered request, 65-byte unnumbered request, no answer).");
}
