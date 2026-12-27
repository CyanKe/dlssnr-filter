// gui_panel.h -- V3 DLSSNR Control Panel (Single-HWND Retained Scene)
//
// Decoupled from DirectShow via PanelHost callbacks so the exact same UI runs:
//   1. Inside the DirectShow DLL (standalone popup from tray + property page)
//   2. Inside tools\preview_ui.exe for deterministic visual & DPI verification
//
// Layout guarantees:
//   * Strict top-to-bottom V3 wireframe order.
//   * Parameters page (page 0) and Status page (page 1) are mutually exclusive
//     scenes built from scratch on every RebuildScene() -> zero page bleeding.
//   * Extrapolate + 4 quality sliders share one identical 4-column grid inside
//     "画质调校 · Layer NN".
//   * Two independent Collapsible Sections ("性能与同步", "高级引擎设置")
//     truly remove child items when collapsed and resize the window cleanly.
//   * Status page displays real telemetry only ("— ms" / waiting state when
//     unavailable; optional test-mode banner strictly gated by isMockData).
#pragma once
#include "gui_widgets.h"
#include "gui_compare.h"
namespace gui {
enum PanelId {
    kIdHeader       = 100, // Sub0=Settings, Sub1=Pin, Sub2=Close
    kIdMaster       = 101, // Main=Enable switch
    kIdNav          = 102, // Sub0=Params, Sub1=Status, Sub2=Compare
    kIdLayerCount   = 110, // Sub0=Minus, Sub1=Plus
    kIdEditLayer    = 111, // Sub0..7=L1..L8
    kIdQualityCap   = 120, // Main=Reset this layer
    kIdStyleBar     = 121, // Sub0..3=Default/Natural/Cinema/Style3
    kIdSldExtrap    = 130, // 100..400 step 10, default 100
    kIdSldIntensity = 131, // 0..100, default 100
    kIdSldTone      = 132, // 0..200, default 100
    kIdSldStruct    = 133, // 0..200, default 100
    kIdSldSkin      = 134, // 0..200, default 0
    kIdChkAutoMask  = 135,
    kIdSecPerf      = 140, // Collapsible: 性能与同步
    kIdChkDrop      = 141,
    kIdChkProc      = 142,
    kIdSldProcScale = 143, // 25..100 step 5, default 50
    kIdDropUps      = 144, // Dropdown: Classic / Ratio / Edge-aware
    kIdDropResCap   = 145, // Dropdown: Source video / Match monitor / Match window
    kIdChkResMul    = 146, // Checkbox: Multiply cap with manual procscale
    kIdSecEngine     = 150, // Collapsible: 高级引擎设置
    kIdDropModel     = 151, // Dropdown: Model preset
    kIdDropFlow      = 152, // Dropdown: Optical flow (Off / HLSL / NVOF)
    kIdSldHdrProtect = 153, // 0..100 step 5, default 90 (HDR highlight protection)
    kIdActionBar    = 160, // Sub0=Reset All, Sub1=More menu
    kIdStatusBar    = 170, // Main=Compact/Normal mode toggle button
    kIdCompactHdr   = 180, // Main=Enable switch, Sub1=Pin, Sub2=Close
    kIdCompactLayer = 181, // Sub0..7=L1..L8, Value=Minus, Reset=Plus
    kIdCmpZoomEdit  = 199, // Inline numeric editor for Studio Compare zoom (10..1000%)
};
struct PanelSnapshot {
    // User settings
    bool enabled      = true;
    int  layerCount   = 1;     // 1..8
    int  selLayer     = 0;     // 0..layerCount-1
    int  style        = 0;     // 0..3
    int  extrapPct    = 100;   // 100..400
    int  pctIntensity = 100;   // 0..100
    int  pctTone      = 100;   // 0..200
    int  pctStruct    = 100;   // 0..200
    int  pctSkin      = 0;     // 0..200
    bool autoMask     = false;
    bool dropFrames   = true;
    bool procEnabled  = false;
    int  procScale    = 50;    // 25..100
    int  resCapMode   = 0;     // 0=Source video, 1=Monitor, 2=Window
    bool resCapMultiply = true;
    int  procUps      = 2;     // 0=Classic, 1=Ratio, 2=Edge-aware
    int  modelPreset   = 0;     // 0..8
    int  flowMode      = 0;     // 0=Off, 1=HLSL, 2=NVOF
    int  hdrProtectPct = 90;    // 0..100 (HDR highlight protection)
    // UI preferences
    int  lang         = 0;     // 0=zh, 1=en
    int  skin         = 0;     // 0=Default, 1=NVIDIA, 2=Anthropic, 3=Claude, 4=Gemini, 5=DeepSeek
    bool autoShow     = true;
    bool compareOpen  = false;
    // Real runtime telemetry
    bool isMockData   = false; // true ONLY in explicit preview/test harness
    bool connected    = false;
    bool engineReady  = false;
    bool engineFailed = false;
    int  lastReason   = 0;     // 0=running, 1=loading, 2=disabled, 4=size, 5=err, 6=fail
    int  videoW       = 0;
    int  videoH       = 0;
    int  inputBpp     = 0;     // 1=NV12, 3=RGB24, 4=RGB32
    int  appliedScale = 100;
    int  appliedW     = 0;
    int  appliedH     = 0;
    int  appliedModel = 0;
    bool modelFellBack= false;
    int  activeLayers = 0;
    bool   hasValidMs    = false;
    double lastMs        = 0.0;
    double frameBudgetMs = 0.0; // video single-frame interval in ms (red line on chart)
    double fps           = 0.0;
    double lagMs      = 0.0;
    long   framesSeen = 0;
    long   framesProc = 0;
    long   framesPass = 0;
    long   framesDrop = 0;
    long   pid        = 0;
    wchar_t dllVersion[48]      = L"?";
    wchar_t availModels[128]    = L"—";
    wchar_t errorText[128]      = L"";
    wchar_t modelLabelReq[32]   = L"";
    wchar_t modelLabelApp[32]   = L"";
    wchar_t colorSpaceLabel[64] = L"";
};
struct PanelHost {
    void* ctx = nullptr;
    void (*readSnapshot)(void* ctx, PanelSnapshot* out) = nullptr;
    void (*setEnabled)(void* ctx, bool on) = nullptr;
    void (*setLayerCount)(void* ctx, int n) = nullptr;
    void (*setSelLayer)(void* ctx, int idx) = nullptr;
    void (*setStyle)(void* ctx, int style) = nullptr;
    void (*setLayerSliders)(void* ctx, int pctInt, int pctTone, int pctStruct, int pctSkin,
                            bool autoMask, bool commit) = nullptr;
    void (*setExtrap)(void* ctx, int pct, bool commit) = nullptr;
    void (*resetLayer)(void* ctx) = nullptr;
    void (*setDropFrames)(void* ctx, bool on) = nullptr;
    void (*setProcScale)(void* ctx, bool enabled, int pct, bool commit) = nullptr;
    void (*setResCapMode)(void* ctx, int mode) = nullptr;
    void (*setResCapMul)(void* ctx, bool on) = nullptr;
    void (*setProcUps)(void* ctx, int mode) = nullptr;
    void (*setModel)(void* ctx, int preset) = nullptr;
    void (*setFlow)(void* ctx, int mode) = nullptr;
    void (*setHdrProtect)(void* ctx, int pct, bool commit) = nullptr;
    void (*resetAll)(void* ctx) = nullptr;
    void (*toggleCompare)(void* ctx) = nullptr;
    void (*setCompareActive)(void* ctx, bool on) = nullptr;
    LONG (*getCompareSeq)(void* ctx) = nullptr;
    bool (*lockCompareFrame)(void* ctx, CompareFrameView* out) = nullptr;
    void (*unlockCompareFrame)(void* ctx) = nullptr;
    void (*setCompareFrozen)(void* ctx, bool freeze) = nullptr;
    void (*selectCompareIndex)(void* ctx, int idx) = nullptr;
    void (*stepCompareFrame)(void* ctx, int delta) = nullptr;
    void (*reinferCompareFrame)(void* ctx) = nullptr;
    void (*togglePlayerPause)(void* ctx) = nullptr;
    void (*setLang)(void* ctx, int lang) = nullptr;
    void (*setSkin)(void* ctx, int skin) = nullptr;
    void (*setAutoShow)(void* ctx, bool on) = nullptr;
    void (*openLog)(void* ctx) = nullptr;
    void (*openIni)(void* ctx) = nullptr;
    void (*openFolder)(void* ctx) = nullptr;
    void (*recheck)(void* ctx) = nullptr;
    void (*showAbout)(void* ctx, HWND owner) = nullptr;
    int  (*loadPrefInt)(void* ctx, const wchar_t* key, int defVal) = nullptr;
    void (*savePrefInt)(void* ctx, const wchar_t* key, int val) = nullptr;
    bool (*isModelAvailable)(void* ctx, int preset) = nullptr;
    void (*formatModelLabel)(void* ctx, int preset, int lang, wchar_t* buf, int cch) = nullptr;
    void (*onChanged)(void* ctx) = nullptr;
};
struct Panel {
    HWND       hwnd          = nullptr;
    HWND       editHwnd      = nullptr; // transient inline numeric editor
    int        editSliderId  = 0;
    WNDPROC    editOrigProc  = nullptr;
    bool       standalone    = true;
    PanelHost  host          = {};
    Theme      th            = {};
    Scene      scene         = {};
    PanelSnapshot snap       = {};
    // Interactive UI state
    int        page          = 0;       // 0 = Parameters, 1 = Status
    bool       secOpen[2]    = { false, false };
    bool       compactMode   = false;   // true = ultra-compact floating panel
    bool       compareMode   = false;   // true = left-expanded studio compare workspace
    int        comparePaneW  = 0;       // left compare pane width in device pixels
    int        savedPanelW   = 0;       // right control pane width before entering compare
    CompareView cmpView      = {};
    LONG       lastCmpSeq    = -1;
    bool       pinOn         = false;
    bool       userResized   = false;
    int        customW       = 0;
    int        customH       = 0;
    HitResult  hot           = {};
    HitResult  pressed       = {};
    int        focusedId     = 0;
    bool       draggingSlider= false;
    int        dragSliderId  = 0;
    int        dragValue     = 0;
    DWORD      confirmUntil  = 0;
    // Real-time status history (60 slots @ 500ms = 30s)
    float      hist[60]         = {};
    int        histHead         = 0;
    int        histCount        = 0;
    long       prevSampleFrames = 0;
    long       fpsCnt[5]        = {};
    DWORD      fpsTick[5]       = {};
    int        fpsPos = 0, fpsFill = 0;
    double     derivedFps       = 0.0;
    // Property-page compatibility hooks (used by CDlssNrPage in dlssnr_page.h)
    void     (*onChanged)(void*) = nullptr;
    void*      onChangedCtx      = nullptr;
    const wchar_t* Tr(const wchar_t* zh, const wchar_t* en) const {
        return (snap.lang == 1) ? en : zh;
    }
    void NotifyChanged() {
        if (host.onChanged) host.onChanged(host.ctx);
        if (onChanged) onChanged(onChangedCtx);
        HWND par = hwnd ? GetParent(hwnd) : nullptr;
        if (par) PostMessageW(par, WM_APP + 10, 0, 0);
    }
    void RefreshSnapshot(bool recordHistory) {
        if (!host.readSnapshot) return;
        PanelSnapshot s{};
        host.readSnapshot(host.ctx, &s);
        // Derive FPS over a 2-second sliding window (avoids 2-FPS quantization at 500ms tick)
        const DWORD now = GetTickCount();
        if (!s.isMockData) {
            if (fpsFill == 0 || s.framesProc < fpsCnt[(fpsPos + 4) % 5]) {
                fpsCnt[0] = s.framesProc; fpsTick[0] = now; fpsPos = 1; fpsFill = 1; derivedFps = 0.0;
            } else if (now - fpsTick[(fpsPos + 4) % 5] >= 400) {
                const int oldest = (fpsFill < 5) ? 0 : fpsPos;
                const double dt = (double)(now - fpsTick[oldest]) / 1000.0;
                if (dt > 0.1) derivedFps = (double)(s.framesProc - fpsCnt[oldest]) / dt;
                fpsCnt[fpsPos] = s.framesProc; fpsTick[fpsPos] = now;
                fpsPos = (fpsPos + 1) % 5; if (fpsFill < 5) ++fpsFill;
            }
            s.fps = derivedFps;
        }
        // Preserve live drag value while dragging a slider
        if (draggingSlider) {
            switch (dragSliderId) {
            case kIdSldExtrap:    s.extrapPct    = dragValue; break;
            case kIdSldIntensity: s.pctIntensity = dragValue; break;
            case kIdSldTone:      s.pctTone      = dragValue; break;
            case kIdSldStruct:    s.pctStruct    = dragValue; break;
            case kIdSldSkin:      s.pctSkin      = dragValue; break;
            case kIdSldProcScale:  s.procScale     = dragValue; break;
            case kIdSldHdrProtect: s.hdrProtectPct = dragValue; break;
            default: break;
            }
        }
        const bool langChanged = (s.lang != snap.lang);
        snap = s;
        // Only push a new point into the latency curve when new frames were actually
        // processed since the previous sample; when playback stops/pauses, freeze
        // the curve instead of appending a flat line of stale EMA values.
        if (recordHistory && snap.hasValidMs && snap.lastMs > 0.0 &&
            (snap.isMockData || snap.framesProc > prevSampleFrames)) {
            prevSampleFrames = snap.framesProc;
            hist[histHead] = (float)snap.lastMs;
            histHead = (histHead + 1) % 60;
            if (histCount < 60) ++histCount;
        }
        if (langChanged) {
            th.Init(th.dpi, snap.lang == 1);
        }
        if (snap.skin != th.skinId) {
            th.SetSkin(snap.skin);
        }
    }
    void RebuildScene(bool allowResizeWindow, bool anchorBottomRight = false) {
        if (!hwnd) return;
        const bool isCompact = standalone && compactMode;
        if (isCompact && compareMode) {
            // Compact mode cannot host Compare workspace
            compareMode = false;
            if (host.setCompareActive) host.setCompareActive(host.ctx, false);
            KillTimer(hwnd, 2);
        }
        const bool isCompare = standalone && !isCompact && compareMode;
        const int rightMinW  = isCompact ? th.Dip(260) : th.minW;
        const int rightDefW  = isCompact ? th.Dip(316) : ((savedPanelW >= th.minW) ? savedPanelW : th.defaultW);
        const int cmpMinW    = th.Dip(420);
        const int cmpDefW    = (comparePaneW >= cmpMinW) ? comparePaneW : th.Dip(640);
        const int minWidth   = isCompare ? (cmpMinW + rightMinW) : rightMinW;
        const int defWidth   = isCompare ? (cmpDefW + rightDefW) : rightDefW;
        RECT cr = {};
        GetClientRect(hwnd, &cr);
        int W = (cr.right > 0) ? cr.right : defWidth;
        int H = (cr.bottom > 0) ? cr.bottom : th.Dip(isCompact ? 256 : 560);
        if (allowResizeWindow && (!userResized || anchorBottomRight)) {
            W = (!isCompare && !isCompact && customW >= rightMinW) ? customW : defWidth;
        }
        if (W < minWidth) W = minWidth;
        RECT wa = {};
        {
            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi = { sizeof(mi) };
            if (mon && GetMonitorInfoW(mon, &mi)) wa = mi.rcWork;
            else SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        }
        if (standalone && allowResizeWindow) {
            const int maxWaW = MaxI(minWidth, (wa.right - wa.left) - th.Dip(24));
            if (W > maxWaW) W = maxWaW;
        }
        const int rightW  = isCompare ? ClampI(rightDefW, rightMinW, MaxI(rightMinW, W - cmpMinW)) : W;
        const int panelX0 = isCompare ? (W - rightW) : 0;
        scene.Clear(W, H);
        scene.panelX0 = panelX0;
        const int padX = isCompact ? th.Dip(10) : th.padX;
        const int x0 = panelX0 + padX;
        const int x1 = W - padX;
        int y = 0;
        int cmpTop = 0;
        if (isCompact) {
            // Merged 1-row compact header: status dot + DLSSNR + Switch + Pin + Close
            const int cHdrH = th.Dip(32);
            Item* hdr = scene.Push(kItemCompactHeader, kIdCompactHdr, RECT{ 0, 0, W, cHdrH }, true);
            if (hdr) {
                wcsncpy_s(hdr->text, snap.isMockData ? L"DLSSNR [MOCK]" : L"DLSSNR", _TRUNCATE);
                hdr->active  = snap.enabled;
                hdr->checked = pinOn;
                wchar_t dummyL[32], dummyR[64];
                FormatFooter(dummyL, _countof(dummyL), dummyR, _countof(dummyR), &hdr->accent);
                const int btnW = th.Dip(24);
                const int btnH = th.Dip(22);
                const int by   = (cHdrH - btnH) / 2;
                int rx = W - th.Dip(6);
                hdr->rcD = RECT{ rx - btnW, by, rx, by + btnH }; rx -= btnW + th.Dip(2);
                hdr->rcC = RECT{ rx - btnW, by, rx, by + btnH }; rx -= btnW + th.Dip(6);
                const int swW = th.Dip(34);
                const int swH = th.Dip(18);
                const int sy  = (cHdrH - swH) / 2;
                hdr->rcA = RECT{ rx - swW, sy, rx, sy + swH };
            }
            y = cHdrH;
            scene.AddDivider(0, W, y, 0, 0, true);
            scene.contentTop = y;
            int cy = scene.contentTop + th.Dip(8);
            BuildCompactPage(x0, x1, cy);
            cy += th.Dip(4);
            scene.contentH = cy - scene.contentTop;
        } else {
            // 1. Fixed Header Bar (standalone only, spans full width [0..W])
            if (standalone) {
                Item* hdr = scene.Push(kItemHeaderBar, kIdHeader, RECT{ 0, 0, W, th.headerH }, true);
                if (hdr) {
                    wchar_t titleBuf[96];
                    if (isCompare) {
                        wcsncpy_s(titleBuf,
                                  snap.isMockData ? L"DLSSNR Studio [MOCK]" : L"DLSSNR Studio",
                                  _TRUNCATE);
                    } else if (snap.isMockData) {
                        _snwprintf_s(titleBuf, _countof(titleBuf), _TRUNCATE, L"%s [MOCK]",
                                     Tr(L"DLSSNR 视频增强", L"DLSSNR Video"));
                    } else {
                        wcsncpy_s(titleBuf, Tr(L"DLSSNR 视频增强", L"DLSSNR Video Enhancement"), _TRUNCATE);
                    }
                    wcsncpy_s(hdr->text, titleBuf, _TRUNCATE);
                    wcsncpy_s(hdr->rightTxt, L"\x4E2D/EN", _TRUNCATE);
                    hdr->checked = pinOn;
                    const int by = (th.headerH - th.iconBtnH) / 2;
                    int rx = W - th.Dip(8);
                    hdr->rcD = RECT{ rx - th.iconBtnW, by, rx, by + th.iconBtnH }; rx -= th.iconBtnW + th.gapSm;
                    hdr->rcC = RECT{ rx - th.iconBtnW, by, rx, by + th.iconBtnH }; rx -= th.iconBtnW + th.gapSm;
                    hdr->rcB = RECT{ rx - th.iconBtnW, by, rx, by + th.iconBtnH }; rx -= th.iconBtnW + th.gapSm;
                    const int langW = th.Dip(44);
                    hdr->rcA = RECT{ rx - langW, by, rx, by + th.iconBtnH };
                }
                y = th.headerH;
                scene.AddDivider(0, W, y, 0, 0, true);
                cmpTop = y;
                y += th.gapMd;
            } else {
                y = th.gapMd;
                cmpTop = 0;
            }
            // 2. Fixed Master Row: Enable DLSSNR + Switch + Run state subtitle (right pane)
            {
                const int mh = th.ctlH + th.smallLineH + th.Dip(2);
                Item* m = scene.Push(kItemMasterBar, kIdMaster, RECT{ x0, y, x1, y + mh }, true);
                if (m) {
                    wcsncpy_s(m->text, Tr(L"启用 DLSSNR", L"Enable DLSSNR"), _TRUNCATE);
                    m->checked = snap.enabled;
                    m->rcA = RECT{ x1 - th.switchW, y + (th.ctlH - th.switchH) / 2,
                                   x1, y + (th.ctlH - th.switchH) / 2 + th.switchH };
                    FormatMasterSubtitle(m->subText, _countof(m->subText), &m->accent);
                }
                y += mh;
                scene.AddDivider(panelX0, W, y, th.gapMd, th.gapMd, true);
            }
            // 3. Fixed Nav Bar: [ Params | Status ]       [ Compare ] (right pane)
            {
                const int nh = th.ctlH + th.Dip(4);
                Item* nav = scene.Push(kItemNavBar, kIdNav, RECT{ x0, y, x1, y + nh }, true);
                if (nav) {
                    nav->selected = page;
                    nav->active   = isCompare;
                    wcsncpy_s(nav->labels[0], Tr(L"参数", L"Params"), _TRUNCATE);
                    wcsncpy_s(nav->labels[1], Tr(L"状态", L"Status"), _TRUNCATE);
                    wcsncpy_s(nav->labels[2],
                              isCompare ? Tr(L"收起对比 \x2192", L"Close \x2192")
                                        : Tr(L"\x2190 画面对比", L"\x2190 Compare"),
                              _TRUNCATE);
                    HDC dc = CreateCompatibleDC(nullptr);
                    int t0w = MaxI(th.Dip(66), Theme::TextW(dc, th.fBodyBold, nav->labels[0]) + th.Dip(22));
                    int t1w = MaxI(th.Dip(66), Theme::TextW(dc, th.fBodyBold, nav->labels[1]) + th.Dip(22));
                    int tw  = MaxI(t0w, t1w);
                    int cw  = MaxI(th.Dip(96), Theme::TextW(dc, th.fBody, nav->labels[2]) + th.Dip(22));
                    if (dc) DeleteDC(dc);
                    const int ty = y + th.Dip(2);
                    nav->rcA = RECT{ x0 + 2, ty, x0 + 2 + tw, ty + th.ctlH };
                    nav->rcB = RECT{ nav->rcA.right + th.gapSm, ty, nav->rcA.right + th.gapSm + tw, ty + th.ctlH };
                    nav->rcC = standalone ? RECT{ x1 - cw, ty, x1, ty + th.ctlH } : RECT{};
                }
                y += nh;
                scene.AddDivider(panelX0, W, y, th.gapMd, 0, true);
            }
            scene.contentTop = y;
            // 4. Scrollable Page Body (strictly ONE page built!)
            int cy = scene.contentTop + th.gapLg;
            if (page == 0) {
                BuildParamsPage(x0, x1, cy);
            } else {
                BuildStatusPage(x0, x1, cy);
            }
            cy += th.gapLg;
            scene.contentH = cy - scene.contentTop;
        }
        // 5. Dynamic window size linkage (right-anchored when expanding/collapsing)
        if (standalone && allowResizeWindow && (!userResized || anchorBottomRight)) {
            const int neededH = scene.contentTop + scene.contentH + th.footH;
            const int maxH = MaxI(th.Dip(220), (wa.bottom - wa.top) - th.Dip(24));
            const int minH = isCompare ? th.Dip(540) : 0;
            const int targetH = ClampI(neededH, minH, maxH);
            const int targetW = W;
            if (targetH != H || targetW != cr.right) {
                if (anchorBottomRight) {
                    RECT wr = {};
                    GetWindowRect(hwnd, &wr);
                    int nx = ClampI(wr.right - targetW, wa.left, MaxI(wa.left, wa.right - targetW));
                    int ny = isCompare
                           ? ClampI(wr.top, wa.top, MaxI(wa.top, wa.bottom - targetH))
                           : ClampI(wr.bottom - targetH, wa.top, MaxI(wa.top, wa.bottom - targetH));
                    SetWindowPos(hwnd, nullptr, nx, ny, targetW, targetH,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                } else {
                    SetWindowPos(hwnd, nullptr, 0, 0, targetW, targetH,
                                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
                GetClientRect(hwnd, &cr);
                W = cr.right;
                H = cr.bottom;
                scene.clientW = W;
                scene.clientH = H;
            }
            if (!isCompare) {
                customW = W;
                customH = H;
                if (!isCompact) savedPanelW = W;
            } else {
                comparePaneW = panelX0;
            }
        }
        // 6. Scroll clamping & Fixed Footer Bar
        scene.footerTop = MaxI(scene.contentTop, H - th.footH);
        const int viewH = MaxI(1, scene.footerTop - scene.contentTop);
        scene.maxScroll = MaxI(0, scene.contentH - viewH);
        scene.scrollY   = ClampI(scene.scrollY, 0, scene.maxScroll);
        // Layout left compare workspace pane cleanly inside [0..panelX0, cmpTop..footerTop)
        if (isCompare && panelX0 > 0) {
            cmpView.Layout(RECT{ 0, cmpTop, panelX0, scene.footerTop }, th, snap.lang == 1);
        }
        Item* foot = scene.Push(kItemStatusBar, kIdStatusBar,
                                RECT{ 0, scene.footerTop, W, H }, true);
        if (foot) {
            FormatFooter(foot->text, _countof(foot->text),
                         foot->rightTxt, _countof(foot->rightTxt), &foot->accent);
            if (isCompare && snap.connected && snap.videoW > 0) {
                wchar_t studioInfo[128];
                wchar_t msBuf[24], fpsBuf[24];
                if (snap.hasValidMs) {
                    _snwprintf_s(msBuf, _countof(msBuf), _TRUNCATE, L"%.2f ms", snap.lastMs);
                    _snwprintf_s(fpsBuf, _countof(fpsBuf), _TRUNCATE, L"%.1f FPS", snap.fps);
                } else {
                    wcscpy_s(msBuf, L"\x2014 ms");
                    wcscpy_s(fpsBuf, L"\x2014 FPS");
                }
                _snwprintf_s(studioInfo, _countof(studioInfo), _TRUNCATE,
                             Tr(L"%dx%d · %s · 推理 %s · %s · 丢帧 %ld",
                                L"%dx%d · %s · Infer %s · %s · Drop %ld"),
                             snap.videoW, snap.videoH,
                             snap.inputBpp == 2 ? L"P010" : (snap.inputBpp == 1 ? L"NV12" : L"RGB"),
                             msBuf, fpsBuf, snap.framesDrop);
                wcsncpy_s(foot->rightTxt, studioInfo, _TRUNCATE);
            }
            if (isCompact) foot->text[0] = 0; // compact footer shows summary on left + toggle on right
            if (standalone && !isCompare) {
                // Compact toggle only available outside Compare mode (compact cannot enter compare)
                wcsncpy_s(foot->labels[0],
                          isCompact ? Tr(L"完整", L"Full") : Tr(L"精简", L"Mini"),
                          _TRUNCATE);
                const int bw = th.Dip(42);
                const int bh = th.Dip(20);
                const int bx = W - th.Dip(8) - bw;
                const int by = scene.footerTop + (th.footH - bh) / 2;
                foot->rcA = RECT{ bx, by, bx + bw, by + bh };
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void PaintAll(HDC targetDc) {
        if (scene.clientW <= 0 || scene.clientH <= 0) return;
        HDC dc = CreateCompatibleDC(targetDc);
        HBITMAP bmp = CreateCompatibleBitmap(targetDc, scene.clientW, scene.clientH);
        HGDIOBJ oldBmp = bmp ? SelectObject(dc, bmp) : nullptr;
        scene.PaintInto(dc, th, hot, pressed, focusedId, standalone, false);
        if (standalone && !compactMode && compareMode && scene.panelX0 > 0) {
            CompareFrameView fv{};
            fv.enabled = snap.enabled;
            bool locked = false;
            if (host.lockCompareFrame) {
                locked = host.lockCompareFrame(host.ctx, &fv);
            }
            cmpView.Paint(dc, th, fv, snap.lang == 1);
            if (locked && host.unlockCompareFrame) {
                host.unlockCompareFrame(host.ctx);
            }
            // Crisp vertical divider separating Compare workspace and Right control panel
            FillSolid(dc, RECT{ scene.panelX0, th.headerH, scene.panelX0 + 1, scene.footerTop },
                      th.pal.border);
        }
        if (standalone) {
            DrawRoundRect(dc, RECT{ 0, 0, scene.clientW, scene.clientH },
                          0, CLR_INVALID, th.pal.border, 1);
        }
        BitBlt(targetDc, 0, 0, scene.clientW, scene.clientH, dc, 0, 0, SRCCOPY);
        if (oldBmp) SelectObject(dc, oldBmp);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    void ToggleCompareWorkspace() {
        // Strict rule: compact mode cannot enter compare mode
        if (!standalone || compactMode) return;
        CloseValueEditor(false);
        if (!compareMode) {
            RECT cr = {};
            GetClientRect(hwnd, &cr);
            if (cr.right >= th.minW) savedPanelW = cr.right;
            compareMode = true;
            if (host.setCompareActive) host.setCompareActive(host.ctx, true);
            SetTimer(hwnd, 2, 33, nullptr);
        } else {
            compareMode = false;
            cmpView.abShowOrig  = false;
            cmpView.dragDivider = false;
            cmpView.dragPan     = false;
            cmpView.dragScrub   = false;
            KillTimer(hwnd, 2);
            if (host.setCompareActive) host.setCompareActive(host.ctx, false);
        }
        RefreshSnapshot(false);
        RebuildScene(true, true);
    }
    void OpenZoomEditor() {
        CloseValueEditor(false);
        RECT r = cmpView.rcZoomEdit;
        if (r.right <= r.left + 8 || r.bottom <= r.top + 6) return;
        r.left   += th.Dip(2);
        r.right  -= th.Dip(2);
        r.top    += th.Dip(3);
        r.bottom -= th.Dip(3);
        editHwnd = CreateWindowExW(0, L"EDIT", L"",
                                   WS_CHILD | WS_VISIBLE | ES_CENTER | ES_AUTOHSCROLL | ES_NUMBER,
                                   r.left, r.top, r.right - r.left, r.bottom - r.top,
                                   hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!editHwnd) return;
        editSliderId = kIdCmpZoomEdit;
        SendMessageW(editHwnd, WM_SETFONT, (WPARAM)th.fSmallBold, TRUE);
        wchar_t buf[16];
        const int curVal = (cmpView.zoomPct > 0) ? cmpView.zoomPct : cmpView.EffectiveFitPct();
        _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%d", curVal);
        SetWindowTextW(editHwnd, buf);
        SendMessageW(editHwnd, EM_SETSEL, 0, -1);
        SetWindowLongPtrW(editHwnd, GWLP_USERDATA, (LONG_PTR)this);
        editOrigProc = (WNDPROC)SetWindowLongPtrW(editHwnd, GWLP_WNDPROC, (LONG_PTR)&Panel::EditSubProc);
        SetFocus(editHwnd);
    }
    void ShowCompareZoomMenu(const RECT& anchor) {
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING | (cmpView.zoomPct == kZoomFit ? MF_CHECKED : 0),
                    1, Tr(L"适应窗口", L"Fit"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        for (int i = 1; i < kZoomPresetCount; ++i) {
            if (kZoomPresets[i] == 100) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            wchar_t lb[16];
            _snwprintf_s(lb, _countof(lb), _TRUNCATE, L"%d%%", kZoomPresets[i]);
            AppendMenuW(m, MF_STRING | (cmpView.zoomPct == kZoomPresets[i] ? MF_CHECKED : 0),
                        1 + i, lb);
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 100, Tr(L"手动输入… (10-1000%)", L"Custom... (10-1000%)"));
        int cmd = RunPopupAt(m, anchor.left, anchor.bottom + 2);
        if (cmd == 100) {
            OpenZoomEditor();
        } else if (cmd >= 1 && cmd <= kZoomPresetCount) {
            cmpView.SetZoomPct(kZoomPresets[cmd - 1]);
            cmpView.Layout(cmpView.rcRoot, th, snap.lang == 1);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    bool HandleCompareClick(CmpHit ch, int x, int y) {
        if (ch == kCmpHitNone) return false;
        switch (ch) {
        case kCmpHitMode0:
        case kCmpHitMode1:
        case kCmpHitMode2:
        case kCmpHitMode3:
            // Preserve splitFrac, zoomPct, panX, panY seamlessly across mode switches!
            cmpView.mode = (int)ch - (int)kCmpHitMode0;
            cmpView.abShowOrig = false;
            cmpView.Layout(cmpView.rcRoot, th, snap.lang == 1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        case kCmpHitZoomEdit:
            OpenZoomEditor();
            return true;
        case kCmpHitZoomDrop:
            ShowCompareZoomMenu(cmpView.rcZoomBtn);
            return true;
        case kCmpHitDiffMetric:
            cmpView.diffMetric = (cmpView.diffMetric == kDiffLumaY) ? kDiffRgbMax : kDiffLumaY;
            cmpView.Layout(cmpView.rcRoot, th, snap.lang == 1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        case kCmpHitDiffGain:
            cmpView.diffGain = (cmpView.diffGain == 1) ? 4 : ((cmpView.diffGain == 4) ? 8 : 1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        case kCmpHitDivider:
            cmpView.dragDivider = true;
            SetCapture(hwnd);
            cmpView.SetSplitFromX(x);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        case kCmpHitCanvas:
            if (cmpView.mode == kCmpAB) {
                cmpView.abShowOrig = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (cmpView.CanPan()) {
                cmpView.dragPan = true;
                cmpView.dragStartX = x;
                cmpView.dragStartY = y;
                cmpView.dragStartPanX = cmpView.panX;
                cmpView.dragStartPanY = cmpView.panY;
                SetCapture(hwnd);
            } else if (cmpView.mode == kCmpWipe) {
                cmpView.dragDivider = true;
                SetCapture(hwnd);
                cmpView.SetSplitFromX(x);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return true;
        case kCmpHitScrubber: {
            CompareFrameView fv{};
            int cnt = 0;
            if (host.lockCompareFrame && host.lockCompareFrame(host.ctx, &fv)) {
                cnt = fv.ringCount;
                if (host.unlockCompareFrame) host.unlockCompareFrame(host.ctx);
            }
            if (cnt > 0 && host.selectCompareIndex) {
                cmpView.dragScrub = true;
                SetCapture(hwnd);
                host.selectCompareIndex(host.ctx, cmpView.RingIndexFromScrubX(x, cnt));
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return true;
        }
        case kCmpHitPlayPause: {
            CompareFrameView fv{};
            bool isFrozen = false, isPlayerPaused = false;
            if (host.lockCompareFrame && host.lockCompareFrame(host.ctx, &fv)) {
                isFrozen       = fv.frozen;
                isPlayerPaused = fv.playerPaused;
                if (host.unlockCompareFrame) host.unlockCompareFrame(host.ctx);
            }
            if (isPlayerPaused && host.togglePlayerPause) {
                if (host.setCompareFrozen) host.setCompareFrozen(host.ctx, false);
                host.togglePlayerPause(host.ctx);
            } else if (host.setCompareFrozen) {
                host.setCompareFrozen(host.ctx, !isFrozen);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        }
        case kCmpHitStepPrev:
            if (host.stepCompareFrame) host.stepCompareFrame(host.ctx, -1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        case kCmpHitStepNext:
            if (host.stepCompareFrame) host.stepCompareFrame(host.ctx, +1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        case kCmpHitReinfer:
            if (host.reinferCompareFrame) host.reinferCompareFrame(host.ctx);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        case kCmpHitResetView:
            cmpView.ResetView();
            cmpView.Layout(cmpView.rcRoot, th, snap.lang == 1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return true;
        default:
            return false;
        }
    }
    void BuildCompactPage(int x0, int x1, int& y) {
        // 1-row Layer selector [L1][L2][L3] + layer count stepper [-][+]
        scene.AddCompactLayerBar(kIdCompactLayer, x0, x1, y, th, snap.layerCount, snap.selLayer);
        // 5 filled scrubber-bar sliders with split-color inverted text + mini ↺
        wchar_t vbuf[24];
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.extrapPct);
        scene.AddCompactSlider(kIdSldExtrap, x0, x1, y, th,
                               Tr(L"外推", L"Extrapolate"),
                               snap.extrapPct, 100, 400, 100, 10, vbuf, true);
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.pctIntensity);
        scene.AddCompactSlider(kIdSldIntensity, x0, x1, y, th,
                               Tr(L"强度", L"Intensity"),
                               snap.pctIntensity, 0, 100, 100, 1, vbuf, true);
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.pctTone);
        scene.AddCompactSlider(kIdSldTone, x0, x1, y, th,
                               Tr(L"局部色调", L"Local tone"),
                               snap.pctTone, 0, 200, 100, 1, vbuf, true);
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.pctStruct);
        scene.AddCompactSlider(kIdSldStruct, x0, x1, y, th,
                               Tr(L"局部结构", L"Local struct."),
                               snap.pctStruct, 0, 200, 100, 1, vbuf, true);
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.pctSkin);
        scene.AddCompactSlider(kIdSldSkin, x0, x1, y, th,
                               Tr(L"皮肤结构", L"Skin struct."),
                               snap.pctSkin, 0, 200, 0, 1, vbuf, true);
    }
    void BuildParamsPage(int x0, int x1, int& y) {
        // Group 1: Inference Config (2 separate rows, never mixed)
        scene.AddSectionCap(0, x0, x1, y, th, Tr(L"推理配置", L"Inference"));
        scene.AddStepperRow(kIdLayerCount, x0, x1, y, th,
                            Tr(L"推理层数", L"Layers"), snap.layerCount, 1, 8);
        scene.AddLayerChipsRow(kIdEditLayer, x0, x1, y, th,
                               Tr(L"当前编辑层", L"Edit layer"), snap.layerCount, snap.selLayer);
        scene.AddDivider(x0, x1, y, th.gapSm, th.gapLg);
        // Group 2: Quality Tuning · Layer NN + Reset layer
        const bool isCustom = (snap.pctIntensity != 100 || snap.pctTone != 100 ||
                               snap.pctStruct != 100 || snap.pctSkin != 0 || snap.autoMask);
        wchar_t qTitle[96];
        if (isCustom) {
            _snwprintf_s(qTitle, _countof(qTitle), _TRUNCATE,
                         Tr(L"画质调校 · Layer %02d · 自定义", L"Quality · Layer %02d · Custom"),
                         snap.selLayer + 1);
        } else {
            _snwprintf_s(qTitle, _countof(qTitle), _TRUNCATE,
                         Tr(L"画质调校 · Layer %02d", L"Quality · Layer %02d"),
                         snap.selLayer + 1);
        }
        scene.AddSectionCap(kIdQualityCap, x0, x1, y, th, qTitle,
                            Tr(L"恢复本层", L"Reset layer"));
        const wchar_t* styleNamesZh[4] = { L"默认", L"自然", L"电影", L"风格3" };
        const wchar_t* styleNamesEn[4] = { L"Default", L"Natural", L"Cinema", L"Style 3" };
        scene.AddStyleBar(kIdStyleBar, x0, x1, y, th,
                          snap.lang == 1 ? styleNamesEn : styleNamesZh,
                          snap.style, isCustom);
        // Unified 4-column slider block: Extrapolate + 4 quality sliders together
        wchar_t vbuf[24];
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.extrapPct);
        scene.AddSliderRow(kIdSldExtrap, x0, x1, y, th,
                           Tr(L"外推", L"Extrapolate"),
                           snap.extrapPct, 100, 400, 100, 10, vbuf, true);
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.pctIntensity);
        scene.AddSliderRow(kIdSldIntensity, x0, x1, y, th,
                           Tr(L"强度", L"Intensity"),
                           snap.pctIntensity, 0, 100, 100, 1, vbuf, true);
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.pctTone);
        scene.AddSliderRow(kIdSldTone, x0, x1, y, th,
                           Tr(L"局部色调", L"Local tone"),
                           snap.pctTone, 0, 200, 100, 1, vbuf, true);
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.pctStruct);
        scene.AddSliderRow(kIdSldStruct, x0, x1, y, th,
                           Tr(L"局部结构", L"Local struct."),
                           snap.pctStruct, 0, 200, 100, 1, vbuf, true);
        _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.pctSkin);
        scene.AddSliderRow(kIdSldSkin, x0, x1, y, th,
                           Tr(L"皮肤结构", L"Skin struct."),
                           snap.pctSkin, 0, 200, 0, 1, vbuf, true);
        y += th.gapSm;
        scene.AddCheckRow(kIdChkAutoMask, x0, x1, y, th,
                          Tr(L"自动遮罩", L"Auto mask"), snap.autoMask, true);
        scene.AddDivider(x0, x1, y, th.gapMd, th.gapSm);
        // Collapsible 0: 性能与同步
        wchar_t perfSum[96];
        if (snap.resCapMode != 0) {
            if (snap.procEnabled)
                _snwprintf_s(perfSum, _countof(perfSum), _TRUNCATE, L"%s \x00B7 %d%%",
                             ResCapName(snap.resCapMode), snap.procScale);
            else
                _snwprintf_s(perfSum, _countof(perfSum), _TRUNCATE, L"%s \x00B7 %s",
                             ResCapName(snap.resCapMode), UpsName(snap.procUps));
        } else if (snap.procEnabled) {
            _snwprintf_s(perfSum, _countof(perfSum), _TRUNCATE, L"%d%% · %s",
                         snap.procScale, UpsName(snap.procUps));
        } else {
            _snwprintf_s(perfSum, _countof(perfSum), _TRUNCATE, L"100%% · %s",
                         snap.dropFrames ? Tr(L"丢帧保同步", L"Drop late") : Tr(L"全帧", L"No drop"));
        }
        scene.AddCollapsible(kIdSecPerf, x0, x1, y, th,
                             Tr(L"性能与同步", L"Performance & Sync"),
                             perfSum, secOpen[0]);
        if (secOpen[0]) {
            scene.AddCheckRow(kIdChkDrop, x0, x1, y, th,
                              Tr(L"丢帧保同步", L"Drop late frames"), snap.dropFrames, true);
            scene.AddDropdownRow(kIdDropResCap, x0, x1, y, th,
                                 Tr(L"分辨率上限", L"Resolution cap"),
                                 ResCapName(snap.resCapMode), true);
            scene.AddCheckRow(kIdChkProc, x0, x1, y, th,
                              Tr(L"降分辨率处理", L"Reduce resolution"), snap.procEnabled, true);
            _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.procScale);
            // Keep x0 identical to the main sliders so all slider tracks start/end on the exact same X
            scene.AddSliderRow(kIdSldProcScale, x0, x1, y, th,
                               Tr(L"处理分辨率", L"Proc. scale"),
                               snap.procScale, 25, 100, 50, 5, vbuf, snap.procEnabled);
            if (snap.resCapMode != 0) {
                scene.AddCheckRow(kIdChkResMul, x0, x1, y, th,
                                  Tr(L"与手动比例叠乘", L"Multiply with cap"),
                                  snap.resCapMultiply, snap.procEnabled);
            }
            y += th.gapSm;
            scene.AddDropdownRow(kIdDropUps, x0, x1, y, th,
                                 Tr(L"上采样", L"Upsampling"),
                                 UpsName(snap.procUps), snap.procEnabled || snap.resCapMode != 0);
        }
        scene.AddDivider(x0, x1, y, th.gapSm, th.gapSm);
        // Collapsible 1: 高级引擎设置
        wchar_t engSum[96];
        _snwprintf_s(engSum, _countof(engSum), _TRUNCATE, L"%s · %s",
                     snap.modelLabelReq[0] ? snap.modelLabelReq : Tr(L"自动", L"Auto"),
                     FlowSummaryName(snap.flowMode));
        scene.AddCollapsible(kIdSecEngine, x0, x1, y, th,
                             Tr(L"高级引擎设置", L"Advanced Engine"),
                             engSum, secOpen[1]);
        if (secOpen[1]) {
            scene.AddDropdownRow(kIdDropModel, x0, x1, y, th,
                                 Tr(L"推理模型", L"Model"),
                                 snap.modelLabelReq[0] ? snap.modelLabelReq : Tr(L"自动", L"Auto"),
                                 true);
            scene.AddDropdownRow(kIdDropFlow, x0, x1, y, th,
                                 Tr(L"光流", L"Optical flow"),
                                 FlowName(snap.flowMode), true);
            _snwprintf_s(vbuf, _countof(vbuf), _TRUNCATE, L"%d%%", snap.hdrProtectPct);
            scene.AddSliderRow(kIdSldHdrProtect, x0, x1, y, th,
                               Tr(L"HDR 高光保护", L"HDR highlight"),
                               snap.hdrProtectPct, 0, 100, 90, 5, vbuf, true);
            scene.AddNoteLine(x0, x1, y, th,
                              Tr(L"部分配置变更需要重建推理会话",
                                 L"Some changes rebuild the inference session"));
        }
        scene.AddDivider(x0, x1, y, th.gapSm, th.gapLg);
        // Bottom Action Row
        const bool confirming = (confirmUntil != 0 && GetTickCount() < confirmUntil);
        scene.AddActionBar(kIdActionBar, x0, x1, y, th,
                           confirming ? Tr(L"再点一次确认", L"Click to confirm")
                                      : Tr(L"恢复全部默认", L"Reset all"),
                           Tr(L"更多操作 \x25BE", L"More \x25BE"),
                           confirming);
    }
    void BuildStatusPage(int x0, int x1, int& y) {
        // 1. Current State (3 independent facts)
        scene.AddSectionCap(0, x0, x1, y, th, Tr(L"当前状态", L"Current State"));
        scene.AddKvRow(x0, x1, y, th, Tr(L"增强开关", L"Enhancement"),
                       snap.enabled ? Tr(L"已启用", L"Enabled") : Tr(L"已关闭", L"Disabled"),
                       snap.enabled ? th.pal.ok : th.pal.textDim);
        {
            const wchar_t* engTxt = Tr(L"未连接", L"Not connected");
            COLORREF engClr = th.pal.textDim;
            if (snap.connected) {
                if (snap.engineFailed)     { engTxt = Tr(L"初始化失败", L"Init failed"); engClr = th.pal.err; }
                else if (snap.engineReady) { engTxt = Tr(L"就绪", L"Ready");             engClr = th.pal.ok; }
                else                       { engTxt = Tr(L"加载中", L"Loading");         engClr = th.pal.warn; }
            }
            scene.AddKvRow(x0, x1, y, th, Tr(L"引擎生命周期", L"Engine state"), engTxt, engClr);
        }
        {
            const bool enhanced = snap.enabled && snap.connected && snap.engineReady && snap.lastReason == 0;
            scene.AddKvRow(x0, x1, y, th, Tr(L"实际输出模式", L"Output mode"),
                           enhanced ? Tr(L"DLSSNR 增强", L"DLSSNR Enhanced")
                                    : Tr(L"原始直通", L"Original Passthrough"),
                           enhanced ? th.pal.accentText : th.pal.textDim);
        }
        scene.AddDivider(x0, x1, y, th.gapMd, th.gapLg);
        // 2. Real-Time Performance (2x2 metric grid)
        scene.AddSectionCap(0, x0, x1, y, th,
                            snap.isMockData ? Tr(L"实时性能（测试模拟数据）", L"Real-Time Performance (MOCK)")
                                            : Tr(L"实时性能", L"Real-Time Performance"));
        {
            const int gridH = th.cardH * 2 + th.gapMd;
            Item* g = scene.Push(kItemMetricGrid, 0, RECT{ x0, y, x1, y + gridH });
            if (g) {
                const int cw = MaxI(60, (x1 - x0 - th.gapMd) / 2);
                for (int i = 0; i < 4; ++i) {
                    int col = i % 2, row = i / 2;
                    int lx = x0 + col * (cw + th.gapMd);
                    int rx = (col == 1) ? x1 : (lx + cw);
                    int ty = y + row * (th.cardH + th.gapMd);
                    g->rcSub[i] = RECT{ lx, ty, rx, ty + th.cardH };
                }
                wcsncpy_s(g->labels[0], Tr(L"推理耗时", L"Inference"), _TRUNCATE);
                wcsncpy_s(g->labels[1], Tr(L"处理吞吐", L"Throughput"), _TRUNCATE);
                wcsncpy_s(g->labels[2], Tr(L"累计丢帧", L"Dropped"), _TRUNCATE);
                wcsncpy_s(g->labels[3], Tr(L"处理滞后", L"Lag"), _TRUNCATE);
                wchar_t v0[24], v1[24], v2[24], v3[24];
                if (snap.hasValidMs) {
                    _snwprintf_s(v0, _countof(v0), _TRUNCATE, L"%.2f", snap.lastMs);
                    _snwprintf_s(v1, _countof(v1), _TRUNCATE, L"%.1f", snap.fps);
                    _snwprintf_s(v3, _countof(v3), _TRUNCATE, L"%.1f", snap.lagMs);
                } else {
                    wcscpy_s(v0, L"\x2014");
                    wcscpy_s(v1, L"\x2014");
                    wcscpy_s(v3, L"\x2014");
                }
                if (snap.connected) _snwprintf_s(v2, _countof(v2), _TRUNCATE, L"%ld", snap.framesDrop);
                else                wcscpy_s(v2, L"\x2014");
                wcsncpy_s(g->subText + 0 * 24, 24, v0, _TRUNCATE);
                wcsncpy_s(g->subText + 1 * 24, 24, v1, _TRUNCATE);
                wcsncpy_s(g->subText + 2 * 24, 24, v2, _TRUNCATE);
                wcsncpy_s(g->subText + 3 * 24, 24, v3, _TRUNCATE);
                wcsncpy_s(g->units[0], L"ms", _TRUNCATE);
                wcsncpy_s(g->units[1], L"FPS", _TRUNCATE);
                wcsncpy_s(g->units[2], L"", _TRUNCATE);
                wcsncpy_s(g->units[3], L"ms", _TRUNCATE);
            }
            y += gridH + th.gapSm;
        }
        scene.AddDivider(x0, x1, y, th.gapMd, th.gapLg);
        // 3. Latency Curve (30 s, real data only)
        scene.AddSectionCap(0, x0, x1, y, th, Tr(L"性能曲线", L"Latency History"));
        {
            Item* ch = scene.Push(kItemLatencyChart, 0, RECT{ x0, y, x1, y + th.chartH });
            if (ch) {
                wcsncpy_s(ch->text, Tr(L"推理延迟 (ms)", L"Inference latency (ms)"), _TRUNCATE);
                wcsncpy_s(ch->rightTxt, Tr(L"最近 30 秒", L"Last 30 s"), _TRUNCATE);
                wcsncpy_s(ch->subText,
                          Tr(L"等待有效推理数据（播放视频后显示）",
                             L"Waiting for real inference data"),
                          _TRUNCATE);
                ch->hist      = hist;
                ch->histHead  = histHead;
                ch->histCount = histCount;
                ch->targetMs  = (float)snap.frameBudgetMs;
            }
            y += th.chartH + th.gapSm;
        }
        scene.AddDivider(x0, x1, y, th.gapMd, th.gapLg);
        // 4. Video Pipeline
        scene.AddSectionCap(0, x0, x1, y, th, Tr(L"视频管线", L"Video Pipeline"));
        scene.AddKvRow(x0, x1, y, th, Tr(L"输入格式", L"Input format"), FormatInputFmt(snap.inputBpp));
        scene.AddKvRow(x0, x1, y, th, Tr(L"色彩空间", L"Color space"),
                       snap.colorSpaceLabel[0] ? snap.colorSpaceLabel : L"\x2014");
        {
            wchar_t b[48];
            if (snap.videoW > 0 && snap.videoH > 0)
                _snwprintf_s(b, _countof(b), _TRUNCATE, L"%d \x00D7 %d", snap.videoW, snap.videoH);
            else
                wcscpy_s(b, L"\x2014");
            scene.AddKvRow(x0, x1, y, th, Tr(L"输入分辨率", L"Input resolution"), b);
        }
        {
            wchar_t b[64];
            if (snap.appliedW > 0 && snap.appliedH > 0)
                _snwprintf_s(b, _countof(b), _TRUNCATE, L"%d \x00D7 %d (%d%%)",
                             snap.appliedW, snap.appliedH, snap.appliedScale);
            else
                _snwprintf_s(b, _countof(b), _TRUNCATE, L"\x2014 (%d%%)",
                             snap.procEnabled ? snap.procScale : 100);
            scene.AddKvRow(x0, x1, y, th, Tr(L"实际处理分辨率", L"Processing res."), b);
        }
        {
            wchar_t b[48];
            _snwprintf_s(b, _countof(b), _TRUNCATE,
                         Tr(L"配置 %d 层 / 已建 %d 层", L"%d configured / %d active"),
                         snap.layerCount, snap.activeLayers);
            scene.AddKvRow(x0, x1, y, th, Tr(L"推理层数", L"Layers"), b);
        }
        scene.AddKvRow(x0, x1, y, th, Tr(L"模型配置", L"Requested model"),
                       snap.modelLabelReq[0] ? snap.modelLabelReq : Tr(L"自动", L"Auto"));
        {
            wchar_t b[64];
            _snwprintf_s(b, _countof(b), _TRUNCATE, L"%s%s",
                         snap.modelLabelApp[0] ? snap.modelLabelApp : L"\x2014",
                         snap.modelFellBack ? Tr(L" (已回退)", L" (fallback)") : L"");
            scene.AddKvRow(x0, x1, y, th, Tr(L"实际模型", L"Active model"), b,
                           snap.modelFellBack ? th.pal.warn : th.pal.text);
        }
        scene.AddDivider(x0, x1, y, th.gapMd, th.gapLg);
        // 5. Diagnostics
        scene.AddSectionCap(0, x0, x1, y, th, Tr(L"诊断信息", L"Diagnostics"));
        {
            wchar_t b[32];
            if (snap.pid > 0) _snwprintf_s(b, _countof(b), _TRUNCATE, L"%ld", snap.pid);
            else              wcscpy_s(b, L"\x2014");
            scene.AddKvRow(x0, x1, y, th, Tr(L"进程 PID", L"Process PID"), b);
        }
        scene.AddKvRow(x0, x1, y, th, Tr(L"DLL 版本", L"DLL version"),
                       snap.dllVersion[0] ? snap.dllVersion : L"\x2014");
        scene.AddKvRow(x0, x1, y, th, Tr(L"可用模型", L"Available models"),
                       snap.availModels[0] ? snap.availModels : L"\x2014");
        {
            wchar_t b[96];
            _snwprintf_s(b, _countof(b), _TRUNCATE,
                         Tr(L"收 %ld · 处 %ld · 通 %ld · 丢 %ld",
                            L"In %ld · Proc %ld · Pass %ld · Drop %ld"),
                         snap.framesSeen, snap.framesProc, snap.framesPass, snap.framesDrop);
            scene.AddKvRow(x0, x1, y, th, Tr(L"帧统计", L"Frame counters"), b);
        }
        scene.AddKvRow(x0, x1, y, th, Tr(L"错误信息", L"Errors"),
                       snap.errorText[0] ? snap.errorText : Tr(L"无", L"None"),
                       snap.errorText[0] ? th.pal.err : th.pal.textDim);
    }
    const wchar_t* ResCapName(int mode) const {
        if (mode == 1) return Tr(L"匹配显示器", L"Match monitor");
        if (mode == 2) return Tr(L"匹配窗口", L"Match window");
        return Tr(L"跟随原视频", L"Source video");
    }
    const wchar_t* UpsName(int mode) const {
        if (mode == 0) return Tr(L"经典 (不推荐)", L"Classic (not rec.)");
        if (mode == 1) return Tr(L"比值", L"Ratio");
        return Tr(L"边缘感知", L"Edge-aware");
    }
    const wchar_t* FlowName(int mode) const {
        if (mode == 1) return L"HLSL";
        if (mode == 2) return L"NVOF";
        return Tr(L"关闭", L"Off");
    }
    const wchar_t* FlowSummaryName(int mode) const {
        if (mode == 1) return Tr(L"光流 HLSL", L"Flow HLSL");
        if (mode == 2) return Tr(L"光流 NVOF", L"Flow NVOF");
        return Tr(L"光流关闭", L"Flow Off");
    }
    const wchar_t* FormatInputFmt(int bpp) const {
        if (bpp == 2) return Tr(L"P010 (10-bit 原生)", L"P010 (10-bit native)");
        if (bpp == 1) return Tr(L"NV12 (8-bit 原生)", L"NV12 (8-bit native)");
        if (bpp == 3) return Tr(L"RGB24 (直通)", L"RGB24 (passthrough)");
        if (bpp == 4) return Tr(L"RGB32 (直通)", L"RGB32 (passthrough)");
        return L"\x2014";
    }
    void FormatMasterSubtitle(wchar_t* out, size_t cch, COLORREF* clr) const {
        if (!snap.enabled) {
            wcsncpy_s(out, cch, Tr(L"已关闭 · 画面原样直通（参数仅保存）",
                                   L"Disabled · passthrough (settings saved)"), _TRUNCATE);
            *clr = th.pal.textDim;
            return;
        }
        if (!snap.connected) {
            wcsncpy_s(out, cch, Tr(L"等待视频流接入…", L"Waiting for video stream..."), _TRUNCATE);
            *clr = th.pal.textDim;
            return;
        }
        if (snap.engineFailed) {
            wcsncpy_s(out, cch, Tr(L"引擎初始化失败 · 已自动直通", L"Engine init failed · passthrough"), _TRUNCATE);
            *clr = th.pal.err;
            return;
        }
        if (!snap.engineReady) {
            wcsncpy_s(out, cch, Tr(L"正在加载神经网络引擎…", L"Loading neural engine..."), _TRUNCATE);
            *clr = th.pal.warn;
            return;
        }
        _snwprintf_s(out, cch, _TRUNCATE, L"%dx%d · %s · %s",
                     snap.videoW, snap.videoH, FormatInputFmt(snap.inputBpp),
                     Tr(L"运行中", L"Active"));
        *clr = th.pal.accentText;
    }
    void FormatFooter(wchar_t* left, size_t lCch, wchar_t* right, size_t rCch, COLORREF* clr) const {
        if (!snap.enabled) {
            wcsncpy_s(left, lCch, Tr(L"已关闭", L"Disabled"), _TRUNCATE);
            *clr = th.pal.textDim;
        } else if (!snap.connected) {
            wcsncpy_s(left, lCch, Tr(L"未连接", L"Idle"), _TRUNCATE);
            *clr = th.pal.textDim;
        } else if (snap.engineFailed) {
            wcsncpy_s(left, lCch, Tr(L"引擎失败", L"Failed"), _TRUNCATE);
            *clr = th.pal.err;
        } else if (!snap.engineReady) {
            wcsncpy_s(left, lCch, Tr(L"加载中", L"Loading"), _TRUNCATE);
            *clr = th.pal.warn;
        } else {
            wcsncpy_s(left, lCch, Tr(L"已启用", L"Enabled"), _TRUNCATE);
            *clr = th.pal.ok;
        }
        const int pct = snap.engineReady ? snap.appliedScale : (snap.procEnabled ? snap.procScale : 100);
        wchar_t msBuf[32];
        if (snap.hasValidMs) _snwprintf_s(msBuf, _countof(msBuf), _TRUNCATE, L"%.2f ms", snap.lastMs);
        else                 wcscpy_s(msBuf, L"\x2014 ms");
        const wchar_t* mdl = snap.modelLabelReq[0] ? snap.modelLabelReq : Tr(L"自动", L"Auto");
        _snwprintf_s(right, rCch, _TRUNCATE, L"%s · %dL · %d%% · %s",
                     mdl, snap.layerCount, pct, msBuf);
    }
    void CloseValueEditor(bool commit) {
        if (!editHwnd) return;
        HWND eh = editHwnd;
        int sid = editSliderId;
        editHwnd = nullptr;
        editSliderId = 0;
        if (commit) {
            wchar_t buf[32] = L"";
            GetWindowTextW(eh, buf, _countof(buf));
            int parsed = _wtoi(buf);
            if (sid == kIdCmpZoomEdit) {
                cmpView.SetZoomPct(parsed);
                cmpView.Layout(cmpView.rcRoot, th, snap.lang == 1);
            } else {
                ApplySliderValue(sid, parsed, true);
            }
        }
        DestroyWindow(eh);
        SetFocus(hwnd);
        if (sid == kIdCmpZoomEdit) {
            InvalidateRect(hwnd, nullptr, FALSE);
        } else {
            RefreshSnapshot(false);
            RebuildScene(false);
        }
    }
    static LRESULT CALLBACK EditSubProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Panel* p = (Panel*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (p) {
            if (msg == WM_KEYDOWN) {
                if (wp == VK_RETURN) { p->CloseValueEditor(true);  return 0; }
                if (wp == VK_ESCAPE) { p->CloseValueEditor(false); return 0; }
            } else if (msg == WM_KILLFOCUS) {
                p->CloseValueEditor(true);
                return 0;
            }
            if (p->editOrigProc) return CallWindowProcW(p->editOrigProc, h, msg, wp, lp);
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
    void OpenValueEditor(const Item& it) {
        CloseValueEditor(false);
        RECT r = it.rcB;
        if (!it.fixed) { r.top -= scene.scrollY; r.bottom -= scene.scrollY; }
        const bool isCompactBar = (it.kind == kItemCompactSlider);
        const int vPad = isCompactBar ? th.Dip(2) : th.Dip(4);
        r.top += vPad;
        r.bottom -= vPad;
        if (isCompactBar) { r.left += th.Dip(2); r.right -= th.Dip(4); }
        editHwnd = CreateWindowExW(0, L"EDIT", L"",
                                   WS_CHILD | WS_VISIBLE | ES_RIGHT | ES_AUTOHSCROLL | ES_NUMBER,
                                   r.left, r.top, r.right - r.left, r.bottom - r.top,
                                   hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!editHwnd) return;
        editSliderId = it.id;
        SendMessageW(editHwnd, WM_SETFONT, (WPARAM)(isCompactBar ? th.fSmallBold : th.fBody), TRUE);
        wchar_t buf[16];
        _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%d", it.val);
        SetWindowTextW(editHwnd, buf);
        SendMessageW(editHwnd, EM_SETSEL, 0, -1);
        SetWindowLongPtrW(editHwnd, GWLP_USERDATA, (LONG_PTR)this);
        editOrigProc = (WNDPROC)SetWindowLongPtrW(editHwnd, GWLP_WNDPROC, (LONG_PTR)&Panel::EditSubProc);
        SetFocus(editHwnd);
    }
    void ApplySliderValue(int id, int v, bool commit) {
        switch (id) {
        case kIdSldExtrap:
            v = ClampI(v, 100, 400);
            snap.extrapPct = v;
            if (host.setExtrap) host.setExtrap(host.ctx, v, commit);
            break;
        case kIdSldIntensity:
            v = ClampI(v, 0, 100);
            snap.pctIntensity = v;
            if (host.setLayerSliders)
                host.setLayerSliders(host.ctx, snap.pctIntensity, snap.pctTone,
                                     snap.pctStruct, snap.pctSkin, snap.autoMask, commit);
            break;
        case kIdSldTone:
            v = ClampI(v, 0, 200);
            snap.pctTone = v;
            if (host.setLayerSliders)
                host.setLayerSliders(host.ctx, snap.pctIntensity, snap.pctTone,
                                     snap.pctStruct, snap.pctSkin, snap.autoMask, commit);
            break;
        case kIdSldStruct:
            v = ClampI(v, 0, 200);
            snap.pctStruct = v;
            if (host.setLayerSliders)
                host.setLayerSliders(host.ctx, snap.pctIntensity, snap.pctTone,
                                     snap.pctStruct, snap.pctSkin, snap.autoMask, commit);
            break;
        case kIdSldSkin:
            v = ClampI(v, 0, 200);
            snap.pctSkin = v;
            if (host.setLayerSliders)
                host.setLayerSliders(host.ctx, snap.pctIntensity, snap.pctTone,
                                     snap.pctStruct, snap.pctSkin, snap.autoMask, commit);
            break;
        case kIdSldProcScale:
            v = ClampI(v, 25, 100);
            snap.procScale = v;
            if (commit && host.setProcScale) host.setProcScale(host.ctx, snap.procEnabled, v, true);
            break;
        case kIdSldHdrProtect:
            v = ClampI(v, 0, 100);
            snap.hdrProtectPct = v;
            if (host.setHdrProtect) host.setHdrProtect(host.ctx, v, commit);
            break;
        default:
            return;
        }
        NotifyChanged();
    }
    int RunPopupAt(HMENU m, int clientX, int clientY) {
        POINT pt = { clientX, clientY };
        ClientToScreen(hwnd, &pt);
        SetForegroundWindow(hwnd);
        int cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                      pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(m);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        return cmd;
    }
    void ShowSettingsMenu(const RECT& anchor) {
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING | (snap.lang == 0 ? MF_CHECKED : 0), 1, L"中文");
        AppendMenuW(m, MF_STRING | (snap.lang == 1 ? MF_CHECKED : 0), 2, L"English");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        HMENU skinMenu = CreatePopupMenu();
        for (int i = 0; i < kSkinCount; ++i) {
            const Palette& sp = GetSkinPalette(i);
            const wchar_t* nm = (snap.lang == 1) ? sp.nameEn : sp.nameZh;
            AppendMenuW(skinMenu, MF_STRING | (snap.skin == i ? MF_CHECKED : 0), 100 + i, nm);
        }
        AppendMenuW(m, MF_POPUP, (UINT_PTR)skinMenu, Tr(L"界面皮肤", L"Theme / Skin"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (snap.autoShow ? MF_CHECKED : 0), 3,
                    Tr(L"启动时自动显示控制面板", L"Show panel on startup"));
        if (standalone) {
            AppendMenuW(m, MF_STRING | (pinOn ? MF_CHECKED : 0), 4,
                        Tr(L"窗口置顶", L"Always on top"));
            AppendMenuW(m, MF_STRING, 5,
                        Tr(L"重置面板窗口尺寸", L"Reset window size"));
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 6,
                    Tr(L"打开配置文件 (dlssnr_dshow.ini)", L"Open config file (dlssnr_dshow.ini)"));
        AppendMenuW(m, MF_STRING, 7,
                    Tr(L"打开插件所在目录", L"Open plugin folder"));
        AppendMenuW(m, MF_STRING, 8,
                    Tr(L"打开运行日志", L"Open log"));
        AppendMenuW(m, MF_STRING, 9,
                    Tr(L"重新检测引擎与模型", L"Recheck engine & models"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 10, Tr(L"关于 DLSSNR", L"About DLSSNR"));
        int cmd = RunPopupAt(m, anchor.left, anchor.bottom + 2);
        if (cmd >= 100 && cmd < 100 + kSkinCount) {
            const int chosen = cmd - 100;
            if (host.setSkin) host.setSkin(host.ctx, chosen);
            else if (host.savePrefInt) host.savePrefInt(host.ctx, L"skin", chosen);
            snap.skin = chosen;
            th.SetSkin(chosen);
            RefreshSnapshot(false);
            RebuildScene(false);
            return;
        }
        switch (cmd) {
        case 1:
        case 2:
            if (host.setLang) host.setLang(host.ctx, cmd == 2 ? 1 : 0);
            RefreshSnapshot(false);
            th.Init(th.dpi, snap.lang == 1);
            RebuildScene(true);
            break;
        case 3:
            if (host.setAutoShow) host.setAutoShow(host.ctx, !snap.autoShow);
            RefreshSnapshot(false);
            break;
        case 4:
            pinOn = !pinOn;
            ApplyTopmost();
            RebuildScene(false);
            break;
        case 5:
            userResized = false;
            customW = 0;
            customH = 0;
            RebuildScene(true);
            break;
        case 6:
            if (host.openIni) host.openIni(host.ctx);
            break;
        case 7:
            if (host.openFolder) host.openFolder(host.ctx);
            break;
        case 8:
            if (host.openLog) host.openLog(host.ctx);
            break;
        case 9:
            if (host.recheck) host.recheck(host.ctx);
            RefreshSnapshot(false);
            RebuildScene(false);
            break;
        case 10:
            if (host.showAbout) host.showAbout(host.ctx, hwnd);
            break;
        default:
            break;
        }
    }
    void ShowMoreMenu(const RECT& anchor) {
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, Tr(L"重新检测", L"Recheck"));
        AppendMenuW(m, MF_STRING, 2, Tr(L"打开日志", L"Open log"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (snap.autoShow ? MF_CHECKED : 0), 3,
                    Tr(L"启动时显示控制面板", L"Show panel on startup"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 4, Tr(L"关于 DLSSNR", L"About DLSSNR"));
        int cmd = RunPopupAt(m, anchor.left, anchor.bottom - scene.scrollY + 2);
        if (cmd == 1) {
            if (host.recheck) host.recheck(host.ctx);
            RefreshSnapshot(false);
            RebuildScene(false);
        } else if (cmd == 2) {
            if (host.openLog) host.openLog(host.ctx);
        } else if (cmd == 3) {
            if (host.setAutoShow) host.setAutoShow(host.ctx, !snap.autoShow);
            RefreshSnapshot(false);
        } else if (cmd == 4) {
            if (host.showAbout) host.showAbout(host.ctx, hwnd);
        }
    }
    void ShowResCapDropdown(const RECT& anchor) {
        HMENU m = CreatePopupMenu();
        for (int i = 0; i < 3; ++i)
            AppendMenuW(m, MF_STRING | (snap.resCapMode == i ? MF_CHECKED : 0), i + 1, ResCapName(i));
        int cmd = RunPopupAt(m, anchor.left, anchor.bottom - scene.scrollY + 2);
        if (cmd >= 1 && cmd <= 3) {
            if (host.setResCapMode) host.setResCapMode(host.ctx, cmd - 1);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(true);
        }
    }
    void ShowUpsDropdown(const RECT& anchor) {
        HMENU m = CreatePopupMenu();
        for (int i = 0; i < 3; ++i)
            AppendMenuW(m, MF_STRING | (snap.procUps == i ? MF_CHECKED : 0), i + 1, UpsName(i));
        int cmd = RunPopupAt(m, anchor.left, anchor.bottom - scene.scrollY + 2);
        if (cmd >= 1 && cmd <= 3) {
            if (host.setProcUps) host.setProcUps(host.ctx, cmd - 1);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
        }
    }
    void ShowModelDropdown(const RECT& anchor) {
        HMENU m = CreatePopupMenu();
        wchar_t buf[32];
        for (int p = 0; p <= 8; ++p) {
            if (p == 3) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            buf[0] = 0;
            if (host.formatModelLabel) host.formatModelLabel(host.ctx, p, snap.lang, buf, _countof(buf));
            if (!buf[0]) _snwprintf_s(buf, _countof(buf), _TRUNCATE, Tr(L"预设 %d", L"Preset %d"), p);
            bool avail = (p == 0 || p >= 3 || !host.isModelAvailable || host.isModelAvailable(host.ctx, p));
            UINT flags = MF_STRING | (snap.modelPreset == p ? MF_CHECKED : 0) | (avail ? 0 : MF_GRAYED);
            AppendMenuW(m, flags, p + 1, buf);
        }
        int cmd = RunPopupAt(m, anchor.left, anchor.bottom - scene.scrollY + 2);
        if (cmd >= 1 && cmd <= 9) {
            if (host.setModel) host.setModel(host.ctx, cmd - 1);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
        }
    }
    void ShowFlowDropdown(const RECT& anchor) {
        HMENU m = CreatePopupMenu();
        for (int i = 0; i < 3; ++i)
            AppendMenuW(m, MF_STRING | (snap.flowMode == i ? MF_CHECKED : 0), i + 1, FlowName(i));
        int cmd = RunPopupAt(m, anchor.left, anchor.bottom - scene.scrollY + 2);
        if (cmd >= 1 && cmd <= 3) {
            if (host.setFlow) host.setFlow(host.ctx, cmd - 1);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
        }
    }
    void ApplyTopmost() {
        if (!standalone || !IsWindow(hwnd)) return;
        SetWindowPos(hwnd, pinOn ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (host.savePrefInt) host.savePrefInt(host.ctx, L"topmost", pinOn ? 1 : 0);
    }
    void HandleClick(const HitResult& h, int x, int y) {
        if (h.idx < 0 || h.idx >= scene.count) return;
        const Item it = scene.items[h.idx]; // copy before any RebuildScene
        switch (it.id) {
        case kIdHeader:
            if (h.part == kHitSub3) {
                if (host.setLang) host.setLang(host.ctx, snap.lang == 0 ? 1 : 0);
                RefreshSnapshot(false);
                th.Init(th.dpi, snap.lang == 1);
                RebuildScene(true);
            }
            else if (h.part == kHitSub0) ShowSettingsMenu(it.rcB);
            else if (h.part == kHitSub1) { pinOn = !pinOn; ApplyTopmost(); RebuildScene(false); }
            else if (h.part == kHitSub2) { DestroyWindow(hwnd); }
            return;
        case kIdMaster:
            if (host.setEnabled) host.setEnabled(host.ctx, !snap.enabled);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
            return;
        case kIdNav:
            if (h.part == kHitSub0 && page != 0) {
                page = 0; scene.scrollY = 0;
                RefreshSnapshot(false);
                RebuildScene(true);
            } else if (h.part == kHitSub1 && page != 1) {
                page = 1; scene.scrollY = 0;
                RefreshSnapshot(false);
                RebuildScene(true);
            } else if (h.part == kHitSub2) {
                // Expand/collapse integrated left-side Compare workspace (never changes tab).
                ToggleCompareWorkspace();
            }
            return;
        case kIdLayerCount: {
            int next = snap.layerCount + (h.part == kHitSub1 ? 1 : -1);
            next = ClampI(next, 1, 8);
            if (next != snap.layerCount) {
                if (host.setLayerCount) host.setLayerCount(host.ctx, next);
                NotifyChanged();
                RefreshSnapshot(false);
                RebuildScene(false);
            }
            return;
        }
        case kIdEditLayer: {
            int idx = (int)h.part - (int)kHitSub0;
            if (idx >= 0 && idx < snap.layerCount && idx != snap.selLayer) {
                if (host.setSelLayer) host.setSelLayer(host.ctx, idx);
                RefreshSnapshot(false);
                RebuildScene(false);
            }
            return;
        }
        case kIdQualityCap:
            if (host.resetLayer) host.resetLayer(host.ctx);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
            return;
        case kIdStyleBar: {
            int st = (int)h.part - (int)kHitSub0;
            if (st >= 0 && st < 4) {
                if (host.setStyle) host.setStyle(host.ctx, st);
                NotifyChanged();
                RefreshSnapshot(false);
                RebuildScene(false);
            }
            return;
        }
        case kIdSldExtrap:
        case kIdSldIntensity:
        case kIdSldTone:
        case kIdSldStruct:
        case kIdSldSkin:
        case kIdSldProcScale:
        case kIdSldHdrProtect:
            if (h.part == kHitReset) {
                ApplySliderValue(it.id, it.defVal, true);
                RefreshSnapshot(false);
                RebuildScene(false);
            } else if (h.part == kHitValue) {
                OpenValueEditor(it);
            } else if (h.part == kHitSub0) {
                focusedId = it.id;
                draggingSlider = true;
                dragSliderId = it.id;
                dragValue = Scene::SliderValueFromX(it, th, x);
                SetCapture(hwnd);
                ApplySliderValue(it.id, dragValue, false);
                RebuildScene(false);
            }
            return;
        case kIdChkAutoMask:
            if (host.setLayerSliders)
                host.setLayerSliders(host.ctx, snap.pctIntensity, snap.pctTone,
                                     snap.pctStruct, snap.pctSkin, !snap.autoMask, true);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
            return;
        case kIdSecPerf:
        case kIdSecEngine: {
            int sIdx = (it.id == kIdSecPerf) ? 0 : 1;
            secOpen[sIdx] = !secOpen[sIdx];
            if (host.savePrefInt)
                host.savePrefInt(host.ctx, L"uicollapse", (secOpen[0] ? 1 : 0) | (secOpen[1] ? 2 : 0));
            RebuildScene(true);
            return;
        }
        case kIdChkDrop:
            if (host.setDropFrames) host.setDropFrames(host.ctx, !snap.dropFrames);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
            return;
        case kIdChkProc:
            if (host.setProcScale) host.setProcScale(host.ctx, !snap.procEnabled, snap.procScale, true);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
            return;
        case kIdChkResMul:
            if (host.setResCapMul) host.setResCapMul(host.ctx, !snap.resCapMultiply);
            NotifyChanged();
            RefreshSnapshot(false);
            RebuildScene(false);
            return;
        case kIdDropResCap: ShowResCapDropdown(it.rcA); return;
        case kIdDropUps:    ShowUpsDropdown(it.rcA);    return;
        case kIdDropModel: ShowModelDropdown(it.rcA); return;
        case kIdDropFlow:  ShowFlowDropdown(it.rcA);  return;
        case kIdActionBar:
            if (h.part == kHitSub0) {
                DWORD now = GetTickCount();
                if (confirmUntil && now < confirmUntil) {
                    confirmUntil = 0;
                    if (host.resetAll) host.resetAll(host.ctx);
                    NotifyChanged();
                    RefreshSnapshot(false);
                    RebuildScene(true);
                } else {
                    confirmUntil = now + 4000;
                    RebuildScene(false);
                }
            } else if (h.part == kHitSub1) {
                ShowMoreMenu(it.rcB);
            }
            return;
        case kIdStatusBar:
            if (standalone && !compareMode && h.part == kHitMain) {
                compactMode = !compactMode;
                userResized = false;
                customW = 0;
                customH = 0;
                scene.scrollY = 0;
                if (host.savePrefInt) host.savePrefInt(host.ctx, L"uicompact", compactMode ? 1 : 0);
                RefreshSnapshot(false);
                RebuildScene(true, true); // anchor bottom-right so toggle stays under cursor
            }
            return;
        case kIdCompactHdr:
            if (h.part == kHitMain) {
                if (host.setEnabled) host.setEnabled(host.ctx, !snap.enabled);
                NotifyChanged();
                RefreshSnapshot(false);
                RebuildScene(false);
            } else if (h.part == kHitSub1) {
                pinOn = !pinOn; ApplyTopmost(); RebuildScene(false);
            } else if (h.part == kHitSub2) {
                DestroyWindow(hwnd);
            }
            return;
        case kIdCompactLayer:
            if (h.part == kHitValue || h.part == kHitReset) {
                int next = snap.layerCount + (h.part == kHitReset ? 1 : -1);
                next = ClampI(next, 1, 8);
                if (next != snap.layerCount) {
                    if (host.setLayerCount) host.setLayerCount(host.ctx, next);
                    NotifyChanged();
                    RefreshSnapshot(false);
                    RebuildScene(false);
                }
            } else if (h.part >= kHitSub0 && h.part <= kHitSub7) {
                int idx = (int)h.part - (int)kHitSub0;
                if (idx >= 0 && idx < snap.layerCount && idx != snap.selLayer) {
                    if (host.setSelLayer) host.setSelLayer(host.ctx, idx);
                    RefreshSnapshot(false);
                    RebuildScene(false);
                }
            }
            return;
        default:
            (void)y;
            return;
        }
    }
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        Panel* p = (Panel*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        switch (msg) {
        case WM_CREATE: {
            p = (Panel*)((CREATESTRUCTW*)lp)->lpCreateParams;
            p->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)p);
            p->RefreshSnapshot(false);
            p->th.Init(QueryDpi(hwnd), p->snap.lang == 1);
            if (p->host.loadPrefInt) {
                int coll = p->host.loadPrefInt(p->host.ctx, L"uicollapse", 0);
                p->secOpen[0]  = (coll & 1) != 0;
                p->secOpen[1]  = (coll & 2) != 0;
                p->pinOn       = p->host.loadPrefInt(p->host.ctx, L"topmost", 0) != 0;
                p->compactMode = p->standalone && (p->host.loadPrefInt(p->host.ctx, L"uicompact", 0) != 0);
            }
            p->ApplyTopmost();
            p->RebuildScene(true);
            SetTimer(hwnd, 1, 500, nullptr);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC dc = BeginPaint(hwnd, &ps);
            if (p) p->PaintAll(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            if (p) {
                SetTextColor(dc, p->th.pal.text);
                SetBkColor(dc, p->th.pal.control);
                if (!p->th.editBrush) p->th.SetSkin(p->th.skinId);
                return (LRESULT)p->th.editBrush;
            }
            break;
        }
        case WM_GETMINMAXINFO: {
            if (p && p->standalone) {
                MINMAXINFO* mmi = (MINMAXINFO*)lp;
                if (p->compactMode) {
                    mmi->ptMinTrackSize.x = p->th.Dip(260);
                    mmi->ptMinTrackSize.y = p->th.Dip(200);
                } else if (p->compareMode) {
                    mmi->ptMinTrackSize.x = p->th.Dip(420) + p->th.minW;
                    mmi->ptMinTrackSize.y = p->th.Dip(480);
                } else {
                    mmi->ptMinTrackSize.x = p->th.minW;
                    mmi->ptMinTrackSize.y = p->th.Dip(300);
                }
            }
            return 0;
        }
        case WM_NCHITTEST: {
            if (!p || !p->standalone) break;
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            ScreenToClient(hwnd, &pt);
            RECT cr = {};
            GetClientRect(hwnd, &cr);
            // Keep interactive footer button (bottom-right compact toggle) clickable
            if (pt.y >= cr.bottom - p->th.footH) {
                HitResult hf = p->scene.HitTest(pt.x, pt.y);
                if (hf.part != kHitNone) return HTCLIENT;
            }
            const int g = p->th.Dip(4);
            const bool L = pt.x < g, R = pt.x >= cr.right - g;
            const bool T = pt.y < g, B = pt.y >= cr.bottom - g;
            if (T && L) return HTTOPLEFT;
            if (T && R) return HTTOPRIGHT;
            if (B && L) return HTBOTTOMLEFT;
            if (B && R) return HTBOTTOMRIGHT;
            if (L) return HTLEFT;
            if (R) return HTRIGHT;
            if (T) return HTTOP;
            if (B) return HTBOTTOM;
            // Title bar drag (excluding interactive header controls)
            const int hdrH = p->compactMode ? p->th.Dip(32) : p->th.headerH;
            if (pt.y >= 0 && pt.y < hdrH) {
                HitResult h = p->scene.HitTest(pt.x, pt.y);
                if (h.part == kHitNone) return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_EXITSIZEMOVE:
            if (p && p->standalone) {
                RECT cr = {};
                GetClientRect(hwnd, &cr);
                if (p->compareMode) {
                    const int rw = (p->savedPanelW >= p->th.minW) ? p->savedPanelW : p->th.defaultW;
                    p->comparePaneW = MaxI(p->th.Dip(420), cr.right - rw);
                } else if (cr.right != p->customW || cr.bottom != p->customH) {
                    p->userResized = true;
                    p->customW = cr.right;
                    p->customH = cr.bottom;
                    if (!p->compactMode) p->savedPanelW = cr.right;
                }
            }
            return 0;
        case WM_SIZE:
            if (p) {
                p->CloseValueEditor(false);
                p->RebuildScene(false);
            }
            return 0;
        case 0x02E0: // WM_DPICHANGED
            if (p) {
                UINT newDpi = HIWORD(wp);
                p->th.Init(newDpi, p->snap.lang == 1);
                const int minW = p->compactMode ? p->th.Dip(260) : p->th.minW;
                if (const RECT* sug = (const RECT*)lp) {
                    SetWindowPos(hwnd, nullptr, sug->left, sug->top,
                                 MaxI(minW, sug->right - sug->left),
                                 sug->bottom - sug->top,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                }
                p->RebuildScene(true);
            }
            return 0;
        case WM_MOUSEMOVE: {
            if (!p) break;
            const int x = (short)LOWORD(lp);
            const int y = (short)HIWORD(lp);
            if (p->cmpView.dragDivider) {
                p->cmpView.SetSplitFromX(x);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (p->cmpView.dragPan) {
                p->cmpView.ApplyPanDelta(x - p->cmpView.dragStartX, y - p->cmpView.dragStartY);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (p->cmpView.dragScrub) {
                CompareFrameView fv{};
                int cnt = 0;
                if (p->host.lockCompareFrame && p->host.lockCompareFrame(p->host.ctx, &fv)) {
                    cnt = fv.ringCount;
                    if (p->host.unlockCompareFrame) p->host.unlockCompareFrame(p->host.ctx);
                }
                if (cnt > 0 && p->host.selectCompareIndex) {
                    p->host.selectCompareIndex(p->host.ctx, p->cmpView.RingIndexFromScrubX(x, cnt));
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (p->draggingSlider) {
                for (int i = 0; i < p->scene.count; ++i) {
                    if (p->scene.items[i].id == p->dragSliderId) {
                        int nv = Scene::SliderValueFromX(p->scene.items[i], p->th, x);
                        if (nv != p->dragValue) {
                            p->dragValue = nv;
                            p->ApplySliderValue(p->dragSliderId, nv, false);
                            p->RebuildScene(false);
                        }
                        break;
                    }
                }
                return 0;
            }
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            bool dirty = false;
            if (p->compareMode && !p->compactMode) {
                CmpHit nch = p->cmpView.HitTest(x, y);
                if (nch != p->cmpView.hot) { p->cmpView.hot = nch; dirty = true; }
            }
            HitResult nh = p->scene.HitTest(x, y);
            if (nh != p->hot) { p->hot = nh; dirty = true; }
            if (dirty) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (p && (p->hot.part != kHitNone || p->cmpView.hot != kCmpHitNone)) {
                p->hot = {};
                p->cmpView.hot = kCmpHitNone;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_SETCURSOR:
            if (p && LOWORD(lp) == HTCLIENT) {
                POINT pt = {};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                if (p->compareMode && !p->compactMode) {
                    CmpHit ch = p->cmpView.HitTest(pt.x, pt.y);
                    if (ch == kCmpHitZoomEdit) {
                        SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_IBEAM));
                        return TRUE;
                    }
                    if (ch == kCmpHitDivider) {
                        SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_SIZEWE));
                        return TRUE;
                    }
                    if (ch == kCmpHitCanvas) {
                        SetCursor(LoadCursorW(nullptr,
                            (p->cmpView.CanPan() && p->cmpView.mode != kCmpAB)
                                ? (LPCWSTR)IDC_SIZEALL
                                : (p->cmpView.mode == kCmpWipe ? (LPCWSTR)IDC_SIZEWE : (LPCWSTR)IDC_HAND)));
                        return TRUE;
                    }
                    if (ch != kCmpHitNone) {
                        SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_HAND));
                        return TRUE;
                    }
                }
                HitResult h = p->scene.HitTest(pt.x, pt.y);
                SetCursor(LoadCursorW(nullptr, (h.part != kHitNone) ? (LPCWSTR)IDC_HAND : (LPCWSTR)IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: {
            if (!p) break;
            if (p->editHwnd) p->CloseValueEditor(true);
            SetFocus(hwnd);
            const int x = (short)LOWORD(lp);
            const int y = (short)HIWORD(lp);
            if (p->compareMode && !p->compactMode) {
                CmpHit ch = p->cmpView.HitTest(x, y);
                if (ch != kCmpHitNone) {
                    p->focusedId = 0;
                    p->cmpView.pressed = ch;
                    p->HandleCompareClick(ch, x, y);
                    return 0;
                }
            }
            HitResult h = p->scene.HitTest(x, y);
            p->pressed = h;
            p->HandleClick(h, x, y);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            if (!p) break;
            if (p->editHwnd) p->CloseValueEditor(true);
            SetFocus(hwnd);
            const int x = (short)LOWORD(lp);
            const int y = (short)HIWORD(lp);
            if (p->compareMode && !p->compactMode) {
                CmpHit ch = p->cmpView.HitTest(x, y);
                if (ch == kCmpHitCanvas || ch == kCmpHitDivider) {
                    p->cmpView.ResetView();
                    p->cmpView.Layout(p->cmpView.rcRoot, p->th, p->snap.lang == 1);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (ch != kCmpHitNone) {
                    p->focusedId = 0;
                    p->cmpView.pressed = ch;
                    p->HandleCompareClick(ch, x, y);
                    return 0;
                }
            }
            HitResult h = p->scene.HitTest(x, y);
            if (h.idx >= 0 && h.part == kHitSub0 &&
                (p->scene.items[h.idx].kind == kItemSliderRow ||
                 p->scene.items[h.idx].kind == kItemCompactSlider)) {
                const Item& it = p->scene.items[h.idx];
                p->ApplySliderValue(it.id, it.defVal, true);
                p->RefreshSnapshot(false);
                p->RebuildScene(false);
                return 0;
            }
            // Forward rapid second clicks on toggles/buttons/steppers so CS_DBLCLKS
            // never swallows fast clicks within Windows' 500 ms double-click window.
            if (h.part != kHitNone) {
                p->pressed = h;
                p->HandleClick(h, x, y);
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            if (!p) break;
            const int x = (short)LOWORD(lp);
            const int y = (short)HIWORD(lp);
            HitResult h = p->scene.HitTest(x, y);
            if (h.idx >= 0 && h.part == kHitSub0 &&
                p->scene.items[h.idx].kind == kItemCompactSlider) {
                p->OpenValueEditor(p->scene.items[h.idx]);
                return 0;
            }
            break;
        }
        case WM_LBUTTONUP:
            if (p) {
                if (p->cmpView.dragDivider || p->cmpView.dragPan || p->cmpView.dragScrub || p->cmpView.abShowOrig) {
                    p->cmpView.dragDivider = false;
                    p->cmpView.dragPan     = false;
                    p->cmpView.dragScrub   = false;
                    p->cmpView.abShowOrig  = false;
                    p->cmpView.pressed     = kCmpHitNone;
                    ReleaseCapture();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                if (p->draggingSlider) {
                    p->draggingSlider = false;
                    ReleaseCapture();
                    p->ApplySliderValue(p->dragSliderId, p->dragValue, true);
                    p->RefreshSnapshot(false);
                    p->RebuildScene(false);
                }
                if (p->pressed.part != kHitNone) {
                    p->pressed = {};
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (p) {
                if (p->cmpView.dragDivider || p->cmpView.dragPan || p->cmpView.dragScrub || p->cmpView.abShowOrig) {
                    p->cmpView.dragDivider = false;
                    p->cmpView.dragPan     = false;
                    p->cmpView.dragScrub   = false;
                    p->cmpView.abShowOrig  = false;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                if (p->draggingSlider) {
                    p->draggingSlider = false;
                    p->ApplySliderValue(p->dragSliderId, p->dragValue, true);
                    p->RefreshSnapshot(false);
                    p->RebuildScene(false);
                }
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (p) {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                if (p->compareMode && !p->compactMode) {
                    POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
                    ScreenToClient(hwnd, &pt);
                    if (PtIn(p->cmpView.rcViewport, pt.x, pt.y)) {
                        if (p->cmpView.StepZoomWheel(delta > 0 ? 1 : -1)) {
                            p->cmpView.Layout(p->cmpView.rcRoot, p->th, p->snap.lang == 1);
                            InvalidateRect(hwnd, nullptr, FALSE);
                        }
                        return 0;
                    }
                }
                if (p->scene.maxScroll > 0) {
                    p->scene.scrollY = ClampI(p->scene.scrollY - (delta / WHEEL_DELTA) * p->th.Dip(48),
                                              0, p->scene.maxScroll);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            break;
        case WM_KEYDOWN:
            if (p && !p->editHwnd) {
                if (p->compareMode && !p->compactMode) {
                    if (wp == VK_SPACE && p->cmpView.mode == kCmpAB) {
                        if (!p->cmpView.abShowOrig) {
                            p->cmpView.abShowOrig = true;
                            InvalidateRect(hwnd, nullptr, FALSE);
                        }
                        return 0;
                    }
                    if (wp == VK_OEM_COMMA && p->host.stepCompareFrame) {
                        p->host.stepCompareFrame(p->host.ctx, -1);
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (wp == VK_OEM_PERIOD && p->host.stepCompareFrame) {
                        p->host.stepCompareFrame(p->host.ctx, +1);
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (p->focusedId == 0 && p->cmpView.mode == kCmpWipe &&
                        (wp == VK_LEFT || wp == VK_RIGHT)) {
                        p->cmpView.splitFrac += (wp == VK_LEFT) ? -0.02f : 0.02f;
                        if (p->cmpView.splitFrac < 0.02f) p->cmpView.splitFrac = 0.02f;
                        if (p->cmpView.splitFrac > 0.98f) p->cmpView.splitFrac = 0.98f;
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                }
            }
            if (p && p->focusedId != 0 && !p->editHwnd) {
                for (int i = 0; i < p->scene.count; ++i) {
                    const Item& it = p->scene.items[i];
                    if (it.id == p->focusedId &&
                        (it.kind == kItemSliderRow || it.kind == kItemCompactSlider) &&
                        it.enabled) {
                        int nv = it.val;
                        int step = (GetKeyState(VK_SHIFT) & 0x8000) ? MaxI(it.step, 10) : it.step;
                        if (wp == VK_LEFT || wp == VK_DOWN)  nv -= step;
                        else if (wp == VK_RIGHT || wp == VK_UP) nv += step;
                        else if (wp == VK_HOME) nv = it.minVal;
                        else if (wp == VK_END)  nv = it.maxVal;
                        else break;
                        nv = ClampI(nv, it.minVal, it.maxVal);
                        if (nv != it.val) {
                            p->ApplySliderValue(it.id, nv, true);
                            p->RefreshSnapshot(false);
                            p->RebuildScene(false);
                        }
                        return 0;
                    }
                }
            }
            break;
        case WM_KEYUP:
            if (p && wp == VK_SPACE && p->cmpView.abShowOrig) {
                p->cmpView.abShowOrig = false;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_TIMER:
            if (p && wp == 2) {
                if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || !p->compareMode) return 0;
                if (p->host.getCompareSeq) {
                    const LONG sq = p->host.getCompareSeq(p->host.ctx);
                    if (sq != p->lastCmpSeq) {
                        p->lastCmpSeq = sq;
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
                return 0;
            }
            if (p && wp == 1) {
                if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return 0; // zero background work while hidden
                if (p->draggingSlider || p->editHwnd) return 0;         // never interrupt active edit/drag
                if (p->confirmUntil && GetTickCount() >= p->confirmUntil) p->confirmUntil = 0;
                p->RefreshSnapshot(true);
                p->RebuildScene(false);
                return 0;
            }
            break;
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_CLOSE && p && p->standalone) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (p && p->standalone) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            KillTimer(hwnd, 2);
            if (p) {
                if (p->compareMode && p->host.setCompareActive)
                    p->host.setCompareActive(p->host.ctx, false);
                p->CloseValueEditor(false);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                delete p;
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    static HWND Create(HWND parent, bool standalone, const PanelHost& host, HINSTANCE hInst) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc = { sizeof(wc) };
            wc.style         = CS_DBLCLKS;
            wc.lpfnWndProc   = &Panel::WndProc;
            wc.hInstance     = hInst;
            wc.hCursor       = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
            wc.hbrBackground = nullptr;
            wc.lpszClassName = L"DlssNrPanelV3Wnd";
            if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return nullptr;
            registered = true;
        }
        Panel* p = new Panel();
        p->standalone = standalone;
        p->host       = host;
        Theme probe;
        probe.Init(QueryDpi(parent), false);
        const int initW = probe.defaultW;
        const int initH = probe.Dip(600);
        const DWORD style   = standalone ? (WS_POPUP | WS_CLIPCHILDREN) : (WS_CHILD | WS_CLIPCHILDREN);
        const DWORD exStyle = standalone ? WS_EX_TOOLWINDOW : 0;
        int initX = 0, initY = 0;
        if (standalone) {
            RECT wa = {};
            POINT cur = {};
            if (GetCursorPos(&cur)) {
                HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi = { sizeof(mi) };
                if (mon && GetMonitorInfoW(mon, &mi)) wa = mi.rcWork;
            }
            if (wa.right <= wa.left) SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
            const int margin = probe.Dip(24);
            initX = MaxI(wa.left + margin, wa.right - initW - margin);
            initY = MaxI(wa.top + margin, wa.top + ((wa.bottom - wa.top) - initH) / 2);
        }
        HWND h = CreateWindowExW(exStyle, L"DlssNrPanelV3Wnd",
                                 standalone ? L"DLSSNR" : L"",
                                 style, initX, initY, initW, initH,
                                 parent, nullptr, hInst, p);
        if (!h) { delete p; return nullptr; }
        if (standalone) {
            // Re-clamp final position inside work area after WM_CREATE resized to actual content
            RECT wr = {}, wa = {};
            GetWindowRect(h, &wr);
            HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi = { sizeof(mi) };
            if (mon && GetMonitorInfoW(mon, &mi)) wa = mi.rcWork;
            else SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
            const int wNow = wr.right - wr.left;
            const int hNow = wr.bottom - wr.top;
            const int margin = p->th.Dip(24);
            const int fx = MaxI(wa.left + margin, wa.right - wNow - margin);
            const int fy = MaxI(wa.top + margin, MinI(wa.bottom - hNow - margin,
                                                      wa.top + ((wa.bottom - wa.top) - hNow) / 2));
            SetWindowPos(h, nullptr, fx, fy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            // Optional Win11 rounded corners (safe no-op on Win10)
            typedef HRESULT (WINAPI* FnDwmSetAttr)(HWND, DWORD, LPCVOID, DWORD);
            if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
                if (auto fn = (FnDwmSetAttr)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute")) {
                    DWORD pref = 2; // DWMWCP_ROUND
                    fn(h, 33, &pref, sizeof(pref));
                }
            }
            ShowWindow(h, SW_SHOW);
            UpdateWindow(h);
        }
        return h;
    }
};
} // namespace gui
