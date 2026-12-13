// unit: protocol parsing over captured reports; the devices are reached only through HID or Bluetooth.
// ROCCAT Kone XP Air: the 0x44 status answer carries the level and the cable flag.
#include "../src/drivers/roccat_xp_air_protocol.h"

#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    using namespace roccat_xp_air;
    int percent = -1;
    bool charging = false;

    // A real answer on the 2.4 GHz link: 80 %, byte 1 = 1.
    std::vector<uint8_t> wireless(30, 0);
    wireless[0] = 0x06;
    wireless[1] = 0x01;  // target: dongle
    wireless[2] = 0x44;
    wireless[3] = 0x08;
    wireless[4] = 15;
    wireless[5] = 0x01;  // ack
    wireless[6] = 0x01;  // wireless
    wireless[7] = 80;
    assert(ParseBatteryReply(wireless, percent, charging));
    assert(percent == 80 && !charging);

    // On the cable / charging: byte 1 = 0.
    wireless[6] = 0x00;
    wireless[7] = 90;
    assert(ParseBatteryReply(wireless, percent, charging));
    assert(percent == 90 && charging);

    // Busy and error statuses are not readings.
    wireless[3] = 0x00;
    assert(!ParseBatteryReply(wireless, percent, charging));
    wireless[3] = 0x0C;
    assert(!ParseBatteryReply(wireless, percent, charging));

    // Wrong command, out-of-range level, short report.
    wireless[3] = 0x08;
    wireless[2] = 0x45;
    assert(!ParseBatteryReply(wireless, percent, charging));
    wireless[2] = 0x44;
    wireless[7] = 101;
    assert(!ParseBatteryReply(wireless, percent, charging));
    assert(!ParseBatteryReply({ 0x06, 0x01, 0x44 }, percent, charging));
    assert(!ParseBatteryReply({}, percent, charging));

    std::puts("roccat_xp_air_test: ok");
    return 0;
}
