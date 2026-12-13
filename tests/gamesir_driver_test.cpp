// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the FF7A GameSir drivers with a simulated transport; no hardware commands are sent.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>

namespace {
std::vector<std::vector<BYTE>> replies;
std::vector<std::vector<BYTE>> writes;
int opens = 0, reads = 0;

HidColl Collection(USHORT pid, USHORT page = 0xFF7A, USHORT inLen = 65, USHORT outLen = 65) {
    HidColl c;
    c.vid = 0x3537;
    c.pid = pid;
    c.path = L"ff7a";
    c.caps.UsagePage = page;
    c.caps.InputReportByteLength = inLen;
    c.caps.OutputReportByteLength = outLen;
    return c;
}

PollContext Context(USHORT pid) {
    opens = reads = 0;
    replies.clear();
    writes.clear();
    PollContext ctx;
    ctx.colls = { Collection(pid) };
    return ctx;
}

std::vector<BYTE> NovaReply(BYTE level) {
    std::vector<BYTE> r(64, 0);
    r[0] = 0x01;
    r[18] = level;
    return r;
}

std::vector<BYTE> Cyclone3Reply(BYTE battery, BYTE charge) {
    std::vector<BYTE> r(64, 0);
    r[0] = 0x20;
    r[2] = 0x23;
    r[21] = battery;
    r[22] = charge;
    return r;
}
}  // namespace

bool HidDev::Open(const HidColl& c) {
    c_ = c;
    ++opens;
    return true;
}
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    writes.push_back(data);
    return true;
}
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 1000);
    ++reads;
    if (replies.empty()) return -1;
    out = replies.front();
    replies.erase(replies.begin());
    return (int)out.size();
}
std::wstring Hex4(USHORT v) {
    wchar_t text[8];
    swprintf(text, 8, L"%04X", v);
    return text;
}

int main() {
    // Nova 2 Lite keeps FF = charging with no percentage.
    auto ctx = Context(0x100F);
    replies = { NovaReply(0xFF) };
    PollGameSir(ctx);
    assert(ctx.out.size() == 1 && ctx.out[0].name == L"GameSir Nova" && ctx.out[0].via == L"USB cable");
    assert(ctx.out[0].charging && ctx.out[0].percent == -1);
    assert(writes.size() == 1 && writes[0] == std::vector<BYTE>({ 0x00, 0x01, 0x01 }));

    // NOVA VISION / T3XS: bit 7 = charging, low 7 bits = percent (issue #2787).
    ctx = Context(0x10BD);
    replies = { NovaReply(0x80 | 55) };
    PollGameSir(ctx);
    assert(ctx.out.size() == 1 && ctx.out[0].name == L"GameSir Nova Vision" && ctx.out[0].key == L"gamesir:10BD");
    assert(ctx.out[0].percent == 55 && ctx.out[0].charging && ctx.out[0].via == L"2.4 GHz receiver");

    ctx = Context(0x105A);
    replies = { NovaReply(42) };
    PollGameSir(ctx);
    assert(ctx.out.size() == 1 && ctx.out[0].name == L"GameSir T3XS" && ctx.out[0].via == L"USB cable");
    assert(ctx.out[0].percent == 42 && !ctx.out[0].charging);

    ctx = Context(0x10BE);
    replies = { NovaReply(0xFF) };  // 127 % is not a level
    PollGameSir(ctx);
    assert(ctx.out.empty());

    // Cyclone 3 / N3S BaseInfo query.
    ctx = Context(0x10EF);
    auto stateFrame = NovaReply(0);
    stateFrame[0] = 0xF4;
    auto wrongLength = Cyclone3Reply(50, 0);
    wrongLength[2] = 0x22;
    replies = { stateFrame, wrongLength, Cyclone3Reply(101, 0), Cyclone3Reply(77, 1) };
    PollGameSirCyclone(ctx);
    assert(ctx.out.size() == 1 && ctx.out[0].name == L"GameSir Cyclone 3" && ctx.out[0].key == L"gamesir:10EF");
    assert(ctx.out[0].percent == 77 && ctx.out[0].charging && ctx.IsClaimed(0x3537, 0x10EF));
    assert(writes.size() == 1 && writes[0] == std::vector<BYTE>({ 0x00, 0x20, 0x00, 0x04, 0x24 }));
    assert(reads == 4);

    ctx = Context(0x10E8);
    replies = { Cyclone3Reply(30, 0) };
    PollGameSirCyclone(ctx);
    assert(ctx.out.size() == 1 && ctx.out[0].name == L"GameSir N3S" && ctx.out[0].percent == 30 && !ctx.out[0].charging);

    // Silence is not 0 %, and the deadline holds.
    ctx = Context(0x10ED);
    ULONGLONG started = GetTickCount64();
    PollGameSirCyclone(ctx);
    assert(ctx.out.empty() && ctx.claimed.empty() && GetTickCount64() - started < 1500);

    // The new ids are not queried on other collections, and Cyclone 3 ids are not sent the Nova query.
    ctx = Context(0x10ED);
    ctx.colls[0].caps.UsagePage = 0xFFF0;
    PollGameSirCyclone(ctx);
    PollGameSir(ctx);
    assert(opens == 0 && writes.empty());
    ctx = Context(0x10E9);
    PollGameSir(ctx);
    assert(opens == 0);
    ctx = Context(0x1142);
    PollGameSir(ctx);
    PollGameSirCyclone(ctx);
    assert(opens == 0);

    puts("GameSir driver tests passed");
}
