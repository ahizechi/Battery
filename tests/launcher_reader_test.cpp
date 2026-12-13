// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise LauncherReadBattery (Darmoshark NRF and Keychron 4K reply layouts) against a simulated
// HID transport; no hardware access.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>
#include <map>

// Defined in darmoshark.cpp; the auto-detect pass declares it in family_readers.h.
bool LauncherReadBattery(const HidColl& collection, int& percent, bool& charging);

namespace {
constexpr size_t kFrame = 64;

// Scripted replies per request command; each Write takes the next queued reply for that command.
std::map<BYTE, std::vector<std::vector<BYTE>>> script;
std::vector<BYTE> pendingReply;
bool hasPendingReply = false;
std::vector<std::vector<BYTE>> writes;

HidColl Collection() {
    HidColl collection;
    collection.path = L"launcher";
    collection.vid = 0x1915;
    collection.pid = 0x0723;
    collection.iface = 3;
    collection.caps.UsagePage = 0xFF0A;
    collection.caps.Usage = 0x0001;
    collection.caps.InputReportByteLength = 65;
    collection.caps.OutputReportByteLength = 65;
    return collection;
}

// 64-byte payload with the 0xA1 checksum at byte 63, as Read() hands it over (report id dropped).
std::vector<BYTE> Frame(std::initializer_list<std::pair<int, BYTE>> bytes) {
    std::vector<BYTE> frame(kFrame, 0);
    for (auto [index, value] : bytes) frame[index] = value;
    unsigned sum = 0;
    for (size_t i = 0; i + 1 < kFrame; ++i) sum += frame[i];
    frame[kFrame - 1] = static_cast<BYTE>((0xA1 - sum) & 0xFF);
    return frame;
}

// The same reply with the report id still in front, as a raw 65-byte report.
std::vector<BYTE> WithReportId(const std::vector<BYTE>& payload) {
    std::vector<BYTE> reply(1, 0x00);
    reply.insert(reply.end(), payload.begin(), payload.end());
    return reply;
}

// Darmoshark NRF reply 41 00 8C 01 with the percent at byte 6 (darmoshark.cpp:98-99).
std::vector<BYTE> Darmoshark(BYTE percent, bool validChecksum = true) {
    std::vector<BYTE> frame = Frame({ { 0, 0x41 }, { 2, 0x8C }, { 3, 0x01 }, { 6, percent } });
    if (!validChecksum) frame[kFrame - 1] ^= 0xFF;
    return frame;
}

// Keychron probe reply 01 .. 01 with the layout tag at bytes 6/7 (keychron.cpp:390-392).
std::vector<BYTE> Probe(USHORT tag) {
    return Frame({ { 0, 0x01 }, { 3, 0x01 }, { 6, static_cast<BYTE>(tag & 0xFF) },
                   { 7, static_cast<BYTE>(tag >> 8) } });
}

// Keychron 4K battery reply 41 .. 01, charging at byte 5, percent at byte 6 (keychron.cpp:394-406).
std::vector<BYTE> Keychron4k(BYTE percent, bool charging) {
    return Frame({ { 0, 0x41 }, { 3, 0x01 }, { 5, static_cast<BYTE>(charging ? 1 : 0) }, { 6, percent } });
}

// The exact output report the reader must send: report id 0, [cmd][00][81][01], checksum at 64.
std::vector<BYTE> ExpectedRequest(BYTE command) {
    std::vector<BYTE> request(65, 0);
    request[1] = command;
    request[3] = 0x81;
    request[4] = 0x01;
    unsigned sum = 0;
    for (size_t i = 1; i + 1 < request.size(); ++i) sum += request[i];
    request[64] = static_cast<BYTE>((0xA1 - sum) & 0xFF);
    return request;
}

struct Reading {
    bool answered = false;
    int percent = -1;
    bool charging = false;
};

Reading Read(std::map<BYTE, std::vector<std::vector<BYTE>>> replies) {
    script = std::move(replies);
    pendingReply.clear();
    hasPendingReply = false;
    writes.clear();
    Reading reading;
    reading.answered = LauncherReadBattery(Collection(), reading.percent, reading.charging);
    return reading;
}
}  // namespace

// Stand-ins for the Win32 HID transport. The production reader is linked unchanged.
bool HidDev::Open(const HidColl& collection) {
    c_ = collection;
    return true;
}
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    writes.push_back(data);
    assert(data.size() == 65 && data[0] == 0x00);
    assert(data[3] == 0x81 && data[4] == 0x01);
    unsigned sum = 0;
    for (size_t i = 1; i + 1 < data.size(); ++i) sum += data[i];
    assert(data[64] == static_cast<BYTE>((0xA1 - sum) & 0xFF));
    const BYTE command = data[1];
    auto found = script.find(command);
    hasPendingReply = found != script.end() && !found->second.empty();
    if (hasPendingReply) {
        pendingReply = found->second.front();
        found->second.erase(found->second.begin());
    }
    return true;
}
int HidDev::Read(std::vector<BYTE>& reply, int timeoutMs) {
    if (hasPendingReply) {
        reply = pendingReply;
        hasPendingReply = false;
        return static_cast<int>(reply.size());
    }
    Sleep(static_cast<DWORD>(timeoutMs));  // a silent device: let the reader's deadline advance
    return -1;
}
// Unused by the reader, but PollDarmoshark/PollDarmosharkNrf are linked from the same file.
bool HidDev::SetFeature(const std::vector<BYTE>&) { return false; }
bool HidDev::GetFeature(BYTE, std::vector<BYTE>&) { return false; }
std::wstring Hex4(USHORT value) {
    wchar_t buffer[5];
    swprintf(buffer, 5, L"%04X", value);
    return buffer;
}

int main() {
    // Darmoshark reply accepted: percent at byte 6, no charging flag in this layout.
    Reading reading = Read({ { 0x41, { Darmoshark(67) } } });
    assert(reading.answered && reading.percent == 67 && !reading.charging);
    assert((writes == std::vector<std::vector<BYTE>>{ ExpectedRequest(0x41) }));

    // The same reply as a raw 65-byte report with the leading report id 0 is accepted too.
    reading = Read({ { 0x41, { WithReportId(Darmoshark(42)) } } });
    assert(reading.answered && reading.percent == 42 && !reading.charging);

    // A broken checksum is rejected. The probe answers 3434 so the 8K tag ends the fallback fast.
    reading = Read({ { 0x41, { Darmoshark(50, false) } }, { 0x01, { Probe(0x3434) } } });
    assert(!reading.answered);
    assert((writes == std::vector<std::vector<BYTE>>{ ExpectedRequest(0x41), ExpectedRequest(0x01) }));

    // A percent above 100 is rejected even with a valid checksum.
    reading = Read({ { 0x41, { Darmoshark(101) } }, { 0x01, { Probe(0x3434) } } });
    assert(!reading.answered);

    // Keychron 4K fallback: the first 41 reply is not the Darmoshark layout (byte 2 is not 8C), the
    // probe tag 1234 selects the 4K layout, the second 41 reply carries percent and charging.
    reading = Read({ { 0x41, { Keychron4k(77, true), Keychron4k(77, true) } },
                     { 0x01, { Probe(0x1234) } } });
    assert(reading.answered && reading.percent == 77 && reading.charging);
    assert((writes == std::vector<std::vector<BYTE>>{ ExpectedRequest(0x41), ExpectedRequest(0x01),
                                                      ExpectedRequest(0x41) }));

    // The 8K tags 3434 and 362D end the fallback without a second 41 request.
    for (USHORT tag : { static_cast<USHORT>(0x3434), static_cast<USHORT>(0x362D) }) {
        reading = Read({ { 0x41, { Keychron4k(77, true) } }, { 0x01, { Probe(tag) } } });
        assert(!reading.answered);
        assert((writes == std::vector<std::vector<BYTE>>{ ExpectedRequest(0x41), ExpectedRequest(0x01) }));
    }

    std::puts("Launcher reader tests passed (Darmoshark NRF, 64/65-byte replies, checksum, percent "
              "range, Keychron 4K fallback, 8K tag rejection).");
    return 0;
}
