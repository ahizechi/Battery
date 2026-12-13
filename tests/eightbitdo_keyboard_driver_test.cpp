// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Simulated HID replies for the 8BitDo driver's keyboard path: request bytes, reply parsing,
// receiver/cable handling and the Ultimate 3-mode product id it shares with a controller.
#include "../src/drivers/drivers.h"
#include <cassert>
#include <cstdio>
#include <deque>

namespace {
std::deque<std::vector<BYTE>> replies;
std::vector<std::vector<BYTE>> writes;
bool openOk = true;

HidColl Coll(USHORT pid, USHORT page, USHORT usage, USHORT in, USHORT out, const wchar_t* path) {
    HidColl c;
    c.path = path;
    c.vid = 0x2DC8;
    c.pid = pid;
    c.caps.UsagePage = page;
    c.caps.Usage = usage;
    c.caps.InputReportByteLength = in;
    c.caps.OutputReportByteLength = out;
    return c;
}
std::vector<HidColl> Keyboard(USHORT pid) {
    return { Coll(pid, 0x0001, 0x0006, 9, 2, L"kbd"), Coll(pid, 0xFFA0, 0x0001, 64, 64, L"vendor") };
}
std::vector<BYTE> Reply(std::initializer_list<BYTE> head) {
    std::vector<BYTE> r(64, 0);
    std::copy(head.begin(), head.end(), r.begin());
    return r;
}
std::vector<BYTE> Link(BYTE linked) { return Reply({ 0x02, 0x04, 0x03, 0x0B, 0x01, 0, 0, 0, 0, 0, linked }); }
std::vector<BYTE> Info(BYTE pct) { return Reply({ 0x02, 0x04, 0x03, 0x0A, 0x06, 0, 0, 0, 0, 0, pct, 0x6B, 0, 0, 0, 0x02 }); }
std::vector<BYTE> Stream() { return Reply({ 0x02, 0x04, 0x03, 0x09, 0x10 }); }

PollContext Run(std::vector<HidColl> colls, std::deque<std::vector<BYTE>> data) {
    replies = std::move(data);
    writes.clear();
    PollContext ctx;
    ctx.colls = std::move(colls);
    Poll8BitDo(ctx);
    return ctx;
}
}  // namespace

std::wstring Hex4(USHORT v) { wchar_t b[8]; swprintf(b, 8, L"%04X", v); return b; }
std::wstring HidProduct(const HidColl&) { return L""; }
bool HidDev::OpenReadOnly(const HidColl& c) { return Open(c); }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { return false; }
bool HidDev::Open(const HidColl& c) {
    if (!openOk) return false;
    c_ = c;
#ifdef _WIN32
    h_ = reinterpret_cast<HANDLE>(1);
    overlapped_ = true;
#else
    fd_ = 1;
#endif
    return true;
}
#ifdef _WIN32
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
#else
void HidDev::Close() { fd_ = -1; }
#endif
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    writes.push_back(data);
    return true;
}
int HidDev::Read(std::vector<BYTE>& buf, int) {
    if (replies.empty()) return -1;
    buf = replies.front();
    replies.pop_front();
    return (int)buf.size();
}

int main() {
    // Receiver, keyboard linked: link check, then the battery byte.
    auto ctx = Run(Keyboard(0x202E), { Link(1), Stream(), Info(96) });
    assert(ctx.out.size() == 1);
    assert(ctx.out[0].percent == 96 && !ctx.out[0].charging);
    assert(ctx.out[0].name == L"8BitDo Retro 87 Keyboard" && ctx.out[0].key == L"8bitdo:retro87");
    assert(ctx.out[0].kind == DeviceKind::Keyboard && ctx.out[0].via == L"2.4 GHz receiver");
    assert(ctx.IsClaimed(0x2DC8, 0x202E));
    assert(writes.size() == 2);
    assert((writes[0] == std::vector<BYTE>{ 0x81, 0x04, 0x0B }));
    assert((writes[1] == std::vector<BYTE>{ 0x81, 0x04, 0x0A }));

    // Receiver, keyboard on its cable or off: claimed but hidden, no battery query.
    ctx = Run(Keyboard(0x202E), { Link(0) });
    assert(ctx.out.empty() && ctx.IsClaimed(0x2DC8, 0x202E) && writes.size() == 1);
    ctx = Run(Keyboard(0x202E), { Reply({ 0x02, 0x04, 0xC0 }) });
    assert(ctx.out.empty() && ctx.IsClaimed(0x2DC8, 0x202E));

    // Cable: no link check, same key as the receiver, charging below 100%.
    ctx = Run(Keyboard(0x2028), { Info(100) });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 100 && ctx.out[0].full && !ctx.out[0].charging);
    assert(ctx.out[0].key == L"8bitdo:retro87" && ctx.out[0].via == L"USB cable");
    assert(writes.size() == 1 && writes[0][2] == 0x0A);
    ctx = Run(Keyboard(0x2028), { Info(97) });
    assert(ctx.out.size() == 1 && ctx.out[0].charging);

    // Garbage is rejected and leaves the device to the other drivers.
    ctx = Run(Keyboard(0x202E), { Link(1), Info(0xC8) });
    assert(ctx.out.empty() && !ctx.IsClaimed(0x2DC8, 0x202E));
    ctx = Run(Keyboard(0x202E), { Link(1) });
    assert(ctx.out.empty() && !ctx.IsClaimed(0x2DC8, 0x202E));

    // The Ultimate 3-mode controller on 2DC8:202E has no keyboard collection: it never gets the
    // keyboard requests (the controller driver handles it as before).
    ctx = Run({ Coll(0x202E, 0x0001, 0x0005, 34, 0, L"pad"), Coll(0x202E, 0xFFA0, 0x0001, 64, 64, L"vendor") }, {});
    for (const auto& w : writes) assert(!(w.size() == 3 && w[0] == 0x81 && w[1] == 0x04 && (w[2] == 0x0A || w[2] == 0x0B)));
    assert(ctx.out.empty());

    // Other 8BitDo products with the same vendor channel (Retro 18 Numpad) do not get the keyboard requests.
    ctx = Run(Keyboard(0x5204), {});
    for (const auto& w : writes) assert(!(w.size() == 3 && w[0] == 0x81 && w[1] == 0x04 && (w[2] == 0x0A || w[2] == 0x0B)));
    assert(ctx.out.empty());

    openOk = false;
    ctx = Run(Keyboard(0x202E), { Link(1), Info(96) });
    assert(ctx.out.empty() && writes.empty());

    std::puts("eightbitdo_keyboard_driver_test: ok");
    return 0;
}
