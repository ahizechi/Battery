// unit: taskbar strip geometry on a hidden window; the real strip sits in Explorer's taskbar.
// Geometry of the taskbar strip (src/widget.cpp Layout): where every icon, number and level bar lands.
// Renders with the real fonts on a hidden window at 96 DPI; nothing is shown.
#include "../src/widget.cpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

namespace {

WidgetItem Battery(DeviceKind kind, int percent) {
    WidgetItem w;
    w.kind = kind;
    w.percent = percent;
    return w;
}

WidgetItem Reading(const wchar_t* tag, const wchar_t* text) {
    WidgetItem w;
    w.tag = tag;
    w.text = text;
    return w;
}

bool Same(Rgb a, Rgb b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
int Bottom(const Piece& p) { return p.y + p.m.h; }
int Baseline(const Piece& p) { return p.y + p.m.base; }
int Right(const Piece& p) { return std::max(p.x + p.m.w, p.barW ? p.barX + p.barW : 0); }
// Twice the vertical centre, so odd heights compare exactly.
int Centre2(int top, int bottom) { return top + bottom; }

std::vector<const Piece*> Find(const std::vector<Piece>& pieces, Role role) {
    std::vector<const Piece*> out;
    for (const auto& p : pieces)
        if (p.role == role) out.push_back(&p);
    return out;
}

void CheckInside(const std::vector<Piece>& pieces, int W, int H) {
    for (const auto& p : pieces) {
        assert(p.x >= 0 && p.y >= 0 && p.x + p.m.w <= W && Bottom(p) <= H);
        if (p.barW) assert(p.barX >= 0 && p.barX + p.barW <= W && p.barY + p.barH <= H);
    }
}

}  // namespace

int main() {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.lpszClassName = L"WidgetLayoutTestBar";
    RegisterClassW(&wc);
    g_taskbar = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1200, 48, nullptr, nullptr, inst, nullptr);
    assert(g_taskbar && Dpi() == 96);
    g_light = false;
    const Rgb fg{ 255, 255, 255 };

    // The app loads Geist from its resources; this test has none, so it loads the same file from res/.
    std::string dir = __FILE__;
    dir = dir.substr(0, dir.find_last_of("/\\") + 1);
    std::ifstream file(dir + "../res/Geist-Variable.ttf", std::ios::binary);
    std::vector<char> ttf((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    assert(!ttf.empty() && LoadGeist(ttf.data(), (DWORD)ttf.size()));
    const Font geist = MakeFont(14, DWRITE_FONT_WEIGHT_SEMI_BOLD, L"Segoe UI Variable Text", L"Segoe UI", true);
    assert(geist.tf);
    // DirectWrite picks the SemiBold named instance of the variable font.
    IDWriteFontFamily* family = nullptr;
    IDWriteFont* semibold = nullptr;
    UINT32 index = 0;
    BOOL exists = FALSE;
    assert(SUCCEEDED(g_geist->FindFamilyName(L"Geist", &index, &exists)) && exists);
    assert(SUCCEEDED(g_geist->GetFontFamily(index, &family)));
    assert(SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STRETCH_NORMAL,
                                                  DWRITE_FONT_STYLE_NORMAL, &semibold)));
    assert(semibold->GetWeight() == DWRITE_FONT_WEIGHT_SEMI_BOLD && !semibold->GetSimulations());
    // Geist has what the strip shows in it; translated level words in other scripts come from Windows' fallback.
    auto covers = [&](const wchar_t* s) {
        for (; *s; s++) {
            BOOL has = FALSE;
            if (FAILED(semibold->HasCharacter(*s, &has)) || !has) return false;
        }
        return true;
    };
    for (const wchar_t* s : { L"100%", L"0123456789%", L"×", L"CPU", L"GPU PWR", L"VRAM", L"64°", L"1.2M" })
        assert(covers(s));
    assert(!covers(L"高"));  // a CJK character ...
    assert(RenderMask(L"高", geist, false).w > 0);  // ... still drawn, from a Windows font
    semibold->Release();
    family->Release();
    // Upright, not mirrored: a T's crossbar is its top row and its stem alone reaches the bottom.
    const Mask tee = RenderMask(L"T", geist, false);
    auto inked = [&](int y) {
        int n = 0;
        for (int x = 0; x < tee.w; x++) n += tee.a[y * tee.w + x] > 64;  // the crossbar's top row can be half-covered
        return n;
    };
    assert(tee.h > 4 && inked(0) > 2 * inked(tee.h - 1) && std::abs(tee.base - tee.h) <= 1);

    // Zek's screenshot: a charging headset at 84% and a mouse at 39%, plus a full keyboard and a low pad.
    WidgetItem headset = Battery(DeviceKind::Headset, 84);
    headset.charging = true;
    WidgetItem mouse = Battery(DeviceKind::Mouse, 39);
    WidgetItem keyboard = Battery(DeviceKind::Keyboard, 100);
    keyboard.full = true;
    WidgetItem pad = Battery(DeviceKind::Gamepad, 5);
    pad.low = true;
    g_items = { headset, mouse, keyboard, pad };

    int W = 0, H = 0;
    auto pieces = Layout(1200, 48, W, H);
    assert(H == 48 && W > 0);
    auto icons = Find(pieces, Role::Icon);
    auto numbers = Find(pieces, Role::Number);
    assert(icons.size() == 4 && numbers.size() == 4);
    CheckInside(pieces, W, H);

    // The numbers are Geist SemiBold, like Glide's tray reading.
    const Mask geist84 = RenderMask(L"84%", geist, false);
    assert(numbers[0]->m.w == geist84.w && numbers[0]->m.h == geist84.h && numbers[0]->m.a == GlideEdges(geist84).a);
    // On a dark taskbar the edges are squared, as Glide's tray icon reaches the screen: fainter, never stronger.
    for (size_t i = 0; i < geist84.a.size(); i++) assert(numbers[0]->m.a[i] == geist84.a[i] * geist84.a[i] / 255);
    // Every bar has one width whatever the levels, so levels compare at a glance. In the row it runs under the icon
    // and the number together (a bar under the number alone left the icon hanging beside it; Zek, 13 Dec 2026): an
    // icon column as wide as the widest icon, the 6 px gap, and a two-digit reading ("88%"; as wide as "100%" bars
    // looked too long, Zek 12 Dec 2026). Each icon is centred in its column; the number starts after the gap.
    const int w88 = RenderMask(L"88%", geist, false).w;
    int iconCol = 0;
    for (auto* ic : icons) iconCol = std::max(iconCol, ic->m.w);
    const int bw = numbers[0]->barW;
    assert(bw == iconCol + 6 + w88);
    for (size_t i = 0; i < numbers.size(); i++) {
        const Piece* n = numbers[i];
        assert(n->barW == bw);
        assert(std::abs((2 * icons[i]->x + icons[i]->m.w) - (2 * n->barX + iconCol)) <= 1);  // icon centred over the bar's start
        assert(n->x == n->barX + iconCol + 6);
        assert(n->barH >= 3 && n->barY >= Bottom(*n) + 5);  // clear of the "%" even where it dips under the baseline
        assert(n->barY - Baseline(*n) == 6);  // 4 sat too close to the digits (Zek, 13 Dec 2026)
    }
    // The bar width does not depend on the levels shown, so the strip keeps its width when a device reaches 100%.
    g_items = { mouse };
    {
        auto alone = Layout(1200, 48, W, H);
        assert(Find(alone, Role::Number)[0]->barW == Find(alone, Role::Icon)[0]->m.w + 6 + w88);
    }
    g_items = { headset, mouse, keyboard, pad };
    pieces = Layout(1200, 48, W, H);
    icons = Find(pieces, Role::Icon);
    numbers = Find(pieces, Role::Number);
    // The digits and the icons are centred on the taskbar's midline, the tray's own line, with the bar below
    // (centring number and bar together lifted the numbers above the tray's line: "looks off", Zek 13 Dec 2026).
    for (size_t i = 0; i < icons.size(); i++) {
        assert(std::abs(Centre2(numbers[i]->y, Baseline(*numbers[i])) - H) <= 1);
        assert(std::abs(Centre2(icons[i]->y, Bottom(*icons[i])) - H) <= 1);
        assert(numbers[i]->barY + numbers[i]->barH <= H - 8);
        assert(Baseline(*numbers[i]) == Baseline(*numbers[0]));  // one baseline
    }
    // Devices draw the strip's own 16 px icons, 13 to 16 px of ink across their longer side like the tray's icons
    // (the keyboard and pad are wide and short), every one at least two thirds as tall as the digits.
    for (auto* ic : icons) {
        const int side = std::max(ic->m.w, ic->m.h);
        assert(side >= 13 && side <= 16 && ic->m.h * 3 >= numbers[0]->m.base * 2);
    }
    assert(icons[0]->m.a == IconMask(panel_icons::Headset, 16).a);
    // Straight strokes land on whole pixels: across the ear cups the four sides are fully covered columns and
    // nothing in that row is half-covered.
    {
        const Mask& hs = icons[0]->m;
        const int y = hs.h - 3;
        int full = 0, part = 0;
        for (int x = 0; x < hs.w; x++) {
            const BYTE v = hs.a[y * hs.w + x];
            full += v == 255;
            part += v > 0 && v < 255;
        }
        assert(full == 4 && part == 0);
    }
    // Left to right: icon, then its number with room between, then a wider gap before the next device.
    for (size_t i = 0; i < icons.size(); i++) {
        assert(numbers[i]->x >= Right(*icons[i]) + 4);
        if (i + 1 < icons.size()) assert(icons[i + 1]->x >= Right(*numbers[i]) + 12);
    }
    assert(icons[0]->x >= 6 && W - Right(*numbers.back()) >= 6);

    // The bar: filled to the level, green while charging or full, red when low, otherwise the text colour.
    assert(numbers[0]->fill == (84 * bw + 50) / 100 && Same(numbers[0]->barColor, Rgb{ 108, 203, 95 }));
    assert(numbers[1]->fill == (39 * bw + 50) / 100 && Same(numbers[1]->barColor, fg));
    assert(numbers[2]->fill == bw && Same(numbers[2]->barColor, Rgb{ 108, 203, 95 }));
    assert(numbers[3]->fill >= numbers[3]->barH && Same(numbers[3]->barColor, Rgb{ 255, 90, 90 }));  // 5%: still a dot
    // ... and the number itself stays in the text colour, also when low.
    for (auto* n : numbers) assert(Same(n->color, fg));
    g_showCharging = false;
    assert(Same(Find(Layout(1200, 48, W, H), Role::Number)[0]->barColor, fg));
    g_showCharging = true;

    // 0% shows an empty track; an unknown level shows "?" without a bar.
    g_items = { Battery(DeviceKind::Mouse, 0), Battery(DeviceKind::Mouse, -1) };
    numbers = Find(pieces = Layout(1200, 48, W, H), Role::Number);
    assert(numbers.size() == 2 && numbers[0]->barW > 0 && numbers[0]->fill == 0 && numbers[1]->barW == 0);

    // Hardware readings: tag and number sit on the batteries' baseline and have no bar.
    g_items = { headset, Reading(L"CPU", L"42%"), Reading(L"NET", L"1.2M") };
    pieces = Layout(1200, 48, W, H);
    auto tags = Find(pieces, Role::Tag);
    numbers = Find(pieces, Role::Number);
    assert(tags.size() == 2 && numbers.size() == 3);
    for (auto* t : tags) assert(Baseline(*t) == Baseline(*numbers[0]));
    for (size_t i = 1; i < numbers.size(); i++) assert(Baseline(*numbers[i]) == Baseline(*numbers[0]) && numbers[i]->barW == 0);
    CheckInside(pieces, W, H);
    // Readings alone are centred on the midline.
    g_items = { Reading(L"CPU", L"42%") };
    numbers = Find(pieces = Layout(1200, 48, W, H), Role::Number);
    assert(std::abs(Centre2(numbers[0]->y, Baseline(*numbers[0])) - H) <= 1);

    // Stacked (icon above the number) on a tall taskbar: all inside, the bar under the number.
    g_stacked = true;
    g_items = { headset, mouse };
    pieces = Layout(1200, 72, W, H);
    icons = Find(pieces, Role::Icon);
    numbers = Find(pieces, Role::Number);
    assert(icons.size() == 2 && numbers.size() == 2);
    CheckInside(pieces, W, H);
    for (size_t i = 0; i < 2; i++) {
        assert(Bottom(*icons[i]) <= numbers[i]->y && numbers[i]->barY >= Bottom(*numbers[i]));
        assert(numbers[i]->barW == w88);  // stacked: the bar sits under the number alone
    }
    g_stacked = false;

    // Vertical taskbar: one block per device, top to bottom, inside the bar's width.
    g_vertical = true;
    pieces = Layout(64, 800, W, H);
    icons = Find(pieces, Role::Icon);
    numbers = Find(pieces, Role::Number);
    assert(W == 64 && icons.size() == 2 && numbers.size() == 2);
    CheckInside(pieces, W, H);
    assert(icons[1]->y > numbers[0]->barY + numbers[0]->barH);
    g_vertical = false;

    std::puts("widget_layout_test: ok");
    return 0;
}
