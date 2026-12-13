// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the 8BitDo driver's D-input path for 2DC8:3106 with a simulated HID transport.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>

namespace {
std::vector<std::vector<BYTE>> pending;
int writes = 0;

HidColl Gamepad(USHORT pid) {
    HidColl c;
    c.path = L"8bitdo";
    c.vid = 0x2DC8;
    c.pid = pid;
    c.caps.UsagePage = 0x01;
    c.caps.Usage = 0x05;
    c.caps.InputReportByteLength = 34;
    return c;
}
std::vector<BYTE> State(BYTE battery) {
    std::vector<BYTE> r(34, 0);
    r[0] = 0x01;
    r[14] = battery;
    return r;
}
PollContext Poll(const HidColl& c, std::vector<std::vector<BYTE>> reports) {
    pending = std::move(reports);
    writes = 0;
    PollContext ctx;
    ctx.colls = { c };
    Poll8BitDo(ctx);
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; h_ = reinterpret_cast<HANDLE>(1); overlapped_ = true; return true; }
bool HidDev::OpenReadOnly(const HidColl& c) { return Open(c); }
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>&, int) { ++writes; return true; }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { return false; }
int HidDev::Read(std::vector<BYTE>& out, int) {
    if (pending.empty()) return -1;
    out = pending.front();
    pending.erase(pending.begin());
    return (int)out.size();
}
std::wstring HidProduct(const HidColl&) { return L"8BitDo Ultimate Wireless"; }
std::wstring Hex4(USHORT v) { wchar_t t[8]; swprintf(t, 8, L"%04X", v); return t; }

int main() {
    // 3106 is read from its gamepad report (byte 14: level, bit 7 charging), named by its USB product name.
    auto ctx = Poll(Gamepad(0x3106), { State(0x80 | 60) });
    assert(ctx.out.size() == 1 && ctx.out[0].key == L"8bitdo:3106");
    assert(ctx.out[0].name == L"8BitDo Ultimate Wireless" && ctx.out[0].kind == DeviceKind::Gamepad);
    assert(ctx.out[0].percent == 60 && ctx.out[0].charging && writes == 0);  // read only

    // Known models keep their table name; unknown ids are not read through the gamepad report.
    ctx = Poll(Gamepad(0x6009), { State(40) });
    assert(ctx.out.size() == 1 && ctx.out[0].name == L"8BitDo Pro 3" && ctx.out[0].percent == 40);
    ctx = Poll(Gamepad(0x3199), { State(40) });
    assert(ctx.out.empty());
    std::puts("8BitDo driver tests passed (3106 detection, model names, unknown ids).");
}
