// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the HyperX Cloud Stinger 2 Wireless path (03F0:0D93) with a simulated receiver and clock: what it
// sends, how often, and that it backs off and leaves a freshly plugged receiver alone. No hardware access.
#include "../src/drivers/drivers.h"
#include "../src/drivers/hyperx_stinger2_gate.h"

#include <cassert>
#include <cstdio>
#include <map>

extern ULONGLONG (*HyperXClock)();

namespace {
using Reports = std::vector<std::vector<BYTE>>;

ULONGLONG fakeNow = 1000000;
std::map<BYTE, std::vector<BYTE>> answers;  // command byte -> reply (none: the receiver stays silent)
Reports pending, writes;
int opens = 0;

HidColl Collection(const wchar_t* path = L"stinger2", USHORT page = 0xFF90, USHORT usage = 0x0303) {
    HidColl c;
    c.path = path;
    c.vid = 0x03F0;
    c.pid = 0x0D93;
    c.iface = 3;
    c.caps.UsagePage = page;
    c.caps.Usage = usage;
    c.caps.InputReportByteLength = 20;
    c.caps.OutputReportByteLength = 52;
    return c;
}
std::vector<BYTE> Reply(BYTE cmd, std::initializer_list<std::pair<int, BYTE>> bytes) {
    std::vector<BYTE> r(20, 0);
    r[0] = 0x06; r[1] = 0xFF; r[2] = 0xBB; r[3] = cmd;
    for (auto [i, v] : bytes) r[i] = v;
    return r;
}
std::map<BYTE, std::vector<BYTE>> Headset(bool linked, BYTE percent = 62, BYTE charge = 0) {
    return { { 0x01, Reply(0x01, { { 4, linked ? 1 : 0 } }) },
             // From the nogenuity 0D93 log: 06 FF BB 02 00 0F 12 3E = 62%.
             { 0x02, Reply(0x02, { { 5, 0x0F }, { 6, 0x12 }, { 7, percent } }) },
             { 0x03, Reply(0x03, { { 4, charge } }) } };
}
std::vector<BYTE> Ask(BYTE cmd) { return { 0x06, 0xFF, 0xBB, cmd }; }

PollContext Poll(std::vector<HidColl> colls, std::map<BYTE, std::vector<BYTE>> replies) {
    answers = std::move(replies);
    pending.clear(); writes.clear(); opens = 0;
    PollContext ctx;
    ctx.colls = std::move(colls);
    PollHyperX(ctx);
    return ctx;
}
void Advance(ULONGLONG ms) { fakeNow += ms; }

void GateTests() {
    using namespace stinger2;
    Gate g;
    assert(!g.MayQuery(0));  // never before it was seen
    g.Seen(100000, true);    // plugged in while the app runs: settle first
    assert(!g.MayQuery(100000) && !g.MayQuery(100000 + kSettleMs - 1) && g.MayQuery(100000 + kSettleMs));
    ULONGLONG t = 100000 + kSettleMs;
    g.Begin(t);
    g.Succeeded();
    assert(!g.MayQuery(t + kMinGapMs - 1) && g.MayQuery(t + kMinGapMs));
    // Failures back off 2, 4, 8, 16 min, then stay at 30 min.
    ULONGLONG expect[] = { 2, 4, 8, 16, 30, 30 };
    t += kMinGapMs;
    for (ULONGLONG minutes : expect) {
        assert(g.MayQuery(t));
        g.Begin(t);
        g.Failed(t);
        assert(g.BackingOff(t) && !g.MayQuery(t + minutes * 60000 - 1) && g.MayQuery(t + minutes * 60000));
        t += minutes * 60000;
    }
    g.Begin(t);
    g.Succeeded();
    assert(!g.BackingOff(t) && g.Failures() == 0 && g.MayQuery(t + kMinGapMs));

    Gate first;
    first.Seen(5, false);  // the app's first poll: the receiver was already there
    assert(first.MayQuery(5));
}
}  // namespace

bool HidDev::Open(const HidColl& c) {
    c_ = c;
    h_ = reinterpret_cast<HANDLE>(1);
    overlapped_ = true;
    ++opens;
    return true;
}
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    // Read-only: only the three status requests, never a set command (21, 22, ...).
    assert(data.size() == 4 && data[0] == 0x06 && data[1] == 0xFF && data[2] == 0xBB);
    assert(data[3] == 0x01 || data[3] == 0x02 || data[3] == 0x03);
    writes.push_back(data);
    auto it = answers.find(data[3]);
    if (it != answers.end()) pending.push_back(it->second);
    return true;
}
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 1000);
    if (pending.empty()) return -1;
    out = pending.front();
    pending.erase(pending.begin());
    return (int)out.size();
}
bool HidDev::SetFeature(const std::vector<BYTE>&) { assert(false); return false; }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { assert(false); return false; }
bool HidDev::GetInputReport(BYTE, std::vector<BYTE>&) { assert(false); return false; }
std::wstring Hex4(USHORT v) {
    wchar_t text[8];
    swprintf(text, 8, L"%04X", v);
    return text;
}
int Clamp100(int v) { return v < 0 ? 0 : v > 100 ? 100 : v; }
int Interpolate(int, const int*, const int*, int) { return 0; }

int main() {
    GateTests();
    HyperXClock = [] { return fakeNow; };
    using stinger2::kMinGapMs;
    using stinger2::kSettleMs;
    const auto rx = Collection();
    const auto consumer = Collection(L"stinger2-consumer", 0x000C, 0x0001);

    // App start: the receiver is queried at once, link first, then level and charge state.
    auto ctx = Poll({ consumer, rx }, Headset(true));
    assert((writes == Reports{ Ask(1), Ask(2), Ask(3) }) && opens == 1);
    assert(ctx.out.size() == 1 && ctx.IsClaimed(0x03F0, 0x0D93));
    assert(ctx.out[0].key == L"hyperx:0D93" && ctx.out[0].name == L"HyperX Cloud Stinger 2 Wireless");
    assert(ctx.out[0].kind == DeviceKind::Headset && ctx.out[0].connected && ctx.out[0].percent == 62);
    assert(!ctx.out[0].charging && !ctx.out[0].full);

    // The retry 250 ms later, and the 3 / 5 / 10 / 15 s follow-ups after a USB arrival: nothing is sent,
    // the last reading is reported again.
    for (ULONGLONG step : { 250, 3000, 5000, 10000, 15000 }) {
        Advance(step);
        ctx = Poll({ consumer, rx }, Headset(true, 10));
        assert(writes.empty() && opens == 0);
        assert(ctx.out.size() == 1 && ctx.out[0].percent == 62 && !ctx.out[0].asleep);
    }
    Advance(kMinGapMs);
    ctx = Poll({ consumer, rx }, Headset(true, 55, 1));
    assert(writes.size() == 3 && ctx.out[0].percent == 55 && ctx.out[0].charging && !ctx.out[0].full);
    Advance(kMinGapMs);
    ctx = Poll({ rx }, Headset(true, 100, 2));
    assert(ctx.out[0].percent == 100 && ctx.out[0].charging && ctx.out[0].full);

    // Headset off: only the link question goes out, nothing is forwarded to the headset.
    Advance(kMinGapMs);
    ctx = Poll({ rx }, Headset(false));
    assert((writes == Reports{ Ask(1) }) && ctx.out.size() == 1 && !ctx.out[0].connected && ctx.out[0].percent == -1);

    // Receiver silent: one link question, then no traffic for 2 minutes. The device stays claimed, so the
    // generic HID fallback never probes it, and the last state is kept.
    Advance(kMinGapMs);
    Poll({ rx }, Headset(true, 40));  // back on, 40%
    Advance(kMinGapMs);
    ctx = Poll({ rx }, {});
    assert((writes == Reports{ Ask(1) }) && ctx.IsClaimed(0x03F0, 0x0D93));
    assert(ctx.out.size() == 1 && ctx.out[0].asleep && ctx.out[0].percent == -1);
    for (int i = 0; i < 3; ++i) {
        Advance(kMinGapMs / 2);  // up to 1.5 minutes later: still backing off
        ctx = Poll({ rx }, Headset(true));
        assert(writes.empty() && ctx.out.size() == 1 && ctx.out[0].asleep && ctx.IsClaimed(0x03F0, 0x0D93));
    }
    Advance(kMinGapMs / 2);
    ctx = Poll({ rx }, {});  // 2 minutes: one more try, silent again -> 4 minutes
    assert(writes.size() == 1);
    Advance(3 * kMinGapMs);
    ctx = Poll({ rx }, Headset(true));
    assert(writes.empty());
    Advance(kMinGapMs);
    ctx = Poll({ rx }, Headset(true, 33));
    assert(writes.size() == 3 && ctx.out[0].percent == 33 && !ctx.out[0].asleep);

    // Linked but no level: shown without one, and counted as a failure (no query for 2 minutes).
    Advance(kMinGapMs);
    auto noLevel = Headset(true);
    noLevel.erase(0x02);
    ctx = Poll({ rx }, noLevel);
    assert((writes == Reports{ Ask(1), Ask(2) }) && ctx.out.size() == 1 && ctx.out[0].connected && ctx.out[0].percent == -1);
    Advance(kMinGapMs);
    Poll({ rx }, Headset(true));
    assert(writes.empty());

    // Replugged (new path) while the app runs: nothing is sent while the receiver settles.
    const auto replugged = Collection(L"stinger2-replugged");
    Advance(kMinGapMs);
    ctx = Poll({ replugged }, Headset(true));
    assert(writes.empty() && opens == 0 && ctx.out.empty() && ctx.IsClaimed(0x03F0, 0x0D93));
    Advance(kSettleMs - 1);
    Poll({ replugged }, Headset(true));
    assert(writes.empty());
    Advance(1);
    ctx = Poll({ replugged }, Headset(true, 71));
    assert(writes.size() == 3 && ctx.out.size() == 1 && ctx.out[0].percent == 71);

    // Only the FF90:0303 vendor collection is ever opened; without it the receiver is still claimed.
    ctx = Poll({ consumer, Collection(L"mic", 0xFFC0, 0x0001) }, Headset(true));
    assert(opens == 0 && writes.empty() && ctx.out.empty() && ctx.IsClaimed(0x03F0, 0x0D93));

    // Another driver already claimed it: untouched.
    PollContext claimed;
    claimed.colls = { Collection(L"claimed") };
    claimed.Claim(0x03F0, 0x0D93);
    opens = 0;
    PollHyperX(claimed);
    assert(opens == 0 && claimed.out.empty());

    std::puts("HyperX Cloud Stinger 2 tests passed (read-only queries, rate limit, settle, backoff, claim).");
}
