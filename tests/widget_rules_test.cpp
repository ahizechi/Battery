// unit: taskbar registry combinations and button layouts constructed by the test; a real taskbar has only its own.
// The Widgets (weather) button search: only when the button can sit next to the notification area.
// Where a dragged strip lands: the free gap nearest to where it was dropped.
#include "../src/widget_rules.h"

#include <cassert>
#include <cstdio>

int main() {
    using widget_rules::kUnset;
    using widget_rules::WidgetsButtonNearTray;

    // Left-aligned taskbar (TaskbarAl = 0) with Widgets on (TaskbarDa = 1, or never changed): next to the tray.
    assert(WidgetsButtonNearTray(0, 1));
    assert(WidgetsButtonNearTray(0, kUnset));
    // Widgets switched off: there is no button.
    assert(!WidgetsButtonNearTray(0, 0));
    // Centred taskbar (Windows 11's default, also when the value was never changed): the button is at the far left.
    assert(!WidgetsButtonNearTray(1, 1));
    assert(!WidgetsButtonNearTray(kUnset, 1));
    assert(!WidgetsButtonNearTray(kUnset, kUnset));

    // After a search that found nothing, wait longer each time (5 s, 10 s, 20 s ...), at most 10 minutes.
    assert(widget_rules::NextRetryMs(0) == 5000);
    assert(widget_rules::NextRetryMs(5000) == 10000);
    assert(widget_rules::NextRetryMs(320000) == 600000);
    assert(widget_rules::NextRetryMs(600000) == 600000);

    // A centred taskbar 1000 wide: Start and app buttons at 400-600, another program's widget at 700-760, the strip
    // 100 wide, 6 clear of everything, never past 900 (the notification area).
    using widget_rules::FreeSpot;
    const std::vector<std::pair<int, int>> taken{ { 700, 760 }, { 400, 600 } };
    assert(FreeSpot(720, 100, 0, 900, taken, 6) == 766);   // dropped on the widget: just right of it
    assert(FreeSpot(450, 100, 0, 900, taken, 6) == 294);   // on the buttons, nearer their left: just left of them
    assert(FreeSpot(560, 100, 0, 900, taken, 6) == 766);   // 606-694 is too narrow; right of the widget is nearer
    assert(FreeSpot(100, 100, 0, 900, taken, 6) == 100);   // already free: stays
    assert(FreeSpot(-50, 100, 0, 900, taken, 6) == 0);     // past the taskbar's edge: at the edge
    assert(FreeSpot(880, 100, 0, 900, taken, 6) == 800);   // not over the notification area
    // Nowhere wide enough: where it was dropped, inside the bounds.
    assert(FreeSpot(450, 100, 0, 300, { { 0, 300 } }, 6) == 200);

    std::puts("widget_rules_test: ok");
    return 0;
}
