// gui_widgets.h -- Declarative retained-layout UI scene (Paint + HitTest)
//
// Core architectural guarantee:
//   Every visible widget on screen is emitted into a flat Scene by ONE layout
//   builder per page. Both WM_PAINT and mouse HitTest traverse the EXACT same
//   Scene items. Therefore:
//     * Page 0 (Parameters) controls CANNOT appear on Page 1 (Status).
//     * Collapsed sections emit zero children -> zero whitespace, zero ghost hits.
//     * All SliderRows share identical 4-column coordinates computed from Theme.
//     * All rendering is double-buffered and viewport-clipped -> zero flicker,
//       and scrolled content never paints over the header, nav bar, or footer.
#pragma once
#include "gui_theme.h"
namespace gui {
enum ItemKind {
    kItemNone = 0,
    kItemDivider,
    kItemHeaderBar,     // Title + Settings / Pin / Close
    kItemMasterBar,     // Enable DLSSNR + Switch + Status subtitle
    kItemNavBar,        // [ Params | Status ]   [ Compare ↗ ]
    kItemSectionCap,    // Section title + optional right text button ("恢复本层")
    kItemStepperRow,    // Label + [ - ] N [ + ]
    kItemLayerChips,    // Label + [ L1 ] [ L2 ] ...
    kItemStyleBar,      // 4 equal-width style preset buttons across full width
    kItemSliderRow,     // 4-col grid: Label | Slider (with default tick) | Value | Reset
    kItemCheckRow,      // [x] Label
    kItemCollapsible,   // ▸/▾ Title          Summary (whole row clickable)
    kItemDropdownRow,   // Label + [ Selected Text   v ]
    kItemActionBar,     // Left btn ("恢复全部默认") + Right btn ("更多操作 v")
    kItemNoteLine,      // Secondary dim hint line
    kItemKvRow,         // Key (left, dim)           Value (right, primary/colored)
    kItemMetricGrid,    // 2x2 real-time performance cards
    kItemLatencyChart,  // 30-second inference latency plot (real samples only)
    kItemStatusBar,     // Fixed footer: dot + state    model · layers · scale · ms + [Compact/Full]
    kItemCompactHeader, // Merged 1-row compact header: dot + DLSSNR + Switch + Pin + Close
    kItemCompactLayers, // Compact 1-row: [L1][L2][L3] ... [-][+]
    kItemCompactSlider, // Filled drag-bar slider with split-color inverted text + mini Reset
};
enum HitPart {
    kHitNone = 0,
    kHitMain,       // Primary target (button, toggle, checkbox, collapsible, dropdown)
    kHitSub0,       // Sub-target 0..7 (tabs, style buttons, layer chips, minus, track)
    kHitSub1,
    kHitSub2,
    kHitSub3,
    kHitSub4,
    kHitSub5,
    kHitSub6,
    kHitSub7,
    kHitValue,      // Slider numeric readout (click for exact input)
    kHitReset,      // Slider reset icon (RotateCcw)
};
struct HitResult {
    int     id   = 0;
    HitPart part = kHitNone;
    int     idx  = -1; // item index in Scene
};
inline bool operator==(const HitResult& a, const HitResult& b) {
    return a.id == b.id && a.part == b.part;
}
inline bool operator!=(const HitResult& a, const HitResult& b) { return !(a == b); }
struct Item {
    ItemKind kind     = kItemNone;
    int      id       = 0;
    RECT     rc       = {};
    bool     enabled  = true;
    bool     checked  = false;
    bool     active   = false;
    bool     fixed    = false; // true = header/nav/footer (never scrolled)
    // Numeric / slider / stepper / selection fields
    int      val      = 0;
    int      minVal   = 0;
    int      maxVal   = 100;
    int      defVal   = 100;
    int      step     = 1;
    int      count    = 0;
    int      selected = -1;
    COLORREF accent   = kClrText;
    // Sub-rectangles computed once during layout and reused by Paint + HitTest
    RECT     rcA      = {};    // track / minus / left-btn / switch
    RECT     rcB      = {};    // value / plus  / right-btn / settings
    RECT     rcC      = {};    // reset / pin   / compare
    RECT     rcD      = {};    // close
    RECT     rcSub[8] = {};    // style buttons / layer chips / metric cards
    // Text payload
    wchar_t  text[96]    = L"";
    wchar_t  subText[128]= L"";
    wchar_t  rightTxt[96]= L"";
    wchar_t  labels[4][32] = {};
    wchar_t  units[4][12]  = {};
    // Chart pointer (non-owning; points into panel state history buffer)
    const float* hist      = nullptr;
    int          histHead  = 0;
    int          histCount = 0;
    float        targetMs  = 0.0f; // video single-frame time budget (red reference line)
};
static const int kMaxSceneItems = 96;
struct Scene {
    Item items[kMaxSceneItems];
    int  count      = 0;
    int  clientW    = 420;
    int  clientH    = 600;
    int  panelX0    = 0;   // left X of control panel pane (0 normally, >0 when compare pane open)
    int  contentTop = 0;
    int  footerTop  = 0;
    int  contentH   = 0;
    int  scrollY    = 0;
    int  maxScroll  = 0;
    void Clear(int w, int h) {
        count = 0;
        clientW = w;
        clientH = h;
        panelX0 = 0;
    }
    Item* Push(ItemKind kind, int id, const RECT& rc, bool fixed = false) {
        if (count >= kMaxSceneItems) return nullptr;
        Item& it = items[count++];
        it = Item{};
        it.kind  = kind;
        it.id    = id;
        it.rc    = rc;
        it.fixed = fixed;
        return &it;
    }
    Item* AddDivider(int x0, int x1, int& y, int padBefore, int padAfter, bool fixed = false) {
        y += padBefore;
        Item* it = Push(kItemDivider, 0, RECT{ x0, y, x1, y + 1 }, fixed);
        y += 1 + padAfter;
        return it;
    }
    Item* AddSectionCap(int id, int x0, int x1, int& y, const Theme& th,
                        const wchar_t* title, const wchar_t* rightBtn = nullptr) {
        Item* it = Push(kItemSectionCap, id, RECT{ x0, y, x1, y + th.secH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, title ? title : L"", _TRUNCATE);
        if (rightBtn && rightBtn[0]) {
            wcsncpy_s(it->rightTxt, rightBtn, _TRUNCATE);
            HDC dc = CreateCompatibleDC(nullptr);
            int bw = Theme::TextW(dc, th.fSmall, rightBtn) + th.Dip(12);
            if (dc) DeleteDC(dc);
            it->rcA = RECT{ x1 - bw, y, x1, y + th.secH };
        }
        y += th.secH + th.gapSm;
        return it;
    }
    Item* AddStepperRow(int id, int x0, int x1, int& y, const Theme& th,
                        const wchar_t* label, int val, int minV, int maxV) {
        Item* it = Push(kItemStepperRow, id, RECT{ x0, y, x1, y + th.ctlH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, label, _TRUNCATE);
        it->val = val; it->minVal = minV; it->maxVal = maxV;
        const int btnW = th.Dip(28);
        const int numW = th.Dip(30);
        const int totalW = btnW * 2 + numW;
        const int sx = x1 - totalW;
        it->rcA = RECT{ sx, y, sx + btnW, y + th.ctlH };                       // minus
        it->rcC = RECT{ sx + btnW, y, sx + btnW + numW, y + th.ctlH };         // count text
        it->rcB = RECT{ sx + btnW + numW, y, x1, y + th.ctlH };                // plus
        y += th.ctlH + th.gapMd;
        return it;
    }
    Item* AddLayerChipsRow(int id, int x0, int x1, int& y, const Theme& th,
                           const wchar_t* label, int layerCount, int selectedLayer) {
        Item* it = Push(kItemLayerChips, id, RECT{ x0, y, x1, y + th.ctlH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, label, _TRUNCATE);
        it->count = ClampI(layerCount, 1, 8);
        it->selected = ClampI(selectedLayer, 0, it->count - 1);
        const int maxAvail = MaxI(th.Dip(90), (x1 - x0) - th.lblW - th.gapMd);
        int chipW = th.Dip(34);
        int total = it->count * chipW + (it->count - 1) * th.gapSm;
        if (total > maxAvail) {
            chipW = MaxI(th.Dip(24), (maxAvail - (it->count - 1) * th.gapSm) / it->count);
            total = it->count * chipW + (it->count - 1) * th.gapSm;
        }
        int cx = x1 - total;
        for (int i = 0; i < it->count; ++i) {
            it->rcSub[i] = RECT{ cx, y, cx + chipW, y + th.ctlH };
            cx += chipW + th.gapSm;
        }
        y += th.ctlH + th.gapMd;
        return it;
    }
    Item* AddStyleBar(int id, int x0, int x1, int& y, const Theme& th,
                      const wchar_t* const names[4], int selected, bool isCustom) {
        Item* it = Push(kItemStyleBar, id, RECT{ x0, y, x1, y + th.ctlH });
        if (!it) return nullptr;
        it->count = 4;
        it->selected = selected;
        it->active = isCustom; // true if parameters deviate from default style preset
        const int avail = MaxI(80, x1 - x0);
        const int w = (avail - 3 * th.gapSm) / 4;
        for (int i = 0; i < 4; ++i) {
            wcsncpy_s(it->labels[i], names[i], _TRUNCATE);
            int lx = x0 + i * (w + th.gapSm);
            int rx = (i == 3) ? x1 : (lx + w);
            it->rcSub[i] = RECT{ lx, y, rx, y + th.ctlH };
        }
        y += th.ctlH + th.gapMd;
        return it;
    }
    // Strict 4-column grid: Label (fixed) | Track (flex) | Value (fixed) | Reset (fixed)
    Item* AddSliderRow(int id, int x0, int x1, int& y, const Theme& th,
                       const wchar_t* label, int val, int minV, int maxV, int defV,
                       int step, const wchar_t* valueText, bool enabled = true) {
        Item* it = Push(kItemSliderRow, id, RECT{ x0, y, x1, y + th.rowH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, label, _TRUNCATE);
        wcsncpy_s(it->rightTxt, valueText, _TRUNCATE);
        it->val = val; it->minVal = minV; it->maxVal = maxV;
        it->defVal = defV; it->step = MaxI(1, step);
        it->enabled = enabled;
        const int xTrack = x0 + th.lblW + th.gapMd;
        const int xReset = x1 - th.rstW;
        const int xVal   = xReset - th.gapMd - th.valW;
        const int trackR = MaxI(xTrack + th.Dip(48), xVal - th.gapMd);
        it->rcA = RECT{ xTrack, y, trackR, y + th.rowH };
        it->rcB = RECT{ xVal,   y, xVal + th.valW, y + th.rowH };
        it->rcC = RECT{ xReset, y, x1, y + th.rowH };
        y += th.rowH;
        return it;
    }
    Item* AddCheckRow(int id, int x0, int x1, int& y, const Theme& th,
                      const wchar_t* label, bool checked, bool enabled = true) {
        Item* it = Push(kItemCheckRow, id, RECT{ x0, y, x1, y + th.ctlH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, label, _TRUNCATE);
        it->checked = checked;
        it->enabled = enabled;
        y += th.ctlH + th.gapSm;
        return it;
    }
    Item* AddCollapsible(int id, int x0, int x1, int& y, const Theme& th,
                         const wchar_t* title, const wchar_t* summary, bool open) {
        Item* it = Push(kItemCollapsible, id, RECT{ x0, y, x1, y + th.collH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, title, _TRUNCATE);
        wcsncpy_s(it->rightTxt, summary ? summary : L"", _TRUNCATE);
        it->checked = open;
        y += th.collH + (open ? th.gapSm : 0);
        return it;
    }
    Item* AddDropdownRow(int id, int x0, int x1, int& y, const Theme& th,
                         const wchar_t* label, const wchar_t* valueTxt, bool enabled = true) {
        Item* it = Push(kItemDropdownRow, id, RECT{ x0, y, x1, y + th.ctlH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, label, _TRUNCATE);
        wcsncpy_s(it->rightTxt, valueTxt ? valueTxt : L"", _TRUNCATE);
        it->enabled = enabled;
        const int xBox = x0 + th.lblW + th.gapMd;
        it->rcA = RECT{ xBox, y, x1, y + th.ctlH };
        y += th.ctlH + th.gapMd;
        return it;
    }
    Item* AddNoteLine(int x0, int x1, int& y, const Theme& th, const wchar_t* text) {
        Item* it = Push(kItemNoteLine, 0, RECT{ x0, y, x1, y + th.smallLineH + th.gapSm });
        if (!it) return nullptr;
        wcsncpy_s(it->text, text ? text : L"", _TRUNCATE);
        y += th.smallLineH + th.gapMd;
        return it;
    }
    Item* AddActionBar(int id, int x0, int x1, int& y, const Theme& th,
                       const wchar_t* leftTxt, const wchar_t* rightTxt, bool confirmActive) {
        Item* it = Push(kItemActionBar, id, RECT{ x0, y, x1, y + th.ctlH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, leftTxt, _TRUNCATE);
        wcsncpy_s(it->rightTxt, rightTxt, _TRUNCATE);
        it->active = confirmActive;
        HDC dc = CreateCompatibleDC(nullptr);
        int lw = MaxI(th.Dip(104), Theme::TextW(dc, th.fSmall, leftTxt) + th.Dip(24));
        int rw = MaxI(th.Dip(84),  Theme::TextW(dc, th.fSmall, rightTxt) + th.Dip(24));
        if (dc) DeleteDC(dc);
        it->rcA = RECT{ x0, y, x0 + lw, y + th.ctlH };
        it->rcB = RECT{ x1 - rw, y, x1, y + th.ctlH };
        y += th.ctlH;
        return it;
    }
    Item* AddKvRow(int x0, int x1, int& y, const Theme& th,
                   const wchar_t* k, const wchar_t* v, COLORREF valColor = CLR_INVALID) {
        const int h = th.lineH + th.gapSm;
        Item* it = Push(kItemKvRow, 0, RECT{ x0, y, x1, y + h });
        if (!it) return nullptr;
        wcsncpy_s(it->text, k ? k : L"", _TRUNCATE);
        wcsncpy_s(it->rightTxt, v ? v : L"", _TRUNCATE);
        it->accent = (valColor == CLR_INVALID) ? th.pal.text : valColor;
        y += h;
        return it;
    }
    // Compact filled scrubber bar + mini reset icon on the right
    Item* AddCompactSlider(int id, int x0, int x1, int& y, const Theme& th,
                           const wchar_t* label, int val, int minV, int maxV, int defV,
                           int step, const wchar_t* valueText, bool enabled = true) {
        const int barH = th.Dip(24);
        const int rstW = th.Dip(22);
        Item* it = Push(kItemCompactSlider, id, RECT{ x0, y, x1, y + barH });
        if (!it) return nullptr;
        wcsncpy_s(it->text, label, _TRUNCATE);
        wcsncpy_s(it->rightTxt, valueText, _TRUNCATE);
        it->val = val; it->minVal = minV; it->maxVal = maxV;
        it->defVal = defV; it->step = MaxI(1, step);
        it->enabled = enabled;
        const int barR = MaxI(x0 + th.Dip(80), x1 - rstW - th.gapSm);
        it->rcA = RECT{ x0, y, barR, y + barH };             // filled drag bar
        it->rcB = RECT{ barR - th.Dip(52), y, barR, y + barH }; // value edit anchor
        it->rcC = RECT{ x1 - rstW, y, x1, y + barH };        // mini reset icon
        y += barH + th.Dip(5);
        return it;
    }
    // Compact 1-row layer bar: [L1][L2][L3] on left, [-][+] stepper on right
    Item* AddCompactLayerBar(int id, int x0, int x1, int& y, const Theme& th,
                             int layerCount, int selectedLayer) {
        const int rowH = th.Dip(26);
        Item* it = Push(kItemCompactLayers, id, RECT{ x0, y, x1, y + rowH });
        if (!it) return nullptr;
        it->count    = ClampI(layerCount, 1, 8);
        it->selected = ClampI(selectedLayer, 0, it->count - 1);
        it->val      = it->count;
        it->minVal   = 1;
        it->maxVal   = 8;
        const int stepW = th.Dip(24);
        const int stepGap = th.Dip(2);
        const int stepTotal = stepW * 2 + stepGap;
        const int stepX = x1 - stepTotal;
        it->rcA = RECT{ stepX, y, stepX + stepW, y + rowH };                       // minus
        it->rcB = RECT{ stepX + stepW + stepGap, y, x1, y + rowH };                // plus
        const int chipsAvail = MaxI(th.Dip(60), stepX - th.gapMd - x0);
        int chipW = (chipsAvail - (it->count - 1) * th.gapSm) / it->count;
        chipW = ClampI(chipW, th.Dip(22), th.Dip(48));
        int cx = x0;
        for (int i = 0; i < it->count; ++i) {
            it->rcSub[i] = RECT{ cx, y, cx + chipW, y + rowH };
            cx += chipW + th.gapSm;
        }
        y += rowH + th.gapMd;
        return it;
    }
    static int SliderValueFromX(const Item& it, const Theme& th, int x) {
        const int pad = (it.kind == kItemCompactSlider) ? 1 : (th.thumbD / 2);
        const int x0  = it.rcA.left + pad;
        const int x1  = it.rcA.right - pad;
        if (x1 <= x0) return it.minVal;
        float t = (float)(x - x0) / (float)(x1 - x0);
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        int raw = it.minVal + (int)(t * (float)(it.maxVal - it.minVal) + 0.5f);
        if (it.step > 1) {
            raw = it.minVal + ((raw - it.minVal + it.step / 2) / it.step) * it.step;
        }
        return ClampI(raw, it.minVal, it.maxVal);
    }
    static int SliderXFromValue(const Item& it, const Theme& th, int v) {
        const int pad = (it.kind == kItemCompactSlider) ? 1 : (th.thumbD / 2);
        const int x0  = it.rcA.left + pad;
        const int x1  = it.rcA.right - pad;
        if (x1 <= x0 || it.maxVal <= it.minVal) return x0;
        float t = (float)(ClampI(v, it.minVal, it.maxVal) - it.minVal) / (float)(it.maxVal - it.minVal);
        return x0 + (int)(t * (float)(x1 - x0) + 0.5f);
    }
    HitResult HitTest(int x, int y) const {
        // 1. Check fixed chrome first (Header, Master, Nav, StatusBar)
        for (int i = count - 1; i >= 0; --i) {
            const Item& it = items[i];
            if (!it.fixed || !it.enabled || !PtIn(it.rc, x, y)) continue;
            HitResult h = HitTestItem(it, i, x, y);
            if (h.part != kHitNone) return h;
        }
        // 2. Check scrollable content only inside right-pane viewport [panelX0..clientW, contentTop..footerTop)
        if (x < panelX0 || y < contentTop || y >= footerTop) return HitResult{};
        const int sy = y + scrollY;
        for (int i = count - 1; i >= 0; --i) {
            const Item& it = items[i];
            if (it.fixed || !it.enabled || !PtIn(it.rc, x, sy)) continue;
            HitResult h = HitTestItem(it, i, x, sy);
            if (h.part != kHitNone) return h;
        }
        return HitResult{};
    }
    static HitResult HitTestItem(const Item& it, int idx, int x, int y) {
        switch (it.kind) {
        case kItemHeaderBar:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitSub3, idx }; // Quick Lang toggle (中/EN)
            if (PtIn(it.rcB, x, y)) return { it.id, kHitSub0, idx }; // Settings
            if (PtIn(it.rcC, x, y)) return { it.id, kHitSub1, idx }; // Pin
            if (PtIn(it.rcD, x, y)) return { it.id, kHitSub2, idx }; // Close
            return {};
        case kItemMasterBar:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitMain, idx }; // Switch
            return {};
        case kItemNavBar:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitSub0, idx }; // Tab Params
            if (PtIn(it.rcB, x, y)) return { it.id, kHitSub1, idx }; // Tab Status
            if (PtIn(it.rcC, x, y)) return { it.id, kHitSub2, idx }; // Compare btn
            return {};
        case kItemSectionCap:
            if (it.rightTxt[0] && PtIn(it.rcA, x, y)) return { it.id, kHitMain, idx };
            return {};
        case kItemStepperRow:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitSub0, idx }; // minus
            if (PtIn(it.rcB, x, y)) return { it.id, kHitSub1, idx }; // plus
            return {};
        case kItemLayerChips:
            for (int k = 0; k < it.count; ++k)
                if (PtIn(it.rcSub[k], x, y)) return { it.id, (HitPart)(kHitSub0 + k), idx };
            return {};
        case kItemStyleBar:
            for (int k = 0; k < it.count; ++k)
                if (PtIn(it.rcSub[k], x, y)) return { it.id, (HitPart)(kHitSub0 + k), idx };
            return {};
        case kItemSliderRow:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitSub0, idx };  // track
            if (PtIn(it.rcB, x, y)) return { it.id, kHitValue, idx }; // value edit
            if (PtIn(it.rcC, x, y)) return { it.id, kHitReset, idx }; // reset icon
            return {};
        case kItemCheckRow:
        case kItemCollapsible:
            return { it.id, kHitMain, idx };
        case kItemDropdownRow:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitMain, idx };
            return {};
        case kItemActionBar:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitSub0, idx }; // Reset All
            if (PtIn(it.rcB, x, y)) return { it.id, kHitSub1, idx }; // More
            return {};
        case kItemStatusBar:
            if (it.rcA.right > it.rcA.left && PtIn(it.rcA, x, y)) return { it.id, kHitMain, idx }; // Compact/Full toggle
            return {};
        case kItemCompactHeader:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitMain, idx }; // Enable switch
            if (PtIn(it.rcC, x, y)) return { it.id, kHitSub1, idx }; // Pin
            if (PtIn(it.rcD, x, y)) return { it.id, kHitSub2, idx }; // Close
            return {};
        case kItemCompactLayers:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitValue, idx }; // Minus
            if (PtIn(it.rcB, x, y)) return { it.id, kHitReset, idx }; // Plus
            for (int k = 0; k < it.count; ++k)
                if (PtIn(it.rcSub[k], x, y)) return { it.id, (HitPart)(kHitSub0 + k), idx };
            return {};
        case kItemCompactSlider:
            if (PtIn(it.rcA, x, y)) return { it.id, kHitSub0, idx };  // Full drag bar
            if (PtIn(it.rcC, x, y)) return { it.id, kHitReset, idx }; // Mini reset icon
            return {};
        default:
            return {};
        }
    }
    void PaintInto(HDC dc, const Theme& th, const HitResult& hot,
                   const HitResult& pressed, int focusedId, bool standalone,
                   bool drawOuterBorder = true) const {
        // 1. Background
        FillSolid(dc, RECT{ 0, 0, clientW, clientH }, th.pal.bg);
        // 2. Scrollable content clipped strictly to [panelX0..clientW, contentTop..footerTop)
        {
            int saved = SaveDC(dc);
            IntersectClipRect(dc, panelX0, contentTop, clientW, footerTop);
            SetWindowOrgEx(dc, 0, scrollY, nullptr);
            for (int i = 0; i < count; ++i) {
                const Item& it = items[i];
                if (it.fixed) continue;
                if (it.rc.bottom - scrollY < contentTop || it.rc.top - scrollY > footerTop) continue;
                PaintItem(dc, th, it, hot, pressed, focusedId);
            }
            SetWindowOrgEx(dc, 0, 0, nullptr);
            RestoreDC(dc, saved);
        }
        // 3. Slim scrollbar indicator (only when content exceeds viewport)
        if (maxScroll > 0) {
            const int viewH = MaxI(1, footerTop - contentTop);
            const int trackH = viewH - th.Dip(8);
            if (trackH > th.Dip(24)) {
                const int barW = MaxI(3, th.Dip(4));
                const int thumbH = MaxI(th.Dip(24), trackH * viewH / MaxI(1, contentH));
                const int thumbY = contentTop + th.Dip(4) + (trackH - thumbH) * scrollY / maxScroll;
                RECT thumb = { clientW - barW - th.Dip(2), thumbY, clientW - th.Dip(2), thumbY + thumbH };
                DrawRoundRect(dc, thumb, barW / 2, th.pal.borderLt, CLR_INVALID);
            }
        }
        // 4. Fixed chrome (Header, Master, Nav, StatusBar) painted on top
        for (int i = 0; i < count; ++i) {
            const Item& it = items[i];
            if (!it.fixed) continue;
            PaintItem(dc, th, it, hot, pressed, focusedId);
        }
        // 5. Outer 1px border on standalone borderless popup
        if (standalone && drawOuterBorder) {
            DrawRoundRect(dc, RECT{ 0, 0, clientW, clientH }, 0, CLR_INVALID, th.pal.border, 1);
        }
    }
    void Paint(HDC targetDc, const Theme& th, const HitResult& hot,
               const HitResult& pressed, int focusedId, bool standalone) const {
        if (clientW <= 0 || clientH <= 0) return;
        HDC dc = CreateCompatibleDC(targetDc);
        HBITMAP bmp = CreateCompatibleBitmap(targetDc, clientW, clientH);
        HGDIOBJ oldBmp = bmp ? SelectObject(dc, bmp) : nullptr;
        PaintInto(dc, th, hot, pressed, focusedId, standalone, true);
        BitBlt(targetDc, 0, 0, clientW, clientH, dc, 0, 0, SRCCOPY);
        if (oldBmp) SelectObject(dc, oldBmp);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    static void PaintItem(HDC dc, const Theme& th, const Item& it,
                          const HitResult& hot, const HitResult& pressed, int focusedId) {
        const Palette& pal = th.pal;
        const int stroke = MaxI(1, th.Dip(1));
        auto isHot = [&](HitPart p) { return hot.id == it.id && hot.part == p; };
        auto isPre = [&](HitPart p) { return pressed.id == it.id && pressed.part == p; };
        switch (it.kind) {
        case kItemDivider:
            DrawHLine(dc, it.rc.left, it.rc.right, it.rc.top, pal.border);
            break;
        case kItemHeaderBar: {
            FillSolid(dc, it.rc, pal.surface);
            int titleRight = (it.rcA.right > it.rcA.left) ? (it.rcA.left - th.gapMd) : (it.rcB.left - th.gapMd);
            RECT tRc = { it.rc.left + th.padX, it.rc.top, titleRight, it.rc.bottom };
            DrawLabel(dc, th.fTitle, tRc, it.text, pal.text,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            // Quick Language Toggle button (中/EN)
            if (it.rcA.right > it.rcA.left) {
                COLORREF bg = isHot(kHitSub3) ? pal.controlH : pal.control;
                COLORREF bd = isHot(kHitSub3) ? pal.accentText : pal.border;
                DrawRoundRect(dc, it.rcA, th.radius, bg, bd);
                DrawLabel(dc, th.fSmallBold, it.rcA, it.rightTxt,
                          isHot(kHitSub3) ? pal.text : pal.textDim,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            // Settings button (crisp vector gear)
            if (it.rcB.right > it.rcB.left) {
                COLORREF bg = isHot(kHitSub0) ? pal.controlH : pal.surface;
                DrawRoundRect(dc, it.rcB, th.radius, bg, isHot(kHitSub0) ? pal.border : CLR_INVALID);
                DrawIconSettings(dc, it.rcB, isHot(kHitSub0) ? pal.text : pal.textDim, stroke);
            }
            // Pin button (crisp vector pushpin)
            if (it.rcC.right > it.rcC.left) {
                COLORREF bg = it.checked ? pal.selBg : (isHot(kHitSub1) ? pal.controlH : pal.surface);
                COLORREF bd = it.checked ? pal.accentText : (isHot(kHitSub1) ? pal.border : CLR_INVALID);
                COLORREF fg = it.checked ? pal.accentText : (isHot(kHitSub1) ? pal.text : pal.textDim);
                DrawRoundRect(dc, it.rcC, th.radius, bg, bd);
                DrawIconPin(dc, it.rcC, fg, it.checked, stroke);
            }
            // Close button (crisp vector X)
            if (it.rcD.right > it.rcD.left) {
                COLORREF bg = isPre(kHitSub2) ? pal.err : (isHot(kHitSub2) ? pal.errBg : pal.surface);
                COLORREF bd = isHot(kHitSub2) ? pal.err : CLR_INVALID;
                COLORREF fg = isPre(kHitSub2) ? RGB(0xFF, 0xFF, 0xFF) : (isHot(kHitSub2) ? pal.onErr : pal.textDim);
                DrawRoundRect(dc, it.rcD, th.radius, bg, bd);
                DrawIconClose(dc, it.rcD, fg, stroke);
            }
            break;
        }
        case kItemMasterBar: {
            FillSolid(dc, it.rc, pal.bg);
            RECT topLine = { it.rc.left, it.rc.top, it.rcA.left - th.gapMd, it.rc.top + th.ctlH };
            DrawLabel(dc, th.fBodyBold, topLine, it.text, pal.text);
            DrawSwitch(dc, it.rcA, it.checked, isHot(kHitMain), pal);
            RECT subLine = { it.rc.left, it.rc.top + th.ctlH, it.rc.right, it.rc.bottom };
            DrawLabel(dc, th.fSmall, subLine, it.subText, it.accent,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            break;
        }
        case kItemNavBar: {
            FillSolid(dc, it.rc, pal.bg);
            // Segmented tab pill container for [ Params | Status ]
            RECT segBox = { it.rcA.left - 2, it.rcA.top - 2, it.rcB.right + 2, it.rcB.bottom + 2 };
            DrawRoundRect(dc, segBox, th.radius + 1, pal.surface, pal.border);
            // Tab 0
            {
                bool sel = (it.selected == 0);
                COLORREF bg = sel ? pal.selBg : (isHot(kHitSub0) ? pal.controlH : pal.surface);
                COLORREF bd = sel ? pal.accentText : CLR_INVALID;
                DrawRoundRect(dc, it.rcA, th.radius, bg, bd);
                DrawLabel(dc, sel ? th.fBodyBold : th.fBody, it.rcA, it.labels[0],
                          sel ? pal.selText : pal.textDim,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            // Tab 1
            {
                bool sel = (it.selected == 1);
                COLORREF bg = sel ? pal.selBg : (isHot(kHitSub1) ? pal.controlH : pal.surface);
                COLORREF bd = sel ? pal.accentText : CLR_INVALID;
                DrawRoundRect(dc, it.rcB, th.radius, bg, bd);
                DrawLabel(dc, sel ? th.fBodyBold : th.fBody, it.rcB, it.labels[1],
                          sel ? pal.selText : pal.textDim,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            // Compare Action Button (visually distinct outline action button)
            {
                COLORREF bg = it.active ? pal.selBg : (isHot(kHitSub2) ? pal.controlH : pal.control);
                COLORREF bd = it.active ? pal.accentText : (isHot(kHitSub2) ? pal.borderLt : pal.border);
                DrawRoundRect(dc, it.rcC, th.radius, bg, bd);
                DrawLabel(dc, th.fBody, it.rcC, it.labels[2], it.active ? pal.selText : pal.text,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            break;
        }
        case kItemSectionCap: {
            RECT lRc = it.rc;
            if (it.rightTxt[0]) lRc.right = it.rcA.left - th.gapMd;
            DrawLabel(dc, th.fSmallBold, lRc, it.text, pal.textDim);
            if (it.rightTxt[0]) {
                if (isHot(kHitMain)) DrawRoundRect(dc, it.rcA, th.radius, pal.controlH, CLR_INVALID);
                DrawLabel(dc, th.fSmall, it.rcA, it.rightTxt,
                          isHot(kHitMain) ? pal.text : pal.accentText,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            break;
        }
        case kItemStepperRow: {
            RECT lRc = { it.rc.left, it.rc.top, it.rcA.left - th.gapMd, it.rc.bottom };
            DrawLabel(dc, th.fBody, lRc, it.text, pal.text);
            // Outer stepper frame
            RECT box = { it.rcA.left, it.rc.top, it.rcB.right, it.rc.bottom };
            DrawRoundRect(dc, box, th.radius, pal.control, pal.border);
            // Minus
            const bool canMinus = it.val > it.minVal;
            if (canMinus && isHot(kHitSub0)) DrawRoundRect(dc, it.rcA, th.radius, pal.controlH, CLR_INVALID);
            DrawLabel(dc, th.fBodyBold, it.rcA, L"\x2212", canMinus ? pal.text : pal.textMute,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            // Value
            wchar_t num[16];
            _snwprintf_s(num, _countof(num), _TRUNCATE, L"%d", it.val);
            DrawLabel(dc, th.fBodyBold, it.rcC, num, pal.text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            // Plus
            const bool canPlus = it.val < it.maxVal;
            if (canPlus && isHot(kHitSub1)) DrawRoundRect(dc, it.rcB, th.radius, pal.controlH, CLR_INVALID);
            DrawLabel(dc, th.fBodyBold, it.rcB, L"+", canPlus ? pal.text : pal.textMute,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            break;
        }
        case kItemLayerChips: {
            RECT lRc = { it.rc.left, it.rc.top, it.rcSub[0].left - th.gapMd, it.rc.bottom };
            DrawLabel(dc, th.fBody, lRc, it.text, pal.text);
            for (int k = 0; k < it.count; ++k) {
                const bool sel = (k == it.selected);
                const bool h   = isHot((HitPart)(kHitSub0 + k));
                COLORREF bg = sel ? pal.selBg : (h ? pal.controlH : pal.control);
                COLORREF bd = sel ? pal.accentText : (h ? pal.borderLt : pal.border);
                DrawRoundRect(dc, it.rcSub[k], th.radius, bg, bd);
                wchar_t txt[8];
                _snwprintf_s(txt, _countof(txt), _TRUNCATE, L"L%d", k + 1);
                DrawLabel(dc, sel ? th.fSmallBold : th.fSmall, it.rcSub[k], txt,
                          sel ? pal.selText : pal.textDim,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            break;
        }
        case kItemStyleBar: {
            for (int k = 0; k < it.count; ++k) {
                const bool sel = (k == it.selected);
                const bool h   = isHot((HitPart)(kHitSub0 + k));
                COLORREF bg = sel ? pal.selBg : (h ? pal.controlH : pal.control);
                COLORREF bd = sel ? pal.accentText : (h ? pal.borderLt : pal.border);
                DrawRoundRect(dc, it.rcSub[k], th.radius, bg, bd);
                DrawLabel(dc, sel ? th.fBodyBold : th.fBody, it.rcSub[k], it.labels[k],
                          sel ? pal.selText : pal.textDim,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            break;
        }
        case kItemSliderRow: {
            // Col 1: Label (left aligned)
            RECT lRc = { it.rc.left, it.rc.top, it.rc.left + th.lblW, it.rc.bottom };
            DrawLabel(dc, th.fBody, lRc, it.text, it.enabled ? pal.text : pal.textMute);
            // Col 2: Slider rail + default-value tick + filled bar + circular thumb
            const int cy = (it.rcA.top + it.rcA.bottom) / 2;
            const int pad = th.thumbD / 2;
            const int railL = it.rcA.left + pad;
            const int railR = it.rcA.right - pad;
            const int thumbX = SliderXFromValue(it, th, it.val);
            const int defX   = SliderXFromValue(it, th, it.defVal);
            // Base groove
            RECT groove = { railL, cy - th.trackH / 2, railR, cy - th.trackH / 2 + th.trackH };
            DrawRoundRect(dc, groove, th.trackH / 2, pal.groove, CLR_INVALID);
            // Default-value marker tick on the rail
            if (it.defVal >= it.minVal && it.defVal <= it.maxVal) {
                RECT tick = { defX, cy - th.trackH - 2, defX + 1, cy + th.trackH + 2 };
                FillSolid(dc, tick, pal.borderLt);
            }
            // Filled active portion
            if (it.enabled && thumbX > railL) {
                RECT filled = { railL, groove.top, thumbX, groove.bottom };
                DrawRoundRect(dc, filled, th.trackH / 2, pal.accent, CLR_INVALID);
            }
            // Circular thumb
            const bool trackHot = isHot(kHitSub0) || isPre(kHitSub0);
            const int tr = (trackHot ? (th.thumbD + 2) : th.thumbD) / 2;
            COLORREF thumbFill = !it.enabled ? pal.textMute : (trackHot ? pal.thumbHot : pal.thumb);
            DrawCircle(dc, thumbX, cy, tr, thumbFill, it.enabled ? pal.accentText : pal.border);
            // Focus ring if keyboard focused
            if (focusedId == it.id && it.enabled) {
                RECT fRc = it.rcA;
                InflateRect(&fRc, -1, -2);
                DrawRoundRect(dc, fRc, th.radius, CLR_INVALID, pal.accentText, 1);
            }
            // Col 3: Value (right-aligned, clickable for exact input)
            if (it.enabled && isHot(kHitValue))
                DrawRoundRect(dc, it.rcB, th.radius, pal.controlH, pal.border);
            DrawLabel(dc, th.fBody, it.rcB, it.rightTxt, it.enabled ? pal.text : pal.textMute,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            // Col 4: Reset icon (RotateCcw)
            const bool isDiff = (it.val != it.defVal);
            if (it.enabled && isHot(kHitReset))
                DrawRoundRect(dc, it.rcC, th.radius, pal.controlH, CLR_INVALID);
            COLORREF rClr = !it.enabled ? pal.textMute
                          : (isHot(kHitReset) ? pal.text : (isDiff ? pal.textDim : pal.borderLt));
            DrawIconReset(dc, it.rcC, rClr, stroke);
            break;
        }
        case kItemCheckRow: {
            const int cy = (it.rc.top + it.rc.bottom) / 2;
            RECT box = { it.rc.left, cy - th.checkSz / 2,
                         it.rc.left + th.checkSz, cy - th.checkSz / 2 + th.checkSz };
            COLORREF bg = it.checked ? pal.accent : (isHot(kHitMain) ? pal.controlH : pal.control);
            COLORREF bd = it.checked ? pal.accentText : (isHot(kHitMain) ? pal.borderLt : pal.border);
            DrawRoundRect(dc, box, th.Dip(3), bg, bd);
            if (it.checked) DrawIconCheck(dc, box, pal.onAccent, stroke);
            RECT tRc = { box.right + th.gapMd, it.rc.top, it.rc.right, it.rc.bottom };
            DrawLabel(dc, th.fBody, tRc, it.text, it.enabled ? pal.text : pal.textMute);
            break;
        }
        case kItemCollapsible: {
            if (isHot(kHitMain)) DrawRoundRect(dc, it.rc, th.radius, pal.surface, CLR_INVALID);
            const int cy = (it.rc.top + it.rc.bottom) / 2;
            const int chevX = it.rc.left + th.Dip(6);
            DrawIconChevron(dc, chevX, cy, th.Dip(4), it.checked ? 1 : 0, pal.textDim, stroke);
            RECT tRc = { chevX + th.Dip(12), it.rc.top, it.rc.right, it.rc.bottom };
            DrawLabel(dc, th.fBodyBold, tRc, it.text, pal.text);
            if (!it.checked && it.rightTxt[0]) {
                RECT sRc = { it.rc.left + th.Dip(120), it.rc.top, it.rc.right - th.Dip(4), it.rc.bottom };
                DrawLabel(dc, th.fSmall, sRc, it.rightTxt, pal.textDim,
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
            break;
        }
        case kItemDropdownRow: {
            RECT lRc = { it.rc.left, it.rc.top, it.rcA.left - th.gapMd, it.rc.bottom };
            DrawLabel(dc, th.fBody, lRc, it.text, it.enabled ? pal.text : pal.textMute);
            COLORREF bg = !it.enabled ? pal.surface : (isHot(kHitMain) ? pal.controlH : pal.control);
            COLORREF bd = (it.enabled && isHot(kHitMain)) ? pal.borderLt : pal.border;
            DrawRoundRect(dc, it.rcA, th.radius, bg, bd);
            RECT vRc = { it.rcA.left + th.gapMd, it.rcA.top, it.rcA.right - th.Dip(22), it.rcA.bottom };
            DrawLabel(dc, th.fBody, vRc, it.rightTxt, it.enabled ? pal.text : pal.textMute,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            const int cy = (it.rcA.top + it.rcA.bottom) / 2;
            DrawIconChevron(dc, it.rcA.right - th.Dip(12), cy, th.Dip(4), 1,
                            it.enabled ? pal.textDim : pal.textMute, stroke);
            break;
        }
        case kItemActionBar: {
            // Left: Reset all (highlight warning border during 2-click confirmation)
            COLORREF bgA = it.active ? pal.errBg : (isHot(kHitSub0) ? pal.controlH : pal.control);
            COLORREF bdA = it.active ? pal.err   : (isHot(kHitSub0) ? pal.borderLt : pal.border);
            DrawRoundRect(dc, it.rcA, th.radius, bgA, bdA);
            DrawLabel(dc, th.fSmall, it.rcA, it.text, it.active ? pal.onErr : pal.textDim,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            // Right: More actions
            COLORREF bgB = isHot(kHitSub1) ? pal.controlH : pal.control;
            COLORREF bdB = isHot(kHitSub1) ? pal.borderLt : pal.border;
            DrawRoundRect(dc, it.rcB, th.radius, bgB, bdB);
            DrawLabel(dc, th.fSmall, it.rcB, it.rightTxt, pal.text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            break;
        }
        case kItemNoteLine:
            DrawLabel(dc, th.fSmall, it.rc, it.text, pal.textDim,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            break;
        case kItemKvRow: {
            DrawLabel(dc, th.fSmall, it.rc, it.text, pal.textDim,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            DrawLabel(dc, th.fSmallBold, it.rc, it.rightTxt, it.accent,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            break;
        }
        case kItemMetricGrid: {
            for (int k = 0; k < 4; ++k) {
                const RECT& c = it.rcSub[k];
                DrawRoundRect(dc, c, th.radius, pal.surface, pal.border);
                RECT kRc = { c.left + th.gapMd, c.top + th.Dip(6), c.right - th.gapMd, c.top + th.Dip(6) + th.smallLineH };
                DrawLabel(dc, th.fSmall, kRc, it.labels[k], pal.textDim);
                RECT vRc = { c.left + th.gapMd, kRc.bottom + th.Dip(2), c.right - th.gapMd, c.bottom - th.Dip(6) };
                // Combine value + unit cleanly
                wchar_t valStr[48];
                if (it.units[k][0]) _snwprintf_s(valStr, _countof(valStr), _TRUNCATE, L"%s %s", it.subText + k * 24, it.units[k]);
                else                wcsncpy_s(valStr, it.subText + k * 24, _TRUNCATE);
                DrawLabel(dc, th.fMetric, vRc, valStr, pal.text);
            }
            break;
        }
        case kItemLatencyChart: {
            DrawRoundRect(dc, it.rc, th.radius, pal.surface, pal.border);
            RECT hdr = { it.rc.left + th.gapMd, it.rc.top + th.Dip(6),
                         it.rc.right - th.gapMd, it.rc.top + th.Dip(6) + th.smallLineH };
            DrawLabel(dc, th.fSmall, hdr, it.text, pal.textDim);
            DrawLabel(dc, th.fSmall, hdr, it.rightTxt, pal.textDim,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            RECT plot = { it.rc.left + th.Dip(34), hdr.bottom + th.Dip(6),
                          it.rc.right - th.gapMd, it.rc.bottom - th.Dip(8) };
            if (plot.right > plot.left + 12 && plot.bottom > plot.top + 12) {
                float maxV = 20.0f;
                if (it.targetMs > 0.0f && it.targetMs * 1.15f > maxV) {
                    maxV = it.targetMs * 1.15f;
                }
                if (it.hist && it.histCount > 0) {
                    for (int i = 0; i < it.histCount; ++i) {
                        int idx = ((it.histHead - it.histCount + i) % 60 + 60) % 60;
                        if (it.hist[idx] > maxV) maxV = it.hist[idx];
                    }
                }
                maxV = (float)(((int)(maxV + 9.99f) / 10) * 10);
                if (maxV < 20.0f) maxV = 20.0f;
                // Horizontal grid lines + axis labels
                for (int g = 0; g <= 2; ++g) {
                    int gy = plot.bottom - (plot.bottom - plot.top) * g / 2;
                    DrawHLine(dc, plot.left, plot.right, gy, pal.border);
                    wchar_t lb[16];
                    _snwprintf_s(lb, _countof(lb), _TRUNCATE, L"%d", (int)(maxV * g / 2));
                    RECT lRc = { it.rc.left + th.Dip(4), gy - th.smallLineH / 2,
                                 plot.left - th.Dip(4), gy + th.smallLineH / 2 };
                    DrawLabel(dc, th.fSmall, lRc, lb, pal.textDim,
                              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                // Red reference line: video single-frame time budget (1000 / video_fps)
                if (it.targetMs > 0.0f) {
                    int ty = plot.bottom - (int)((float)(plot.bottom - plot.top) * (it.targetMs / maxV));
                    ty = ClampI(ty, plot.top, plot.bottom);
                    HPEN rPen = CreatePen(PS_DASH, MaxI(1, th.Dip(1)), pal.err);
                    HGDIOBJ oldRP = SelectObject(dc, rPen);
                    SetBkMode(dc, TRANSPARENT);
                    MoveToEx(dc, plot.left, ty, nullptr);
                    LineTo(dc, plot.right, ty);
                    SelectObject(dc, oldRP);
                    DeleteObject(rPen);
                    wchar_t budgetTxt[40];
                    const double estFps = 1000.0 / (double)it.targetMs;
                    _snwprintf_s(budgetTxt, _countof(budgetTxt), _TRUNCATE,
                                 L"%.1f ms (%.0ffps)", (double)it.targetMs, estFps);
                    int lblTop = (ty - th.smallLineH - 2 >= plot.top) ? (ty - th.smallLineH - 2) : (ty + 2);
                    RECT bRc = { plot.left + th.Dip(4), lblTop, plot.right - th.Dip(2), lblTop + th.smallLineH };
                    DrawLabel(dc, th.fSmall, bRc, budgetTxt, pal.err,
                              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                if (!it.hist || it.histCount < 2) {
                    DrawLabel(dc, th.fSmall, plot, it.subText, pal.textDim,
                              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                } else {
                    HPEN pn = CreatePen(PS_SOLID, MaxI(1, th.Dip(2)), pal.accentText);
                    HGDIOBJ oldP = SelectObject(dc, pn);
                    const int n = it.histCount;
                    for (int i = 0; i < n; ++i) {
                        int idx = ((it.histHead - n + i) % 60 + 60) % 60;
                        float v = it.hist[idx];
                        if (v < 0.0f) v = 0.0f;
                        int px = plot.left + (int)((long long)(plot.right - plot.left) * i / MaxI(1, n - 1));
                        int py = plot.bottom - (int)((float)(plot.bottom - plot.top) * (v / maxV));
                        py = ClampI(py, plot.top, plot.bottom);
                        if (i == 0) MoveToEx(dc, px, py, nullptr);
                        else        LineTo(dc, px, py);
                    }
                    SelectObject(dc, oldP);
                    DeleteObject(pn);
                }
            }
            break;
        }
        case kItemStatusBar: {
            FillSolid(dc, it.rc, pal.surface);
            DrawHLine(dc, it.rc.left, it.rc.right, it.rc.top, pal.border);
            const int cy = (it.rc.top + it.rc.bottom) / 2;
            const int rightLimit = (it.rcA.right > it.rcA.left)
                                 ? (it.rcA.left - th.gapMd)
                                 : (it.rc.right - th.padX);
            if (it.text[0]) {
                const int dotR = MaxI(3, th.Dip(4));
                const int dotX = it.rc.left + th.padX + dotR;
                DrawCircle(dc, dotX, cy, dotR, it.accent);
                RECT lRc = { dotX + dotR + th.gapMd, it.rc.top, rightLimit, it.rc.bottom };
                DrawLabel(dc, th.fSmall, lRc, it.text, it.accent);
                DrawLabel(dc, th.fSmall, lRc, it.rightTxt, pal.textDim,
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            } else {
                // Compact footer: left-aligned summary text so right button has room
                RECT lRc = { it.rc.left + th.Dip(10), it.rc.top, rightLimit, it.rc.bottom };
                DrawLabel(dc, th.fSmall, lRc, it.rightTxt, pal.textDim,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
            // Persistent bottom-right Normal/Compact toggle button
            if (it.rcA.right > it.rcA.left) {
                COLORREF bg = isHot(kHitMain) ? pal.selBg : pal.control;
                COLORREF bd = isHot(kHitMain) ? pal.accentText : pal.border;
                COLORREF fg = isHot(kHitMain) ? pal.selText : pal.textDim;
                DrawRoundRect(dc, it.rcA, th.radius, bg, bd);
                DrawLabel(dc, th.fSmallBold, it.rcA, it.labels[0], fg,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            break;
        }
        case kItemCompactHeader: {
            FillSolid(dc, it.rc, pal.surface);
            const int cy = (it.rc.top + it.rc.bottom) / 2;
            const int dotR = MaxI(3, th.Dip(4));
            const int dotX = it.rc.left + th.Dip(10) + dotR;
            DrawCircle(dc, dotX, cy, dotR, it.accent);
            RECT tRc = { dotX + dotR + th.Dip(6), it.rc.top, it.rcA.left - th.gapSm, it.rc.bottom };
            DrawLabel(dc, th.fBodyBold, tRc, it.text, pal.text,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            // Merged Enable Switch
            DrawSwitch(dc, it.rcA, it.active, isHot(kHitMain), pal);
            // Pin button
            if (it.rcC.right > it.rcC.left) {
                COLORREF bg = it.checked ? pal.selBg : (isHot(kHitSub1) ? pal.controlH : pal.surface);
                COLORREF bd = it.checked ? pal.accentText : (isHot(kHitSub1) ? pal.border : CLR_INVALID);
                COLORREF fg = it.checked ? pal.accentText : (isHot(kHitSub1) ? pal.text : pal.textDim);
                DrawRoundRect(dc, it.rcC, th.radius, bg, bd);
                DrawIconPin(dc, it.rcC, fg, it.checked, stroke);
            }
            // Close button
            if (it.rcD.right > it.rcD.left) {
                COLORREF bg = isPre(kHitSub2) ? pal.err : (isHot(kHitSub2) ? pal.errBg : pal.surface);
                COLORREF bd = isHot(kHitSub2) ? pal.err : CLR_INVALID;
                COLORREF fg = isPre(kHitSub2) ? RGB(0xFF, 0xFF, 0xFF) : (isHot(kHitSub2) ? pal.onErr : pal.textDim);
                DrawRoundRect(dc, it.rcD, th.radius, bg, bd);
                DrawIconClose(dc, it.rcD, fg, stroke);
            }
            break;
        }
        case kItemCompactLayers: {
            // Left: Layer selector chips [L1] [L2] ...
            for (int k = 0; k < it.count; ++k) {
                const bool sel = (k == it.selected);
                const bool h   = isHot((HitPart)(kHitSub0 + k));
                COLORREF bg = sel ? pal.selBg : (h ? pal.controlH : pal.control);
                COLORREF bd = sel ? pal.accentText : (h ? pal.borderLt : pal.border);
                DrawRoundRect(dc, it.rcSub[k], th.radius, bg, bd);
                wchar_t txt[8];
                _snwprintf_s(txt, _countof(txt), _TRUNCATE, L"L%d", k + 1);
                DrawLabel(dc, sel ? th.fSmallBold : th.fSmall, it.rcSub[k], txt,
                          sel ? pal.selText : pal.textDim,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            // Right: [-] and [+] layer count buttons
            const bool canMinus = it.val > it.minVal;
            const bool canPlus  = it.val < it.maxVal;
            DrawRoundRect(dc, it.rcA, th.radius,
                          (canMinus && isHot(kHitValue)) ? pal.controlH : pal.control,
                          (canMinus && isHot(kHitValue)) ? pal.borderLt : pal.border);
            DrawLabel(dc, th.fBodyBold, it.rcA, L"\x2212", canMinus ? pal.text : pal.textMute,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            DrawRoundRect(dc, it.rcB, th.radius,
                          (canPlus && isHot(kHitReset)) ? pal.controlH : pal.control,
                          (canPlus && isHot(kHitReset)) ? pal.borderLt : pal.border);
            DrawLabel(dc, th.fBodyBold, it.rcB, L"+", canPlus ? pal.text : pal.textMute,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            break;
        }
        case kItemCompactSlider: {
            const RECT bar = it.rcA;
            const bool barHot = isHot(kHitSub0) || isPre(kHitSub0);
            const int fillX = SliderXFromValue(it, th, it.val);
            const int defX  = SliderXFromValue(it, th, it.defVal);
            // 1. Base rounded bar background
            DrawRoundRect(dc, bar, th.radius, pal.control, CLR_INVALID);
            // 2. Clipped interior: accent fill bar + default tick + dual-color inverted text
            {
                int sv = SaveDC(dc);
                BeginPath(dc);
                RoundRect(dc, bar.left, bar.top, bar.right, bar.bottom,
                          th.radius * 2, th.radius * 2);
                EndPath(dc);
                SelectClipPath(dc, RGN_AND);
                // Accent fill region [bar.left, fillX]
                if (it.enabled && fillX > bar.left) {
                    COLORREF fillClr = barHot ? pal.accentHot : pal.accent;
                    FillSolid(dc, RECT{ bar.left, bar.top, fillX, bar.bottom }, fillClr);
                }
                // Subtle default-value reference tick inside the bar
                if (it.defVal >= it.minVal && it.defVal <= it.maxVal &&
                    defX > bar.left + 2 && defX < bar.right - 2) {
                    COLORREF tickClr = (it.enabled && defX < fillX) ? pal.accentTick : pal.borderLt;
                    FillSolid(dc, RECT{ defX, bar.top + th.Dip(3), defX + 1, bar.bottom - th.Dip(3) }, tickClr);
                }
                // Dual-pass pixel-accurate color inversion at fillX boundary
                RECT tRc = { bar.left + th.Dip(8), bar.top, bar.right - th.Dip(8), bar.bottom };
                // Pass A: Unfilled right side -> primary text on control background
                {
                    int svR = SaveDC(dc);
                    IntersectClipRect(dc, it.enabled ? fillX : bar.left, bar.top, bar.right, bar.bottom);
                    COLORREF fgR = it.enabled ? pal.text : pal.textMute;
                    DrawLabel(dc, th.fSmallBold, tRc, it.text, fgR,
                              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    DrawLabel(dc, th.fSmallBold, tRc, it.rightTxt, fgR,
                              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    RestoreDC(dc, svR);
                }
                // Pass B: Filled left side -> high-contrast onAccent ink over accent fill
                if (it.enabled && fillX > bar.left) {
                    int svL = SaveDC(dc);
                    IntersectClipRect(dc, bar.left, bar.top, fillX, bar.bottom);
                    DrawLabel(dc, th.fSmallBold, tRc, it.text, pal.onAccent,
                              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    DrawLabel(dc, th.fSmallBold, tRc, it.rightTxt, pal.onAccent,
                              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    RestoreDC(dc, svL);
                }
                RestoreDC(dc, sv);
            }
            // 3. Crisp outer border (accent on focus/drag, hover border on hot)
            COLORREF bd = (focusedId == it.id && it.enabled) ? pal.accentText
                        : (barHot && it.enabled ? pal.borderLt : pal.border);
            DrawRoundRect(dc, bar, th.radius, CLR_INVALID, bd, 1);
            // 4. Mini reset icon (↺) on right
            const bool isDiff = (it.val != it.defVal);
            if (it.enabled && isHot(kHitReset))
                DrawRoundRect(dc, it.rcC, th.radius, pal.controlH, CLR_INVALID);
            COLORREF rClr = !it.enabled ? pal.textMute
                          : (isHot(kHitReset) ? pal.text : (isDiff ? pal.textDim : pal.borderLt));
            DrawIconReset(dc, it.rcC, rClr, stroke);
            break;
        }
        default:
            break;
        }
    }
};
} // namespace gui
