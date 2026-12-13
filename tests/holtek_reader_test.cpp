// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the exported ATK Holtek reader (HoltekQueryBattery) with a simulated HID transport; no USB
// writes or hardware needed. The production driver is linked unchanged.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>
#include <deque>

// Exported by src/drivers/atk_bitmouse.cpp for the auto-detect pass; declared here because the test
// links the driver directly.
bool HoltekQueryBattery(HidDev& device, DeviceStatus& status);

namespace {

std::deque<std::vector<BYTE>> responses;  // reports the dongle sends after the GetConfigData request
std::deque<std::vector<BYTE>> pending;    // reports waiting for the next Read
std::vector<std::vector<BYTE>> requests;  // feature requests seen

HidColl Collection() {
    HidColl c;
    c.path = L"nano8k";
    c.vid = 0x373B;
    c.pid = 0x1178;
    c.caps.UsagePage = 0xFF10;
    c.caps.Usage = 0x0001;
    c.caps.InputReportByteLength = 65;
    c.caps.OutputReportByteLength = 65;
    c.caps.FeatureReportByteLength = 9;
    return c;
}

// GetConfigData reply: [82][rate][dpi][light][brightness][speed][color][reserved][battery][link]...
std::vector<BYTE> BatteryReply(BYTE battery, BYTE linkState) {
    std::vector<BYTE> report(65, 0);
    report[0] = 0x82;
    report[8] = battery;
    report[9] = linkState;
    return report;
}

// A DPI / rate notification the dongle may send before the answer; the reader must skip it.
std::vector<BYTE> Notification() {
    std::vector<BYTE> report(65, 0);
    report[0] = 0x12;
    return report;
}

void Reset() {
    responses.clear();
    pending.clear();
    requests.clear();
}

}  // namespace

// Stand-ins for the Win32 HID transport.
bool HidDev::Open(const HidColl& collection) {
    c_ = collection;
    return true;
}
void HidDev::Close() {}
void HidDev::Flush() { pending.clear(); }
bool HidDev::SetFeature(const std::vector<BYTE>& data) {
    requests.push_back(data);
    pending = responses;  // the dongle answers only after the request
    return true;
}
bool HidDev::Write(const std::vector<BYTE>&, int) { return false; }  // the Holtek reader never writes
int HidDev::Read(std::vector<BYTE>& out, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 700);
    if (pending.empty()) return -1;
    out = pending.front();
    pending.pop_front();
    return (int)out.size();
}
std::wstring HidProduct(const HidColl&) { return L""; }
std::wstring Hex4(USHORT value) {
    wchar_t buffer[5];
    swprintf(buffer, 5, L"%04X", value);
    return buffer;
}

int main() {
    HidDev device;
    assert(device.Open(Collection()));

    // 1. Battery 64 %, charging: the charging bit must not leak into the level.
    Reset();
    responses.push_back(Notification());  // an unrelated notification before the answer
    responses.push_back(BatteryReply(0x40 | 0x80, 0x01));
    DeviceStatus status;
    assert(HoltekQueryBattery(device, status));
    assert(status.percent == 64 && status.charging && !status.asleep);
    assert(requests.size() == 1 && requests[0].size() == 2 && requests[0][0] == 0x00 &&
           requests[0][1] == 0x82);

    // 2. Battery on its own, no charging bit.
    Reset();
    responses.push_back(BatteryReply(46, 0x01));
    status = DeviceStatus();
    assert(HoltekQueryBattery(device, status));
    assert(status.percent == 46 && !status.charging && !status.asleep);

    // 3. Link 0: the receiver answered but no mouse is paired or awake.
    Reset();
    responses.push_back(BatteryReply(0, 0x00));
    status = DeviceStatus();
    assert(HoltekQueryBattery(device, status));
    assert(status.asleep && status.percent == -1 && !status.charging);

    // 4. Percent above 100 is rejected; so is 0 (1..100 is the valid range).
    for (BYTE battery : { (BYTE)0x00, (BYTE)0x65 }) {
        Reset();
        responses.push_back(BatteryReply(battery, 0x01));
        status = DeviceStatus();
        assert(!HoltekQueryBattery(device, status));
        assert(status.percent == -1 && !status.charging && !status.asleep);
    }

    // 5. A reply without the 0x82 echo is not accepted.
    Reset();
    responses.push_back(Notification());
    status = DeviceStatus();
    assert(!HoltekQueryBattery(device, status));
    assert(status.percent == -1 && !status.asleep);

    puts("ATK Holtek reader tests passed");
}
