// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Pulsar receivers on the Kysona protocol: a missed model request is repeated once per wake, not per poll.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>

namespace {
std::vector<BYTE> pending;
bool awake = true, modelAnswers = false;
int modelRequests = 0;

BYTE Checksum(const std::vector<BYTE>& b) {
    unsigned sum = 0;
    for (size_t i = 0; i < 16; ++i) sum += b[i];
    return (BYTE)(0x55 - sum);
}
std::vector<DeviceStatus> Poll() {
    HidColl c;
    c.path = L"receiver";
    c.vid = 0x3710;
    c.pid = 0x5406;
    c.caps.UsagePage = 0xFF02;
    c.caps.Usage = 0x0002;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 17;
    PollContext ctx;
    ctx.colls = { c };
    PollKysona(ctx);
    return ctx.out;
}
}  // namespace

bool HidDev::Open(const HidColl& c) { c_ = c; return true; }
void HidDev::Close() {}
void HidDev::Flush() { pending.clear(); }
bool HidDev::Write(const std::vector<BYTE>& req, int) {
    if (req[1] == 0x10) ++modelRequests;
    if (req[1] == 0x10 && !modelAnswers) return true;
    pending.assign(17, 0);
    pending[0] = 0x08;
    pending[1] = req[1];
    if (req[1] == 0x03) pending[6] = awake;
    if (req[1] == 0x04) pending[6] = 64;
    if (req[1] == 0x10) { pending[5] = 2; pending[6] = 87; pending[7] = 36; }
    pending[16] = Checksum(pending);
    return true;
}
int HidDev::Read(std::vector<BYTE>& out, int) {
    if (pending.empty()) return -1;
    out = pending;
    pending.clear();
    return (int)out.size();
}
std::wstring HidProduct(const HidColl&) { return L"Example Dongle"; }
std::wstring Hex4(USHORT v) { wchar_t t[8]; swprintf(t, 8, L"%04X", v); return t; }
DeviceKind KindFromCollections(const std::vector<HidColl>&, USHORT, USHORT) { return DeviceKind::Mouse; }
const wchar_t* GWolvesModelName(USHORT) { return L""; }
bool GWolvesIsCable(USHORT) { return false; }

int main() {
    auto out = Poll();
    assert(out.size() == 1 && out[0].percent == 64 && out[0].name == L"Example");
    Poll();
    assert(modelRequests == 1);  // still awake: no second wait for the reply
    awake = false;
    assert(Poll().empty());
    awake = modelAnswers = true;
    out = Poll();
    assert(modelRequests == 2 && out.size() == 1 && out[0].name == L"Pulsar Lab. X2F");
    std::puts("Pulsar model tests passed (asked again after a sleep).");
}
