// unit: protocol parsing over captured reports; the devices are reached only through HID or Bluetooth.
// Logitech G435 on the 046D:0ACB dongle: bridge messages, reply parsing, poll gate and charging inference.
// Reply bytes are the captures published by deddroid/logitech-g435-battery (src/protocol.rs tests, issue #3)
// and minchiki/g435-hub (hub/src/hid.rs tests).
#include "../src/drivers/logitech_g435_0acb.h"
#include "../src/drivers/logitech_g435_0adf.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

static std::vector<std::uint8_t> Hex(const std::string& s) {
    std::vector<std::uint8_t> v;
    for (size_t i = 0; i + 1 < s.size(); i += 2) v.push_back((std::uint8_t)std::stoi(s.substr(i, 2), nullptr, 16));
    return v;
}

int main() {
    using namespace G435Acb;

    // Requests as sent in the trace of deddroid's issue #3 (enter, connect status, battery, leave).
    assert(Enter() == Hex("060103"));
    assert(Leave() == Hex("060803"));
    assert(Send(Pa(kCatWireless, 1, 1, { kGetConnect })) == Hex("060403060050410e0101e3"));
    assert(Send(Pa(kCatOta, 2, 1, { 0x00, 0x31 })) == Hex("060403070050410602010031"));
    assert(Send(Pa(kCatWireless, 3, 2, { kSetMode, 0x01 })) == Hex("060403070050410e0302e101"));
    assert(NextSeq(1) == 2 && NextSeq(126) == 127 && NextSeq(127) == 1);

    // ACKs on the input endpoint; a volume-key report (ID 3) is not one.
    auto ack = Hex("065a000000000000");
    assert(ParseAck(ack.data(), ack.size()) == kAckOk);
    auto already = Hex("06fe");
    assert(ParseAck(already.data(), already.size()) == kAckAlready);
    auto key = Hex("0301000000");
    assert(ParseAck(key.data(), key.size()) == -1);
    auto empty = Hex("06ffffffff");
    assert(IsEmpty(empty.data(), empty.size()));

    // GET_BATTERY replies: 4146 mV (deddroid) and 3768 mV (minchiki, "dongle 2026-11-01").
    auto b1 = Hex("06504901c875480d00070006820032100000ffffff");
    assert(ParseBatteryRaw(b1.data(), b1.size()) == 4146 && IsBatteryMv(4146));
    assert(!IsEmpty(b1.data(), b1.size()));
    auto b2 = Hex("06504901c6272c1e000700068400b80e0000ffff");
    assert(ParseBatteryRaw(b2.data(), b2.size()) == 3768);
    // From issue #3: ...00 06 82 00 d6 0e = 3798 mV.
    auto b3 = Hex("0650490100000000000700068200d60e0000ffff");
    assert(ParseBatteryRaw(b3.data(), b3.size()) == 3798);
    // Remote mode 0: the dongle answers itself with 210, which is not a headset voltage.
    auto wrong = Hex("06504901c0d64300000700068200d2000000ffff");
    assert(ParseBatteryRaw(wrong.data(), wrong.size()) == 210 && !IsBatteryMv(210));
    // Without the 0x80 flag on the sequence byte it is not a reply.
    auto noflag = Hex("06504901000000000007000602003210");
    assert(ParseBatteryRaw(noflag.data(), noflag.size()) == -1);

    // Remote "get" replies.
    auto mode1 = Hex("0650490ec7000000000200e001ffff");
    assert(ParseRemoteValue(mode1.data(), mode1.size(), 0xE0) == 1);
    auto mode0 = Hex("0650490ec5000000000200e000ffff");
    assert(ParseRemoteValue(mode0.data(), mode0.size(), 0xE0) == 0);
    auto conn = Hex("0650490ec2000000000200e301ffff");
    assert(ParseRemoteValue(conn.data(), conn.size(), kGetConnect) == 1);
    assert(ParseRemoteValue(conn.data(), conn.size(), 0xE0) == -1);
    auto connOff = Hex("0650490ec4000000000200e300ffff");
    assert(ParseRemoteValue(connOff.data(), connOff.size(), kGetConnect) == 0);

    // Same Li-Po curve as deddroid (and the 0ADF driver).
    assert(G435Adf::Percent(4146) == 95 && G435Adf::Percent(3725) == 40);
    assert(G435Adf::Percent(4300) == 100 && G435Adf::Percent(3300) == 0);

    // Gate: first poll reads at once, a newly plugged dongle settles, reads are 15 min apart, failures 5 min.
    {
        Gate g;
        assert(!g.Due(0));
        g.Seen(1000, false);
        assert(g.Due(1000));
        g.Done(1000, true);
        assert(!g.Due(1000 + kIntervalMs - 1) && g.Due(1000 + kIntervalMs));
        g.Done(1000 + kIntervalMs, false);
        assert(!g.Due(1000 + kIntervalMs + kRetryMs - 1) && g.Due(1000 + kIntervalMs + kRetryMs));
        static_assert(kRetryMs >= 5 * 60 * 1000, "never more often than every 5 minutes");
        Gate plugged;
        plugged.Seen(5000, true);
        assert(!plugged.Due(5000) && plugged.Due(5000 + kSettleMs));
    }

    // Charging inference.
    {
        const std::uint64_t m = 15 * 60 * 1000;
        ChargeInference ci;
        assert(!ci.Observe(3700, 0));          // first reading
        assert(!ci.Observe(3690, m));          // discharging
        assert(ci.Observe(3725, 2 * m));       // +35 mV: charging
        assert(ci.Observe(3760, 3 * m));       // still rising
        assert(ci.Observe(3750, 4 * m));       // within 15 mV of the peak
        assert(!ci.Observe(3740, 5 * m));      // 20 mV below the peak: unplugged
        assert(!ci.Observe(3800, 5 * m + 3 * 60 * 60 * 1000));  // a rise after a 3 h gap does not count
    }

    std::puts("logitech_g435_0acb_driver_test: ok");
    return 0;
}
