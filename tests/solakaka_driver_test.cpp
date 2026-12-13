// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the Solakaka SM809 Pro driver with a simulated HID transport; no USB access or hardware needed.
// Frames are the ones captured from the real mouse (receiver 04F3:026F, cable 04F3:026E).
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>
#include <map>

namespace {
std::map<std::wstring, std::vector<std::vector<BYTE>>> reports;
int opens = 0;

HidColl Collection(USHORT pid, const wchar_t* path, USHORT page = 0x000A, USHORT length = 32) {
    HidColl c;
    c.path = path;
    c.vid = 0x04F3;
    c.pid = pid;
    c.caps.UsagePage = page;
    c.caps.Usage = 0;
    c.caps.InputReportByteLength = length;
    return c;
}

// 04 LL 01 01 PP CC 00 00 01 11 00 01, zero-padded to 32 bytes.
std::vector<BYTE> Status(bool active, BYTE percent, bool charging) {
    std::vector<BYTE> r(32, 0);
    BYTE head[] = { 0x04, (BYTE)(active ? 1 : 0), 0x01, 0x01, percent, (BYTE)(charging ? 1 : 0),
                    0x00, 0x00, 0x01, 0x11, 0x00, 0x01 };
    for (size_t i = 0; i < sizeof(head); i++) r[i] = head[i];
    return r;
}
}  // namespace

// Stand-ins for the Win32 HID transport. The production driver is linked unchanged.
bool HidDev::OpenReadOnly(const HidColl& c) {
    c_ = c;
    h_ = reinterpret_cast<HANDLE>(1);
    ++opens;
    return true;
}
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 5000);
    auto& queue = reports[c_.path];
    if (queue.empty()) return -1;
    out = queue.front();
    queue.erase(queue.begin());
    return (int)out.size();
}

int main() {
    auto receiver = Collection(0x026F, L"receiver");
    auto cable = Collection(0x026E, L"cable");

    // Receiver only, mouse on battery (captured: 04 01 01 01 32 00 ...).
    PollContext ctx;
    ctx.colls = { receiver };
    reports = { { L"receiver", { Status(true, 0x32, false) } } };
    PollSolakaka(ctx);
    assert(ctx.out.size() == 1 && ctx.out[0].key == L"solakaka:sm809pro");
    assert(ctx.out[0].name == L"Solakaka SM809 Pro" && ctx.out[0].kind == DeviceKind::Mouse);
    assert(ctx.out[0].percent == 50 && !ctx.out[0].charging);
    assert(ctx.out[0].via == L"2.4 GHz receiver" && ctx.out[0].graceSec == 1800);
    assert(ctx.IsClaimed(0x04F3, 0x026F));

    // Cable plugged in: the receiver repeats the frame with LL = 0, the cable sends LL = 1 and charging.
    // One entry, read from the cable; both products claimed. An unrelated report is skipped first.
    ctx = {};
    ctx.colls = { receiver, cable };
    reports = { { L"receiver", { Status(false, 0x3C, true) } },
                { L"cable", { { 0x01, 0x00, 0x00 }, Status(true, 0x3C, true) } } };
    PollSolakaka(ctx);
    assert(ctx.out.size() == 1 && ctx.out[0].key == L"solakaka:sm809pro");
    assert(ctx.out[0].percent == 60 && ctx.out[0].charging && ctx.out[0].via == L"USB cable");
    assert(ctx.IsClaimed(0x04F3, 0x026E) && ctx.IsClaimed(0x04F3, 0x026F));

    // Mouse switched off: the receiver keeps pushing LL = 0 with a stale level. No reading is shown,
    // but the receiver is claimed so the generic fallbacks do not list it either.
    ctx = {};
    ctx.colls = { receiver };
    reports = { { L"receiver", { Status(false, 0x3C, false) } } };
    PollSolakaka(ctx);
    assert(ctx.out.empty() && ctx.IsClaimed(0x04F3, 0x026F));

    // Persistent handle: the receiver's handle is reused, queued reports are drained and the newest wins.
    // (The receiver was opened by the first poll above and has stayed present since.)
    opens = 0;
    ctx = {};
    ctx.colls = { receiver };
    reports = { { L"receiver", { Status(true, 52, false), Status(true, 51, false) } } };
    PollSolakaka(ctx);
    assert(opens == 0 && ctx.out.size() == 1 && ctx.out[0].percent == 51);

    // Unplugged receiver: the cached handle is dropped and reopened when it comes back.
    ctx = {};
    PollSolakaka(ctx);
    ctx = {};
    ctx.colls = { receiver };
    reports = { { L"receiver", { Status(true, 49, false) } } };
    PollSolakaka(ctx);
    assert(opens == 1 && ctx.out.size() == 1 && ctx.out[0].percent == 49);

    // Silent receiver (no report before the deadline): nothing invented, nothing claimed.
    ctx = {};
    ctx.colls = { receiver };
    reports.clear();
    PollSolakaka(ctx);
    assert(ctx.out.empty() && ctx.claimed.empty());

    // Malformed frames are rejected: level above 100, unknown link or charging values, wrong report id.
    ctx = {};
    ctx.colls = { receiver };
    auto badLink = Status(true, 50, false);
    badLink[1] = 2;
    auto badCharge = Status(true, 50, false);
    badCharge[5] = 7;
    auto otherId = Status(true, 50, false);
    otherId[0] = 0x05;
    reports = { { L"receiver", { Status(true, 0xFF, false), badLink, badCharge, otherId } } };
    PollSolakaka(ctx);
    assert(ctx.out.empty() && ctx.claimed.empty());

    // Exact matching only: other ELAN products (touchpads share vendor 04F3), other usage pages and
    // other report lengths on the right product are never opened. Claimed products are skipped.
    opens = 0;
    ctx = {};
    ctx.colls = { Collection(0x3195, L"elan-touchpad"), Collection(0x026F, L"mouse-page", 0x0001, 8),
                  Collection(0x026F, L"feature-only", 0x000A, 0), Collection(0x026E, L"other-len", 0x000A, 64) };
    PollSolakaka(ctx);
    assert(opens == 0 && ctx.out.empty());
    ctx.colls = { Collection(0x026F, L"claimed") };
    ctx.Claim(0x04F3, 0x026F);
    PollSolakaka(ctx);
    assert(opens == 0 && ctx.out.empty());

    std::puts("Solakaka driver tests passed (receiver, cable, switched off, queue, timeout, malformed, filtering).");
}