// unit: protocol parsing over captured reports; the devices are reached only through HID or Bluetooth.
// Glorious Model I 2 Wireless: input report 6 on FF00:FF00 carries the level; everything else is
// ignored, and the cable's toggle byte is not a charging flag.
#include "../src/drivers/glorious_model_i2_protocol.h"

#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    using namespace glorious_model_i2;
    int percent = -1;

    // A real battery frame (report id 6, FB, level, toggle).
    assert(ParseBatteryReport({ 0x06, 0xFB, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00 }, percent));
    assert(percent == 100);

    assert(ParseBatteryReport({ 0x06, 0xFB, 0x2A, 0x01, 0x00, 0x00, 0x00, 0x00 }, percent));
    assert(percent == 42);

    // A full 0 is a real reading, not a missing value.
    assert(ParseBatteryReport({ 0x06, 0xFB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, percent));
    assert(percent == 0);

    // Other report ids and other frame types are ignored.
    assert(!ParseBatteryReport({ 0x06, 0xF9, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00 }, percent));
    assert(!ParseBatteryReport({ 0x06, 0xF6, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, percent));
    assert(!ParseBatteryReport({ 0x07, 0xFB, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00 }, percent));
    assert(!ParseBatteryReport({ 0x05, 0xFB, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00 }, percent));

    // Out-of-range levels and short reports are rejected.
    assert(!ParseBatteryReport({ 0x06, 0xFB, 0x65, 0x00, 0x00, 0x00, 0x00, 0x00 }, percent));
    assert(!ParseBatteryReport({ 0x06, 0xFB }, percent));
    assert(!ParseBatteryReport({}, percent));

    std::puts("glorious_model_i2_test: ok");
    return 0;
}
