// unit: the level guard needs hours of charging on real hardware; replayed readings stand in for them.
// A voltage-based level must not jump while charging: it starts from the last reading on battery.
#include <cassert>
#include <cstdio>

#include "../src/charge_level.h"

using charge_level::Next;
using charge_level::State;

int main() {
    // Headset ran down to 3%, died, and was plugged in 20 minutes later: the charger's voltage reads 58%.
    State st;
    assert(Next(st, 3, false, false, true, 1000) == 3);
    assert(Next(st, 58, true, false, true, 1000 + 20 * 60) == 3);   // starts from 3%, not 58%
    assert(Next(st, 60, true, false, true, 1000 + 50 * 60) == 53);  // 30 minutes later: at most +50%
    assert(Next(st, 31, true, false, true, 1000 + 51 * 60) == 53);  // never backwards while charging
    assert(Next(st, 99, true, false, true, 1000 + 200 * 60) == 99); // never above the voltage's level
    // Unplugged: the resting voltage is trusted again.
    assert(Next(st, 92, false, false, true, 1000 + 210 * 60) == 92);

    // The device reports full: its own level is shown.
    assert(Next(st, 40, true, false, true, 20000) == 92);
    assert(Next(st, 100, true, true, true, 20060) == 100);

    // No reading on battery to start from (first seen while charging): the voltage is all there is.
    State fresh;
    assert(Next(fresh, 58, true, false, true, 5) == 58);

    // A reading on battery older than a day is not a start.
    State old;
    Next(old, 10, false, false, true, 0);
    assert(Next(old, 70, true, false, true, 25 * 3600) == 70);

    // A device that reports its own percentage is passed through untouched.
    State own;
    Next(own, 10, false, false, false, 0);
    assert(Next(own, 70, true, false, false, 60) == 70);
    assert(Next(own, -1, true, false, true, 120) == -1);

    puts("Charge level tests passed (start from battery reading, rate cap, monotonic, voltage cap, full, stale).");
}
