// unit: decision rules over constructed readings; the devices are reached only through HID or Bluetooth.
// Coarse battery levels (XInput, Switch Pro) are shown as text, never as a made-up percentage.
#include "../src/coarse_level.h"

#include <cassert>
#include <cstdio>

int main() {
    using namespace coarse_level;
    // Third-party pads in XInput mode show up as a wired Xbox 360 pad (Flydigi Dune Fox / Direwolf 3)
    // or behind the 360 wireless receiver: Windows.Gaming.Input has no real battery for them.
    assert(!WgiHasRealBattery(0x045E, 0x028E));
    assert(!WgiHasRealBattery(0x045E, 0x0719));
    assert(!WgiHasRealBattery(0x045E, 0x02A1));
    // Xbox One / Series pads and GameSir in GIP mode keep their measured percentage.
    assert(WgiHasRealBattery(0x045E, 0x0B12));
    assert(WgiHasRealBattery(0x045E, 0x02EA));
    assert(WgiHasRealBattery(0x3537, 0x105E));
    assert(!WgiHasRealBattery(0x2DC8, 0x3106));  // 8BitDo in X-input mode
    assert(!WgiHasRealBattery(0x2DC8, 0x310A));  // Ultimate 2C: a constant 1000/1000 mWh (PR #4290)
    assert(WgiHasRealBattery(0x2DC8, 0x2072));   // 8BitDo Ultimate 3 for Xbox (GIP)

    assert(FromXInput(0).percent == 5 && std::wstring(FromXInput(0).text) == L"Empty");
    assert(std::wstring(FromXInput(1).text) == L"Low");
    assert(std::wstring(FromXInput(2).text) == L"Medium");
    assert(FromXInput(3).percent == 100 && std::wstring(FromXInput(3).text) == L"Full");

    assert(IconLabel(L"Full") == L"F");
    assert(IconLabel(L"Medium") == L"M");
    assert(IconLabel(L"") == L"");
    assert(IconLabel(L"~45%") == L"");  // an estimate with a number keeps the number
    std::puts("coarse_level_test: ok");
    return 0;
}
