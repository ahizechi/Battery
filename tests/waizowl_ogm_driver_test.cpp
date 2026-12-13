// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercises the actual driver without accessing HID hardware.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cwchar>

namespace {
int opens = 0, reads = 0;
std::vector<BYTE> response(int percent) {
    std::vector<BYTE> r(64, 0);
    r[0] = 0x41; r[2] = 0x8C; r[3] = 1; r[6] = static_cast<BYTE>(percent);
    r[63] = static_cast<BYTE>(0xA1 - 0x41 - 0x8C - 1 - percent);
    return r;
}
PollContext context(USHORT pid) {
    HidColl c;
    c.vid = 0x1915; c.pid = pid; c.iface = 3;
    c.caps.UsagePage = 0xFF0A; c.caps.Usage = 1;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 65;
    PollContext ctx;
    ctx.colls.push_back(c);
    return ctx;
}
}

bool HidDev::Open(const HidColl&) { ++opens; reads = 0; return true; }
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::SetFeature(const std::vector<BYTE>&) { assert(false); return false; }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { assert(false); return false; }
bool HidDev::Write(const std::vector<BYTE>& bytes, int timeout) {
    std::vector<BYTE> expected(65, 0);
    expected[1] = 0x41; expected[3] = 0x81; expected[4] = 1; expected[64] = 0xDE;
    assert(bytes == expected && timeout > 0 && timeout <= 500);
    return true;
}
int HidDev::Read(std::vector<BYTE>& r, int timeout) {
    assert(timeout > 0 && timeout <= 100);
    switch (++reads) {
        case 1: r = response(42); r[63] ^= 1; break;
        case 2: r = response(101); break;
        default: r = response(73); break;
    }
    return static_cast<int>(r.size());
}
std::wstring Hex4(USHORT id) {
    wchar_t text[5];
    std::swprintf(text, 5, L"%04X", static_cast<unsigned>(id));
    return text;
}
int main() {
    auto other = context(0x0728);
    PollWaizowlOgm(other);
    assert(opens == 0 && other.out.empty());
    auto wrong = context(0x0727);
    wrong.colls.front().caps.UsagePage = 0xFF01;
    PollWaizowlOgm(wrong);
    assert(opens == 0 && wrong.out.empty());

    auto ogm = context(0x0727);
    PollWaizowlOgm(ogm);
    assert(opens == 1 && reads == 3 && ogm.out.size() == 1);
    assert(ogm.out[0].percent == 73 && ogm.out[0].name == L"WAIZOWL OGM Wireless");
    assert(ogm.IsClaimed(0x1915, 0x0727));
    PollWaizowlOgm(ogm);
    assert(opens == 1);

    auto darmoshark = context(0x0723);
    PollDarmosharkNrf(darmoshark);
    assert(darmoshark.out.size() == 1 && darmoshark.out[0].percent == 73);
    assert(darmoshark.out[0].name == L"Darmoshark M3S Pro");
}
