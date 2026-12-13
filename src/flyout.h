#pragma once
// The panel that opens when the taskbar strip or a tray icon is clicked: a small window drawn with Direct2D and
// DirectWrite in Geist, in the look of Zek's Glide and AccountSwitcher. It shows pages of rows (devices, check
// boxes, choices, actions) that main.cpp builds; a row with a page behind it opens that page, and Esc or Back
// returns. Keys only move focus and activate rows: no letter is a shortcut, so typing never runs a command.
//
// Nothing is kept while the panel is closed: the window, its render target, the Direct2D factory and the fonts
// are made when it opens and released when it closes (d2d1.dll is loaded only then).
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace flyout {

enum class RowType {
    Device,   // glyph, name, a status line, the level on the right and a chevron
    Check,    // label and a check box
    Choice,   // label with a tick when selected (one of a list)
    Action,   // label; runs something
    Picker,   // label, the current value and a chevron; opens a page of choices
    Heading,  // small section label, not focusable
    Note,     // muted text, not focusable
    Edit,     // a text field (rename)
    Tabs,     // a segmented control that picks which rows of the page show (`options`; rows say their `tab`)
};

struct Page;
using Builder = std::function<Page()>;

struct Row {
    RowType type = RowType::Action;
    std::wstring text;    // label, or the device name
    std::wstring detail;  // device status line, or a picker's current value
    std::wstring value;   // device level text ("32%", "Low")
    wchar_t glyph = 0;    // device glyph (Segoe Fluent Icons)
    int percent = -1;     // device level bar; -1 = none
    bool on = false;      // check box ticked / choice selected
    bool enabled = true;
    bool dim = false;     // device asleep, stale or hidden
    bool low = false;     // device level at or under its alert level
    bool charging = false;
    bool closes = false;  // the panel closes before `act` runs (it opens a window or exits)
    bool back = false;    // after `act`, return to the previous page (a choice was made)
    bool submit = false;  // runs the page's Edit `commit` (the Save row)
    std::function<void()> act;                     // click, Enter or Space
    Builder open;                                  // the page this row opens
    std::function<bool(const std::wstring&)> commit;  // Edit: Enter or the Save row; true = accepted
    int maxLength = 64;                            // Edit
    std::vector<std::wstring> options;             // Tabs: the segment labels
    int tab = -1;                                  // the tab this row belongs to; -1 = every tab
    // Consecutive rows with the same `columns` above 1 share a grid, to keep long lists short: half-width rows
    // (2), or with `chip`, a block of buttons where the selected one is raised (a segmented control on rows).
    int columns = 1;
    bool chip = false;
};

struct Page {
    std::wstring title;
    std::vector<Row> rows;
    std::vector<Row> footer;  // buttons along the bottom (Action rows); the first page only
    // A page whose subject is gone (an unplugged device) asks to be closed: the panel goes back one page.
    bool gone = false;
};

// Opens the panel near `anchor` (the click, in screen pixels) with `home` as its first page, or closes it when it
// is already open. `owner` is the app's hidden window. A click that arrives right after the panel closed itself
// (the same click that closed it) does nothing.
void Toggle(HINSTANCE inst, HWND owner, POINT anchor, bool light, bool rtl, Builder home);
// Rebuilds the open pages from their builders (devices changed, a setting changed elsewhere).
void Refresh();
// Follows the taskbar's light or dark theme.
void SetLight(bool light);
bool Visible();
void Close();

}  // namespace flyout
