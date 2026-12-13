// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Razer Barracuda X (2022) on its YS-Tech receiver (1532:0550): the production poller against a simulated
// receiver and clock. Checks what is sent, how often, that remote mode is always switched off again, that a
// freshly plugged receiver is left alone and that failed rounds back off. No hardware access.
#include "../src/drivers/drivers.h"
#include "../src/drivers/razer_barracuda_gate.h"

#include <cstdio>
#include <deque>

extern ULONGLONG (*RazerHeadsetClock)();

namespace {
int failures = 0;
const char* current = "";
void Check(bool ok, const char* expression, int line) {
    if (!ok) { std::printf("FAIL %s:%d %s\n", current, line, expression); ++failures; }
}
#define CHECK(x) Check((x), #x, __LINE__)

ULONGLONG fakeNow = 1000000;
bool linked = true;          // the headset answers
bool dropRemoteAck = false;  // remote-on reaches the receiver but its acknowledgement is lost
int level = 64, cable = 0;
int opens = 0, remoteOn = 0, remoteOff = 0, getCount = 0;
std::deque<std::vector<BYTE>> input;

HidColl Receiver(const wchar_t* path = L"barracuda") {
    HidColl c;
    c.path = path;
    c.vid = 0x1532; c.pid = 0x0550; c.iface = 3;
    c.caps.UsagePage = 0xFF00; c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 64;
    return c;
}
// One Airoha reply frame [50 49][group][..][len lo][len hi][payload], wrapped in an input report [02][len][..].
void Reply(BYTE group, std::vector<BYTE> payload) {
    std::vector<BYTE> frame(10, 0);
    frame[0] = 0x50; frame[1] = 0x49; frame[2] = group;
    frame[8] = (BYTE)payload.size();
    frame.insert(frame.end(), payload.begin(), payload.end());
    std::vector<BYTE> r(64, 0);
    r[0] = 0x02; r[1] = (BYTE)frame.size();
    std::copy(frame.begin(), frame.end(), r.begin() + 2);
    input.push_back(r);
}
PollContext Poll(std::vector<HidColl> colls = { Receiver() }) {
    opens = remoteOn = remoteOff = getCount = 0;
    input.clear();
    PollContext ctx;
    ctx.colls = std::move(colls);
    PollRazerHeadsets(ctx);
    CHECK(ctx.colls.empty() || ctx.IsClaimed(0x1532, 0x0550));  // the generic fallback never probes the receiver
    CHECK(remoteOn == remoteOff);          // remote mode is never left on
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; ++opens; return true; }
bool HidDev::OpenFeatureOnly(const HidColl& c) { c_ = c; return true; }
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& f, int) {
    CHECK(c_.pid == 0x0550);
    CHECK(f.size() == 64 && f[0] == 0x02 && f[1] == 0x80 && f[5] == 0x50 && f[6] == 0x41);
    BYTE group = f[7], seq = f[8];
    if (group == 0x0E) {
        // Remote mode: 02 E1 01 / 00; nothing else.
        CHECK(f[9] == 0x02 && f[10] == 0xE1 && f[11] <= 1);
        (f[11] ? remoteOn : remoteOff)++;
        if (linked && !(f[11] && dropRemoteAck)) Reply(0x0E, { (BYTE)0x0E, (BYTE)(0x80 | seq), 0x00 });
    } else {
        // Read-only customer data GET (03 <cmd> 00 00) for battery 21 and cable 2A; never a SET.
        CHECK(group == 0x08 && f[9] == 0x03 && (f[10] == 0x21 || f[10] == 0x2A));
        ++getCount;
        if (linked) Reply(0x08, { f[10], 0x01, 0x01, (BYTE)(f[10] == 0x21 ? level : cable) });
    }
    return true;
}
bool HidDev::GetInputReport(BYTE, std::vector<BYTE>& r) { r = { 0x02, 'O' }; return true; }
int HidDev::Read(std::vector<BYTE>& r, int) {
    if (input.empty()) return -1;
    r = input.front();
    input.pop_front();
    return (int)r.size();
}
bool HidDev::SetFeature(const std::vector<BYTE>&) { return false; }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { return false; }
std::wstring Hex4(USHORT v) { wchar_t b[8]; std::swprintf(b, 8, L"%04X", v); return b; }
int Clamp100(int v) { return v < 0 ? 0 : v > 100 ? 100 : v; }
int MapTo100(int v, int lo, int hi) { return Clamp100((v - lo) * 100 / (hi - lo)); }

int main() {
    using namespace barracuda;
    RazerHeadsetClock = [] { return fakeNow; };

    current = "first poll";  // the app's first poll: the receiver was already plugged in, so it is asked at once
    PollContext ctx = Poll();
    CHECK(opens == 1 && remoteOn == 1 && getCount == 2);
    CHECK(ctx.out.size() == 1 && ctx.out[0].percent == 64 && !ctx.out[0].charging && ctx.out[0].key == L"barracuda:0550");

    current = "rate limit";  // refreshes, the 250 ms retry and arrival follow-ups reuse the reading
    for (ULONGLONG step : { 250ULL, 3000ULL, 5000ULL, 10000ULL, 15000ULL }) {
        fakeNow += step;
        ctx = Poll();
        CHECK(opens == 0 && ctx.out.size() == 1 && ctx.out[0].percent == 64);
    }
    fakeNow += kMinGapMs;
    level = 63; cable = 1;
    ctx = Poll();
    CHECK(opens == 1 && ctx.out.size() == 1 && ctx.out[0].percent == 63 && ctx.out[0].charging);

    current = "headset off";  // no answer: shown dimmed, then asked again only after 2, 4, 8, 16, 30, 30 min
    linked = false;
    fakeNow += kMinGapMs;
    ctx = Poll();
    CHECK(opens == 1 && getCount == 0 && ctx.out.size() == 1 && ctx.out[0].asleep && ctx.out[0].percent == -1);
    for (ULONGLONG minutes : { 2ULL, 4ULL, 8ULL, 16ULL, 30ULL, 30ULL }) {
        fakeNow += minutes * 60000 - 1;
        ctx = Poll();
        CHECK(opens == 0 && ctx.out.size() == 1 && ctx.out[0].asleep);
        fakeNow += 1;
        ctx = Poll();
        CHECK(opens == 1);
    }
    linked = true;
    fakeNow += kBackoffMaxMs;
    ctx = Poll();
    CHECK(opens == 1 && ctx.out.size() == 1 && !ctx.out[0].asleep && ctx.out[0].percent == 63);

    current = "lost remote ack";  // remote-on reached the receiver unacknowledged: it is still switched off
    dropRemoteAck = true;
    fakeNow += kBackoffMaxMs;
    ctx = Poll();
    CHECK(remoteOn == 1 && remoteOff == 1 && getCount == 0);
    dropRemoteAck = false;

    current = "replug";  // a receiver plugged in while the app runs is left alone for kSettleMs
    fakeNow += kBackoffMaxMs;
    ctx = Poll({});
    CHECK(ctx.out.empty());
    ctx = Poll({ Receiver(L"barracuda-replugged") });
    CHECK(opens == 0 && ctx.out.empty());
    fakeNow += kSettleMs - 1;
    ctx = Poll({ Receiver(L"barracuda-replugged") });
    CHECK(opens == 0);
    fakeNow += 1;
    ctx = Poll({ Receiver(L"barracuda-replugged") });
    CHECK(opens == 1 && ctx.out.size() == 1 && ctx.out[0].percent == 63);

    if (failures) return 1;
    std::puts("Razer Barracuda X (2022) tests passed (rate limit, settle, backoff, remote mode off, read-only)");
    return 0;
}
