// unit: the devices are reached only through HID; a simulated transport replays their replies.
// 8BitDo Ultimate 2: a dongle without a level is asleep for graceSec after the last one, then off.
#include <windows.h>
static ULONGLONG now = 1000;
#define GetTickCount64() now
#include "../src/drivers/eightbitdo.cpp"
#undef GetTickCount64

#include <cassert>
#include <cstdio>

namespace {
std::vector<BYTE> reply;
bool levelKnown = true;

DeviceStatus Poll(USHORT pid) {
    HidColl c;
    c.path = L"dongle";
    c.vid = 0x2DC8;
    c.pid = pid;
    c.caps.UsagePage = 0xFFA0;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 64;
    PollContext ctx;
    ctx.colls = { c };
    Poll8BitDo(ctx);
    assert(ctx.out.size() == 1);
    return ctx.out[0];
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; return true; }
bool HidDev::OpenReadOnly(const HidColl& c) { return Open(c); }
void HidDev::Close() {}
void HidDev::Flush() { reply.clear(); }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { return false; }
bool HidDev::Write(const std::vector<BYTE>& req, int) {
    if (req[2] == 0x21 && !levelKnown) return true;
    reply.assign(64, 0);
    reply[0] = 0x02; reply[1] = 0x04; reply[4] = req[2]; reply[5] = 0x01;
    if (req[2] == 0x00) { reply[22] = 0x13; reply[23] = 0x60; }  // the dongle itself, 6013
    if (req[2] == 0x20) reply[18] = 1;                           // a controller is linked
    if (req[2] == 0x21) reply[18] = 64;
    return true;
}
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    if (reply.empty()) { now += timeoutMs; return -1; }
    out = reply;
    return (int)out.size();
}
std::wstring HidProduct(const HidColl&) { return L"8BitDo Ultimate 2"; }
std::wstring Hex4(USHORT v) { wchar_t t[8]; swprintf(t, 8, L"%04X", v); return t; }

int main() {
    levelKnown = false;
    assert(!Poll(0x6013).connected);  // never heard: off
    levelKnown = true;
    DeviceStatus s = Poll(0x6013);
    assert(s.connected && s.percent == 64 && s.graceSec > 0);
    const ULONGLONG grace = (ULONGLONG)s.graceSec * 1000;
    levelKnown = false;
    now += grace / 2;
    s = Poll(0x6013);
    assert(s.connected && s.asleep && s.percent < 0);
    now += grace;
    assert(!Poll(0x6013).connected);
    std::puts("8BitDo Ultimate 2 tests passed (asleep, then off).");
}
