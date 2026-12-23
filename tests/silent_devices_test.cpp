// unit: the devices are reached only through HID; a simulated transport replays their replies.
// A receiver whose device gives no answer reports "silent", so the app keeps the last level for a while
// (tests/app_devices_test.cpp). Only the device's own "off" reply reports it as off straight away.
#include "../src/drivers/drivers.h"

#include <cstdio>

// The X23 only pushes its level, so it is silent once it had the time to: that time is skipped, not waited.
static ULONGLONG skippedMs = 0;
#define GetTickCount64() (GetTickCount64() + skippedMs)
#include "../src/drivers/fnatic_eweadn_x23.cpp"
#undef GetTickCount64

namespace {
int failures = 0;
const char* current = "";
void Check(bool ok, const char* expression, int line) {
    if (!ok) { std::printf("FAIL %s:%d %s\n", current, line, expression); ++failures; }
}
#define CHECK(x) Check((x), #x, __LINE__)

using Report = std::vector<BYTE>;
std::vector<Report> replies;  // what the receiver sends after it was opened or asked, in order

HidColl Collection(USHORT vid, USHORT pid, USHORT page, USHORT usage, USHORT length, int iface = 0) {
    HidColl c;
    c.path = L"receiver";
    c.vid = vid;
    c.pid = pid;
    c.iface = iface;
    c.caps.UsagePage = page;
    c.caps.Usage = usage;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = length;
    return c;
}

// `bytes` are { position, value } pairs in a report of `size` bytes.
Report Bytes(size_t size, std::initializer_list<std::pair<size_t, BYTE>> bytes) {
    Report r(size, 0);
    for (auto [at, value] : bytes) r[at] = value;
    return r;
}

DeviceStatus Poll(void (*poll)(PollContext&), const HidColl& c, std::vector<Report> r) {
    replies = std::move(r);
    PollContext ctx;
    ctx.colls = { c };
    poll(ctx);
    if (ctx.againMs) {  // as the app does: poll again when the driver asked for it
        skippedMs += ctx.againMs;
        ctx = PollContext();
        ctx.colls = { c };
        ctx.early = true;
        poll(ctx);
    }
    CHECK(ctx.out.size() == 1 && ctx.IsClaimed(c.vid, c.pid));
    return ctx.out.empty() ? DeviceStatus{} : ctx.out[0];
}

struct Case {
    const char* name;
    void (*poll)(PollContext&);
    HidColl receiver;
    std::vector<Report> answer;  // reads as 64 %
};
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; h_ = reinterpret_cast<HANDLE>(1); return true; }
bool HidDev::OpenReadOnly(const HidColl& c) { return Open(c); }
bool HidDev::OpenFeatureOnly(const HidColl&) { return false; }
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
void HidDev::Flush() {}
bool HidDev::Write(const Report&, int) { return true; }
bool HidDev::SetFeature(const Report&) { return false; }
bool HidDev::GetFeature(BYTE, Report&) { return false; }
int HidDev::Read(Report& out, int) {
    if (replies.empty()) return -1;
    out = replies.front();
    replies.erase(replies.begin());
    return (int)out.size();
}
std::wstring HidProduct(const HidColl&) { return L""; }
std::wstring Hex4(USHORT v) { wchar_t t[8]; swprintf(t, 8, L"%04X", v); return t; }
int Clamp100(int v) { return v < 0 ? 0 : v > 100 ? 100 : v; }

int main() {
    const HidColl centurion = Collection(0x046D, 0x0AF7, 0xFFA0, 0x0001, 64);
    const Report bridge = Bytes(64, { { 0, 0x51 }, { 1, 0x04 }, { 3, 0x00 }, { 4, 0x01 }, { 5, 0x05 } });
    const Report feature = Bytes(64, { { 0, 0x51 }, { 1, 0x09 }, { 3, 0x05 }, { 4, 0x10 }, { 8, 0x00 }, { 9, 0x01 }, { 10, 0x07 } });
    const Report level = Bytes(64, { { 0, 0x51 }, { 1, 0x0B }, { 3, 0x05 }, { 4, 0x10 }, { 8, 0x07 }, { 9, 0x01 }, { 10, 64 } });
    const HidColl hub = Collection(0x3837, 0x6045, 0xFF90, 0x0001, 64);

    const Case cases[] = {
        { "AJAZZ AJ200", PollAjazzAj200p, Collection(0x363C, 0xED1C, 0xFFA0, 0x0002, 128),
          { Bytes(128, { { 0, 0x0B }, { 1, 0x13 }, { 2, 18 }, { 18, 64 }, { 20, 1 } }) } },
        { "VGN Turbo", PollVgnTurbo, Collection(0x391D, 0x1A20, 0xFFC1, 0x0001, 64), { Bytes(64, { { 0, 0xB4 }, { 1, 0x06 }, { 20, 64 } }) } },
        { "EWEADN X23", PollEweadnX23, Collection(0x04F3, 0x026F, 0x000A, 0, 32), { Bytes(32, { { 0, 4 }, { 1, 1 }, { 2, 2 }, { 3, 2 }, { 4, 64 } }) } },
        { "HECATE G5 Max", PollHecateG5, Collection(0x35BB, 0xA00B, 0xFF02, 0x0002, 64),
          { Bytes(64, { { 0, 0xD0 }, { 1, 0x35 }, { 2, 0xBB }, { 3, 0x0A }, { 5, 1 }, { 6, 64 } }) } },
        { "MOJHON", PollMojhon, Collection(0xE2B7, 0x122C, 0xFFAB, 0, 65), { Bytes(64, { { 0, 0xA5 }, { 1, 5 }, { 2, 4 }, { 3, 64 }, { 4, 0xEE } }) } },
        { "ROCCAT Kone Pro Air", PollRoccat, Collection(0x1E7D, 0x2C8E, 0xFF00, 0, 65), { Bytes(64, { { 0, 0x90 }, { 1, 0x0A }, { 2, 4 }, { 5, 64 } }) } },
        { "Logitech Centurion", PollLogitechCenturion, centurion, { bridge, feature, level } },
        { "55 65 headset", PollHub5565Headsets, hub, { Bytes(64, { { 0, 0x55 }, { 1, 0x65 }, { 2, 64 }, { 3, 2 } }) } },
    };
    for (const Case& c : cases) {
        current = c.name;
        DeviceStatus s = Poll(c.poll, c.receiver, {});
        CHECK(s.silent && !s.connected && s.percent < 0 && s.graceSec > 0);
        s = Poll(c.poll, c.receiver, c.answer);
        CHECK(!s.silent && s.connected && s.percent == 64);
    }

    current = "the headset says it is off";
    DeviceStatus s = Poll(PollHub5565Headsets, hub, { Bytes(64, { { 0, 0x55 }, { 1, 0x0A } }) });
    CHECK(!s.silent && !s.connected);
    s = Poll(PollHub5565Headsets, hub, { Bytes(64, { { 0, 0x55 }, { 1, 0x65 }, { 3, 0x1A } }) });
    CHECK(!s.silent && !s.connected);
    s = Poll(PollLogitechCenturion, centurion, { Bytes(64, { { 0, 0x51 }, { 1, 0x05 }, { 3, 0x05 } }) });  // "disconnected" event
    CHECK(!s.silent && !s.connected);

    if (failures) { std::printf("silent devices: %d failed checks\n", failures); return 1; }
    std::puts("Silent device tests passed (no answer is not off: AJ200, VGN Turbo, X23, G5 Max, MOJHON, Kone Pro Air, Centurion, 55 65).");
}
