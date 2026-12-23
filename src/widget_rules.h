// Pure rules for the taskbar strip, kept apart from widget.cpp so they can be tested without a taskbar.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

namespace widget_rules {

// A registry value that was never written.
constexpr int kUnset = -1;

// Whether the Widgets (weather) button can sit next to the notification area, where it would overlap the strip.
// al = TaskbarAl (0 = left-aligned; 1 or unset = centred, which puts the button at the far left),
// da = TaskbarDa (0 = Widgets off; 1 or unset = on).
inline bool WidgetsButtonNearTray(int al, int da) { return al == 0 && da != 0; }

// How long to wait before searching again after a search that found no button: 5 s, then twice as long each time,
// at most 10 minutes. A taskbar setting change or Explorer restart resets the wait.
inline int NextRetryMs(int prev) { return prev <= 0 ? 5000 : std::min(prev * 2, 600000); }

// Where a strip `w` wide goes when it was dragged to `want`: the free spot nearest to it between `lo` and `hi`
// that keeps `gap` clear of everything in `taken` (spans [left, right) along the taskbar). With no gap wide
// enough it stays at `want`, kept between lo and hi. Like Aux's taskbar player, it never covers a button or
// another program's widget, so it follows them as apps open and close.
inline int FreeSpot(int want, int w, int lo, int hi, std::vector<std::pair<int, int>> taken, int gap) {
    std::sort(taken.begin(), taken.end());
    std::vector<std::pair<int, int>> free;
    int x = lo;
    for (const auto& t : taken) {
        if (t.first - gap > x) free.push_back({ x, t.first - gap });
        x = std::max(x, t.second + gap);
    }
    if (hi > x) free.push_back({ x, hi });
    int best = std::clamp(want, lo, std::max(lo, hi - w));
    int bestDist = -1;
    for (const auto& f : free) {
        if (f.second - f.first < w) continue;
        const int p = std::clamp(want, f.first, f.second - w), d = std::abs(p - want);
        if (bestDist < 0 || d < bestDist) { best = p; bestDist = d; }
    }
    return best;
}

// Where the strip goes when it is let go at `at`: its usual place `home` from within `snap` of it, even if another
// widget has moved in meanwhile (the usual place is the strip's own, and those widgets make room); else the free spot
// nearest to where it is.
inline int DropSpot(int at, int w, int home, int snap, const std::vector<std::pair<int, int>>& taken, int gap) {
    home = std::max(0, home);
    if (home - at < snap) return home;
    const int spot = FreeSpot(at, w, 0, home + w, taken, gap);
    return home - spot < snap ? home : spot;
}

}  // namespace widget_rules
