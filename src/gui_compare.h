// gui_compare.h -- Studio Compare Workspace Pane (Wipe / Side-by-Side / A-B / Diff)
//
// Embedded directly to the LEFT of the V3 control panel inside the same window
// (never a detached popup). Designed specifically for rigorous video quality
// evaluation:
//   * Strict frame pairing: renders paired (origBgr, procBgr) tagged with exact
//     (frameId, pts100ns, paramRev, processed, reInferred).
//   * Identical geometry & color management: both sides share ONE integer crop
//     transform and the exact same BT.709 limited-range NV12->BGR24 conversion.
//   * Exact pixel inspection: Fit (HALFTONE), 10%..1000% fixed presets & manual
//     entry (nearest-neighbor COLORONCOLOR at >=100%, HALFTONE at <100%).
//   * Persistent view state: splitPct, zoomPct, and normalized pan (panX, panY)
//     survive switching across Wipe / Side-by-Side / A-B / Difference.
//   * Transparent Difference map: explicitly labels color space, metric formula,
//     gain multiplier, and mean/max delta (BT.709 |dY| or RGB L-inf max(|dRGB|)).
#pragma once
#include "gui_theme.h"
#include <stdlib.h>
#include <math.h>
namespace gui {
enum CompareMode {
    kCmpWipe       = 0,
    kCmpSideBySide = 1,
    kCmpAB         = 2,
    kCmpDiff       = 3,
};
enum CompareZoom {
    kZoomFit    = 0,
    kZoomMinPct = 10,
    kZoomMaxPct = 1000,
    kZoom100    = 100,
    kZoom200    = 200,
    kZoom400    = 400,
};
static const int kZoomPresets[] = {
    0, 10, 25, 50, 75,
    100, 200, 300, 400, 500, 600, 700, 800, 900, 1000
};
static const int kZoomPresetCount = (int)(sizeof(kZoomPresets) / sizeof(kZoomPresets[0]));
enum CompareDiffMetric {
    kDiffLumaY  = 0, // BT.709 Y = 0.2126R + 0.7152G + 0.0722B -> |Y_enh - Y_orig| * gain
    kDiffRgbMax = 1, // BT.709 RGB L-inf -> max(|dR|, |dG|, |dB|) * gain
};
// Borrowed/copied paired frame view provided by the host (locked during Paint)
struct CompareFrameView {
    const BYTE* origBgr      = nullptr; // packed top-down BGR24 (w * h * 3)
    const BYTE* procBgr      = nullptr; // packed top-down BGR24 (w * h * 3)
    int         w            = 0;
    int         h            = 0;
    LONG        seq          = 0;       // increments whenever pixels or slot change
    uint64_t    frameId      = 0;       // monotonic frame number paired at Receive()
    int64_t     pts100ns     = 0;       // DirectShow REFERENCE_TIME (100ns ticks)
    bool        hasPts       = false;
    bool        processed    = false;   // true if DLSSNR actually ran on this frame
    bool        reInferred   = false;   // true if re-inferred while paused/frozen
    LONG        paramRev     = 0;
    int         ringIndex    = 0;       // 0 .. ringCount-1 (oldest .. newest)
    int         ringCount    = 0;
    bool        frozen       = false;   // compare buffer frozen on selected frame
    bool        playerPaused = false;   // DirectShow filter currently in State_Paused
    bool        enabled      = true;
    int         colorMatrix  = 0;       // 0=BT.709, 1=BT.601, 2=BT.2020
    bool        fullRange    = false;
    int         transferFunc = 0;       // 0=SDR, 1=PQ HDR10, 2=HLG HDR
    const wchar_t* colorSpace = L"BT.709 Limited";
};
enum CmpHit {
    kCmpHitNone = 0,
    kCmpHitMode0,      // Wipe
    kCmpHitMode1,      // Side-by-Side
    kCmpHitMode2,      // A/B Toggle
    kCmpHitMode3,      // Difference
    kCmpHitZoomEdit,   // Zoom text area (click to manually enter 10..1000%)
    kCmpHitZoomDrop,   // Zoom chevron dropdown (presets)
    kCmpHitDiffMetric, // Diff formula toggle (|dY| / dRGB)
    kCmpHitDiffGain,   // Diff gain cycle (1x / 4x / 8x)
    kCmpHitDivider,    // Wipe vertical divider grab handle
    kCmpHitCanvas,     // Image canvas (pan / A-B hold)
    kCmpHitPlayPause,  // Freeze/Resume or Play/Pause
    kCmpHitScrubber,   // Frame ring buffer scrubber
    kCmpHitStepPrev,   // Previous frame (-1)
    kCmpHitStepNext,   // Next frame (+1 / live step)
    kCmpHitReinfer,    // Re-infer current paused frame
    kCmpHitResetView,  // Reset zoom/pan/split
};
struct CompareView {
    // Persistent view parameters (preserved across all 4 modes!)
    int   mode       = kCmpWipe;
    int   zoomPct    = kZoomFit;  // 0 = Fit, 10..1000 = percentage
    float splitFrac  = 0.50f;     // [0.02 .. 0.98]
    float panX       = 0.50f;     // normalized center in source image [0..1]
    float panY       = 0.50f;     // normalized center in source image [0..1]
    // Difference map configuration
    int   diffMetric = kDiffLumaY;
    int   diffGain   = 4;         // 1, 4, or 8
    // Transient interactive state
    bool  abShowOrig    = false;  // true while holding mouse/Space in A/B mode
    bool  dragDivider   = false;
    bool  dragPan       = false;
    bool  dragScrub     = false;
    int   dragStartX    = 0;
    int   dragStartY    = 0;
    float dragStartPanX = 0.5f;
    float dragStartPanY = 0.5f;
    CmpHit hot          = kCmpHitNone;
    CmpHit pressed      = kCmpHitNone;
    // Layout rects (recomputed on Layout())
    RECT  rcRoot        = {};
    RECT  rcToolbar     = {};
    RECT  rcViewport    = {};
    RECT  rcTransport   = {};
    RECT  rcModeBtn[4]  = {};
    RECT  rcZoomBtn     = {};
    RECT  rcZoomEdit    = {};
    RECT  rcZoomDrop    = {};
    RECT  rcDiffMetric  = {};
    RECT  rcDiffGain    = {};
    RECT  rcPlayBtn     = {};
    RECT  rcScrubBar    = {};
    RECT  rcStepPrev    = {};
    RECT  rcStepNext    = {};
    RECT  rcReinfer     = {};
    RECT  rcResetView   = {};
    // Cached last viewport geometry for pixel-accurate panning & split dragging
    RECT  lastDstA      = {};     // main viewport dst rect (or left pane in SBS)
    RECT  lastDstB      = {};     // right pane dst rect in SBS
    int   lastSrcW      = 1;
    int   lastSrcH      = 1;
    int   lastImgW      = 0;
    int   lastImgH      = 0;
    int   lastSplitX    = 0;
    // Cached difference map buffer (rebuilt only when seq/metric/gain/size changes)
    BYTE* diffBuf       = nullptr;
    size_t diffCap      = 0;
    int   diffW         = 0;
    int   diffH         = 0;
    LONG  diffSeq       = -1;
    int   diffBuiltMet  = -1;
    int   diffBuiltGain = -1;
    double diffMean     = 0.0;
    int    diffMax      = 0;
    ~CompareView() {
        if (diffBuf) { free(diffBuf); diffBuf = nullptr; }
    }
    static void FormatZoomLabel(int pct, bool en, wchar_t* buf, size_t cch) {
        if (pct <= 0) wcsncpy_s(buf, cch, en ? L"Fit" : L"适应窗口", _TRUNCATE);
        else          _snwprintf_s(buf, cch, _TRUNCATE, L"%d%%", ClampI(pct, kZoomMinPct, kZoomMaxPct));
    }
    int EffectiveFitPct() const {
        if (lastImgW <= 0) return 100;
        const int dw = lastDstA.right - lastDstA.left;
        if (dw <= 0) return 100;
        return ClampI((int)((double)dw * 100.0 / (double)lastImgW + 0.5), kZoomMinPct, kZoomMaxPct);
    }
    bool CanPan() const {
        return zoomPct > 0 && lastImgW > 0 && lastImgH > 0 &&
               (lastSrcW < lastImgW || lastSrcH < lastImgH);
    }
    void SetZoomPct(int pct) {
        zoomPct = (pct <= 0) ? kZoomFit : ClampI(pct, kZoomMinPct, kZoomMaxPct);
    }
    // Step smoothly along presets on mouse wheel (dir > 0 = zoom in, dir < 0 = zoom out)
    bool StepZoomWheel(int dir) {
        const int cur = (zoomPct <= 0) ? EffectiveFitPct() : zoomPct;
        int next = zoomPct;
        if (dir > 0) {
            next = kZoomMaxPct;
            for (int i = 1; i < kZoomPresetCount; ++i) {
                if (kZoomPresets[i] > cur) { next = kZoomPresets[i]; break; }
            }
        } else {
            next = kZoomMinPct;
            for (int i = kZoomPresetCount - 1; i >= 1; --i) {
                if (kZoomPresets[i] < cur) { next = kZoomPresets[i]; break; }
            }
        }
        if (next == zoomPct) return false;
        zoomPct = next;
        return true;
    }
    void ResetView() {
        zoomPct   = kZoomFit;
        splitFrac = 0.50f;
        panX      = 0.50f;
        panY      = 0.50f;
    }
    void Layout(const RECT& area, const Theme& th, bool isEn) {
        rcRoot = area;
        const int padX   = th.Dip(12);
        const int topH   = th.Dip(36);
        const int botH   = th.Dip(50);
        rcToolbar   = RECT{ area.left, area.top, area.right, area.top + topH };
        rcTransport = RECT{ area.left, area.bottom - botH, area.right, area.bottom };
        rcViewport  = RECT{ area.left + padX, rcToolbar.bottom + th.Dip(4),
                            area.right - padX, rcTransport.top - th.Dip(4) };
        // Top toolbar: [ Wipe | Side-by-Side | A/B | Diff ]   ...   [ Diff opts ] [ Zoom v ]
        const wchar_t* modeZh[4] = { L"分割线", L"并排", L"A/B", L"差异" };
        const wchar_t* modeEn[4] = { L"Wipe", L"Side-by-Side", L"A/B", L"Diff" };
        HDC dc = CreateCompatibleDC(nullptr);
        const int btnH = th.Dip(26);
        const int by   = rcToolbar.top + (topH - btnH) / 2;
        int x = area.left + padX;
        for (int i = 0; i < 4; ++i) {
            const wchar_t* lb = isEn ? modeEn[i] : modeZh[i];
            int bw = MaxI(th.Dip(46), Theme::TextW(dc, th.fSmallBold, lb) + th.Dip(18));
            rcModeBtn[i] = RECT{ x, by, x + bw, by + btnH };
            x += bw + th.Dip(4);
        }
        // Right cluster of toolbar: split zoom box [ text (edit) | v (presets) ]
        int rx = area.right - padX;
        {
            wchar_t zl[24];
            FormatZoomLabel(zoomPct, isEn, zl, _countof(zl));
            const int dropW = th.Dip(22);
            const int txtW  = MaxI(th.Dip(64),
                                   MaxI(Theme::TextW(dc, th.fSmallBold, zl),
                                        Theme::TextW(dc, th.fSmallBold, L"1000%")) + th.Dip(16));
            const int zw = txtW + dropW;
            rcZoomBtn  = RECT{ rx - zw, by, rx, by + btnH };
            rcZoomDrop = RECT{ rcZoomBtn.right - dropW, by, rcZoomBtn.right, by + btnH };
            rcZoomEdit = RECT{ rcZoomBtn.left, by, rcZoomDrop.left, by + btnH };
            rx = rcZoomBtn.left - th.Dip(6);
        }
        if (mode == kCmpDiff) {
            const int gw = th.Dip(38);
            rcDiffGain = RECT{ rx - gw, by, rx, by + btnH };
            rx = rcDiffGain.left - th.Dip(4);
            const wchar_t* ml = (diffMetric == kDiffLumaY) ? L"|\x0394Y|" : L"\x0394RGB";
            int mw = MaxI(th.Dip(46), Theme::TextW(dc, th.fSmallBold, ml) + th.Dip(14));
            rcDiffMetric = RECT{ rx - mw, by, rx, by + btnH };
        } else {
            rcDiffGain   = RECT{};
            rcDiffMetric = RECT{};
        }
        // Bottom transport bar:
        // Row 1 (top 16 DIP): Frame scrubber rail across full width
        // Row 2 (bottom 26 DIP): [ Play/Pause ]  #frame · PTS     [ -1 ] [ +1 逐帧 ] [ 重推 ] [ 复位 ]
        const int scrubH = th.Dip(14);
        rcScrubBar = RECT{ area.left + padX, rcTransport.top + th.Dip(3),
                           area.right - padX, rcTransport.top + th.Dip(3) + scrubH };
        const int row2Y = rcScrubBar.bottom + th.Dip(4);
        const int row2H = th.Dip(24);
        rcPlayBtn = RECT{ area.left + padX, row2Y, area.left + padX + th.Dip(28), row2Y + row2H };
        int brx = area.right - padX;
        {
            const int rw = th.Dip(26);
            rcResetView = RECT{ brx - rw, row2Y, brx, row2Y + row2H };
            brx = rcResetView.left - th.Dip(4);
            const wchar_t* reTxt = isEn ? L"Re-infer" : L"重推";
            int rew = MaxI(th.Dip(44), Theme::TextW(dc, th.fSmallBold, reTxt) + th.Dip(14));
            rcReinfer = RECT{ brx - rew, row2Y, brx, row2Y + row2H };
            brx = rcReinfer.left - th.Dip(6);
            const wchar_t* nextTxt = isEn ? L"Step +" : L"逐帧 +";
            int nw = MaxI(th.Dip(50), Theme::TextW(dc, th.fSmallBold, nextTxt) + th.Dip(12));
            rcStepNext = RECT{ brx - nw, row2Y, brx, row2Y + row2H };
            brx = rcStepNext.left - th.Dip(3);
            const int pw = th.Dip(26);
            rcStepPrev = RECT{ brx - pw, row2Y, brx, row2Y + row2H };
        }
        if (dc) DeleteDC(dc);
    }
    CmpHit HitTest(int x, int y) const {
        if (!PtIn(rcRoot, x, y)) return kCmpHitNone;
        for (int i = 0; i < 4; ++i)
            if (PtIn(rcModeBtn[i], x, y)) return (CmpHit)(kCmpHitMode0 + i);
        if (PtIn(rcZoomDrop, x, y))   return kCmpHitZoomDrop;
        if (PtIn(rcZoomEdit, x, y))   return kCmpHitZoomEdit;
        if (mode == kCmpDiff) {
            if (PtIn(rcDiffMetric, x, y)) return kCmpHitDiffMetric;
            if (PtIn(rcDiffGain, x, y))   return kCmpHitDiffGain;
        }
        if (PtIn(rcScrubBar, x, y))   return kCmpHitScrubber;
        if (PtIn(rcPlayBtn, x, y))    return kCmpHitPlayPause;
        if (PtIn(rcStepPrev, x, y))   return kCmpHitStepPrev;
        if (PtIn(rcStepNext, x, y))   return kCmpHitStepNext;
        if (PtIn(rcReinfer, x, y))    return kCmpHitReinfer;
        if (PtIn(rcResetView, x, y))  return kCmpHitResetView;
        if (PtIn(rcViewport, x, y)) {
            if (mode == kCmpWipe && lastImgW > 0 && abs(x - lastSplitX) <= 12)
                return kCmpHitDivider;
            return kCmpHitCanvas;
        }
        return kCmpHitNone;
    }
    // Map a scrub bar X click/drag to ring index [0 .. ringCount-1]
    int RingIndexFromScrubX(int x, int ringCount) const {
        if (ringCount <= 1) return 0;
        const int x0 = rcScrubBar.left + 6;
        const int x1 = rcScrubBar.right - 6;
        if (x1 <= x0) return 0;
        float t = (float)(x - x0) / (float)(x1 - x0);
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        return ClampI((int)(t * (float)(ringCount - 1) + 0.5f), 0, ringCount - 1);
    }
    void SetSplitFromX(int x) {
        if (lastDstA.right <= lastDstA.left) return;
        float f = (float)(x - lastDstA.left) / (float)(lastDstA.right - lastDstA.left);
        if (f < 0.02f) f = 0.02f;
        if (f > 0.98f) f = 0.98f;
        splitFrac = f;
    }
    void ApplyPanDelta(int dx, int dy) {
        if (lastImgW <= 0 || lastImgH <= 0) return;
        const int paneW = MaxI(1, lastDstA.right - lastDstA.left);
        const int paneH = MaxI(1, lastDstA.bottom - lastDstA.top);
        const float dSrcX = (float)dx * (float)lastSrcW / (float)paneW;
        const float dSrcY = (float)dy * (float)lastSrcH / (float)paneH;
        panX = dragStartPanX - dSrcX / (float)lastImgW;
        panY = dragStartPanY - dSrcY / (float)lastImgH;
        if (panX < 0.0f) panX = 0.0f;
        if (panX > 1.0f) panX = 1.0f;
        if (panY < 0.0f) panY = 0.0f;
        if (panY > 1.0f) panY = 1.0f;
    }
    // Guarantees both Original and Enhanced always use the EXACT same source
    // pixel region and exact same scaling factor (1x/2x/4x pixel-exact when zoomed).
    struct CropPlan {
        int srcX = 0, srcY = 0, srcW = 0, srcH = 0;
        RECT dst = {};
        bool nearest = false;
    };
    CropPlan ComputeCrop(const RECT& box, int imgW, int imgH) const {
        CropPlan p{};
        const int bw = box.right - box.left;
        const int bh = box.bottom - box.top;
        if (bw <= 0 || bh <= 0 || imgW <= 0 || imgH <= 0) return p;
        if (zoomPct <= 0) {
            int dw = bw, dh = bh;
            if ((long long)dw * imgH > (long long)dh * imgW)
                dw = MaxI(1, (int)((long long)dh * imgW / imgH));
            else
                dh = MaxI(1, (int)((long long)dw * imgH / imgW));
            p.srcX = 0; p.srcY = 0; p.srcW = imgW; p.srcH = imgH;
            p.dst.left   = box.left + (bw - dw) / 2;
            p.dst.top    = box.top  + (bh - dh) / 2;
            p.dst.right  = p.dst.left + dw;
            p.dst.bottom = p.dst.top  + dh;
            p.nearest    = (dw >= imgW && dh >= imgH);
            return p;
        }
        const int pct = ClampI(zoomPct, kZoomMinPct, kZoomMaxPct);
        int visSrcW = imgW, visSrcH = imgH, dw = bw, dh = bh;
        if (pct >= 100 && (pct % 100) == 0) {
            // Exact integer pixel zoom (100%..1000%) -> exact square NxN pixel blocks
            const int mult = pct / 100;
            visSrcW = MinI(imgW, MaxI(1, bw / mult));
            visSrcH = MinI(imgH, MaxI(1, bh / mult));
            dw = visSrcW * mult;
            dh = visSrcH * mult;
        } else {
            // Arbitrary percentage (e.g. 10%, 25%, 50%, 75%, 150%, 350%)
            const double sc = (double)pct / 100.0;
            const int fullW = MaxI(1, (int)((double)imgW * sc + 0.5));
            const int fullH = MaxI(1, (int)((double)imgH * sc + 0.5));
            if (fullW <= bw) {
                visSrcW = imgW;
                dw      = fullW;
            } else {
                visSrcW = ClampI((int)((double)bw / sc + 0.5), 1, imgW);
                dw      = MinI(bw, MaxI(1, (int)((double)visSrcW * sc + 0.5)));
            }
            if (fullH <= bh) {
                visSrcH = imgH;
                dh      = fullH;
            } else {
                visSrcH = ClampI((int)((double)bh / sc + 0.5), 1, imgH);
                dh      = MinI(bh, MaxI(1, (int)((double)visSrcH * sc + 0.5)));
            }
        }
        int sx = (int)(panX * (float)imgW + 0.5f) - visSrcW / 2;
        int sy = (int)(panY * (float)imgH + 0.5f) - visSrcH / 2;
        sx = ClampI(sx, 0, MaxI(0, imgW - visSrcW));
        sy = ClampI(sy, 0, MaxI(0, imgH - visSrcH));
        p.srcX = sx; p.srcY = sy; p.srcW = visSrcW; p.srcH = visSrcH;
        p.dst.left   = box.left + (bw - dw) / 2;
        p.dst.top    = box.top  + (bh - dh) / 2;
        p.dst.right  = p.dst.left + dw;
        p.dst.bottom = p.dst.top  + dh;
        p.nearest    = (pct >= 100);
        return p;
    }
    // Converts paired BT.709 BGR24 frames into an amplified BGR24 difference map.
    // Explicitly caches result by (seq, diffMetric, diffGain, w, h).
    static inline void HeatColor(int v, BYTE& outB, BYTE& outG, BYTE& outR) {
        // Dark navy (0) -> deep blue (64) -> cyan (128) -> amber/yellow (192) -> bright red/white (255)
        if (v <= 0) { outR = 14; outG = 18; outB = 26; return; }
        if (v < 64) {
            outR = (BYTE)(14 + (20 * v) / 64);
            outG = (BYTE)(18 + (56 * v) / 64);
            outB = (BYTE)(26 + (134 * v) / 64);
        } else if (v < 128) {
            int t = v - 64;
            outR = (BYTE)(34 + (26 * t) / 64);
            outG = (BYTE)(74 + (116 * t) / 64);
            outB = (BYTE)(160 + (60 * t) / 64);
        } else if (v < 192) {
            int t = v - 128;
            outR = (BYTE)(60 + (182 * t) / 64);
            outG = (BYTE)(190 + (16 * t) / 64);
            outB = (BYTE)(220 - (164 * t) / 64);
        } else {
            int t = v - 192;
            outR = (BYTE)(242 + (13 * t) / 63);
            outG = (BYTE)(206 - (124 * t) / 63);
            outB = (BYTE)(56 - (26 * t) / 63);
        }
    }
    void EnsureDiffBuffer(const CompareFrameView& f) {
        if (!f.origBgr || !f.procBgr || f.w <= 0 || f.h <= 0) return;
        if (diffBuf && diffW == f.w && diffH == f.h &&
            diffSeq == f.seq && diffBuiltMet == diffMetric && diffBuiltGain == diffGain) {
            return;
        }
        const size_t pixels = (size_t)f.w * (size_t)f.h;
        const size_t bytes  = pixels * 3;
        if (diffCap < bytes) {
            BYTE* nb = (BYTE*)realloc(diffBuf, bytes);
            if (!nb) return;
            diffBuf = nb;
            diffCap = bytes;
        }
        const BYTE* a = f.origBgr;
        const BYTE* b = f.procBgr;
        BYTE* d = diffBuf;
        uint64_t sumDelta = 0;
        int maxDelta = 0;
        const int gain = diffGain;
        if (diffMetric == kDiffLumaY) {
            // Luma weights matching the preview RGB primaries (Q8, sum = 256).
            // Tone-mapped HDR previews are already gamut-mapped to BT.709 sRGB.
            int wR = 54, wG = 183, wB = 19; // BT.709
            if (f.transferFunc == 0) {
                if (f.colorMatrix == 1)      { wR = 77; wG = 150; wB = 29; } // BT.601
                else if (f.colorMatrix == 2) { wR = 67; wG = 174; wB = 15; } // BT.2020
            }
            for (size_t i = 0; i < pixels; ++i) {
                const size_t o = i * 3;
                const int yA = (wB * (int)a[o + 0] + wG * (int)a[o + 1] + wR * (int)a[o + 2] + 128) >> 8;
                const int yB = (wB * (int)b[o + 0] + wG * (int)b[o + 1] + wR * (int)b[o + 2] + 128) >> 8;
                const int delta = (yB >= yA) ? (yB - yA) : (yA - yB);
                sumDelta += (uint64_t)delta;
                if (delta > maxDelta) maxDelta = delta;
                int amp = delta * gain;
                if (amp > 255) amp = 255;
                HeatColor(amp, d[o + 0], d[o + 1], d[o + 2]);
            }
        } else {
            // BT.709 RGB L-infinity: max(|dR|, |dG|, |dB|)
            for (size_t i = 0; i < pixels; ++i) {
                const size_t o = i * 3;
                const int db = abs((int)b[o + 0] - (int)a[o + 0]);
                const int dg = abs((int)b[o + 1] - (int)a[o + 1]);
                const int dr = abs((int)b[o + 2] - (int)a[o + 2]);
                const int delta = MaxI(dr, MaxI(dg, db));
                sumDelta += (uint64_t)delta;
                if (delta > maxDelta) maxDelta = delta;
                int amp = delta * gain;
                if (amp > 255) amp = 255;
                HeatColor(amp, d[o + 0], d[o + 1], d[o + 2]);
            }
        }
        diffW         = f.w;
        diffH         = f.h;
        diffSeq       = f.seq;
        diffBuiltMet  = diffMetric;
        diffBuiltGain = diffGain;
        diffMean      = pixels > 0 ? ((double)sumDelta / (double)pixels) : 0.0;
        diffMax       = maxDelta;
    }
    static void BlitCrop(HDC dc, const BYTE* bgr, int imgW, int imgH, const CropPlan& p) {
        if (!bgr || imgW <= 0 || imgH <= 0 || p.srcW <= 0 || p.srcH <= 0) return;
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth       = imgW;
        bi.bmiHeader.biHeight      = -imgH; // top-down BGR24
        bi.bmiHeader.biPlanes      = 1;
        bi.bmiHeader.biBitCount    = 24;
        bi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, p.nearest ? COLORONCOLOR : HALFTONE);
        if (!p.nearest) SetBrushOrgEx(dc, 0, 0, nullptr);
        // StretchDIBits with top-down DIB (biHeight < 0): ySrc is measured from bottom of
        // the DIB in Windows GDI, so flip Y carefully: ySrcBottom = imgH - (p.srcY + p.srcH).
        const int ySrcDIB = imgH - (p.srcY + p.srcH);
        StretchDIBits(dc,
                      p.dst.left, p.dst.top, p.dst.right - p.dst.left, p.dst.bottom - p.dst.top,
                      p.srcX, ySrcDIB, p.srcW, p.srcH,
                      bgr, &bi, DIB_RGB_COLORS, SRCCOPY);
    }
    static void DrawBadge(HDC dc, const Theme& th, int x, int y, const wchar_t* text,
                          bool alignRight, COLORREF borderClr) {
        const Palette& pal = th.pal;
        const int h = th.Dip(22);
        const int w = Theme::TextW(dc, th.fSmallBold, text) + th.Dip(16);
        RECT r = alignRight ? RECT{ x - w, y, x, y + h } : RECT{ x, y, x + w, y + h };
        DrawRoundRect(dc, r, th.radius, pal.surface, borderClr, 1);
        DrawLabel(dc, th.fSmallBold, r, text, pal.text,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    void Paint(HDC dc, const Theme& th, const CompareFrameView& f, bool isEn) {
        const Palette& pal = th.pal;
        const int stroke = MaxI(1, th.Dip(1));
        // Workspace background
        FillSolid(dc, rcRoot, pal.bg);
        const wchar_t* modeZh[4] = { L"分割线", L"并排", L"A/B", L"差异" };
        const wchar_t* modeEn[4] = { L"Wipe", L"Side-by-Side", L"A/B", L"Diff" };
        for (int i = 0; i < 4; ++i) {
            const bool sel = (mode == i);
            const bool h   = (hot == (CmpHit)(kCmpHitMode0 + i));
            COLORREF bg = sel ? pal.selBg : (h ? pal.controlH : pal.control);
            COLORREF bd = sel ? pal.accentText : (h ? pal.borderLt : pal.border);
            COLORREF fg = sel ? pal.selText : pal.textDim;
            DrawRoundRect(dc, rcModeBtn[i], th.radius, bg, bd);
            DrawLabel(dc, sel ? th.fSmallBold : th.fSmall, rcModeBtn[i],
                      isEn ? modeEn[i] : modeZh[i], fg,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        // Diff metric + gain controls (when in Diff mode)
        if (mode == kCmpDiff) {
            const wchar_t* ml = (diffMetric == kDiffLumaY) ? L"|\x0394Y|" : L"\x0394RGB";
            DrawRoundRect(dc, rcDiffMetric, th.radius,
                          hot == kCmpHitDiffMetric ? pal.controlH : pal.control,
                          hot == kCmpHitDiffMetric ? pal.accentText : pal.border);
            DrawLabel(dc, th.fSmallBold, rcDiffMetric, ml, pal.text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            wchar_t gt[12];
            _snwprintf_s(gt, _countof(gt), _TRUNCATE, L"%d\x00D7", diffGain);
            DrawRoundRect(dc, rcDiffGain, th.radius,
                          hot == kCmpHitDiffGain ? pal.controlH : pal.control,
                          hot == kCmpHitDiffGain ? pal.accentText : pal.border);
            DrawLabel(dc, th.fSmallBold, rcDiffGain, gt, pal.accentText,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        // Split zoom control: [ clickable numeric value | v dropdown ]
        {
            const bool hEdit = (hot == kCmpHitZoomEdit);
            const bool hDrop = (hot == kCmpHitZoomDrop);
            const bool hAny  = hEdit || hDrop;
            DrawRoundRect(dc, rcZoomBtn, th.radius, pal.control,
                          hAny ? pal.accentText : pal.border);
            if (hEdit) {
                RECT hl = { rcZoomEdit.left + 1, rcZoomEdit.top + 1, rcZoomEdit.right, rcZoomEdit.bottom - 1 };
                FillSolid(dc, hl, pal.controlH);
            } else if (hDrop) {
                RECT hl = { rcZoomDrop.left + 1, rcZoomDrop.top + 1, rcZoomDrop.right - 1, rcZoomDrop.bottom - 1 };
                FillSolid(dc, hl, pal.controlH);
            }
            // Subtle vertical separator between manual input text and dropdown chevron
            FillSolid(dc, RECT{ rcZoomDrop.left, rcZoomBtn.top + th.Dip(4),
                                rcZoomDrop.left + 1, rcZoomBtn.bottom - th.Dip(4) },
                      pal.border);
            wchar_t zl[24];
            FormatZoomLabel(zoomPct, isEn, zl, _countof(zl));
            RECT zt = { rcZoomEdit.left + th.Dip(6), rcZoomEdit.top,
                        rcZoomEdit.right - th.Dip(6), rcZoomEdit.bottom };
            DrawLabel(dc, th.fSmallBold, zt, zl, pal.text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            DrawIconChevron(dc, (rcZoomDrop.left + rcZoomDrop.right) / 2,
                            (rcZoomDrop.top + rcZoomDrop.bottom) / 2,
                            th.Dip(3), 1, hDrop ? pal.text : pal.textDim, stroke);
        }
        DrawRoundRect(dc, rcViewport, th.radius, pal.surface, pal.border, 1);
        RECT inner = rcViewport;
        InflateRect(&inner, -1, -1);
        lastImgW = f.w;
        lastImgH = f.h;
        if (!f.origBgr || !f.procBgr || f.w <= 0 || f.h <= 0 ||
            inner.right <= inner.left || inner.bottom <= inner.top) {
            lastDstA = inner;
            lastDstB = RECT{};
            const int cw = MinI(inner.right - inner.left - th.Dip(24), th.Dip(340));
            const int ch = th.Dip(96);
            RECT card = { (inner.left + inner.right - cw) / 2,
                          (inner.top + inner.bottom - ch) / 2,
                          (inner.left + inner.right + cw) / 2,
                          (inner.top + inner.bottom + ch) / 2 };
            DrawRoundRect(dc, card, th.radius * 2, pal.bg, pal.border);
            RECT l1 = { card.left + th.padX, card.top + th.Dip(18), card.right - th.padX, card.top + th.Dip(40) };
            RECT l2 = { card.left + th.padX, l1.bottom + th.Dip(4), card.right - th.padX, card.bottom - th.Dip(12) };
            DrawLabel(dc, th.fBodyBold, l1,
                      f.enabled ? (isEn ? L"Waiting for paired video frames" : L"等待捕获配对视频帧")
                                : (isEn ? L"DLSSNR is disabled" : L"增强已关闭"),
                      pal.text, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
            DrawLabel(dc, th.fSmall, l2,
                      f.enabled ? (isEn ? L"Play video briefly to capture paired original & enhanced frames."
                                        : L"播放视频后将按帧号与 PTS 配对捕获原始帧与增强帧。")
                                : (isEn ? L"Enable DLSSNR on the right panel to compare."
                                        : L"请在右侧面板打开「启用 DLSSNR」以进行对比。"),
                      pal.textDim, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        } else {
            const int svCanvas = SaveDC(dc);
            IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
            if (mode == kCmpSideBySide) {
                const int gap = th.Dip(4);
                const int mid = (inner.left + inner.right) / 2;
                RECT boxL = { inner.left, inner.top, mid - gap / 2, inner.bottom };
                RECT boxR = { mid + gap - gap / 2, inner.top, inner.right, inner.bottom };
                CropPlan cL = ComputeCrop(boxL, f.w, f.h);
                CropPlan cR = ComputeCrop(boxR, f.w, f.h);
                lastDstA = cL.dst; lastDstB = cR.dst;
                lastSrcW = cL.srcW; lastSrcH = cL.srcH;
                BlitCrop(dc, f.origBgr, f.w, f.h, cL);
                BlitCrop(dc, f.procBgr, f.w, f.h, cR);
                FillSolid(dc, RECT{ boxL.right, inner.top, boxR.left, inner.bottom }, pal.border);
                DrawBadge(dc, th, cL.dst.left + th.Dip(8), cL.dst.top + th.Dip(8),
                          isEn ? L"Original" : L"原始", false, pal.border);
                DrawBadge(dc, th, cR.dst.left + th.Dip(8), cR.dst.top + th.Dip(8),
                          L"DLSSNR", false, pal.accentText);
            } else {
                CropPlan c = ComputeCrop(inner, f.w, f.h);
                lastDstA = c.dst; lastDstB = RECT{};
                lastSrcW = c.srcW; lastSrcH = c.srcH;
                if (mode == kCmpWipe) {
                    const int splitX = c.dst.left + (int)((float)(c.dst.right - c.dst.left) * splitFrac + 0.5f);
                    lastSplitX = splitX;
                    int s1 = SaveDC(dc);
                    IntersectClipRect(dc, c.dst.left, c.dst.top, splitX, c.dst.bottom);
                    BlitCrop(dc, f.origBgr, f.w, f.h, c);
                    RestoreDC(dc, s1);
                    int s2 = SaveDC(dc);
                    IntersectClipRect(dc, splitX, c.dst.top, c.dst.right, c.dst.bottom);
                    BlitCrop(dc, f.procBgr, f.w, f.h, c);
                    RestoreDC(dc, s2);
                    // Divider line + circular <> grab handle
                    const int lineW = MaxI(1, th.Dip(2));
                    FillSolid(dc, RECT{ splitX - lineW / 2, c.dst.top,
                                        splitX - lineW / 2 + lineW, c.dst.bottom },
                              RGB(0xFF, 0xFF, 0xFF));
                    const int cy = (c.dst.top + c.dst.bottom) / 2;
                    const int hr = th.Dip(12);
                    const bool hotDiv = (hot == kCmpHitDivider || dragDivider);
                    DrawCircle(dc, splitX, cy, hr,
                               hotDiv ? pal.accent : RGB(0x18, 0x19, 0x1B),
                               RGB(0xFF, 0xFF, 0xFF));
                    const COLORREF icClr = hotDiv ? pal.onAccent : RGB(0xFF, 0xFF, 0xFF);
                    DrawLabel(dc, th.fSmallBold,
                              RECT{ splitX - hr, cy - hr, splitX + hr, cy + hr },
                              L"\x2039\x203A", icClr,
                              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    DrawBadge(dc, th, c.dst.left + th.Dip(8), c.dst.top + th.Dip(8),
                              isEn ? L"Original" : L"原始", false, pal.border);
                    DrawBadge(dc, th, c.dst.right - th.Dip(8), c.dst.top + th.Dip(8),
                              L"DLSSNR", true, pal.accentText);
                } else if (mode == kCmpAB) {
                    BlitCrop(dc, abShowOrig ? f.origBgr : f.procBgr, f.w, f.h, c);
                    DrawBadge(dc, th, c.dst.left + th.Dip(8), c.dst.top + th.Dip(8),
                              abShowOrig ? (isEn ? L"A · Original" : L"A · 原始画面")
                                         : (isEn ? L"B · DLSSNR"   : L"B · DLSSNR 增强"),
                              false, abShowOrig ? pal.warn : pal.accentText);
                    DrawBadge(dc, th, c.dst.right - th.Dip(8), c.dst.top + th.Dip(8),
                              isEn ? L"Hold click / Space = Original" : L"按住画面 / 空格 = 原始",
                              true, pal.border);
                } else if (mode == kCmpDiff) {
                    EnsureDiffBuffer(f);
                    if (diffBuf) BlitCrop(dc, diffBuf, f.w, f.h, c);
                    // Explicit color space + formula + stats overlay (bottom-left)
                    const wchar_t* csName = (f.colorSpace && f.colorSpace[0]) ? f.colorSpace : L"BT.709";
                    wchar_t formula[160];
                    if (diffMetric == kDiffLumaY) {
                        _snwprintf_s(formula, _countof(formula), _TRUNCATE,
                                     isEn ? L"%s |dY| x%d  |  mean %.2f  max %d / 255"
                                          : L"%s 亮度差 |\x0394Y|\x00D7%d  |  均值 %.2f  峰值 %d/255",
                                     csName, diffGain, diffMean, diffMax);
                    } else {
                        _snwprintf_s(formula, _countof(formula), _TRUNCATE,
                                     isEn ? L"%s RGB L-inf max(|dRGB|) x%d  |  mean %.2f  max %d / 255"
                                          : L"%s RGB max(|\x0394RGB|)\x00D7%d  |  均值 %.2f  峰值 %d/255",
                                     csName, diffGain, diffMean, diffMax);
                    }
                    const int lh = th.Dip(22);
                    const int lw = Theme::TextW(dc, th.fSmall, formula) + th.Dip(78);
                    RECT leg = { inner.left + th.Dip(8), inner.bottom - lh - th.Dip(8),
                                 MinI(inner.right - th.Dip(8), inner.left + th.Dip(8) + lw),
                                 inner.bottom - th.Dip(8) };
                    DrawRoundRect(dc, leg, th.radius, pal.surface, pal.border);
                    // Mini color ramp bar inside legend
                    const int rampW = th.Dip(48);
                    const int rampH = th.Dip(8);
                    const int rampX = leg.left + th.Dip(8);
                    const int rampY = (leg.top + leg.bottom - rampH) / 2;
                    for (int k = 0; k < rampW; ++k) {
                        BYTE rb, rg, rr;
                        HeatColor((k * 255) / MaxI(1, rampW - 1), rb, rg, rr);
                        FillSolid(dc, RECT{ rampX + k, rampY, rampX + k + 1, rampY + rampH },
                                  RGB(rr, rg, rb));
                    }
                    RECT ftRc = { rampX + rampW + th.Dip(8), leg.top, leg.right - th.Dip(6), leg.bottom };
                    DrawLabel(dc, th.fSmall, ftRc, formula, pal.text,
                              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                    DrawBadge(dc, th, c.dst.left + th.Dip(8), c.dst.top + th.Dip(8),
                              isEn ? L"Difference Map (changed areas)" : L"差异图（高亮像素变化区）",
                              false, pal.accentText);
                }
                // Zoom / pixel-grid indicator badge (bottom-right when not in Fit mode)
                if (zoomPct > 0) {
                    wchar_t zl[24], zInfo[72];
                    FormatZoomLabel(zoomPct, isEn, zl, _countof(zl));
                    if (zoomPct >= 100) {
                        _snwprintf_s(zInfo, _countof(zInfo), _TRUNCATE, L"%s · %s (%d,%d)",
                                     zl, isEn ? L"Nearest 1:1" : L"像素级无模糊", c.srcX, c.srcY);
                    } else {
                        _snwprintf_s(zInfo, _countof(zInfo), _TRUNCATE, L"%s · %s",
                                     zl, isEn ? L"Downscaled" : L"缩略视图");
                    }
                    DrawBadge(dc, th, inner.right - th.Dip(8), inner.bottom - th.Dip(30),
                              zInfo, true, pal.border);
                }
            }
            RestoreDC(dc, svCanvas);
        }
        // Scrubber rail
        {
            const int cy = (rcScrubBar.top + rcScrubBar.bottom) / 2;
            const int x0 = rcScrubBar.left + 6;
            const int x1 = rcScrubBar.right - 6;
            RECT rail = { x0, cy - th.Dip(2), x1, cy + th.Dip(2) };
            DrawRoundRect(dc, rail, th.Dip(2), pal.groove, CLR_INVALID);
            float frac = 1.0f;
            if (f.ringCount > 1)
                frac = (float)ClampI(f.ringIndex, 0, f.ringCount - 1) / (float)(f.ringCount - 1);
            const int kx = x0 + (int)((float)(x1 - x0) * frac + 0.5f);
            if (f.ringCount > 0 && kx > x0) {
                DrawRoundRect(dc, RECT{ x0, rail.top, kx, rail.bottom },
                              th.Dip(2), pal.accent, CLR_INVALID);
            }
            const bool scHot = (hot == kCmpHitScrubber || dragScrub);
            DrawCircle(dc, kx, cy, scHot ? th.Dip(6) : th.Dip(5),
                       scHot ? pal.thumbHot : pal.thumb, pal.accentText);
        }
        // Play / Pause (Freeze) button
        {
            const bool h = (hot == kCmpHitPlayPause);
            const bool isPaused = f.frozen || f.playerPaused;
            DrawRoundRect(dc, rcPlayBtn, th.radius,
                          isPaused ? pal.selBg : (h ? pal.controlH : pal.control),
                          isPaused ? pal.accentText : (h ? pal.borderLt : pal.border));
            DrawLabel(dc, th.fSmallBold, rcPlayBtn,
                      isPaused ? L"\x25B6" : L"\x23F8",
                      isPaused ? pal.selText : pal.text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        // Frame pairing metadata: Frame # + PTS + buffer pos + re-inferred tag
        {
            wchar_t meta[128] = L"";
            if (f.ringCount > 0) {
                wchar_t ptsBuf[32] = L"";
                if (f.hasPts && f.pts100ns >= 0) {
                    const long long totalMs = f.pts100ns / 10000;
                    const int mins = (int)(totalMs / 60000);
                    const int secs = (int)((totalMs / 1000) % 60);
                    const int ms   = (int)(totalMs % 1000);
                    _snwprintf_s(ptsBuf, _countof(ptsBuf), _TRUNCATE, L"%02d:%02d.%03d", mins, secs, ms);
                } else {
                    wcscpy_s(ptsBuf, L"--:--");
                }
                _snwprintf_s(meta, _countof(meta), _TRUNCATE,
                             L"#%llu · %s · [%d/%d]%s",
                             (unsigned long long)f.frameId, ptsBuf,
                             f.ringIndex + 1, f.ringCount,
                             f.reInferred ? (isEn ? L" (Re-inferred)" : L" (已重推)")
                                          : (f.frozen ? (isEn ? L" (Frozen)" : L" (已冻结)") : L""));
            } else {
                wcsncpy_s(meta, isEn ? L"No frames buffered" : L"尚未缓存对比帧", _TRUNCATE);
            }
            RECT metaRc = { rcPlayBtn.right + th.Dip(8), rcPlayBtn.top,
                            rcStepPrev.left - th.Dip(8), rcPlayBtn.bottom };
            DrawLabel(dc, th.fSmall, metaRc, meta, pal.textDim,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        // Frame Step Prev (-1)
        {
            const bool canPrev = (f.ringCount > 1 && f.ringIndex > 0);
            const bool h = (hot == kCmpHitStepPrev) && canPrev;
            DrawRoundRect(dc, rcStepPrev, th.radius, h ? pal.controlH : pal.control,
                          h ? pal.borderLt : pal.border);
            DrawLabel(dc, th.fSmallBold, rcStepPrev, L"\x25C0",
                      canPrev ? pal.text : pal.textMute,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        // Frame Step Next (+1 / live step)
        {
            const bool canNext = (f.ringCount > 0);
            const bool h = (hot == kCmpHitStepNext) && canNext;
            DrawRoundRect(dc, rcStepNext, th.radius, h ? pal.controlH : pal.control,
                          h ? pal.accentText : pal.border);
            DrawLabel(dc, th.fSmallBold, rcStepNext, isEn ? L"Step +" : L"逐帧 +",
                      canNext ? pal.text : pal.textMute,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        // Re-infer paused frame button
        {
            const bool canRe = (f.ringCount > 0 && f.enabled);
            const bool h = (hot == kCmpHitReinfer) && canRe;
            DrawRoundRect(dc, rcReinfer, th.radius, h ? pal.selBg : pal.control,
                          h ? pal.accentText : pal.border);
            DrawLabel(dc, th.fSmallBold, rcReinfer, isEn ? L"Re-infer" : L"重推",
                      canRe ? (h ? pal.selText : pal.accentText) : pal.textMute,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        // Reset view button
        {
            const bool h = (hot == kCmpHitResetView);
            DrawRoundRect(dc, rcResetView, th.radius, h ? pal.controlH : pal.control,
                          h ? pal.borderLt : pal.border);
            DrawIconReset(dc, rcResetView, h ? pal.text : pal.textDim, stroke);
        }
    }
};
} // namespace gui
