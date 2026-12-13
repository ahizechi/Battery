#pragma once
// The level shown for a device whose percentage comes from its battery voltage (Logitech G headsets and
// others that report millivolts). A charger lifts the cell's voltage well above its resting value, so a
// flat headset plugged in reads 50-60% at once. While such a device charges, the level starts from its
// last reading on battery and rises no faster than a full charge in an hour, never above what the
// voltage says and never backwards. Without a recent reading on battery the voltage is all there is.
// Plain C++ so it can be tested without Windows.
#include <algorithm>
#include <cstdint>

namespace charge_level {

constexpr std::uint64_t kFullChargeSec = 3600;     // the fastest plausible 0 -> 100% charge
constexpr std::uint64_t kRestingFreshSec = 24 * 3600;  // an older reading on battery is not a start

struct State {
    int resting = -1;               // the last level read on battery
    std::uint64_t restingAt = 0;    // seconds
    bool charging = false;
    int start = -1;                 // the level this charge started from (-1: not known)
    std::uint64_t startAt = 0;
    int shown = -1;                 // the last level shown during this charge
};

// `measured` is the driver's level (-1: none); `fromVoltage` says it was worked out from millivolts.
// Returns the level to show.
inline int Next(State& st, int measured, bool charging, bool full, bool fromVoltage, std::uint64_t nowSec) {
    if (measured < 0) return measured;
    if (!fromVoltage || full || !charging) {  // a level the device reports itself, a full battery, or on battery
        st.charging = false;
        if (!charging) {
            st.resting = measured;
            st.restingAt = nowSec;
        }
        return measured;
    }
    if (!st.charging) {
        st.charging = true;
        st.startAt = nowSec;
        st.start = st.resting >= 0 && nowSec - st.restingAt <= kRestingFreshSec ? st.resting : -1;
        st.shown = -1;
    }
    if (st.start < 0) return measured;
    int rise = (int)((nowSec - st.startAt) * 100 / kFullChargeSec);
    int level = std::max({ std::min(measured, st.start + rise), st.start, st.shown });
    st.shown = std::clamp(level, 0, 100);
    return st.shown;
}

}  // namespace charge_level
