// gui_theme.h -- V3 Design Tokens, 6 Skin Palettes, DPI Fonts & GDI Primitives.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
namespace gui {
enum SkinId { kSkinDefault = 0, kSkinNvidia, kSkinAnthropic, kSkinClaude, kSkinGemini, kSkinDeepSeek, kSkinCount };
struct Palette {
    const wchar_t* nameZh, * nameEn; bool isLight;
    COLORREF bg, surface, control, controlH, groove, border, borderLt;
    COLORREF text, textDim, textMute, accent, accentHot, accentText, onAccent, accentTick;
    COLORREF selBg, selText, thumb, thumbHot, ok, warn, err, errBg, onErr;
};
inline const Palette& GetSkinPalette(int id) {
    static const Palette kSkins[kSkinCount] = {
        { L"默认深灰", L"Default Dark", false,
          RGB(0x18,0x19,0x1B), RGB(0x22,0x23,0x26), RGB(0x29,0x2C,0x31), RGB(0x33,0x37,0x3E), RGB(0x29,0x2C,0x31), RGB(0x37,0x3B,0x42), RGB(0x49,0x4F,0x59),
          RGB(0xE3,0xE5,0xE8), RGB(0x96,0x9C,0xA5), RGB(0x63,0x69,0x73), RGB(0x63,0x9C,0xAF), RGB(0x72,0xAC,0xC0), RGB(0x63,0x9C,0xAF), RGB(0x11,0x14,0x17), RGB(0x23,0x3D,0x47),
          RGB(0x29,0x3F,0x48), RGB(0xE3,0xE5,0xE8), RGB(0xE3,0xE5,0xE8), RGB(0xFF,0xFF,0xFF), RGB(0x78,0xB9,0x9A), RGB(0xD4,0xA4,0x5E), RGB(0xD9,0x68,0x68), RGB(0x5A,0x26,0x28), RGB(0xE3,0xE5,0xE8) },
        { L"NVIDIA", L"NVIDIA", false,
          RGB(0x0A,0x0A,0x0A), RGB(0x14,0x14,0x14), RGB(0x1A,0x1A,0x1A), RGB(0x26,0x26,0x26), RGB(0x2A,0x2A,0x2A), RGB(0x33,0x33,0x33), RGB(0x5E,0x5E,0x5E),
          RGB(0xFF,0xFF,0xFF), RGB(0xA7,0xA7,0xA7), RGB(0x75,0x75,0x75), RGB(0x76,0xB9,0x00), RGB(0x89,0xCE,0x10), RGB(0x76,0xB9,0x00), RGB(0x00,0x00,0x00), RGB(0x3C,0x5E,0x00),
          RGB(0x1E,0x2F,0x05), RGB(0xFF,0xFF,0xFF), RGB(0xFF,0xFF,0xFF), RGB(0xBF,0xF2,0x30), RGB(0x76,0xB9,0x00), RGB(0xEF,0x91,0x00), RGB(0xE5,0x20,0x20), RGB(0x65,0x0B,0x0B), RGB(0xFF,0xFF,0xFF) },
        { L"Anthropic", L"Anthropic", true,
          RGB(0xFA,0xF9,0xF5), RGB(0xF5,0xF4,0xED), RGB(0xE8,0xE6,0xDC), RGB(0xDE,0xDC,0xD1), RGB(0xD8,0xD5,0xC8), RGB(0xDE,0xDC,0xD1), RGB(0xC2,0xC0,0xB6),
          RGB(0x14,0x14,0x13), RGB(0x5E,0x5D,0x59), RGB(0x87,0x86,0x7F), RGB(0x14,0x14,0x13), RGB(0x30,0x30,0x2E), RGB(0x14,0x14,0x13), RGB(0xFA,0xF9,0xF5), RGB(0x87,0x86,0x7F),
          RGB(0xE8,0xE6,0xDC), RGB(0x14,0x14,0x13), RGB(0xFA,0xF9,0xF5), RGB(0xFF,0xFF,0xFF), RGB(0x2F,0x7A,0x4D), RGB(0xB5,0x7C,0x1E), RGB(0xC6,0x45,0x45), RGB(0xF3,0xDB,0xD8), RGB(0x14,0x14,0x13) },
        { L"Claude", L"Claude", true,
          RGB(0xFA,0xF9,0xF5), RGB(0xF5,0xF0,0xE8), RGB(0xEF,0xE9,0xDE), RGB(0xE8,0xE0,0xD2), RGB(0xDF,0xD7,0xCA), RGB(0xE6,0xDF,0xD8), RGB(0xC9,0xBF,0xB3),
          RGB(0x14,0x14,0x13), RGB(0x6C,0x6A,0x64), RGB(0x8E,0x8B,0x82), RGB(0xCC,0x78,0x5C), RGB(0xB8,0x66,0x4B), RGB(0xA9,0x58,0x3E), RGB(0xFF,0xFF,0xFF), RGB(0x8C,0x45,0x2F),
          RGB(0xF4,0xE2,0xDB), RGB(0x14,0x14,0x13), RGB(0xFF,0xFF,0xFF), RGB(0xFA,0xF9,0xF5), RGB(0x38,0x8E,0x4E), RGB(0xB8,0x86,0x0B), RGB(0xC6,0x45,0x45), RGB(0xF6,0xDD,0xDD), RGB(0x14,0x14,0x13) },
        { L"Gemini", L"Gemini", true,
          RGB(0xFA,0xF9,0xF9), RGB(0xFF,0xFF,0xFF), RGB(0xF2,0xF0,0xF0), RGB(0xE6,0xE5,0xE5), RGB(0xDE,0xE1,0xE6), RGB(0xE0,0xDF,0xDF), RGB(0xC0,0xC4,0xCA),
          RGB(0x1F,0x1F,0x1F), RGB(0x44,0x47,0x46), RGB(0x73,0x73,0x73), RGB(0x9D,0xD2,0xFF), RGB(0x82,0xC4,0xFC), RGB(0x0B,0x57,0xD0), RGB(0x00,0x00,0x00), RGB(0x4A,0x7D,0xAD),
          RGB(0xC2,0xE2,0xFD), RGB(0x00,0x00,0x00), RGB(0xFF,0xFF,0xFF), RGB(0xFA,0xF9,0xF9), RGB(0x18,0x80,0x38), RGB(0xC5,0x7B,0x00), RGB(0xD9,0x30,0x25), RGB(0xFA,0xDB,0xD8), RGB(0x1F,0x1F,0x1F) },
        { L"DeepSeek", L"DeepSeek", true,
          RGB(0xF9,0xF8,0xF8), RGB(0xFF,0xFF,0xFF), RGB(0xEB,0xF2,0xF9), RGB(0xDC,0xE7,0xF5), RGB(0xD2,0xDD,0xEC), RGB(0xC3,0xCC,0xD9), RGB(0x9E,0xB0,0xC8),
          RGB(0x1E,0x23,0x2C), RGB(0x57,0x57,0x57), RGB(0x81,0x85,0x8C), RGB(0x41,0x76,0xE6), RGB(0x32,0x65,0xD4), RGB(0x41,0x76,0xE6), RGB(0xFF,0xFF,0xFF), RGB(0x1D,0x3E,0x85),
          RGB(0xC0,0xD0,0xEE), RGB(0x15,0x24,0x43), RGB(0xFF,0xFF,0xFF), RGB(0xEB,0xF2,0xF9), RGB(0x1F,0x8A,0x5B), RGB(0xC5,0x7D,0x18), RGB(0xD9,0x4A,0x4A), RGB(0xF8,0xDC,0xDC), RGB(0x1E,0x23,0x2C) },
    };
    return kSkins[(id < 0 || id >= kSkinCount) ? kSkinDefault : id];
}
static const COLORREF kClrBg = RGB(0x18,0x19,0x1B), kClrSurface = RGB(0x22,0x23,0x26), kClrControl = RGB(0x29,0x2C,0x31);
static const COLORREF kClrControlH = RGB(0x33,0x37,0x3E), kClrBorder = RGB(0x37,0x3B,0x42), kClrBorderLt = RGB(0x49,0x4F,0x59);
static const COLORREF kClrText = RGB(0xE3,0xE5,0xE8), kClrTextDim = RGB(0x96,0x9C,0xA5), kClrTextMute = RGB(0x63,0x69,0x73);
static const COLORREF kClrAccent = RGB(0x63,0x9C,0xAF), kClrSelBg = RGB(0x29,0x3F,0x48), kClrOk = RGB(0x78,0xB9,0x9A);
static const COLORREF kClrWarn = RGB(0xD4,0xA4,0x5E), kClrErr = RGB(0xD9,0x68,0x68), kClrErrBg = RGB(0x5A,0x26,0x28);
inline int MaxI(int a, int b) { return a > b ? a : b; }
inline int MinI(int a, int b) { return a < b ? a : b; }
inline int ClampI(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline UINT QueryDpi(HWND hwnd) {
    typedef UINT (WINAPI* FnDpi)(HWND);
    static FnDpi fn = []() -> FnDpi {
        HMODULE u = GetModuleHandleW(L"user32.dll");
        return u ? (FnDpi)(void*)GetProcAddress(u, "GetDpiForWindow") : nullptr;
    }();
    if (fn && hwnd) { UINT d = fn(hwnd); if (d >= 72 && d <= 480) return d; }
    HDC dc = GetDC(hwnd); UINT d = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSX) : 96u; if (dc) ReleaseDC(hwnd, dc);
    return (d >= 72 && d <= 480) ? d : 96u;
}
struct Theme {
    UINT dpi = 96; float sc = 1.0f; int skinId = kSkinDefault;
    Palette pal = GetSkinPalette(kSkinDefault);
    HBRUSH editBrush = nullptr;
    int defaultW = 420, minW = 380, padX = 16, gapSm = 4, gapMd = 8, gapLg = 12;
    int headerH = 36, ctlH = 28, rowH = 32, secH = 26, collH = 32, footH = 28;
    int radius = 4, trackH = 4, thumbD = 11, checkSz = 15, switchW = 38, switchH = 20;
    int iconBtnW = 28, iconBtnH = 26, lblW = 88, valW = 48, rstW = 24, lineH = 16, smallLineH = 14, cardH = 54, chartH = 96;
    HFONT fTitle = nullptr, fBody = nullptr, fBodyBold = nullptr, fSmall = nullptr, fSmallBold = nullptr, fMetric = nullptr;
    int Dip(int v) const { return (int)((float)v * sc + 0.5f); }
    void DestroyFonts() { HFONT* all[] = { &fTitle,&fBody,&fBodyBold,&fSmall,&fSmallBold,&fMetric }; for (HFONT* f : all) if (*f) { DeleteObject(*f); *f = nullptr; } }
    void SetSkin(int id) { skinId = (id < 0 || id >= kSkinCount) ? kSkinDefault : id; pal = GetSkinPalette(skinId); if (editBrush) DeleteObject(editBrush); editBrush = CreateSolidBrush(pal.control); }
    ~Theme() { DestroyFonts(); if (editBrush) DeleteObject(editBrush); }
    static HFONT MakeFont(int px, int wt, const wchar_t* face) {
        return CreateFontW(-px, 0, 0, 0, wt, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    }
    static int TextW(HDC dc, HFONT f, const wchar_t* s) {
        if (!dc || !s || !s[0]) return 0;
        HGDIOBJ o = f ? SelectObject(dc, f) : nullptr; SIZE sz{}; GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
        if (o) SelectObject(dc, o); return sz.cx;
    }
    void Init(UINT newDpi, bool isEn) {
        DestroyFonts(); if (!editBrush) editBrush = CreateSolidBrush(pal.control);
        dpi = (newDpi >= 72 && newDpi <= 480) ? newDpi : 96u; sc = (float)dpi / 96.0f;
        const wchar_t* face = isEn ? L"Segoe UI" : L"Microsoft YaHei UI";
        fTitle = MakeFont(Dip(15), FW_SEMIBOLD, face); fBody = MakeFont(Dip(13), FW_NORMAL, face);
        fBodyBold = MakeFont(Dip(13), FW_SEMIBOLD, face); fSmall = MakeFont(Dip(12), FW_NORMAL, face);
        fSmallBold = MakeFont(Dip(12), FW_SEMIBOLD, face); fMetric = MakeFont(Dip(17), FW_SEMIBOLD, L"Segoe UI");
        padX = Dip(16); gapSm = Dip(4); gapMd = Dip(8); gapLg = Dip(12); headerH = Dip(36);
        ctlH = Dip(28); rowH = Dip(32); secH = Dip(24); collH = Dip(32); footH = Dip(28);
        radius = Dip(4); trackH = MaxI(3, Dip(4)); thumbD = MaxI(10, Dip(11)); checkSz = MaxI(14, Dip(15));
        switchW = Dip(38); switchH = Dip(20); iconBtnW = Dip(28); iconBtnH = Dip(24); cardH = Dip(54); chartH = Dip(96);
        lineH = Dip(16); smallLineH = Dip(14); lblW = Dip(88); valW = Dip(52); rstW = Dip(24); minW = Dip(380); defaultW = Dip(420);
        if (HDC dc = CreateCompatibleDC(nullptr)) {
            TEXTMETRICW tm{}; HGDIOBJ o = SelectObject(dc, fBody); GetTextMetricsW(dc, &tm); if (tm.tmHeight > 0) lineH = tm.tmHeight;
            SelectObject(dc, fSmall); GetTextMetricsW(dc, &tm); if (tm.tmHeight > 0) smallLineH = tm.tmHeight; SelectObject(dc, o);
            const wchar_t* zh[] = { L"推理层数",L"当前编辑层",L"外推",L"强度",L"局部色调",L"局部结构",L"皮肤结构",L"处理分辨率",L"上采样",L"推理模型",L"光流" };
            const wchar_t* en[] = { L"Layers",L"Edit layer",L"Extrapolate",L"Intensity",L"Local tone",L"Local struct.",L"Skin struct.",L"Proc. scale",L"Upsampling",L"Model",L"Optical flow" };
            int lw = Dip(84); for (const wchar_t* s : (isEn ? en : zh)) lw = MaxI(lw, TextW(dc, fBody, s));
            lblW = lw + Dip(8); valW = MaxI(Dip(48), TextW(dc, fBody, L"400%") + Dip(6));
            minW = MaxI(Dip(380), MaxI(padX*2 + lblW + gapMd + Dip(156) + gapMd + valW + gapMd + rstW, padX*2 + Dip(66)*2 + gapSm + Dip(108) + gapMd));
            defaultW = MaxI(Dip(420), minW);
            DeleteDC(dc);
        }
    }
};
inline void FillSolid(HDC dc, const RECT& rc, COLORREF c) { if (rc.right <= rc.left || rc.bottom <= rc.top) return; HBRUSH br = CreateSolidBrush(c); FillRect(dc, &rc, br); DeleteObject(br); }
inline void DrawHLine(HDC dc, int x0, int x1, int y, COLORREF c) { FillSolid(dc, RECT{ x0, y, x1, y + 1 }, c); }
inline void DrawRoundRect(HDC dc, const RECT& rc, int r, COLORREF fill, COLORREF border, int penW = 1) {
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    HBRUSH br = fill != CLR_INVALID ? CreateSolidBrush(fill) : nullptr;
    HPEN   pn = border != CLR_INVALID ? CreatePen(PS_SOLID, MaxI(1, penW), border) : nullptr;
    HGDIOBJ ob = SelectObject(dc, br ? (HGDIOBJ)br : GetStockObject(NULL_BRUSH));
    HGDIOBJ op = SelectObject(dc, pn ? (HGDIOBJ)pn : GetStockObject(NULL_PEN));
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, MaxI(0, r * 2), MaxI(0, r * 2));
    SelectObject(dc, ob); SelectObject(dc, op); if (br) DeleteObject(br); if (pn) DeleteObject(pn);
}
inline void DrawCircle(HDC dc, int cx, int cy, int r, COLORREF fill, COLORREF border = CLR_INVALID) {
    HBRUSH br = fill != CLR_INVALID ? CreateSolidBrush(fill) : nullptr;
    HPEN   pn = border != CLR_INVALID ? CreatePen(PS_SOLID, 1, border) : nullptr;
    HGDIOBJ ob = SelectObject(dc, br ? (HGDIOBJ)br : GetStockObject(NULL_BRUSH));
    HGDIOBJ op = SelectObject(dc, pn ? (HGDIOBJ)pn : GetStockObject(NULL_PEN));
    Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
    SelectObject(dc, ob); SelectObject(dc, op); if (br) DeleteObject(br); if (pn) DeleteObject(pn);
}
inline void DrawLabel(HDC dc, HFONT f, const RECT& rc, const wchar_t* text, COLORREF color, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX) {
    if (!text || !text[0]) return;
    HGDIOBJ o = f ? SelectObject(dc, f) : nullptr; SetBkMode(dc, TRANSPARENT); SetTextColor(dc, color);
    RECT r = rc; DrawTextW(dc, text, -1, &r, flags); if (o) SelectObject(dc, o);
}
inline void DrawIconClose(HDC dc, const RECT& rc, COLORREF c, int s) {
    const int cx = (rc.left+rc.right)/2, cy = (rc.top+rc.bottom)/2, d = MaxI(4, MinI(rc.right-rc.left, rc.bottom-rc.top)/4);
    HPEN pn = CreatePen(PS_SOLID, MaxI(1, s), c); HGDIOBJ o = SelectObject(dc, pn);
    MoveToEx(dc, cx-d, cy-d, nullptr); LineTo(dc, cx+d+1, cy+d+1);
    MoveToEx(dc, cx+d, cy-d, nullptr); LineTo(dc, cx-d-1, cy+d+1);
    SelectObject(dc, o); DeleteObject(pn);
}
inline void DrawIconReset(HDC dc, const RECT& rc, COLORREF c, int s) {
    const int cx = (rc.left+rc.right)/2, cy = (rc.top+rc.bottom)/2, r = MaxI(4, MinI(rc.right-rc.left, rc.bottom-rc.top)/4);
    HPEN pn = CreatePen(PS_SOLID, MaxI(1, s), c); HGDIOBJ o = SelectObject(dc, pn);
    Arc(dc, cx-r, cy-r, cx+r+1, cy+r+1, cx-r, cy, cx, cy-r);
    MoveToEx(dc, cx-r, cy-r/2, nullptr); LineTo(dc, cx-r, cy+1); LineTo(dc, cx-r/2+1, cy+1);
    SelectObject(dc, o); DeleteObject(pn);
}
inline void DrawIconChevron(HDC dc, int cx, int cy, int r, int dir, COLORREF c, int s) {
    HPEN pn = CreatePen(PS_SOLID, MaxI(1, s), c); HGDIOBJ o = SelectObject(dc, pn);
    if (dir == 0) { MoveToEx(dc, cx-r/2, cy-r, nullptr); LineTo(dc, cx+r/2, cy); LineTo(dc, cx-r/2, cy+r); }
    else          { MoveToEx(dc, cx-r, cy-r/2, nullptr); LineTo(dc, cx, cy+r/2); LineTo(dc, cx+r, cy-r/2); }
    SelectObject(dc, o); DeleteObject(pn);
}
inline void DrawIconCheck(HDC dc, const RECT& b, COLORREF c, int s) {
    const int w = b.right - b.left, h = b.bottom - b.top;
    HPEN pn = CreatePen(PS_SOLID, MaxI(2, s), c); HGDIOBJ o = SelectObject(dc, pn);
    MoveToEx(dc, b.left+w*22/100, b.top+h*52/100, nullptr); LineTo(dc, b.left+w*43/100, b.top+h*74/100); LineTo(dc, b.left+w*78/100, b.top+h*28/100);
    SelectObject(dc, o); DeleteObject(pn);
}
inline void DrawIconSettings(HDC dc, const RECT& rc, COLORREF c, int s) {
    const int cx = (rc.left+rc.right)/2, cy = (rc.top+rc.bottom)/2;
    const int rO = MaxI(4, MinI(rc.right-rc.left, rc.bottom-rc.top)*25/100), rI = MaxI(2, rO*45/100), d = rO + MaxI(2, rO/3), dg = d*72/100, ig = rO*72/100;
    HPEN pn = CreatePen(PS_SOLID, MaxI(1, s), c); HGDIOBJ op = SelectObject(dc, pn), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, cx-rO, cy-rO, cx+rO+1, cy+rO+1); Ellipse(dc, cx-rI, cy-rI, cx+rI+1, cy+rI+1);
    MoveToEx(dc, cx, cy-d, nullptr); LineTo(dc, cx, cy-rO); MoveToEx(dc, cx, cy+rO, nullptr); LineTo(dc, cx, cy+d+1);
    MoveToEx(dc, cx-d, cy, nullptr); LineTo(dc, cx-rO, cy); MoveToEx(dc, cx+rO, cy, nullptr); LineTo(dc, cx+d+1, cy);
    MoveToEx(dc, cx-dg, cy-dg, nullptr); LineTo(dc, cx-ig, cy-ig); MoveToEx(dc, cx+ig, cy+ig, nullptr); LineTo(dc, cx+dg+1, cy+dg+1);
    MoveToEx(dc, cx+dg, cy-dg, nullptr); LineTo(dc, cx+ig, cy-ig); MoveToEx(dc, cx-ig, cy+ig, nullptr); LineTo(dc, cx-dg-1, cy+dg+1);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(pn);
}
inline void DrawIconPin(HDC dc, const RECT& rc, COLORREF c, bool pinned, int s) {
    const int cx = (rc.left+rc.right)/2, cy = (rc.top+rc.bottom)/2, u = MaxI(2, MinI(rc.right-rc.left, rc.bottom-rc.top)/6);
    HPEN pn = CreatePen(PS_SOLID, MaxI(1, s), c); HBRUSH br = pinned ? CreateSolidBrush(c) : nullptr;
    HGDIOBJ op = SelectObject(dc, pn), ob = SelectObject(dc, br ? (HGDIOBJ)br : GetStockObject(NULL_BRUSH));
    Rectangle(dc, cx-u, cy-u*2, cx+u+1, cy);
    MoveToEx(dc, cx-u*3/2, cy, nullptr); LineTo(dc, cx+u*3/2+1, cy);
    MoveToEx(dc, cx, cy, nullptr); LineTo(dc, cx, cy+u*2+1);
    SelectObject(dc, ob); SelectObject(dc, op); if (br) DeleteObject(br); DeleteObject(pn);
}
inline void DrawSwitch(HDC dc, const RECT& pill, bool on, bool hot, const Palette& pal) {
    const int h = pill.bottom - pill.top, pad = MaxI(2, h/6), kr = MaxI(3, (h - 2*pad)/2);
    DrawRoundRect(dc, pill, h/2, on ? pal.accent : (hot ? pal.controlH : pal.control), on ? pal.accentText : pal.border, 1);
    DrawCircle(dc, on ? (pill.right - pad - kr) : (pill.left + pad + kr), (pill.top + pill.bottom)/2, kr, pal.thumb,
               pal.isLight ? (on ? pal.accentText : pal.borderLt) : CLR_INVALID);
}
inline bool PtIn(const RECT& rc, int x, int y) { return x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom; }
} // namespace gui
