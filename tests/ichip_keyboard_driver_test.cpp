// unit: the devices are reached only through HID; a simulated transport replays their replies.
#include "../src/drivers/drivers.h"
#include <cassert>
#include <cstdio>

namespace {
std::vector<std::vector<BYTE>> replies;
std::vector<std::vector<BYTE>> writes;
int opens = 0;
bool openOk = true, writeOk = true;

HidColl Collection() {
    HidColl c;
    c.vid = 0x056D;
    c.pid = 0xC077;
    c.iface = 1;
    c.caps.UsagePage = 0xFF00;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = 64;
    c.caps.OutputReportByteLength = 64;
    return c;
}

std::vector<BYTE> Reply(BYTE percent, BYTE voltage = 0x2A) {
    std::vector<BYTE> r(64, 0);
    r[0] = 0x0A;
    r[1] = 0x05;
    r[14] = percent;
    r[15] = voltage;
    return r;
}

PollContext Poll(std::vector<std::vector<BYTE>> input, HidColl c = Collection(),
                 bool open = true, bool write = true) {
    replies = std::move(input);
    writes.clear();
    opens = 0;
    openOk = open;
    writeOk = write;
    PollContext ctx;
    ctx.colls = { c };
    PollIChipKeyboard(ctx);
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl&) {
    ++opens;
    return openOk;
}
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& request, int timeoutMs) {
    assert(timeoutMs == 500);
    writes.push_back(request);
    return writeOk;
}
int HidDev::Read(std::vector<BYTE>& reply, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 500);
    if (replies.empty()) return -1;
    reply = replies.front();
    replies.erase(replies.begin());
    return (int)reply.size();
}
std::wstring HidProduct(const HidColl& c) { return c.product; }

int main() {
    auto ctx = Poll({ Reply(80) });
    assert(ctx.out.size() == 1);
    assert(ctx.out[0].key == L"ichip:056D:C077");
    assert(ctx.out[0].kind == DeviceKind::Keyboard);
    assert(ctx.out[0].percent == 80 && ctx.out[0].millivolts == 4200);
    assert(ctx.out[0].via == L"2.4 GHz receiver");
    assert(ctx.IsClaimed(0x056D, 0xC077));
    assert(writes.size() == 1 && writes[0].size() == 64);
    assert(writes[0][0] == 0x0A && writes[0][1] == 0x05);
    for (size_t i = 2; i < writes[0].size(); ++i) assert(writes[0][i] == 0);

    auto unrelated = Reply(80);
    unrelated[1] = 0x06;
    ctx = Poll({ unrelated, Reply(35, 0x24) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 35 && ctx.out[0].millivolts == 3600);

    for (BYTE invalid : { BYTE(0), BYTE(101) })
        assert(Poll({ Reply(invalid) }).out.empty());
    auto wrongId = Reply(50);
    wrongId[0] = 0;
    assert(Poll({ wrongId }).out.empty());
    auto shortReply = Reply(50);
    shortReply.resize(15);
    assert(Poll({ shortReply }).out.empty());
    assert(Poll({}).out.empty());

    for (int field = 0; field < 7; ++field) {
        auto c = Collection();
        if (field == 0) ++c.vid;
        if (field == 1) ++c.pid;
        if (field == 2) ++c.iface;
        if (field == 3) ++c.caps.UsagePage;
        if (field == 4) ++c.caps.Usage;
        if (field == 5) --c.caps.InputReportByteLength;
        if (field == 6) ++c.caps.FeatureReportByteLength;
        assert(Poll({ Reply(50) }, c).out.empty());
        assert(opens == 0);
    }

    PollContext claimed;
    claimed.colls = { Collection() };
    claimed.Claim(0x056D, 0xC077);
    opens = 0;
    PollIChipKeyboard(claimed);
    assert(opens == 0);

    assert(Poll({ Reply(50) }, Collection(), false).out.empty());
    assert(Poll({ Reply(50) }, Collection(), true, false).out.empty());

    std::puts("I-CHIP keyboard driver tests passed");
}
