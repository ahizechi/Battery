// unit: decision rules over constructed readings; the devices are reached only through HID or Bluetooth.
// Generic battery readings: a 0% from a device that works is "no reading" (issue #9).
#include "../src/drivers/battery_sanity.h"

#include <cassert>
#include <cstdio>

int main() {
    using battery_sanity::GenericLevel;
    assert(GenericLevel(0, false) == -1);   // declared but never filled in: not a real empty battery
    assert(GenericLevel(0, true) == 0);     // charging from empty is plausible
    assert(GenericLevel(1, false) == 1);
    assert(GenericLevel(57, false) == 57);
    assert(GenericLevel(100, true) == 100);
    assert(GenericLevel(-1, false) == -1);
    assert(GenericLevel(101, false) == -1);
    std::puts("battery_sanity_test: ok");
    return 0;
}
