// unit: the devices are reached only through HID; a simulated transport replays their replies.
// Exercise the AULA F99 MAX poller without accessing HID hardware.
#include "../src/drivers/drivers.h"
#include <cassert>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

static std::deque<std::vector<BYTE>> replies;
static std::vector<std::vector<BYTE>> requests;
static std::wstring product = L"F99 MAX Dongle";
static bool openOk = true, writeOk = true;

bool HidDev::Open(const HidColl& c) { c_ = c; return openOk; }
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& request, int ms) {
    assert(ms == 500);
    requests.push_back(request);
    return writeOk;
}
int HidDev::Read(std::vector<BYTE>& reply, int ms) {
    assert(ms > 0 && ms <= 750);
    if (replies.empty()) return -1;
    reply = replies.front();
    replies.pop_front();
    return reply.empty() ? -1 : static_cast<int>(reply.size());
}
std::wstring HidProduct(const HidColl&) { return product; }
std::wstring Hex4(USHORT value) {
    wchar_t result[5];
    swprintf(result, 5, L"%04X", value);
    return result;
}

static HidColl Collection(int iface = 3) {
    HidColl c;
    c.vid = 0x05AC;
    c.pid = 0x024F;
    c.iface = iface;
    c.caps.UsagePage = 0xFF60;
    c.caps.Usage = 0x0061;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 33;
    return c;
}

static std::vector<BYTE> BatteryReply(BYTE level, BYTE charging) {
    std::vector<BYTE> r(32, 0);
    r[0] = 0x55; r[1] = 0x10; r[2] = 0x18; r[3] = 0x00;
    r[8] = 0x40; r[11] = 0x0C;
    r[12] = 0x45; r[13] = 0x0C; r[14] = 0x0A; r[15] = 0x80;
    r[16] = 0x18; r[17] = 0x01; r[18] = 0xFF; r[19] = 0xFF;
    r[20] = 0x11; r[21] = 0x00; r[22] = 0x06; r[23] = 0x00;
    r[24] = 0x02; r[25] = level; r[26] = charging;
    return r;
}

static std::vector<BYTE> ConfirmReply() {
    std::vector<BYTE> r(32, 0);
    r[0] = 0x55; r[1] = 0x10; r[2] = 0x18; r[3] = 0x18;
    r[4] = 0x00; r[5] = 0x00; r[6] = 0x01;
    return r;
}

static PollContext Poll(HidColl collection, std::deque<std::vector<BYTE>> input) {
    requests.clear();
    replies = input;
    PollContext ctx;
    ctx.colls = { collection };
    PollAulaF99Max(ctx);
    return ctx;
}

int main() {
    // The two requests exactly as the AULA HUB capture shows them (33 bytes, report ID 0 first).
    std::vector<BYTE> firstRequest(33, 0);
    firstRequest[0] = 0x00; firstRequest[1] = 0xAA; firstRequest[2] = 0x10; firstRequest[3] = 0x18;
    std::vector<BYTE> secondRequest = firstRequest;
    secondRequest[4] = 0x18; secondRequest[7] = 0x01;

    // Battery from the first reply, charging from its byte 26.
    for (auto [level, charging] : { std::pair<BYTE, BYTE>{ 61, 0 }, std::pair<BYTE, BYTE>{ 1, 0 },
                                    std::pair<BYTE, BYTE>{ 100, 0 }, std::pair<BYTE, BYTE>{ 61, 1 } }) {
        auto ctx = Poll(Collection(), { BatteryReply(level, charging), ConfirmReply() });
        assert(ctx.out.size() == 1);
        assert(ctx.out[0].percent == level);
        assert(ctx.out[0].charging == (charging == 1));
        assert(ctx.out[0].key == L"aula-f99max:05AC:024F");
        assert(ctx.out[0].name == L"AULA F99 MAX");
        assert(ctx.out[0].kind == DeviceKind::Keyboard);
        assert(ctx.out[0].via == L"2.4 GHz receiver");
        assert(ctx.out[0].graceSec == 1800);
        assert(ctx.out[0].connected);
        assert(requests.size() == 2 && requests[0] == firstRequest && requests[1] == secondRequest);
    }

    // The dongle pushes unrelated frames; they are skipped until the two expected replies arrive.
    {
        std::vector<BYTE> noise(32, 0x13);
        auto ctx = Poll(Collection(), { noise, {}, BatteryReply(42, 0), noise, ConfirmReply() });
        assert(ctx.out.size() == 1 && ctx.out[0].percent == 42);
        assert(requests.size() == 3);  // the noise and the timeout end the first attempt
    }

    // Retry: the first exchange goes unanswered (keyboard still waking up), the second one works.
    {
        auto ctx = Poll(Collection(), { {}, BatteryReply(73, 0), ConfirmReply() });
        assert(ctx.out.size() == 1 && ctx.out[0].percent == 73);
        assert(requests.size() == 3);
    }

    // A SONiX reply on the same collection is not a battery answer for this keyboard.
    {
        auto ctx = Poll(Collection(), { { 0x20, 0x01, 0x00, 73 }, { 0x20, 0x01, 0x00, 73 } });
        assert(ctx.out.empty() && requests.size() == 2);
    }

    // Faulty replies: magic, identity bytes, level range, charging byte, missing confirmation.
    for (int fault = 0; fault < 7; ++fault) {
        auto battery = BatteryReply(61, 0);
        std::deque<std::vector<BYTE>> input;
        if (fault == 0) battery[0] = 0x54;
        if (fault == 1) battery[12] = 0x46;
        if (fault == 2) battery[25] = 0;
        if (fault == 3) battery[25] = 101;
        if (fault == 4) battery[26] = 2;
        if (fault == 5) battery.resize(31);
        input.push_back(battery);
        if (fault != 6) input.push_back(ConfirmReply());
        auto ctx = Poll(Collection(), input);
        assert(ctx.out.empty());
        // A failed first frame aborts that attempt before the confirmation request.
        assert(requests.size() == (fault == 6 ? 3u : 2u));  // fault 6: both requests, then one retry write
    }
    {
        auto badConfirm = ConfirmReply();
        badConfirm[6] = 0x00;
        auto ctx = Poll(Collection(), { BatteryReply(61, 0), badConfirm });
        assert(ctx.out.empty() && requests.size() == 3);  // first accepted, confirmation failed, one retry write
    }

    // Only the exact F99 MAX product string is claimed; the other dongles on 05AC:024F stay with SONiX.
    for (const wchar_t* name : { L"", L"2.4G Dongle", L"AJAZZ AK820 MAX 2.4G", L"AULA F108 Pro Dongle",
                                 L"EPOMAKER EA75", L"F99 MAX" }) {
        product = name;
        auto ctx = Poll(Collection(), { BatteryReply(61, 0), ConfirmReply() });
        assert(ctx.out.empty() && requests.empty() && ctx.claimed.empty());
    }
    product = L"F99 MAX Dongle";

    // Layout gates: wrong interface, wrong collection, wrong report lengths.
    for (int fault = 0; fault < 5; ++fault) {
        auto c = Collection();
        if (fault == 0) c.iface = 1;
        if (fault == 1) c.caps.UsagePage = 0xFF59;
        if (fault == 2) c.caps.Usage = 0x0001;
        if (fault == 3) --c.caps.InputReportByteLength;
        if (fault == 4) --c.caps.OutputReportByteLength;
        auto ctx = Poll(c, { BatteryReply(61, 0), ConfirmReply() });
        assert(ctx.out.empty() && requests.empty() && ctx.claimed.empty());
    }

    // Opening or writing fails: no answer, no claim.
    openOk = false;
    {
        auto ctx = Poll(Collection(), { BatteryReply(61, 0), ConfirmReply() });
        assert(ctx.out.empty() && requests.empty());
    }
    openOk = true;
    writeOk = false;
    {
        auto ctx = Poll(Collection(), { BatteryReply(61, 0), ConfirmReply() });
        assert(ctx.out.empty() && requests.size() == 2);  // one request per attempt, no reply expected
    }

    printf("AULA F99 MAX driver tests passed\n");
    return 0;
}
