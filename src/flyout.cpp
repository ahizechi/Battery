// The click panel. See flyout.h.
//
// Look (Zek's Glide and AccountSwitcher): a 300 DIP panel with Windows 11 rounded corners and a hairline edge,
// Geist 13 for text, 40 DIP rows with an 8 DIP hover wash, 16 DIP check boxes filled green when on, hand-drawn
// chevrons and ticks on a 16-unit grid, and the Windows accent colour only for what is selected or focused.
// The focus ring shows only once the keyboard is used. Drawn by a software Direct2D target (no GPU device).
#include "flyout.h"

#include "panel_icons.h"

#include <commctrl.h>
#include <d2d1.h>
#include <dwrite_3.h>
#include <windowsx.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace flyout {
namespace {

// ---- metrics (DIPs) -------------------------------------------------------------------------------

constexpr float kWidth = 300;
constexpr float kEdge = 14;      // text inset from the panel edge
constexpr float kListX = 6;      // hover wash inset
constexpr float kTop = 6;
constexpr float kHeader = 36;    // title row; its rule is at kTop + kHeader
constexpr float kListGap = 4;    // rule to the first row
constexpr float kBottom = 6;
constexpr float kRowH = 40;
constexpr float kDeviceH = 50;
constexpr float kHeadingH = 30;
constexpr float kEditH = 48;
constexpr float kTabsH = 46;
constexpr float kChipH = 32;     // a chip in a grid; chips sit kChipGap apart and kChipGap from the rows around them
constexpr float kChipGap = 8;
constexpr float kIcon = 20;      // device icons
constexpr float kPageShift = 12; // a new page slides in this far as it fades in
constexpr float kFooterH = 48;
constexpr float kButtonH = 32;
constexpr float kMargin = 12;    // panel to the work area's edge
constexpr float kLift = 12;      // the panel rises this far as it opens
constexpr ULONGLONG kOpenMs = 180, kHoverMs = 100, kReopenMs = 300, kPageMs = 160, kTabMs = 180;
constexpr UINT_PTR kAnimTimer = 1;
constexpr int kBackIndex = -2;   // hit-test result for the header's back button

// ---- colours ---------------------------------------------------------------------------------------

D2D1_COLOR_F Rgb(UINT32 rgb, float a = 1.0f) {
    return { ((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, a };
}

struct Theme {
    D2D1_COLOR_F bg, hover, line, field, segment, text, muted, faint, live, boxOff, good, bad, accentText;
    UINT32 edge = 0;  // DWM border colour, 0xRRGGBB
    bool light = false;
};

float Channel(float c) { return c <= 0.03928f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float Luminance(D2D1_COLOR_F c) { return 0.2126f * Channel(c.r) + 0.7152f * Channel(c.g) + 0.0722f * Channel(c.b); }
float Contrast(D2D1_COLOR_F a, D2D1_COLOR_F b) {
    float la = Luminance(a), lb = Luminance(b);
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

// The Windows accent colour, stepped towards white (dark theme) or black (light) until it reads at 4.5:1.
D2D1_COLOR_F AccentText(D2D1_COLOR_F bg, bool light) {
    DWORD abgr = 0, size = sizeof(abgr);
    D2D1_COLOR_F c = Rgb(0x0078D4);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, nullptr, &abgr,
                     &size) == ERROR_SUCCESS)
        c = { (abgr & 0xFF) / 255.0f, ((abgr >> 8) & 0xFF) / 255.0f, ((abgr >> 16) & 0xFF) / 255.0f, 1.0f };
    for (int i = 0; i < 20 && Contrast(c, bg) < 4.5f; i++) {
        float t = light ? 0.0f : 1.0f;
        c.r += (t - c.r) * 0.12f;
        c.g += (t - c.g) * 0.12f;
        c.b += (t - c.b) * 0.12f;
    }
    return c;
}

Theme MakeTheme(bool light) {
    Theme t;
    t.light = light;
    t.bg = Rgb(light ? 0xFAFAFA : 0x111113);
    t.hover = Rgb(light ? 0xEBEBEE : 0x1B1B1E);
    t.line = Rgb(light ? 0xEBEBEE : 0x222225);
    t.field = Rgb(light ? 0xF0F0F2 : 0x18181B);
    t.segment = Rgb(light ? 0xFFFFFF : 0x242428);  // the selected tab, raised off the field
    t.text = Rgb(light ? 0x18181B : 0xFAFAFA);
    t.muted = Rgb(light ? 0x52525B : 0xA1A1AA);
    t.faint = Rgb(light ? 0x6B6B74 : 0x82828C);
    t.live = Rgb(light ? 0x16A34A : 0x4ADE80);
    t.boxOff = Rgb(light ? 0xA1A1AA : 0x5C5C66);
    t.good = Rgb(light ? 0x107C41 : 0x4ADE80);
    t.bad = Rgb(light ? 0xC42B1C : 0xFF8A80);
    t.edge = light ? 0xE2E2E6 : 0x2A2A2E;
    t.accentText = AccentText(t.bg, light);
    return t;
}

D2D1_COLOR_F Mix(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
}

template <class T> void SafeRelease(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// The Geist font data is the exe's own resource, read in place; this owner keeps nothing alive.
struct StaticOwner : IUnknown {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** p) override {
        *p = id == __uuidof(IUnknown) ? this : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
} g_owner;

bool GeistResource(const void*& data, DWORD& size) {
    HRSRC r = FindResourceW(nullptr, L"GEIST", MAKEINTRESOURCEW(10));  // RT_RCDATA
    HGLOBAL res = r ? LoadResource(nullptr, r) : nullptr;
    data = res ? LockResource(res) : nullptr;
    size = data ? SizeofResource(nullptr, r) : 0;
    return data != nullptr;
}

// ---- state (exists only while the panel is open) ----------------------------------------------------

struct PageState {
    Builder build;
    Page full;          // every row the builder made
    Page page;          // the rows of the selected tab (all of them on a page without tabs)
    int tab = 0;
    int focus = -1;     // index into rows, then footer (rows.size() + i); -1 = none
    float scroll = 0;   // DIPs scrolled down in the row list
};

enum class Edge { Bottom, Top, Left, Right };

struct State {
    HINSTANCE inst = nullptr;
    HWND owner = nullptr, wnd = nullptr, edit = nullptr;
    bool rtl = false;
    Theme th;
    std::vector<PageState> stack;

    HMODULE d2dLib = nullptr;
    ID2D1Factory* d2d = nullptr;
    ID2D1HwndRenderTarget* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    ID2D1StrokeStyle* round = nullptr;
    IDWriteFactory5* dw = nullptr;
    IDWriteInMemoryFontFileLoader* loader = nullptr;
    IDWriteFontCollection1* geist = nullptr;
    IDWriteRenderingParams* params = nullptr;
    IDWriteTypography* tabular = nullptr;
    IDWriteTextFormat *title = nullptr, *body = nullptr, *medium = nullptr, *small = nullptr, *label = nullptr,
                      *icons = nullptr;
    HANDLE gdiGeist = nullptr;
    HFONT editFont = nullptr;
    HBRUSH editBrush = nullptr;

    float dpi = 96;
    POINT anchor{};
    Edge edge = Edge::Bottom;
    RECT work{};
    float height = 0;           // panel height in DIPs
    int hover = -1, pressed = -1;
    int hoverSegment = -1;      // which tab is under the pointer
    bool tracking = false, keyboard = false;
    std::vector<float> wash;    // hover wash per hit index (+2 so the back button fits at 0)
    ULONGLONG openStart = 0, lastTick = 0;
    bool opening = false, animate = true;
    ULONGLONG pageStart = 0;    // a page change is sliding in (0: none)
    int pageDir = 0;            // 1: a page opened (comes from the trailing side), -1: went back
    ULONGLONG tabStart = 0;     // the selected tab's pill is sliding from `tabFrom`
    int tabFrom = 0;
    ID2D1Layer* layer = nullptr;
    ID2D1PathGeometry* glyphs[panel_icons::Count] = {};  // device icons, made on first use
    bool inAct = false;         // a row's action is running; a request to close waits for it
    bool closeAfterAct = false;
};

State* g;
ULONGLONG g_closedAt;

float Scale() { return g->dpi / 96.0f; }
float Snap(float v) { return std::round(v * Scale()) / Scale(); }  // to a whole physical pixel
float Hair() { return 1.0f / Scale(); }                             // one physical pixel

PageState& Top() { return g->stack.back(); }
Page& Cur() { return Top().page; }
bool HasBack() { return g->stack.size() > 1; }
int Count() { return (int)(Cur().rows.size() + Cur().footer.size()); }
Row* RowAt(int i) {
    if (i < 0) return nullptr;
    if (i < (int)Cur().rows.size()) return &Cur().rows[i];
    i -= (int)Cur().rows.size();
    return i < (int)Cur().footer.size() ? &Cur().footer[i] : nullptr;
}
bool Focusable(const Row& r) { return r.enabled && r.type != RowType::Heading && r.type != RowType::Note; }

float RowHeight(const Row& r) {
    switch (r.type) {
        case RowType::Device: return kDeviceH;
        case RowType::Heading: return kHeadingH;
        case RowType::Edit: return kEditH;
        case RowType::Tabs: return kTabsH;
        case RowType::Note: {
            float h = 20;
            IDWriteTextLayout* l = nullptr;
            if (g->small && SUCCEEDED(g->dw->CreateTextLayout(r.text.c_str(), (UINT32)r.text.size(), g->small,
                                                                 kWidth - 2 * kEdge, 1000, &l))) {
                DWRITE_TEXT_METRICS m{};
                l->GetMetrics(&m);
                h = m.height;
                l->Release();
            }
            return std::ceil(h) + 12;
        }
        default: return kRowH;
    }
}

float ListTop() { return kTop + kHeader + kListGap; }

// Where each row sits in the list, before mirroring and scrolling. A row normally spans the list; a run of rows
// with the same `columns` shares a grid (see Row::columns). Chips line up with the text edge, other cells with
// the hover wash. `total` is the list's height.
struct Cell { float x, y, w, h; };
std::vector<Cell> Cells(const std::vector<Row>& rows, float* total = nullptr) {
    std::vector<Cell> out(rows.size());
    float y = 0;
    size_t i = 0;
    while (i < rows.size()) {
        int cols = std::max(1, rows[i].columns);
        if (cols == 1) {
            float h = RowHeight(rows[i]);
            out[i] = { kListX, y, kWidth - 2 * kListX, h };
            y += h;
            i++;
            continue;
        }
        size_t j = i;
        while (j < rows.size() && rows[j].columns == cols && rows[j].chip == rows[i].chip) j++;
        bool chip = rows[i].chip;
        float x0 = chip ? kEdge : kListX, gap = chip ? kChipGap : 0, ch = chip ? kChipH : kRowH;
        float cw = (kWidth - 2 * x0 - gap * (cols - 1)) / cols;
        if (chip) y += kChipGap / 2;
        int lines = (int)((j - i + cols - 1) / cols);
        for (size_t k = i; k < j; k++) {
            int c = (int)((k - i) % cols), r = (int)((k - i) / cols);
            out[k] = { x0 + c * (cw + gap), y + r * (ch + gap), cw, ch };
        }
        y += lines * ch + (lines - 1) * gap + (chip ? kChipGap : 0);
        i = j;
    }
    if (total) *total = y;
    return out;
}

float ContentHeight() {
    float h = 0;
    Cells(Cur().rows, &h);
    return h;
}
// The tallest tab, so the panel keeps one height while tabs are switched.
float PanelContentHeight() {
    const Page& full = Top().full;
    int tabs = 1;
    for (const Row& r : full.rows)
        if (r.type == RowType::Tabs) tabs = std::max(tabs, (int)r.options.size());
    float best = 0;
    for (int t = 0; t < tabs; t++) {
        std::vector<Row> rows;
        for (const Row& r : full.rows)
            if (r.tab < 0 || r.tab == t) rows.push_back(r);
        float h = 0;
        Cells(rows, &h);
        best = std::max(best, h);
    }
    return best;
}

// The run of grid rows that row `i` belongs to: [first, end) and its column count (1 outside a grid).
int GridRun(int i, int& first, int& end) {
    const auto& rows = Cur().rows;
    first = end = i;
    if (i < 0 || i >= (int)rows.size() || rows[i].columns <= 1) return 1;
    int cols = rows[i].columns;
    bool chip = rows[i].chip;
    while (first > 0 && rows[first - 1].columns == cols && rows[first - 1].chip == chip) first--;
    end = i + 1;
    while (end < (int)rows.size() && rows[end].columns == cols && rows[end].chip == chip) end++;
    return cols;
}

void Filter(PageState& ps) {
    ps.page = ps.full;
    auto& rows = ps.page.rows;
    rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const Row& r) { return r.tab >= 0 && r.tab != ps.tab; }), rows.end());
}

void Load(PageState& ps) {
    ps.full = ps.build();
    for (const Row& r : ps.full.rows)
        if (r.type == RowType::Tabs) ps.tab = std::clamp(ps.tab, 0, std::max(0, (int)r.options.size() - 1));
    Filter(ps);
}

int TabsRow() {
    for (size_t i = 0; i < Cur().rows.size(); i++)
        if (Cur().rows[i].type == RowType::Tabs) return (int)i;
    return -1;
}

// Segment i of a Tabs row, before mirroring.
D2D1_RECT_F Segment(const Row& r, int i, float y) {
    float x0 = kEdge, w = (kWidth - 2 * kEdge - 6) / std::max<size_t>(1, r.options.size());
    return { x0 + 3 + w * i, y + 10, x0 + 3 + w * (i + 1), y + kTabsH - 6 };
}
float FooterHeight() { return Cur().footer.empty() ? 0 : kFooterH; }
float ListHeight() { return g->height - ListTop() - kBottom - FooterHeight(); }  // the visible part
float MaxScroll() { return std::max(0.0f, ContentHeight() - ListHeight()); }

// Row i's top within the list (before scrolling).
float RowTop(int i) {
    auto cells = Cells(Cur().rows);
    return i >= 0 && i < (int)cells.size() ? cells[i].y : 0;
}

// Mirrors a box for right-to-left languages.
D2D1_RECT_F Box(float x, float y, float w, float h) {
    if (g->rtl) x = kWidth - x - w;
    return { x, y, x + w, y + h };
}

struct FooterBox { float x, w; };
std::vector<FooterBox> FooterBoxes();

// ---- text -------------------------------------------------------------------------------------------

IDWriteTextFormat* MakeFormat(IDWriteFontCollection* coll, const wchar_t* family, DWRITE_FONT_WEIGHT weight, float size) {
    IDWriteTextFormat* f = nullptr;
    if (FAILED(g->dw->CreateTextFormat(family, coll, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us",
                                       &f)))
        return nullptr;
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (g->rtl) f->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
    DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
    IDWriteInlineObject* ellipsis = nullptr;
    if (SUCCEEDED(g->dw->CreateEllipsisTrimmingSign(f, &ellipsis))) {
        f->SetTrimming(&trim, ellipsis);
        ellipsis->Release();
    }
    return f;
}

bool HasSystemFamily(const wchar_t* name) {
    IDWriteFontCollection* sys = nullptr;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(static_cast<IDWriteFactory*>(g->dw)->GetSystemFontCollection(&sys, FALSE))) sys->FindFamilyName(name, &index, &exists);
    SafeRelease(sys);
    return exists;
}

bool MakeText() {
    // The shared factory (the strip already holds it) reuses Windows' font cache. An isolated one rebuilt the
    // system font list on every open, about 47 ms of CPU each time.
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), reinterpret_cast<IUnknown**>(&g->dw))))
        return false;
    const void* data = nullptr;
    DWORD size = 0;
    IDWriteFontFile* file = nullptr;
    IDWriteFontSetBuilder1* builder = nullptr;
    IDWriteFontSet* set = nullptr;
    if (GeistResource(data, size) && SUCCEEDED(g->dw->CreateInMemoryFontFileLoader(&g->loader)) &&
        SUCCEEDED(g->dw->RegisterFontFileLoader(g->loader)) &&
        SUCCEEDED(g->loader->CreateInMemoryFontFileReference(g->dw, data, size, &g_owner, &file)) &&
        SUCCEEDED(g->dw->CreateFontSetBuilder(&builder)) && SUCCEEDED(builder->AddFontFile(file)) &&
        SUCCEEDED(builder->CreateFontSet(&set)))
        g->dw->CreateFontCollectionFromFontSet(set, &g->geist);
    SafeRelease(set);
    SafeRelease(builder);
    SafeRelease(file);

    IDWriteFontCollection* coll = g->geist;
    const wchar_t* family = coll ? L"Geist" : L"Segoe UI";
    g->title = MakeFormat(coll, family, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13);
    g->body = MakeFormat(coll, family, DWRITE_FONT_WEIGHT_NORMAL, 13);
    g->medium = MakeFormat(coll, family, DWRITE_FONT_WEIGHT_MEDIUM, 13);
    g->small = MakeFormat(coll, family, DWRITE_FONT_WEIGHT_NORMAL, 12);
    g->label = MakeFormat(coll, family, DWRITE_FONT_WEIGHT_MEDIUM, 12);
    g->icons = MakeFormat(nullptr, HasSystemFamily(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets",
                          DWRITE_FONT_WEIGHT_NORMAL, 16);
    if (g->small) g->small->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    if (g->icons) g->icons->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);

    if (SUCCEEDED(g->dw->CreateTypography(&g->tabular))) g->tabular->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1 });

    // Windows' text gamma and contrast, grayscale smoothing at natural positions (as the strip draws).
    IDWriteRenderingParams* def = nullptr;
    if (SUCCEEDED(g->dw->CreateRenderingParams(&def))) {
        float gray = def->GetEnhancedContrast();
        IDWriteRenderingParams1* def1 = nullptr;
        if (SUCCEEDED(def->QueryInterface(__uuidof(IDWriteRenderingParams1), reinterpret_cast<void**>(&def1))))
            gray = def1->GetGrayscaleEnhancedContrast();
        IDWriteRenderingParams1* p1 = nullptr;
        if (SUCCEEDED(static_cast<IDWriteFactory1*>(g->dw)->CreateCustomRenderingParams(def->GetGamma(), def->GetEnhancedContrast(), gray, 0.0f,
                                                         DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, &p1)))
            g->params = p1;
        SafeRelease(def1);
        SafeRelease(def);
    }
    return g->title && g->body && g->medium && g->small && g->label;
}

void FreeText() {
    SafeRelease(g->title);
    SafeRelease(g->body);
    SafeRelease(g->medium);
    SafeRelease(g->small);
    SafeRelease(g->label);
    SafeRelease(g->icons);
    SafeRelease(g->tabular);
    SafeRelease(g->params);
    SafeRelease(g->geist);
    if (g->loader && g->dw) g->dw->UnregisterFontFileLoader(g->loader);
    SafeRelease(g->loader);
    SafeRelease(g->dw);
}

float TextWidth(const std::wstring& s, IDWriteTextFormat* f) {
    IDWriteTextLayout* l = nullptr;
    float w = 0;
    if (f && SUCCEEDED(g->dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, 2000, 100, &l))) {
        DWRITE_TEXT_METRICS m{};
        l->GetMetrics(&m);
        w = m.widthIncludingTrailingWhitespace;
        l->Release();
    }
    return w;
}

void Fill(D2D1_RECT_F r, D2D1_COLOR_F c, float radius = 0) {
    g->brush->SetColor(c);
    if (radius > 0) g->rt->FillRoundedRectangle({ r, radius, radius }, g->brush);
    else g->rt->FillRectangle(r, g->brush);
}

// Draws `s` in the box, leading-aligned (right-aligned for RTL) unless `align` says otherwise, trimmed with "...".
void Text(const std::wstring& s, IDWriteTextFormat* f, D2D1_RECT_F r, D2D1_COLOR_F c,
          DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, bool tabular = false) {
    if (!f || s.empty() || r.right <= r.left) return;
    IDWriteTextLayout* l = nullptr;
    if (FAILED(g->dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, r.right - r.left, r.bottom - r.top, &l))) return;
    l->SetTextAlignment(align);
    if (tabular && g->tabular) l->SetTypography(g->tabular, { 0, (UINT32)s.size() });
    g->brush->SetColor(c);
    g->rt->DrawTextLayout({ r.left, r.top }, l, g->brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    l->Release();
}

// A polyline on the 16-unit icon grid, `size` DIPs across, placed at (x, y), 1.5 units thick.
void Polyline(const D2D1_POINT_2F* pts, int n, float x, float y, float size, D2D1_COLOR_F c, bool mirror = false) {
    float k = size / 16.0f;
    g->brush->SetColor(c);
    for (int i = 0; i + 1 < n; i++) {
        float x0 = mirror ? 16 - pts[i].x : pts[i].x, x1 = mirror ? 16 - pts[i + 1].x : pts[i + 1].x;
        g->rt->DrawLine({ x + x0 * k, y + pts[i].y * k }, { x + x1 * k, y + pts[i + 1].y * k }, g->brush, 1.5f * k, g->round);
    }
}

void Chevron(float x, float y, D2D1_COLOR_F c, bool back) {  // 12 DIPs; points right (forward) or left (back)
    static const D2D1_POINT_2F right[] = { { 6.5f, 4.5f }, { 10, 8 }, { 6.5f, 11.5f } };
    bool left = back != g->rtl;
    Polyline(right, 3, x, y, 12, c, left);
}

void Tick(float x, float y, float size, D2D1_COLOR_F c) {
    static const D2D1_POINT_2F pts[] = { { 3.5f, 8.5f }, { 6.5f, 11.5f }, { 12.5f, 4.5f } };
    Polyline(pts, 3, x, y, size, c);
}

// ---- painting ---------------------------------------------------------------------------------------

float EaseOutQuart(float t) { return 1 - std::pow(1 - t, 4.0f); }

float WashAt(int hit) {
    size_t i = (size_t)(hit + 2);
    return i < g->wash.size() ? g->wash[i] : 0.0f;
}

void DrawFocus(D2D1_RECT_F r) {
    g->brush->SetColor(g->th.accentText);
    float in = 1.0f;
    g->rt->DrawRoundedRectangle({ { r.left + in, r.top + in, r.right - in, r.bottom - in }, 7, 7 }, g->brush, 2.0f);
}

// ---- icons ------------------------------------------------------------------------------------------

// Builds a stroked outline from SVG path data (M, L, H, V, A, Z, absolute or relative); see panel_icons.h.
ID2D1PathGeometry* ParsePath(const char* d) {
    ID2D1PathGeometry* geo = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (!d || FAILED(g->d2d->CreatePathGeometry(&geo))) return nullptr;
    if (FAILED(geo->Open(&sink))) {
        geo->Release();
        return nullptr;
    }
    const char* p = d;
    float cx = 0, cy = 0, sx = 0, sy = 0;
    bool open = false;
    char cmd = 0;
    auto skip = [&] { while (*p == ' ' || *p == ',') p++; };
    auto num = [&] {
        skip();
        char* e = nullptr;
        float v = std::strtof(p, &e);
        p = e;
        return v;
    };
    auto flag = [&] {  // arc flags may be written together ("01")
        skip();
        return *p ? *p++ == '1' : false;
    };
    while (true) {
        skip();
        if (!*p) break;
        if (std::isalpha((unsigned char)*p)) cmd = *p++;
        bool rel = std::islower((unsigned char)cmd) != 0;
        switch (std::tolower((unsigned char)cmd)) {
            case 'm': {
                float x = num(), y = num();
                if (rel) x += cx, y += cy;
                if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->BeginFigure({ x, y }, D2D1_FIGURE_BEGIN_HOLLOW);
                open = true;
                cx = sx = x;
                cy = sy = y;
                cmd = rel ? 'l' : 'L';  // further pairs are lines
                break;
            }
            case 'l': {
                float x = num(), y = num();
                if (rel) x += cx, y += cy;
                sink->AddLine({ x, y });
                cx = x, cy = y;
                break;
            }
            case 'h': {
                float x = num();
                if (rel) x += cx;
                sink->AddLine({ x, cy });
                cx = x;
                break;
            }
            case 'v': {
                float y = num();
                if (rel) y += cy;
                sink->AddLine({ cx, y });
                cy = y;
                break;
            }
            case 'a': {
                float rx = num(), ry = num(), rot = num();
                bool large = flag(), sweep = flag();
                float x = num(), y = num();
                if (rel) x += cx, y += cy;
                sink->AddArc(D2D1::ArcSegment({ x, y }, { rx, ry }, rot,
                                              sweep ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                              large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                cx = x, cy = y;
                break;
            }
            case 'z':
                if (open) sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                open = false;
                cx = sx, cy = sy;
                cmd = 0;
                break;
            default: p++; break;  // anything else is skipped
        }
    }
    if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    sink->Release();
    return geo;
}

// Draws a device icon `size` DIPs across at (x, y), strokes 1.5 DIPs whatever the size. False if there is none.
bool DrawIcon(panel_icons::Icon i, float x, float y, float size, D2D1_COLOR_F c) {
    if (i <= panel_icons::None || i >= panel_icons::Count) return false;
    if (!g->glyphs[i]) g->glyphs[i] = ParsePath(panel_icons::Path(i));
    if (!g->glyphs[i]) return false;
    float k = size / panel_icons::kCanvas;
    D2D1_MATRIX_3X2_F was;
    g->rt->GetTransform(&was);
    g->rt->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(x, y) * was);
    g->brush->SetColor(c);
    g->rt->DrawGeometry(g->glyphs[i], g->brush, 1.5f / k, g->round);
    g->rt->SetTransform(was);
    return true;
}

// Paints row `r` in `cell` (list coordinates already offset by the list's top and scroll, before mirroring).
void PaintRow(const Row& r, int index, Cell cell, bool focused) {
    const Theme& t = g->th;
    const float y = cell.y, h = cell.h;
    const float inset = kEdge - kListX;                      // the hover wash to the text
    const float x0 = r.chip ? cell.x : cell.x + inset;       // the leading text edge, before mirroring
    const float right = r.chip ? cell.x + cell.w : cell.x + cell.w - inset;  // the trailing edge
    const D2D1_RECT_F wash = Box(cell.x, y, cell.w, h);
    const bool button = r.type == RowType::Action && r.submit;  // the page's primary action (Save)
    bool interactive = Focusable(r) && r.type != RowType::Edit && r.type != RowType::Tabs && !r.chip && !button;
    float amount = interactive ? WashAt(index) : 0.0f;
    if (amount > 0.001f) Fill(wash, Mix(t.bg, t.hover, amount), 8);
    if (focused && g->keyboard && interactive) DrawFocus(wash);

    D2D1_COLOR_F text = r.enabled ? (r.dim ? t.muted : t.text) : t.faint;
    float chevronX = right - 12;
    if (r.chip) {  // a chip: the field colour, raised and in the accent colour when selected
        float a = WashAt(index);
        Fill(wash, r.on ? t.segment : Mix(t.field, t.hover, a), 8);
        if (focused && g->keyboard) DrawFocus(wash);
        D2D1_COLOR_F ink = !r.enabled ? t.faint : r.on ? t.accentText : Mix(t.muted, t.text, a);
        Text(r.text, g->medium, { wash.left + 4, wash.top, wash.right - 4, wash.bottom }, ink, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }
    switch (r.type) {
        case RowType::Tabs: {
            Fill(Box(x0, y + 7, right - x0, kTabsH - 10), t.field, 8);
            // The pill slides from the previous tab to the selected one.
            D2D1_RECT_F to = Segment(r, Top().tab, y), from = Segment(r, std::clamp(g->tabFrom, 0, (int)r.options.size() - 1), y);
            float e = 1;
            if (g->tabStart) e = EaseOutQuart(std::min(1.0f, (GetTickCount64() - g->tabStart) / (float)kTabMs));
            float left = from.left + (to.left - from.left) * e;
            D2D1_RECT_F pill = Box(left, to.top, to.right - to.left, to.bottom - to.top);
            Fill(pill, t.segment, 6);
            if (focused && g->keyboard) {
                g->brush->SetColor(t.accentText);
                g->rt->DrawRoundedRectangle({ { pill.left + 1, pill.top + 1, pill.right - 1, pill.bottom - 1 }, 5, 5 }, g->brush, 2.0f);
            }
            for (int i = 0; i < (int)r.options.size(); i++) {
                D2D1_RECT_F s = Segment(r, i, y);
                D2D1_RECT_F b = Box(s.left, s.top, s.right - s.left, s.bottom - s.top);
                bool sel = i == Top().tab;
                bool hot = !sel && g->hover == index && i == g->hoverSegment;
                Text(r.options[i], g->medium, b, sel || hot ? t.text : t.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            break;
        }
        case RowType::Heading:
            Text(r.text, g->label, Box(x0, y + 10, right - x0, h - 10), t.muted);
            break;
        case RowType::Note: {
            IDWriteTextLayout* l = nullptr;
            D2D1_RECT_F b = Box(x0, y + 6, right - x0, h - 12);
            if (SUCCEEDED(g->dw->CreateTextLayout(r.text.c_str(), (UINT32)r.text.size(), g->small, b.right - b.left, b.bottom - b.top,
                                                  &l))) {
                l->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                g->brush->SetColor(t.muted);
                g->rt->DrawTextLayout({ b.left, b.top }, l, g->brush);
                l->Release();
            }
            break;
        }
        case RowType::Device: {
            D2D1_COLOR_F glyphColor = r.dim ? t.faint : t.muted;
            if (r.glyph) {
                D2D1_RECT_F ib = Box(x0, y + (h - kIcon) / 2, kIcon, kIcon);
                if (!DrawIcon(panel_icons::FromGlyph(r.glyph), ib.left, ib.top, kIcon, glyphColor)) {
                    wchar_t gs[2] = { r.glyph, 0 };
                    Text(gs, g->icons, Box(x0, y, kIcon, h), glyphColor, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }
            const float nameX = x0 + kIcon + 10;
            const float valueW = std::max(28.0f, TextWidth(r.value, g->medium) + 1);  // at least the bar's width
            const float valueX = chevronX - 4 - valueW;
            Text(r.text, g->body, Box(nameX, y + 7, valueX - 6 - nameX, 18), r.dim ? t.muted : t.text);
            Text(r.detail, g->small, Box(nameX, y + 25, valueX - 6 - nameX, 17), r.dim ? t.faint : t.muted);
            D2D1_COLOR_F level = r.dim ? t.faint : r.low ? t.bad : r.charging ? t.good : t.text;
            // Trailing is the panel's outer edge in both directions (an RTL format leads from the right).
            Text(r.value, g->medium, Box(valueX, y + 7, valueW, 18), level, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            if (r.percent >= 0) {  // a 28 x 4 level bar under the number
                const float bw = 28, bh = 4;
                D2D1_RECT_F track = Box(valueX + valueW - bw, y + 31, bw, bh);
                Fill(track, t.line, 2);
                float fill = bw * std::clamp(r.percent, 0, 100) / 100.0f;
                if (fill > 0) {
                    D2D1_RECT_F f = Box(valueX + valueW - bw, y + 31, std::max(fill, bh), bh);
                    Fill(f, level, 2);
                }
            }
            if (r.open) {
                D2D1_RECT_F c = Box(chevronX, y + (h - 12) / 2, 12, 12);
                Chevron(c.left, c.top, t.faint, false);
            }
            break;
        }
        case RowType::Check: {
            const float box = 16;
            D2D1_RECT_F b = Box(right - box, y + (h - box) / 2, box, box);
            Text(r.text, g->body, Box(x0, y, right - box - 12 - x0, h), text);
            float a = r.enabled ? 1.0f : 0.4f;
            if (r.on) {
                Fill(b, { t.live.r, t.live.g, t.live.b, a }, 5);
                Tick(b.left + 1, b.top + 1, 14, { t.bg.r, t.bg.g, t.bg.b, a });
            } else {
                g->brush->SetColor({ t.boxOff.r, t.boxOff.g, t.boxOff.b, a });
                g->rt->DrawRoundedRectangle({ { b.left + 0.75f, b.top + 0.75f, b.right - 0.75f, b.bottom - 0.75f }, 4.5f, 4.5f },
                                            g->brush, 1.5f);
            }
            break;
        }
        case RowType::Choice: {
            Text(r.text, g->body, Box(x0, y, right - (r.on ? 14 + 12 : 0) - x0, h), r.on ? t.text : text);  // room for the tick only when shown
            if (r.on) {
                D2D1_RECT_F b = Box(right - 14, y + (h - 14) / 2, 14, 14);
                Tick(b.left, b.top, 14, t.accentText);
            }
            break;
        }
        case RowType::Picker: {
            float vw = std::min(TextWidth(r.detail, g->body) + 1, 120.0f);
            float vx = chevronX - 6 - vw;
            Text(r.text, g->body, Box(x0, y, vx - 12 - x0, h), text);
            Text(r.detail, g->body, Box(vx, y, vw, h), r.enabled ? t.muted : t.faint, DWRITE_TEXT_ALIGNMENT_TRAILING);
            D2D1_RECT_F c = Box(chevronX, y + (h - 12) / 2, 12, 12);
            Chevron(c.left, c.top, r.enabled ? t.faint : Mix(t.bg, t.faint, 0.5f), false);
            break;
        }
        case RowType::Edit: {
            D2D1_RECT_F field = { kEdge, y + 6, kWidth - kEdge, y + h - 6 };
            Fill(field, t.field, 6);
            g->brush->SetColor(focused ? t.accentText : Rgb(t.edge));
            float w = focused ? 2.0f : Hair();
            g->rt->DrawRoundedRectangle({ { field.left + w / 2, field.top + w / 2, field.right - w / 2, field.bottom - w / 2 }, 6, 6 },
                                        g->brush, w);
            break;
        }
        case RowType::Action:
            if (button) {  // off-white with dark text (dark theme), near-black with light text (light theme)
                D2D1_RECT_F b = Box(kEdge, y + 4, kWidth - 2 * kEdge, h - 8);
                Fill(b, Mix(t.text, t.muted, 0.18f * WashAt(index)), 8);
                if (focused && g->keyboard) {
                    g->brush->SetColor(t.accentText);
                    g->rt->DrawRoundedRectangle({ { b.left - 2, b.top - 2, b.right + 2, b.bottom + 2 }, 10, 10 }, g->brush, 2.0f);
                }
                Text(r.text, g->medium, b, t.bg, DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }
            Text(r.text, g->body, Box(x0, y, right - x0, h), text);
            if (r.open) {
                D2D1_RECT_F c = Box(chevronX, y + (h - 12) / 2, 12, 12);
                Chevron(c.left, c.top, t.faint, false);
            }
            break;
    }
}

std::vector<FooterBox> FooterBoxes() {
    std::vector<FooterBox> out;
    const auto& f = Cur().footer;
    float x = kListX;
    for (size_t i = 0; i < f.size(); i++) {
        float w = TextWidth(f[i].text, g->medium) + 24;
        if (i + 1 == f.size() && f.size() > 1) out.push_back({ kWidth - kListX - w, w });  // the last one sits at the end
        else out.push_back({ x, w });
        x += w + 2;
    }
    return out;
}

void Paint() {
    if (!g->rt) return;
    const Theme& t = g->th;
    g->rt->BeginDraw();
    g->rt->SetTransform(D2D1::Matrix3x2F::Identity());
    g->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (g->params) g->rt->SetTextRenderingParams(g->params);
    g->rt->Clear(t.bg);

    // header: back button and title, then a hairline
    const Page& p = Cur();
    float titleX = kEdge;
    if (HasBack()) {
        D2D1_RECT_F b = Box(kListX, kTop + 3, 30, 30);
        float a = WashAt(kBackIndex);
        if (a > 0.001f) Fill(b, Mix(t.bg, t.hover, a), 8);
        Chevron(b.left + 9, b.top + 9, t.muted, true);
        titleX = kListX + 34;
    }
    float ruleY = Snap(kTop + kHeader) + Hair() / 2;
    g->brush->SetColor(t.line);
    g->rt->DrawLine({ kEdge, ruleY }, { kWidth - kEdge, ruleY }, g->brush, Hair());

    // A page that just opened slides in from the trailing side as it fades in (from the leading side after Back);
    // the frame, the back button and the rule stay put.
    float pe = 1;
    if (g->pageStart) pe = EaseOutQuart(std::min(1.0f, (GetTickCount64() - g->pageStart) / (float)kPageMs));
    const bool sliding = pe < 1 && g->layer;
    if (sliding) {
        float shift = (1 - pe) * kPageShift * g->pageDir * (g->rtl ? -1.0f : 1.0f);
        g->rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                               D2D1::IdentityMatrix(), pe),
                         g->layer);
        g->rt->SetTransform(D2D1::Matrix3x2F::Translation(shift, 0));
    }
    Text(p.title, g->title, Box(titleX, kTop, kWidth - kEdge - titleX, kHeader), t.text);

    // rows, clipped to the list and scrolled
    float top = ListTop(), listH = ListHeight();
    g->rt->PushAxisAlignedClip({ 0, top, kWidth, top + listH }, D2D1_ANTIALIAS_MODE_ALIASED);
    auto cells = Cells(p.rows);
    for (size_t i = 0; i < p.rows.size(); i++) {
        Cell c = cells[i];
        c.y += top - Top().scroll;
        if (c.y + c.h > top && c.y < top + listH) PaintRow(p.rows[i], (int)i, c, Top().focus == (int)i);
    }
    g->rt->PopAxisAlignedClip();
    if (MaxScroll() > 0) {  // a thin scroll indicator at the trailing edge
        float trackH = listH - 8, thumbH = std::max(24.0f, trackH * listH / ContentHeight());
        float thumbY = top + 4 + (trackH - thumbH) * (Top().scroll / MaxScroll());
        Fill(Box(kWidth - 4, thumbY, 2, thumbH), t.line, 1);
    }
    if (sliding) {
        g->rt->SetTransform(D2D1::Matrix3x2F::Identity());
        g->rt->PopLayer();
    }

    // footer buttons
    if (!p.footer.empty()) {
        float fy = g->height - kBottom - kFooterH;
        float lineY = Snap(fy) + Hair() / 2;
        g->brush->SetColor(t.line);
        g->rt->DrawLine({ kEdge, lineY }, { kWidth - kEdge, lineY }, g->brush, Hair());
        auto boxes = FooterBoxes();
        for (size_t i = 0; i < p.footer.size(); i++) {
            int index = (int)(p.rows.size() + i);
            D2D1_RECT_F b = Box(boxes[i].x, fy + (kFooterH - kButtonH) / 2 + 2, boxes[i].w, kButtonH);
            float a = WashAt(index);
            if (a > 0.001f) Fill(b, Mix(t.bg, t.hover, a), 8);
            if (Top().focus == index && g->keyboard) DrawFocus(b);
            Text(p.footer[i].text, g->medium, b, p.footer[i].enabled ? t.text : t.faint, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    if (g->rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        SafeRelease(g->layer);
        SafeRelease(g->brush);
        SafeRelease(g->rt);
    }
}

// ---- geometry, hit testing and focus ----------------------------------------------------------------

int HitTest(float x, float y) {
    if (g->rtl) x = kWidth - x;
    if (HasBack() && x >= kListX && x < kListX + 30 && y >= kTop + 3 && y < kTop + 33) return kBackIndex;
    if (!Cur().footer.empty() && y >= g->height - kBottom - kFooterH) {
        float fy = g->height - kBottom - kFooterH + (kFooterH - kButtonH) / 2 + 2;
        if (y < fy || y >= fy + kButtonH) return -1;
        auto boxes = FooterBoxes();
        for (size_t i = 0; i < boxes.size(); i++)
            if (x >= boxes[i].x && x < boxes[i].x + boxes[i].w) return (int)(Cur().rows.size() + i);
        return -1;
    }
    float top = ListTop();
    if (y < top || y >= top + ListHeight() || x < kListX || x >= kWidth - kListX) return -1;
    float ry = y - top + Top().scroll;
    auto cells = Cells(Cur().rows);
    for (size_t i = 0; i < cells.size(); i++) {
        const Cell& c = cells[i];
        if (x >= c.x && x < c.x + c.w && ry >= c.y && ry < c.y + c.h) return Focusable(Cur().rows[i]) ? (int)i : -1;
    }
    return -1;
}

void ScrollTo(float s) { Top().scroll = std::clamp(s, 0.0f, MaxScroll()); }

void RevealFocus() {
    int f = Top().focus;
    if (f < 0 || f >= (int)Cur().rows.size()) return;
    Cell c = Cells(Cur().rows)[f];
    float y = c.y - (Cur().rows[f].chip ? kChipGap : 0), h = c.h + (Cur().rows[f].chip ? 2 * kChipGap : 0);
    if (y < Top().scroll) ScrollTo(y);
    else if (y + h > Top().scroll + ListHeight()) ScrollTo(y + h - ListHeight());
}

// Places the panel by the click, inside the work area: above a bottom taskbar, below a top one, beside a side one.
void Place(bool lifted) {
    float s = Scale();
    int w = (int)std::ceil(kWidth * s), h = (int)std::ceil(g->height * s);
    int m = (int)std::round(kMargin * s);
    const RECT& wa = g->work;
    int x = g->anchor.x - w / 2, y = g->anchor.y - h / 2;
    int lift = lifted ? (int)std::round(kLift * s) : 0;
    switch (g->edge) {
        case Edge::Bottom: y = wa.bottom - m - h + lift; break;
        case Edge::Top: y = wa.top + m - lift; break;
        case Edge::Left: x = wa.left + m - lift; break;
        case Edge::Right: x = wa.right - m - w + lift; break;
    }
    x = std::clamp(x, (int)wa.left + m, std::max((int)wa.left + m, (int)wa.right - m - w));
    if (g->edge == Edge::Left || g->edge == Edge::Right)
        y = std::clamp(y, (int)wa.top + m, std::max((int)wa.top + m, (int)wa.bottom - m - h));
    SetWindowPos(g->wnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
}

void Measure() {
    float maxH = (g->work.bottom - g->work.top) / Scale() - 2 * kMargin;
    float want = ListTop() + PanelContentHeight() + kBottom + FooterHeight();
    g->height = std::min(want, std::max(maxH, 160.0f));
    ScrollTo(Top().scroll);
}

void SyncEdit();

void Relayout() {
    Measure();
    Place(false);
    SyncEdit();
    InvalidateRect(g->wnd, nullptr, FALSE);
}

int FirstFocusable(int from, int step) {
    int n = Count();
    for (int i = from; i >= 0 && i < n; i += step)
        if (Focusable(*RowAt(i))) return i;
    return -1;
}

void SetFocusIndex(int i) {
    Top().focus = i;
    RevealFocus();
    SyncEdit();
    InvalidateRect(g->wnd, nullptr, FALSE);
}

void MoveFocus(int step, bool wrap) {
    int n = Count();
    if (!n) return;
    int cur = Top().focus;
    int start = cur < 0 ? (step > 0 ? 0 : n - 1) : cur + step;
    int next = FirstFocusable(start, step);
    if (next < 0 && wrap) next = FirstFocusable(step > 0 ? 0 : n - 1, step);
    if (next >= 0) SetFocusIndex(next);
}

// ---- the rename field (a native edit control inside the panel) --------------------------------------

int EditRow() {
    for (size_t i = 0; i < Cur().rows.size(); i++)
        if (Cur().rows[i].type == RowType::Edit) return (int)i;
    return -1;
}

void Back();
void Submit();

LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) { Submit(); return 0; }
        if (wp == VK_ESCAPE) { Back(); return 0; }
        if (wp == VK_TAB || wp == VK_DOWN || wp == VK_UP) {
            g->keyboard = true;
            SetFocus(g->wnd);
            MoveFocus(wp == VK_UP || (wp == VK_TAB && GetKeyState(VK_SHIFT) < 0) ? -1 : 1, wp == VK_TAB);
            return 0;
        }
    }
    if (msg == WM_CHAR && (wp == L'\r' || wp == 27 || wp == L'\t')) return 0;  // no beep
    return DefSubclassProc(h, msg, wp, lp);
}

void DestroyEdit() {
    if (g->edit) DestroyWindow(g->edit);
    g->edit = nullptr;
}

// Creates, places or removes the edit control to match the page, and gives it the keyboard when focused.
void SyncEdit() {
    int row = EditRow();
    if (row < 0) {
        if (g->edit) {
            DestroyEdit();
            SetFocus(g->wnd);
        }
        return;
    }
    float s = Scale();
    const Row& r = Cur().rows[row];
    float y = ListTop() + RowTop(row) - Top().scroll;
    float lineH = 20;
    int x = (int)std::round((kEdge + 10) * s), w = (int)std::round((kWidth - 2 * kEdge - 20) * s);
    int top = (int)std::round((y + (kEditH - lineH) / 2) * s), hh = (int)std::round(lineH * s);
    if (!g->edit) {
        if (!g->gdiGeist) {
            const void* data = nullptr;
            DWORD size = 0, count = 0;
            if (GeistResource(data, size)) g->gdiGeist = AddFontMemResourceEx(const_cast<void*>(data), size, nullptr, &count);
        }
        if (!g->editFont)
            g->editFont = CreateFontW(-(int)std::round(13 * s), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                      CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, g->gdiGeist ? L"Geist" : L"Segoe UI");
        g->edit = CreateWindowExW(0, L"EDIT", r.text.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | (g->rtl ? ES_RIGHT : 0), x, top, w,
                                  hh, g->wnd, nullptr, g->inst, nullptr);
        if (!g->edit) return;
        SendMessageW(g->edit, WM_SETFONT, (WPARAM)g->editFont, FALSE);
        SendMessageW(g->edit, EM_SETLIMITTEXT, r.maxLength, 0);
        SendMessageW(g->edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        SetWindowSubclass(g->edit, EditProc, 1, 0);
        SendMessageW(g->edit, EM_SETSEL, 0, -1);
        if (Top().focus < 0) Top().focus = row;
    } else {
        SetWindowPos(g->edit, nullptr, x, top, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (Top().focus == row && GetFocus() != g->edit) SetFocus(g->edit);
}

std::wstring EditText() {
    if (!g->edit) return L"";
    int n = GetWindowTextLengthW(g->edit);
    std::wstring s(n + 1, L'\0');
    GetWindowTextW(g->edit, s.data(), n + 1);
    s.resize(n);
    return s;
}

// ---- pages ------------------------------------------------------------------------------------------

void StartAnim();
void Tick();
// A page change slides in (dir 1: opened, -1: went back); at once when Windows animations are off.
void StartPage(int dir) {
    g->pageDir = dir;
    g->pageStart = g->animate ? GetTickCount64() : 0;
    StartAnim();
}

void ResetWash() { g->wash.assign(Count() + 2, 0.0f); }

void Push(const Builder& b) {
    if (!b) return;
    PageState ps;
    ps.build = b;
    Load(ps);
    DestroyEdit();
    g->stack.push_back(std::move(ps));
    if (g->keyboard) Top().focus = FirstFocusable(0, 1);
    g->hover = g->pressed = -1;
    ResetWash();
    Relayout();
    StartPage(1);
}

void Rebuild() {
    if (!g || g->stack.empty()) return;
    Load(Top());
    while (Cur().gone && HasBack()) {
        g->stack.pop_back();
        Load(Top());
    }
    if (Top().focus >= Count()) Top().focus = FirstFocusable(Count() - 1, -1);
    if (Top().focus >= 0 && !Focusable(*RowAt(Top().focus))) Top().focus = FirstFocusable(Top().focus, 1);
    if ((int)g->wash.size() != Count() + 2) ResetWash();
    Relayout();
}

void Back() {
    if (!HasBack()) {
        Close();
        return;
    }
    DestroyEdit();
    SetFocus(g->wnd);
    g->stack.pop_back();
    g->hover = g->pressed = -1;
    ResetWash();
    Rebuild();
    if (g) StartPage(-1);
}

void Submit() {
    int row = EditRow();
    if (row < 0) return;
    auto commit = Cur().rows[row].commit;
    if (commit && commit(EditText())) Back();
    else if (g->edit) {
        SetFocus(g->edit);
        MessageBeep(MB_OK);
    }
}

// Shows tab i of the page; the focus stays on the tabs when the keyboard chose it.
void SelectTab(int i) {
    int row = TabsRow();
    if (row < 0) return;
    int n = (int)Cur().rows[row].options.size();
    if (n <= 0) return;
    i = (i % n + n) % n;
    if (i == Top().tab) return;
    g->tabFrom = Top().tab;
    g->tabStart = g->animate ? GetTickCount64() : 0;
    Top().tab = i;
    Filter(Top());
    Top().scroll = 0;
    Top().focus = g->keyboard ? TabsRow() : -1;
    g->hover = g->pressed = -1;
    ResetWash();
    Relayout();
    StartAnim();
}

// Which segment of the Tabs row `row` a point (DIPs, client) falls in, or -1.
int SegmentAt(int row, float x, float y) {
    if (row < 0 || row >= (int)Cur().rows.size() || Cur().rows[row].type != RowType::Tabs) return -1;
    if (g->rtl) x = kWidth - x;
    float top = ListTop() + RowTop(row) - Top().scroll;
    const Row& r = Cur().rows[row];
    for (int i = 0; i < (int)r.options.size(); i++) {
        D2D1_RECT_F b = Segment(r, i, top);
        if (x >= b.left && x < b.right && y >= b.top - 4 && y < b.bottom + 4) return i;
    }
    return -1;
}

void Activate(int index) {
    if (index == kBackIndex) {
        Back();
        return;
    }
    Row* row = RowAt(index);
    if (!row || !Focusable(*row)) return;
    Row r = *row;  // the action may rebuild the page under us
    if (r.type == RowType::Edit) {
        SetFocusIndex(index);
        return;
    }
    if (r.submit) {
        Submit();
        return;
    }
    if (r.act) {
        if (r.closes) {
            Close();
            r.act();
            return;
        }
        g->inAct = true;
        r.act();
        if (!g) return;
        g->inAct = false;
        if (g->closeAfterAct) {
            Close();
            return;
        }
        if (r.back) Back();
        else Rebuild();
        return;
    }
    if (r.open) Push(r.open);
}

// ---- animation --------------------------------------------------------------------------------------

// Runs the hover, page and tab motion; with Windows animations off, one Tick() jumps straight to the end state
// (only repainting there left the hover wash at nothing: no row ever highlighted, Zek 12 Dec 2026).
void StartAnim() {
    if (g->animate) SetTimer(g->wnd, kAnimTimer, 15, nullptr);
    else Tick();
}

void Tick() {
    ULONGLONG now = GetTickCount64();
    float dt = (float)(now - g->lastTick);
    g->lastTick = now;
    bool busy = false;
    for (size_t i = 0; i < g->wash.size(); i++) {
        if (i == 1) continue;  // hit -1: nothing
        float target = (int)i - 2 == g->hover ? 1.0f : 0.0f;
        float& v = g->wash[i];
        if (!g->animate) v = target;
        else if (v < target) v = std::min(target, v + dt / kHoverMs);
        else if (v > target) v = std::max(target, v - dt / kHoverMs);
        busy |= v != target;
    }
    if (g->opening) {
        float t = std::min(1.0f, (now - g->openStart) / (float)kOpenMs);
        float e = EaseOutQuart(t);
        SetLayeredWindowAttributes(g->wnd, 0, (BYTE)std::round(255 * e), LWA_ALPHA);
        float s = Scale();
        Place(false);
        RECT target;
        GetWindowRect(g->wnd, &target);
        int lift = (int)std::round(kLift * s * (1 - e));
        int dx = 0, dy = 0;
        switch (g->edge) {
            case Edge::Bottom: dy = lift; break;
            case Edge::Top: dy = -lift; break;
            case Edge::Left: dx = -lift; break;
            case Edge::Right: dx = lift; break;
        }
        SetWindowPos(g->wnd, nullptr, target.left + dx, target.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (t >= 1) {
            g->opening = false;
            SetWindowLongPtrW(g->wnd, GWL_EXSTYLE, GetWindowLongPtrW(g->wnd, GWL_EXSTYLE) & ~WS_EX_LAYERED);
            RedrawWindow(g->wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
        } else {
            busy = true;
        }
    }
    if (g->pageStart && now - g->pageStart >= kPageMs) g->pageStart = 0;
    if (g->tabStart && now - g->tabStart >= kTabMs) g->tabStart = 0;
    busy |= g->pageStart != 0 || g->tabStart != 0;
    if (!busy) KillTimer(g->wnd, kAnimTimer);
    InvalidateRect(g->wnd, nullptr, FALSE);
}

void SetHover(int h) {
    if (h == g->hover) return;
    g->hover = h;
    g->lastTick = GetTickCount64();
    StartAnim();
}

// ---- window -----------------------------------------------------------------------------------------

bool EnsureTarget() {
    if (g->rt) return true;
    RECT rc;
    GetClientRect(g->wnd, &rc);
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), g->dpi, g->dpi);
    if (FAILED(g->d2d->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(g->wnd, D2D1::SizeU(rc.right, rc.bottom)),
                                              &g->rt)))
        return false;
    g->rt->CreateSolidColorBrush(g->th.text, &g->brush);
    g->rt->CreateLayer(&g->layer);  // for a page sliding in; without it pages change at once
    return g->brush != nullptr;
}

void ApplyFrame() {
    using SetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static auto set = dwm ? (SetAttr)GetProcAddress(dwm, "DwmSetWindowAttribute") : nullptr;
    if (!set) return;
    DWORD round = 2;  // DWMWCP_ROUND
    BOOL dark = !g->th.light;
    COLORREF edge = RGB((g->th.edge >> 16) & 0xFF, (g->th.edge >> 8) & 0xFF, g->th.edge & 0xFF);
    set(g->wnd, 33, &round, sizeof(round));  // DWMWA_WINDOW_CORNER_PREFERENCE
    set(g->wnd, 20, &dark, sizeof(dark));    // DWMWA_USE_IMMERSIVE_DARK_MODE
    set(g->wnd, 34, &edge, sizeof(edge));    // DWMWA_BORDER_COLOR
}

void OnKey(WPARAM vk, LPARAM lp) {
    bool repeat = (lp & (1 << 30)) != 0;
    bool forward = g->rtl ? vk == VK_LEFT : vk == VK_RIGHT;
    bool backward = g->rtl ? vk == VK_RIGHT : vk == VK_LEFT;
    Row* focused = RowAt(Top().focus);
    if (focused && focused->type == RowType::Tabs && (forward || backward)) {  // arrows pick a tab here, not Back
        g->keyboard = true;
        SelectTab(Top().tab + (forward ? 1 : -1));
        InvalidateRect(g->wnd, nullptr, FALSE);
        return;
    }
    // In a grid the arrows move between cells; Left from the first column still goes back.
    int gridFirst = 0, gridEnd = 0;
    int cols = GridRun(Top().focus, gridFirst, gridEnd);
    if (cols > 1 && (vk == VK_UP || vk == VK_DOWN || forward || backward)) {
        int f = Top().focus, col = (f - gridFirst) % cols, next = -1, dir = 1;
        bool handled = true;
        if (forward && col < cols - 1 && f + 1 < gridEnd) next = f + 1;
        else if (backward && col > 0) next = f - 1, dir = -1;
        else if (vk == VK_DOWN) next = f + cols < gridEnd ? f + cols : FirstFocusable(gridEnd, 1);
        else if (vk == VK_UP) next = f - cols >= gridFirst ? f - cols : FirstFocusable(gridFirst - 1, -1), dir = -1;
        else handled = false;
        if (handled) {
            g->keyboard = true;
            if (next >= 0 && !Focusable(*RowAt(next))) next = FirstFocusable(next, dir);
            if (next >= 0) SetFocusIndex(next);
            InvalidateRect(g->wnd, nullptr, FALSE);
            return;
        }
    }
    if (vk == VK_TAB && GetKeyState(VK_CONTROL) < 0 && TabsRow() >= 0) {
        g->keyboard = true;
        SelectTab(Top().tab + (GetKeyState(VK_SHIFT) < 0 ? -1 : 1));
        InvalidateRect(g->wnd, nullptr, FALSE);
        return;
    }
    switch (vk) {
        case VK_DOWN: g->keyboard = true; MoveFocus(1, false); break;
        case VK_UP: g->keyboard = true; MoveFocus(-1, false); break;
        case VK_TAB: g->keyboard = true; MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1, true); break;
        case VK_HOME: g->keyboard = true; SetFocusIndex(FirstFocusable(0, 1)); break;
        case VK_END: g->keyboard = true; SetFocusIndex(FirstFocusable(Count() - 1, -1)); break;
        case VK_PRIOR: ScrollTo(Top().scroll - ListHeight()); InvalidateRect(g->wnd, nullptr, FALSE); break;
        case VK_NEXT: ScrollTo(Top().scroll + ListHeight()); InvalidateRect(g->wnd, nullptr, FALSE); break;
        case VK_RETURN:
        case VK_SPACE:
            if (repeat) break;
            g->keyboard = true;
            if (Top().focus >= 0) Activate(Top().focus);
            else MoveFocus(1, false);
            break;
        case VK_ESCAPE: Back(); break;
        case VK_BACK: if (HasBack()) Back(); break;
        default:
            if (forward && !repeat) {
                Row* r = RowAt(Top().focus);
                if (r && r->open && r->enabled) Activate(Top().focus);
            } else if (backward && HasBack()) {
                Back();
            }
            break;  // letters and everything else do nothing
    }
    if (g && g->keyboard) InvalidateRect(g->wnd, nullptr, FALSE);
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g || h != g->wnd) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(h, &ps);
            if (EnsureTarget()) Paint();
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            if (g->rt) g->rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
            return 0;
        case WM_DPICHANGED: {
            g->dpi = (float)HIWORD(wp);
            if (g->rt) g->rt->SetDpi(g->dpi, g->dpi);
            if (g->editFont) {
                DestroyEdit();
                DeleteObject(g->editFont);
                g->editFont = nullptr;
            }
            Relayout();
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!g->tracking) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 };
                g->tracking = TrackMouseEvent(&tme);
            }
            float s = Scale(), x = GET_X_LPARAM(lp) / s, y = GET_Y_LPARAM(lp) / s;
            int hit = HitTest(x, y), seg = SegmentAt(hit, x, y);
            if (seg != g->hoverSegment) {
                g->hoverSegment = seg;
                InvalidateRect(h, nullptr, FALSE);
            }
            SetHover(hit);
            return 0;
        }
        case WM_MOUSELEAVE:
            g->tracking = false;
            SetHover(-1);
            return 0;
        case WM_LBUTTONDOWN: {
            float s = Scale();
            g->pressed = HitTest(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
            SetCapture(h);
            return 0;
        }
        case WM_LBUTTONUP: {
            ReleaseCapture();
            float s = Scale();
            int hit = HitTest(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
            int pressed = g->pressed;
            g->pressed = -1;
            g->keyboard = false;
            int seg = SegmentAt(hit, GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
            if (hit == pressed && seg >= 0) {
                SelectTab(seg);
            } else if (hit == pressed && (hit >= 0 || hit == kBackIndex)) {
                if (hit >= 0 && hit < (int)Cur().rows.size() && Cur().rows[hit].type != RowType::Edit) Top().focus = hit;
                Activate(hit);
            }
            if (g) InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL:
            ScrollTo(Top().scroll - GET_WHEEL_DELTA_WPARAM(wp) / 120.0f * kRowH);
            SyncEdit();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (msg == WM_SYSKEYDOWN && wp == VK_F4) {
                Close();
                return 0;
            }
            OnKey(wp, lp);
            return 0;
        case WM_CHAR:
        case WM_SYSCHAR:
        case WM_SYSKEYUP:
            return 0;  // typed letters never act (and Alt+letter does not beep)
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                g_closedAt = GetTickCount64();
                PostMessageW(h, WM_CLOSE, 0, 0);
            }
            return 0;
        case WM_CLOSE:
            if (g->inAct) g->closeAfterAct = true;
            else Close();
            return 0;
        case WM_TIMER:
            if (wp == kAnimTimer) Tick();
            return 0;
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            const Theme& t = g->th;
            auto cr = [](D2D1_COLOR_F c) { return RGB((BYTE)(c.r * 255), (BYTE)(c.g * 255), (BYTE)(c.b * 255)); };
            SetTextColor(dc, cr(t.text));
            SetBkColor(dc, cr(t.field));
            if (!g->editBrush) g->editBrush = CreateSolidBrush(cr(t.field));
            return (LRESULT)g->editBrush;
        }
        case WM_MOUSEACTIVATE: return MA_ACTIVATE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

const wchar_t kClass[] = L"BatteryHubPanel";

bool Open(HINSTANCE inst, HWND owner, POINT anchor, bool light, bool rtl, const Builder& home) {
    g = new State();
    g->inst = inst;
    g->owner = owner;
    g->rtl = rtl;
    g->anchor = anchor;
    g->th = MakeTheme(light);
    BOOL anim = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    g->animate = anim != FALSE;

    using CreateFactoryFn = HRESULT(WINAPI*)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
    g->d2dLib = LoadLibraryExW(L"d2d1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto create = g->d2dLib ? (CreateFactoryFn)GetProcAddress(g->d2dLib, "D2D1CreateFactory") : nullptr;
    if (!create || FAILED(create(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, reinterpret_cast<void**>(&g->d2d))) ||
        !MakeText())
        return false;
    D2D1_STROKE_STYLE_PROPERTIES sp{};
    sp.startCap = sp.endCap = D2D1_CAP_STYLE_ROUND;
    sp.lineJoin = D2D1_LINE_JOIN_ROUND;
    g->d2d->CreateStrokeStyle(sp, nullptr, 0, &g->round);

    // The monitor and the side of it the taskbar is on decide where the panel goes.
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &mi);
    g->work = mi.rcWork;
    const RECT &mr = mi.rcMonitor, &wa = mi.rcWork;
    if (wa.bottom < mr.bottom && anchor.y >= wa.bottom - 1) g->edge = Edge::Bottom;
    else if (wa.top > mr.top && anchor.y < wa.top + 1) g->edge = Edge::Top;
    else if (wa.left > mr.left && anchor.x < wa.left + 1) g->edge = Edge::Left;
    else if (wa.right < mr.right && anchor.x >= wa.right - 1) g->edge = Edge::Right;
    else g->edge = Edge::Bottom;

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        registered = RegisterClassExW(&wc) != 0;
    }
    DWORD ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (g->animate ? WS_EX_LAYERED : 0);
    g->wnd = CreateWindowExW(ex, kClass, L"BatteryHub", WS_POPUP | WS_CLIPCHILDREN, anchor.x, anchor.y, 1, 1, owner, nullptr, inst,
                             nullptr);
    if (!g->wnd) return false;
    g->dpi = (float)GetDpiForWindow(g->wnd);
    if (g->animate) SetLayeredWindowAttributes(g->wnd, 0, 0, LWA_ALPHA);
    ApplyFrame();

    PageState ps;
    ps.build = home;
    Load(ps);
    g->stack.push_back(std::move(ps));
    ResetWash();
    Measure();
    Place(g->animate);
    ShowWindow(g->wnd, SW_SHOWNORMAL);
    SetForegroundWindow(g->wnd);
    SetFocus(g->wnd);
    SyncEdit();
    if (g->animate) {
        g->opening = true;
        g->openStart = g->lastTick = GetTickCount64();
        StartAnim();
    }
    return true;
}

void Free() {
    if (!g) return;
    State* s = g;
    if (s->wnd) {
        KillTimer(s->wnd, kAnimTimer);
        if (s->edit) DestroyWindow(s->edit);
        HWND w = s->wnd;
        s->wnd = nullptr;
        DestroyWindow(w);
    }
    for (auto*& geo : s->glyphs) SafeRelease(geo);
    SafeRelease(s->layer);
    SafeRelease(s->brush);
    SafeRelease(s->rt);
    SafeRelease(s->round);
    SafeRelease(s->d2d);
    FreeText();
    if (s->editFont) DeleteObject(s->editFont);
    if (s->editBrush) DeleteObject(s->editBrush);
    if (s->gdiGeist) RemoveFontMemResourceEx(s->gdiGeist);
    if (s->d2dLib) FreeLibrary(s->d2dLib);
    g = nullptr;
    delete s;
}

}  // namespace

void Toggle(HINSTANCE inst, HWND owner, POINT anchor, bool light, bool rtl, Builder home) {
    if (g) {
        Close();
        return;
    }
    if (GetTickCount64() - g_closedAt < kReopenMs) return;  // this click is the one that closed the panel
    if (!Open(inst, owner, anchor, light, rtl, home)) Free();
}

void Refresh() {
    if (g && !g->inAct) Rebuild();
}

void SetLight(bool light) {
    if (!g) return;
    g->th = MakeTheme(light);
    if (g->editBrush) DeleteObject(g->editBrush);
    g->editBrush = nullptr;
    ApplyFrame();
    InvalidateRect(g->wnd, nullptr, FALSE);
    if (g->edit) InvalidateRect(g->edit, nullptr, TRUE);
}

bool Visible() { return g != nullptr; }

void Close() {
    Free();
}

}  // namespace flyout
