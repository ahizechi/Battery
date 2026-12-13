// unit: protocol parsing over captured reports; the devices are reached only through HID or Bluetooth.
// Exercise the read-only XIBERIA 36F9 chip reader with scripted replies; no hardware access.
// The production reader is linked unchanged; only the Win32 HID transport is stubbed.
#include "../src/drivers/headset_chips.h"

#include <cassert>
#include <cstdio>

namespace {

std::vector<std::vector<BYTE>> pendingReplies;
int opens = 0;
std::vector<std::vector<BYTE>> writes;

HidColl Collection(USHORT page = 0xFF90, USHORT usage = 0x0001, USHORT inLength = 64,
                   USHORT outLength = 64) {
    HidColl collection;
    collection.path = L"xiberia-36f9";
    collection.vid = 0x36F9;
    collection.pid = 0xF008;
    collection.iface = 0;
    collection.caps.UsagePage = page;
    collection.caps.Usage = usage;
    collection.caps.InputReportByteLength = inLength;
    collection.caps.OutputReportByteLength = outLength;
    return collection;
}

// Shape A reply: 55 65 00 <percent>.
std::vector<BYTE> ActHidReply(BYTE percent) {
    std::vector<BYTE> reply(64, 0);
    reply[0] = 0x55;
    reply[1] = 0x65;
    reply[2] = 0x00;
    reply[3] = percent;
    return reply;
}

// Shape B reply: 55 10 01, link state at byte 4, level at byte 7.
std::vector<BYTE> StatusReply(BYTE linkState, BYTE percent) {
    std::vector<BYTE> reply(64, 0);
    reply[0] = 0x55;
    reply[1] = 0x10;
    reply[2] = 0x01;
    reply[4] = linkState;
    reply[7] = percent;
    return reply;
}

void Reset(std::vector<std::vector<BYTE>> replies) {
    pendingReplies = std::move(replies);
    opens = 0;
    writes.clear();
}

bool Query(const HidColl& collection, int& percent, bool& charging) {
    percent = 123;
    charging = true;
    return XiberiaQueryBattery(collection, percent, charging);
}

}  // namespace

// Stand-ins for the Win32 HID transport.
bool HidDev::Open(const HidColl& collection) {
    c_ = collection;
#ifdef _WIN32
    h_ = reinterpret_cast<HANDLE>(1);
#else
    fd_ = 1;
#endif
    ++opens;
    return true;
}
void HidDev::Close() {
#ifdef _WIN32
    h_ = INVALID_HANDLE_VALUE;
#else
    fd_ = -1;
#endif
}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& data, int) {
    writes.push_back(data);
    return true;
}
int HidDev::Read(std::vector<BYTE>& data, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 500);
    if (pendingReplies.empty()) return -1;
    data = pendingReplies.front();
    pendingReplies.erase(pendingReplies.begin());
    // An empty vector scripts a silent read without spending the whole timeout.
    return data.empty() ? -1 : static_cast<int>(data.size());
}

int main() {
    const std::vector<BYTE> actHidRequest = {0x55, 0x65, 0x00, 0x00};
    const std::vector<BYTE> statusRequest = {0x55, 0x10, 0x01};

    // Shape A accepted: 0x4B = 75%. One query is enough, and charging stays unknown.
    {
        Reset({ActHidReply(0x4B)});
        int percent = -1;
        bool charging = true;
        assert(Query(Collection(), percent, charging));
        assert(percent == 75 && !charging);
        assert(opens == 1 && writes.size() == 1 && writes[0] == actHidRequest);
    }

    // The request read back (55 65 00 00) is not a reading; both documented queries are tried.
    {
        Reset({ActHidReply(0x00)});
        int percent = -1;
        bool charging = true;
        assert(!Query(Collection(), percent, charging));
        assert(percent == -1 && !charging);
        assert(opens == 1 && writes.size() == 2);
        assert(writes[0] == actHidRequest && writes[1] == statusRequest);
    }

    // Out-of-range levels are refused.
    for (const BYTE badLevel : {static_cast<BYTE>(101), static_cast<BYTE>(255)}) {
        Reset({ActHidReply(badLevel)});
        int percent = -1;
        bool charging = true;
        assert(!Query(Collection(), percent, charging));
        assert(percent == -1 && !charging);
    }

    // Unrelated traffic on the collection is ignored until the battery frame arrives.
    {
        Reset({std::vector<BYTE>(64, 0), ActHidReply(42)});
        int percent = -1;
        bool charging = true;
        assert(Query(Collection(), percent, charging));
        assert(percent == 42 && !charging);
        assert(writes.size() == 1);
    }

    // Shape B accepted: link state 1 (2.4 GHz connected), 0x37 = 55%.
    {
        Reset({std::vector<BYTE>(), StatusReply(0x01, 0x37)});
        int percent = -1;
        bool charging = true;
        assert(Query(Collection(), percent, charging));
        assert(percent == 55 && !charging);
        assert(writes.size() == 2);
        assert(writes[0] == actHidRequest && writes[1] == statusRequest);
    }

    // Bit 7 of the level byte is masked off: 0x80 | 80 = 0xD0 -> 80%.
    {
        Reset({std::vector<BYTE>(), StatusReply(0x01, 0xD0)});
        int percent = -1;
        bool charging = true;
        assert(Query(Collection(), percent, charging));
        assert(percent == 80 && !charging);
    }

    // Link state 0 is offline and 2 is wired mode; neither is a 2.4 GHz reading.
    for (const BYTE linkState : {static_cast<BYTE>(0x00), static_cast<BYTE>(0x02)}) {
        Reset({std::vector<BYTE>(), StatusReply(linkState, 50)});
        int percent = -1;
        bool charging = true;
        assert(!Query(Collection(), percent, charging));
        assert(percent == -1 && !charging);
    }

    // 0x7F after masking is 127, outside 0..100.
    {
        Reset({std::vector<BYTE>(), StatusReply(0x01, 0x7F)});
        int percent = -1;
        bool charging = true;
        assert(!Query(Collection(), percent, charging));
        assert(percent == -1 && !charging);
    }

    // A silent device costs both queries and reports nothing.
    {
        Reset({});
        int percent = -1;
        bool charging = true;
        assert(!Query(Collection(), percent, charging));
        assert(opens == 1 && writes.size() == 2);
        assert(percent == -1 && !charging);
    }

    // Another vendor page, usage or report length is not this chip: nothing is opened or written.
    for (const HidColl& wrong : {Collection(0xFF01, 0x0001, 64, 64),
                                 Collection(0xFF90, 0x0002, 64, 64),
                                 Collection(0xFF90, 0x0001, 65, 65),
                                 Collection(0xFF90, 0x0001, 64, 32)}) {
        Reset({ActHidReply(50)});
        int percent = -1;
        bool charging = true;
        assert(!Query(wrong, percent, charging));
        assert(opens == 0 && writes.empty());
    }

    puts("headset chip tests passed");
    return 0;
}
