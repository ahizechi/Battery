// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the AKG N9 Hybrid driver (Airoha RACE over report 06 / 07) with a simulated dongle.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>

namespace {
std::vector<std::vector<BYTE>> queued;     // reports 07 waiting before the query is written
std::vector<std::vector<std::vector<BYTE>>> perWrite;
std::vector<std::vector<BYTE>> writes;
bool drainedBeforeWrite = true;

HidColl Collection() {
    HidColl c;
    c.path = L"akg";
    c.vid = 0x0ECB;
    c.pid = 0x20D9;
    c.iface = 3;
    c.caps.UsagePage = 0xFF13;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = 62;
    c.caps.OutputReportByteLength = 62;
    return c;
}

// Report 07 with `valid` RACE bytes, followed by a stale tail.
std::vector<BYTE> Report(std::vector<BYTE> race, std::vector<BYTE> tail = {}) {
    std::vector<BYTE> r = { 0x07, (BYTE)race.size(), 0x80 };
    r.insert(r.end(), race.begin(), race.end());
    r.insert(r.end(), tail.begin(), tail.end());
    r.resize(62, 0);
    return r;
}
const std::vector<BYTE> kAck = { 0x05, 0x5B, 0x03, 0x00, 0xD6, 0x0C, 0x00 };
std::vector<BYTE> Battery(BYTE pct) { return { 0x05, 0x5D, 0x05, 0x00, 0xD6, 0x0C, 0x00, 0x00, pct }; }
const std::vector<BYTE> kNotify = { 0x05, 0x5D, 0x04, 0x00, 0x80, 0x2C, 0x01, 0x02 };

PollContext Poll(std::vector<std::vector<BYTE>> before, std::vector<std::vector<std::vector<BYTE>>> after) {
    queued = std::move(before);
    perWrite = std::move(after);
    writes.clear();
    drainedBeforeWrite = true;
    PollContext ctx;
    ctx.colls = { Collection() };
    PollAkg(ctx);
    return ctx;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; h_ = reinterpret_cast<HANDLE>(1); overlapped_ = true; return true; }
void HidDev::Close() { h_ = INVALID_HANDLE_VALUE; }
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    if (!queued.empty()) drainedBeforeWrite = false;
    writes.push_back(data);
    if (writes.size() <= perWrite.size()) queued = perWrite[writes.size() - 1];
    return true;
}
bool HidDev::GetInputReport(BYTE id, std::vector<BYTE>& out) {
    assert(id == 0x07);
    if (queued.empty()) { out = { 0x07, 0x00, 0x80 }; out.resize(62, 0); return true; }
    out = queued.front();
    queued.erase(queued.begin());
    return true;
}
std::wstring Hex4(USHORT v) { wchar_t t[8]; swprintf(t, 8, L"%04X", v); return t; }

int main() {
    std::vector<BYTE> request = { 0x06, 0x07, 0x80, 0x05, 0x5A, 0x03, 0x00, 0xD6, 0x0C, 0x00 };
    request.resize(62, 0);

    // Unsolicited reports (including an old battery frame) are drained before the query; the ack and the
    // reply then arrive, the reply split over two reports.
    auto b = Battery(50);
    auto ctx = Poll({ Report(kNotify), Report(Battery(10)) },
                    { { Report(kAck), Report({ b.begin(), b.begin() + 5 }), Report({ b.begin() + 5, b.end() }) } });
    assert(drainedBeforeWrite);
    assert(writes.size() == 1 && writes[0] == request);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 50 && ctx.out[0].graceSec == 600);
    assert(ctx.out[0].name == L"AKG N9 Hybrid" && ctx.IsClaimed(0x0ECB, 0x20D9));

    // Ack and reply in one report, with a notification between them.
    std::vector<BYTE> all = kAck;
    all.insert(all.end(), kNotify.begin(), kNotify.end());
    all.insert(all.end(), b.begin(), b.end());
    ctx = Poll({}, { { Report(all) } });
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 50 && writes.size() == 1);

    // A reply without its ack is not taken; an old battery frame in the stale tail is never read.
    // No answer on the first query: one retry, which is answered.
    ctx = Poll({}, { { Report(Battery(77)), Report(kNotify, Battery(33)) }, { Report(kAck), Report(Battery(64)) } });
    assert(writes.size() == 2 && writes[1] == request);
    assert(ctx.out.size() == 1 && ctx.out[0].percent == 64);

    // Headset off: no battery reply after the retry, nothing listed.
    ctx = Poll({}, { { Report(kNotify) }, { Report(kNotify) } });
    assert(writes.size() == 2 && ctx.out.empty() && ctx.claimed.empty());
    std::puts("AKG N9 Hybrid driver tests passed (drain, reassembly, ack before reply, stale tail, retry).");
}
