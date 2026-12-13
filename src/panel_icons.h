#pragma once
// The app's device icons, drawn for it (Zek's fork): outline, a 20-unit canvas shown at 20 DIPs, 1.5 DIP
// strokes with round caps and joins, keyshapes rounded like the panel's controls, matching the hand-drawn
// chevrons and ticks. SVG path data (M, L, H, V, A, Z, absolute or relative), stroked, never filled.
// The panel strokes them with Direct2D. The taskbar strip has its own drawings (Path16): a 16-unit canvas shown at
// 16 px beside the tray's 16 px icons, 1-unit strokes on half-pixel lines so straight edges land on whole pixels
// as crisp as the tray's (the 20-unit set scaled down came out soft; Zek 13 Dec 2026: "looks off"). The strip
// rasterizes Flatten()'s polylines itself, so it still loads no Direct2D.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace panel_icons {

enum Icon { None, Headset, Mouse, Keyboard, Gamepad, Phone, Microphone, Speaker, Bluetooth, Battery, Count };

constexpr float kCanvas = 20;

inline const char* Path(Icon i) {
    switch (i) {
        case Headset:  // a band over two ear cups
            return "M3.25 13V10a6.75 6.75 0 0 1 13.5 0v3"
                   "M4.75 11.25h1a1.5 1.5 0 0 1 1.5 1.5v2.5a1.5 1.5 0 0 1-1.5 1.5h-1a1.5 1.5 0 0 1-1.5-1.5v-2.5a1.5 1.5 0 0 1 1.5-1.5z"
                   "M14.25 11.25h1a1.5 1.5 0 0 1 1.5 1.5v2.5a1.5 1.5 0 0 1-1.5 1.5h-1a1.5 1.5 0 0 1-1.5-1.5v-2.5a1.5 1.5 0 0 1 1.5-1.5z";
        case Mouse:  // a body and its wheel
            return "M5.5 7.75a4.5 4.5 0 0 1 9 0v4.5a4.5 4.5 0 0 1-9 0z"
                   "M10 6v2.5";
        case Keyboard:  // a board, three keys and a space bar
            return "M4.5 5.5h11a2 2 0 0 1 2 2v5a2 2 0 0 1-2 2h-11a2 2 0 0 1-2-2v-5a2 2 0 0 1 2-2z"
                   "M5.75 8.5h1M9.5 8.5h1M13.25 8.5h1M7 11.5h6";
        case Gamepad:  // a controller, a pad and two buttons
            return "M6.75 5.5h6.5a3.75 3.75 0 0 1 3.66 2.94l.84 3.82a2.1 2.1 0 0 1-3.62 1.86L12.5 12.25h-5l-1.63 1.87a2.1 2.1 0 0 1-3.62-1.86l.84-3.82A3.75 3.75 0 0 1 6.75 5.5z"
                   "M6.75 7.75v2.5M5.5 9h2.5M12.75 8.25h.25M14.25 9.75h.25";
        case Phone:  // a handset and its home bar
            return "M8 2.5h4a2 2 0 0 1 2 2v11a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2v-11a2 2 0 0 1 2-2z"
                   "M9 14.75h2";
        case Microphone:  // a capsule in its holder on a stem
            return "M7.5 5a2.5 2.5 0 0 1 5 0v4a2.5 2.5 0 0 1-5 0z"
                   "M4.75 9.25a5.25 5.25 0 0 0 10.5 0"
                   "M10 14.5v3";
        case Speaker:  // a cabinet, a woofer and a tweeter
            return "M7 2.5h6a2 2 0 0 1 2 2v11a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2v-11a2 2 0 0 1 2-2z"
                   "M7.25 12a2.75 2.75 0 1 0 5.5 0a2.75 2.75 0 1 0-5.5 0z"
                   "M9.75 6.25h.5";
        case Bluetooth:  // the rune
            return "M6 6.75l8 6.75-4 3.5V3l4 3.5-8 6.75";
        case Battery:  // a device with no kind: a cell and its terminal
            return "M4.5 6.5h9a2 2 0 0 1 2 2v3a2 2 0 0 1-2 2h-9a2 2 0 0 1-2-2v-3a2 2 0 0 1 2-2z"
                   "M17.5 9v2";
        default: return nullptr;
    }
}

// The same objects drawn for the taskbar strip, on a 16-unit canvas with 1-unit strokes. Straight strokes sit on
// .5 so each is one pixel wide; keys and buttons are 1-pixel dots; every gap is at least 1 px.
constexpr float kCanvas16 = 16;
inline const char* Path16(Icon i) {
    switch (i) {
        case Headset:  // a band over two ear cups
            return "M1.5 11V9a6.5 6.5 0 0 1 13 0v2"
                   "M2.5 10.5h2a1 1 0 0 1 1 1v2a1 1 0 0 1-1 1h-2a1 1 0 0 1-1-1v-2a1 1 0 0 1 1-1z"
                   "M11.5 10.5h2a1 1 0 0 1 1 1v2a1 1 0 0 1-1 1h-2a1 1 0 0 1-1-1v-2a1 1 0 0 1 1-1z";
        case Mouse:  // a body and its wheel
            return "M3.5 5.5a4 4 0 0 1 8 0v5a4 4 0 0 1-8 0z"
                   "M7.5 4v2";
        case Keyboard:  // a board, four keys and a space bar
            return "M3 4.5h10a1.5 1.5 0 0 1 1.5 1.5v4a1.5 1.5 0 0 1-1.5 1.5H3a1.5 1.5 0 0 1-1.5-1.5V6A1.5 1.5 0 0 1 3 4.5z"
                   "M3.5 6.5h0M6.5 6.5h0M9.5 6.5h0M12.5 6.5h0M5.5 9.5h5";
        case Gamepad:  // a controller, a pad and two buttons
            return "M5 4.5h6a3 3 0 0 1 2.9 2.2l1 3.6a1.6 1.6 0 0 1-2.7 1.6L10.5 10h-5l-1.7 1.9a1.6 1.6 0 0 1-2.7-1.6l1-3.6A3 3 0 0 1 5 4.5z"
                   "M4.5 6.5v2M3.5 7.5h2M11.5 6.5h0M12.5 8.5h0";
        case Phone:  // a handset and its home bar
            return "M5.5 1.5h5a1 1 0 0 1 1 1v11a1 1 0 0 1-1 1h-5a1 1 0 0 1-1-1v-11a1 1 0 0 1 1-1z"
                   "M7.5 12.5h1";
        case Microphone:  // a capsule in its holder on a stem
            return "M5.5 3.5a2 2 0 0 1 4 0v3a2 2 0 0 1-4 0z"
                   "M3.5 7.5a4 4 0 0 0 8 0"
                   "M7.5 11.5v3";
        case Speaker:  // a cabinet, a woofer and a tweeter
            return "M4.5 1.5h7a1 1 0 0 1 1 1v11a1 1 0 0 1-1 1h-7a1 1 0 0 1-1-1v-11a1 1 0 0 1 1-1z"
                   "M5.5 10a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0-5 0z"
                   "M7.5 4.5h1";
        case Bluetooth:  // the rune
            return "M4.5 11L11 5 7.5 1.5v13L11 11 4.5 5";
        case Battery:  // a device with no kind: a cell and its terminal
            return "M3 5.5h8a1.5 1.5 0 0 1 1.5 1.5v2a1.5 1.5 0 0 1-1.5 1.5H3A1.5 1.5 0 0 1 1.5 9V7A1.5 1.5 0 0 1 3 5.5z"
                   "M14.5 7v2";
        default: return nullptr;
    }
}

// The widget's Segoe Fluent codepoints (widget::GlyphFor) mapped to the panel's own icons.
inline Icon FromGlyph(wchar_t g) {
    switch (g) {
        case 0xE7F6: return Headset;
        case 0xE962: return Mouse;
        case 0xE765: return Keyboard;
        case 0xE7FC: return Gamepad;
        case 0xE8EA: return Phone;
        case 0xE720: return Microphone;
        case 0xE7F5: return Speaker;
        case 0xE702: return Bluetooth;
        case 0xE772: return Battery;
        default: return None;
    }
}

struct Pt { float x, y; };

// The path as polylines in canvas units, arcs cut into chords of at most 11 degrees (well under a tenth of a
// pixel off the curve at the sizes shown). Stops at the first malformed number.
inline std::vector<std::vector<Pt>> Flatten(const char* d) {
    std::vector<std::vector<Pt>> out;
    if (!d) return out;
    const char* p = d;
    char cmd = 0;
    float cx = 0, cy = 0, sx = 0, sy = 0;
    auto skip = [&] { while (*p == ' ' || *p == ',') p++; };
    auto number = [&](float& v) {
        skip();
        char* e = nullptr;
        v = std::strtof(p, &e);
        if (e == p) return false;
        p = e;
        return true;
    };
    auto flag = [&](bool& f) {  // arc flags may be written without a separator ("01")
        skip();
        if (*p != '0' && *p != '1') return false;
        f = *p++ == '1';
        return true;
    };
    auto lineTo = [&](float x, float y) {
        if (out.empty()) out.push_back({ { cx, cy } });
        out.back().push_back({ x, y });
        cx = x;
        cy = y;
    };
    const float pi = 3.14159265f;
    for (;;) {
        skip();
        if (!*p) break;
        if (std::isalpha((unsigned char)*p)) cmd = *p++;
        else if (!cmd) break;
        const bool rel = std::islower((unsigned char)cmd) != 0;
        const float ox = rel ? cx : 0, oy = rel ? cy : 0;
        float x = 0, y = 0;
        switch (cmd) {
            case 'M': case 'm':
                if (!number(x) || !number(y)) return out;
                cx = sx = ox + x;
                cy = sy = oy + y;
                out.push_back({ { cx, cy } });
                cmd = rel ? 'l' : 'L';  // further pairs are lines
                break;
            case 'L': case 'l':
                if (!number(x) || !number(y)) return out;
                lineTo(ox + x, oy + y);
                break;
            case 'H': case 'h':
                if (!number(x)) return out;
                lineTo(ox + x, cy);
                break;
            case 'V': case 'v':
                if (!number(y)) return out;
                lineTo(cx, oy + y);
                break;
            case 'Z': case 'z':
                lineTo(sx, sy);
                cmd = 0;
                break;
            case 'A': case 'a': {  // SVG 1.1 F.6.5: endpoint to centre parameters
                float rx, ry, rot;
                bool large, sweep;
                if (!number(rx) || !number(ry) || !number(rot) || !flag(large) || !flag(sweep) || !number(x) || !number(y))
                    return out;
                const float x1 = cx, y1 = cy, x2 = ox + x, y2 = oy + y;
                rx = std::fabs(rx);
                ry = std::fabs(ry);
                if (rx == 0 || ry == 0 || (x1 == x2 && y1 == y2)) {
                    lineTo(x2, y2);
                    break;
                }
                const float phi = rot * pi / 180, c = std::cos(phi), s = std::sin(phi);
                const float dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
                const float xp = c * dx + s * dy, yp = -s * dx + c * dy;
                const float lam = xp * xp / (rx * rx) + yp * yp / (ry * ry);
                if (lam > 1) {
                    rx *= std::sqrt(lam);
                    ry *= std::sqrt(lam);
                }
                const float num = rx * rx * ry * ry - rx * rx * yp * yp - ry * ry * xp * xp;
                const float den = rx * rx * yp * yp + ry * ry * xp * xp;
                float co = den > 0 && num > 0 ? std::sqrt(num / den) : 0;
                if (large == sweep) co = -co;
                const float cxp = co * rx * yp / ry, cyp = -co * ry * xp / rx;
                const float ccx = c * cxp - s * cyp + (x1 + x2) / 2, ccy = s * cxp + c * cyp + (y1 + y2) / 2;
                auto angle = [](float ux, float uy, float vx, float vy) { return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy); };
                const float ux = (xp - cxp) / rx, uy = (yp - cyp) / ry, vx = (-xp - cxp) / rx, vy = (-yp - cyp) / ry;
                const float t1 = angle(1, 0, ux, uy);
                float dt = angle(ux, uy, vx, vy);
                if (!sweep && dt > 0) dt -= 2 * pi;
                else if (sweep && dt < 0) dt += 2 * pi;
                const int n = std::max(2, (int)std::ceil(std::fabs(dt) / (pi / 16)));
                for (int i = 1; i < n; i++) {
                    const float t = t1 + dt * i / n, ex = rx * std::cos(t), ey = ry * std::sin(t);
                    lineTo(ccx + c * ex - s * ey, ccy + s * ex + c * ey);
                }
                lineTo(x2, y2);
                break;
            }
            default: return out;
        }
    }
    return out;
}

}  // namespace panel_icons
