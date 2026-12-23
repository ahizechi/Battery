// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise PollDarmosharkNrf: the M3S Pro on the Nordic 1K receiver, the M3 PRO on its receivers and cable.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>
#include <deque>

namespace {
std::deque<std::vector<BYTE>> replies;
std::vector<std::vector<BYTE>> writes;
int opens;

HidColl Coll(USHORT pid, int iface = 3) {
    HidColl c;
    c.vid = 0x1915;
    c.pid = pid;
    c.iface = iface;
    c.caps.UsagePage = 0xFF0A;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 65;
    return c;
}

// All 64 bytes of a frame add up to A1.
void Sign(std::vector<BYTE>& bytes, size_t first) {
    unsigned sum = 0;
    for (size_t i = first; i + 1 < bytes.size(); ++i) sum += bytes[i];
    bytes.back() = (BYTE)(0xA1 - sum);
}
std::vector<BYTE> Reply(BYTE percent, BYTE charging = 0, BYTE op = 0x41) {
    std::vector<BYTE> r(64, 0);
    r[0] = op;
    r[2] = 0x8C;
    r[3] = 0x01;
    r[5] = charging;
    r[6] = percent;
    Sign(r, 0);
    return r;
}
std::vector<BYTE> Request(BYTE op) {
    std::vector<BYTE> w(65, 0);
    w[1] = op;
    w[3] = 0x81;
    w[4] = 0x01;
    Sign(w, 1);
    return w;
}

PollContext Poll(std::vector<HidColl> colls, std::deque<std::vector<BYTE>> input) {
    replies = input;
    writes.clear();
    opens = 0;
    PollContext ctx;
    ctx.colls = colls;
    PollDarmosharkNrf(ctx);
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; ++opens; return true; }
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::SetFeature(const std::vector<BYTE>&) { assert(false); return false; }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { assert(false); return false; }
bool HidDev::Write(const std::vector<BYTE>& data, int) { writes.push_back(data); return true; }
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    if (replies.empty()) {
        Sleep((DWORD)timeoutMs);  // a silent receiver: let the driver's deadline pass
        return -1;
    }
    out = replies.front();
    replies.pop_front();
    return (int)out.size();
}
std::wstring Hex4(USHORT value) {
    wchar_t text[5];
    swprintf(text, 5, L"%04X", value);
    return text;
}

int main() {
    // M3S Pro: its charging byte is unverified, so it is never shown as charging.
    auto ctx = Poll({ Coll(0x0723) }, { Reply(67, 1) });
    assert(ctx.out.size() == 1 && ctx.IsClaimed(0x1915, 0x0723));
    assert(ctx.out[0].percent == 67 && !ctx.out[0].charging && ctx.out[0].name == L"Darmoshark M3S Pro");
    assert(ctx.out[0].key == L"darmoshark:1915:0723" && ctx.out[0].via == L"2.4 GHz receiver");
    assert((writes == std::vector<std::vector<BYTE>>{ Request(0x41) }));

    // Damaged, out-of-range and Keychron-style replies are skipped until a good one arrives.
    auto damaged = Reply(50);
    damaged[63] ^= 0xFF;
    auto keychron = Reply(77);
    keychron[2] = 0x00;
    Sign(keychron, 0);
    ctx = Poll({ Coll(0x0723) }, { damaged, Reply(101), keychron, Reply(42) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 42);

    // Only those: nothing is listed, after one request and a bounded wait.
    const ULONGLONG start = GetTickCount64();
    ctx = Poll({ Coll(0x0723) }, { damaged, Reply(101), keychron });
    assert(ctx.out.empty() && !ctx.IsClaimed(0x1915, 0x0723) && writes.size() == 1 && GetTickCount64() - start < 1000);

    // M3 PRO on a receiver.
    ctx = Poll({ Coll(0x0725) }, { Reply(58, 1) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 58 && ctx.out[0].charging);
    assert(ctx.out[0].key == L"darmoshark:m3pro" && ctx.out[0].name == L"Darmoshark M3 PRO");

    // On its cable it is asked with op 01 and its receivers are left alone: one entry.
    ctx = Poll({ Coll(0x0725), Coll(0x0734), Coll(0x072D) }, { Reply(81, 1, 0x01) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 81 && ctx.out[0].charging && ctx.out[0].via == L"USB cable");
    assert(opens == 1 && (writes == std::vector<std::vector<BYTE>>{ Request(0x01) }));

    // The shared receiver id counts only on interface 3.
    ctx = Poll({ Coll(0x0723, 1) }, { Reply(67) });
    assert(ctx.out.empty() && opens == 0);

    std::puts("Darmoshark Nordic receiver tests passed");
}
