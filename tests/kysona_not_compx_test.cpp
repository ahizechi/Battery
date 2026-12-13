// unit: decision rules over constructed readings; the devices are reached only through HID or Bluetooth.
#include "../src/drivers/kysona_not_compx.h"

#include <cassert>
#include <cstdio>
#include <iterator>

int main() {
    // Strictly ascending, or the binary search misses entries.
    for (size_t index = 1; index < std::size(kysona::kNotCompx); index++)
        assert(kysona::kNotCompx[index - 1] < kysona::kNotCompx[index]);

    // Other protocols, as each vendor's own software lists them.
    assert(kysona::IsNotCompx(0x373B, 0x1216));  // ATK NK mouse NANO dongle (BitMouse)
    assert(kysona::IsNotCompx(0x373B, 0x1028));  // VGN S87 (Evision keyboard)
    assert(kysona::IsNotCompx(0x33E4, 0x5808));  // G-Wolves HSK Pro (DriverCore)
    assert(kysona::IsNotCompx(0x3770, 0x0136));  // Hitscan Hyperlight X (DriverCore)
    assert(kysona::IsNotCompx(0x3710, 0x2402));  // Pulsar keyboard
    assert(kysona::IsNotCompx(0x33E4, 0x0017));  // first entry
    assert(kysona::IsNotCompx(0x3770, 0xF301));  // last entry

    // Compx devices PollKysona reads stay in.
    assert(!kysona::IsNotCompx(0x3554, 0xF58A));  // VXE R1 receiver
    assert(!kysona::IsNotCompx(0x373B, 0x1085));  // VXE R1 SE+ receiver
    assert(!kysona::IsNotCompx(0x373B, 0x1272));  // VXE R1 Pro cable
    assert(!kysona::IsNotCompx(0x3770, 0x0200));  // Hitscan Hyperlight 1K receiver

    // PollKysona's own skips are listed too, so Compx and Semico never probe them.
    assert(kysona::IsNotCompx(0x373B, 0x1178));  // ATK 8K Nano (Holtek)
    assert(kysona::IsNotCompx(0x373B, 0x11CA));  // ATK N9 serial headset
    assert(kysona::IsNotCompx(0x3554, 0xFA09));  // BY keyboard receiver, issue #191

    std::printf("Kysona exclusion tests passed (%zu ids, sorted, other protocols out, Compx in).\n",
                std::size(kysona::kNotCompx));
    return 0;
}
