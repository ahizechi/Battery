// unit: the devices are reached only through HID; a simulated transport replays their replies.
// The CBMouse 33-byte summed battery frame reader with a simulated HID transport: the AULA SC580 command
// (0x30) is tried first, the AJAZZ AJ179 command (0x10) second. Reply layouts from tests/aula_sc580_test.cpp
// (captured SC580 frames) and the AJ179 protocol in misc_mice.cpp PollAjazz.
#include "../src/drivers/drivers.h"

#include <cstdio>

bool CbmouseReadBattery(const HidColl& collection, int& percent, bool& charging);

namespace {

// 32-byte reply (report id already stripped by HidDev::Read) with its sum byte at 31.
std::vector<BYTE> Summed(std::initializer_list<BYTE> head) {
    std::vector<BYTE> reply(head);
    reply.resize(32, 0);
    unsigned sum = 0;
    for (int index = 4; index <= 30; ++index) sum += reply[index];
    reply[31] = (BYTE)sum;
    return reply;
}

// SC580 receiver, mouse awake on battery: 90%, charge state 0, online flag 1.
const std::vector<BYTE> kSc580Awake = Summed({ 0x30, 0x00, 0x01, 0x0B, 0x4D, 0x31, 0x33, 0x37, 0x01, 0x16, 0x11,
                                               0xAA, 0x00, 0x5A, 0x01 });
// SC580 cable while charging: charge state 1, fixed level 100.
const std::vector<BYTE> kSc580Charging = Summed({ 0x30, 0x00, 0x01, 0x0B, 0x4D, 0x31, 0x33, 0x37, 0x01, 0x16,
                                                  0x11, 0xAA, 0x01, 0x64, 0x01 });
// SC580 cable, charge complete: state 2 keeps its 100.
const std::vector<BYTE> kSc580Full = Summed({ 0x30, 0x00, 0x01, 0x0B, 0x4D, 0x31, 0x33, 0x37, 0x01, 0x16, 0x11,
                                              0xAA, 0x02, 0x64, 0x01 });
// SC580 reply whose online flag (payload byte 10) is 0: the mouse is off, no level.
const std::vector<BYTE> kSc580NoLink = Summed({ 0x30, 0x00, 0x01, 0x0B, 0x4D, 0x31, 0x33, 0x37, 0x01, 0x16, 0x11,
                                              0xAA, 0x00, 0x5A, 0x00 });
// SC580 status replies that carry no level.
const std::vector<BYTE> kSc580Busy = Summed({ 0x30, 0x01 });
const std::vector<BYTE> kSc580DataError = Summed({ 0x30, 0x03 });
// AJ179 receiver, mouse on battery: 64%, charging 0, connected 1.
const std::vector<BYTE> kAjazzAwake = Summed({ 0x10, 0x00, 0x01, 0x0B, 0x4D, 0x31, 0x37, 0x39, 0x01, 0x16, 0x11,
                                               0xAA, 0x00, 0x40, 0x01 });
// Echoes with an all-zero 32-byte payload: sum 0 matches the checksum byte 0, so only the
// zero-payload rule rejects them.
std::vector<BYTE> ZeroEcho(BYTE command) {
    std::vector<BYTE> frame(32, 0);
    frame[0] = command;
    return frame;
}
const std::vector<BYTE> kSc580ZeroEcho = ZeroEcho(0x30);
const std::vector<BYTE> kAjazzZeroEcho = ZeroEcho(0x10);
// Level 101: outside 0..100.
const std::vector<BYTE> kSc580Over = Summed({ 0x30, 0x00, 0x01, 0x0B, 0x4D, 0x31, 0x33, 0x37, 0x01, 0x16, 0x11,
                                              0xAA, 0x00, 0x65, 0x01 });
const std::vector<BYTE> kAjazzOver = Summed({ 0x10, 0x00, 0x01, 0x0B, 0x4D, 0x31, 0x37, 0x39, 0x01, 0x16, 0x11,
                                              0xAA, 0x00, 0x65, 0x01 });

// SC580 reply with status 2: the mouse is off.
std::vector<BYTE> OfflineReply() {
    std::vector<BYTE> frame(33, 0);
    frame[0] = 0x30;
    frame[1] = 0x02;
    return frame;
}

int failures = 0, writes = 0, sc580Writes = 0, ajazzWrites = 0;
bool writeOk = true;
BYTE lastCommand = 0;
std::vector<std::vector<BYTE>> sc580Replies, ajazzReplies;
const char* current = "";

void Check(bool result, const char* expression, int line) {
    if (!result) {
        std::printf("FAIL %s:%d %s\n", current, line, expression);
        ++failures;
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

void Reset() {
    writes = 0;
    sc580Writes = 0;
    ajazzWrites = 0;
    writeOk = true;
    lastCommand = 0;
    sc580Replies.clear();
    ajazzReplies.clear();
}

HidColl Collection() {
    HidColl collection;
    collection.vid = 0x089D;
    collection.pid = 0x062F;
    collection.iface = 2;
    collection.path = L"receiver";
    collection.caps.UsagePage = 0xFF02;
    collection.caps.Usage = 0x0000;
    collection.caps.InputReportByteLength = collection.caps.OutputReportByteLength = 33;
    return collection;
}

}  // namespace

bool HidDev::Open(const HidColl& collection) {
    c_ = collection;
    return true;
}
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    ++writes;
    if (data.size() == 33 && data[1] == 0x30) {
        lastCommand = 0x30;
        ++sc580Writes;
        std::vector<BYTE> expected(33, 0);
        expected[1] = 0x30;
        expected[3] = 0x01;
        CHECK(data == expected);
    } else if (data.size() == 2 && data[0] == 0x00 && data[1] == 0x10) {
        lastCommand = 0x10;
        ++ajazzWrites;
    } else {
        CHECK(false);
    }
    return writeOk;
}
int HidDev::Read(std::vector<BYTE>& buffer, int timeoutMs) {
    std::vector<std::vector<BYTE>>& queue = lastCommand == 0x30 ? sc580Replies : ajazzReplies;
    if (queue.empty()) {
        Sleep((DWORD)timeoutMs);  // a real timeout, as the production Read does
        return -1;
    }
    buffer = queue.front();
    queue.erase(queue.begin());
    return (int)buffer.size();
}
std::wstring HidProduct(const HidColl&) { return L"Wireless-Receiver"; }
std::wstring Hex4(USHORT value) {
    wchar_t buffer[8];
    swprintf(buffer, 8, L"%04X", value);
    return buffer;
}

int main() {
    int percent = -1;
    bool charging = false;

    current = "SC580 command accepted first, level and charge state decoded";
    Reset();
    sc580Replies = { kSc580Awake };
    CHECK(CbmouseReadBattery(Collection(), percent, charging));
    CHECK(percent == 90 && !charging);
    CHECK(writes == 1 && lastCommand == 0x30);

    current = "SC580 charging: byte 12 charge state 1, fixed 100 is not the level";
    Reset();
    sc580Replies = { kSc580Charging };
    percent = -1;
    charging = false;
    CHECK(CbmouseReadBattery(Collection(), percent, charging));
    CHECK(percent == -1 && charging);

    current = "SC580 charge state 2 (full): 100% and not charging";
    Reset();
    sc580Replies = { kSc580Full };
    percent = -1;
    charging = false;
    CHECK(CbmouseReadBattery(Collection(), percent, charging));
    CHECK(percent == 100 && !charging);

    current = "AJ179 fallback accepted after the SC580 command stays unanswered";
    Reset();
    ajazzReplies = { kAjazzAwake };
    percent = -1;
    charging = false;
    CHECK(CbmouseReadBattery(Collection(), percent, charging));
    CHECK(percent == 64 && !charging);
    CHECK(writes >= 2 && lastCommand == 0x10);

    current = "a foreign 33-byte frame before silence: one SC580 write, no resend";
    Reset();
    sc580Replies = { std::vector<BYTE>(33, 0x99) };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(sc580Writes == 1);

    current = "SC580 Offline: no level, and no AJ179 frame";
    Reset();
    sc580Replies = { OfflineReply() };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(ajazzWrites == 0 && percent == 42 && charging);

    current = "SC580 reply without a link sends no AJ179 frame";
    Reset();
    sc580Replies = { kSc580NoLink };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(ajazzWrites == 0 && percent == 42 && charging);

    current = "SC580 Busy and DataError replies send no AJ179 frame";
    for (const auto& reply : { kSc580Busy, kSc580DataError }) {
        Reset();
        sc580Replies = { reply };
        percent = 42;
        charging = true;
        CHECK(!CbmouseReadBattery(Collection(), percent, charging));
        CHECK(ajazzWrites == 0 && sc580Writes == 1);
    }

    current = "SC580 zero-payload echo rejected, no AJ179 frame";
    Reset();
    sc580Replies = { kSc580ZeroEcho };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(ajazzWrites == 0 && percent == 42 && charging);

    current = "AJ179 zero-payload echo rejected";
    Reset();
    ajazzReplies = { kAjazzZeroEcho };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(ajazzWrites == 1 && percent == 42 && charging);

    current = "SC580 level above 100 rejected, no AJ179 frame";
    Reset();
    sc580Replies = { kSc580Over };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(ajazzWrites == 0 && percent == 42 && charging);

    current = "AJ179 level above 100 rejected";
    Reset();
    ajazzReplies = { kAjazzOver };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(ajazzWrites == 1 && percent == 42 && charging);

    current = "SC580 sum mismatch: unusable reply, AJ179 is tried";
    Reset();
    auto sc580Damaged = kSc580Awake;
    sc580Damaged[31] ^= 0xFF;
    sc580Replies = { sc580Damaged };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(sc580Writes == 1 && ajazzWrites == 1 && percent == 42 && charging);

    current = "AJ179 sum mismatch rejected";
    Reset();
    auto ajazzDamaged = kAjazzAwake;
    ajazzDamaged[31] ^= 0xFF;
    ajazzReplies = { ajazzDamaged };
    percent = 42;
    charging = true;
    CHECK(!CbmouseReadBattery(Collection(), percent, charging));
    CHECK(ajazzWrites == 1 && percent == 42 && charging);

    if (failures) {
        std::printf("CBMouse reader: %d failed checks\n", failures);
        return 1;
    }
    std::puts("CBMouse reader tests passed (SC580, AJ179 fallback, charging, zero echo, bounds, checksum).");
}
