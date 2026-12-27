// dlssnr_ui_v3.h -- DirectShow UI adapter (V3 Panel + Studio Compare + Tray).
#pragma once
#include <commctrl.h>
#include <shellapi.h>
#include <string.h>
#include "gui_panel.h"
static void DlssNrIniPath(wchar_t* b, int c) { _snwprintf_s(b, (size_t)c, _TRUNCATE, L"%s\\%s", g_dir, kIniName); }
static void DlssNrIniWriteInt(const wchar_t* k, int v) {
    wchar_t ini[MAX_PATH], s[32]; DlssNrIniPath(ini, MAX_PATH);
    _snwprintf_s(s, _countof(s), _TRUNCATE, L"%d", v);
    WritePrivateProfileStringW(L"DLSSNR", k, s, ini);
}
static int DlssNrIniReadInt(const wchar_t* k, int d) {
    wchar_t ini[MAX_PATH]; DlssNrIniPath(ini, MAX_PATH);
    return (int)GetPrivateProfileIntW(L"DLSSNR", k, d, ini);
}
static int g_uiLang = -1, g_uiSkin = -1;
static void DlssNrLoadLang() {
    wchar_t ini[MAX_PATH], buf[16] = L""; DlssNrIniPath(ini, MAX_PATH);
    GetPrivateProfileStringW(L"DLSSNR", L"lang", L"zh", buf, _countof(buf), ini);
    g_uiLang = (_wcsicmp(buf, L"en") == 0) ? 1 : 0;
}
static void DlssNrLoadSkin() {
    int s = DlssNrIniReadInt(L"skin", gui::kSkinDefault);
    g_uiSkin = (s < 0 || s >= gui::kSkinCount) ? gui::kSkinDefault : s;
}
static const wchar_t* T(const wchar_t* zh, const wchar_t* en) { if (g_uiLang < 0) DlssNrLoadLang(); return g_uiLang == 1 ? en : zh; }
static bool DlssNrAutoshow() { return DlssNrIniReadInt(L"autoshow", 1) != 0; }
static const int kDlssNrStyleCount = 4, kDlssNrModelBtnCustom = 3, kDlssNrPctCount = 5;
static const int kDlssNrPct100[5] = { 0, 25, 50, 75, 100 };
static const int kDlssNrPct200[5] = { 0, 50, 100, 150, 200 };
static const int kDlssNrSliderMax[4] = { 100, 200, 200, 200 };
static int DlssNrPctMax(float v, int m) { int p = (int)(v * 100.0f + 0.5f); return p < 0 ? 0 : (p > m ? m : p); }
static void DlssNrWriteLayerKeys(int layer1, const dlssnr::LayerCfg& l) {
    wchar_t k[64];
    dlssnr::LayerKeyName(layer1, L"style",         k, _countof(k)); DlssNrIniWriteInt(k, l.style);
    dlssnr::LayerKeyName(layer1, L"intensity",     k, _countof(k)); DlssNrIniWriteInt(k, l.pctIntensity);
    dlssnr::LayerKeyName(layer1, L"localtone",     k, _countof(k)); DlssNrIniWriteInt(k, l.pctTone);
    dlssnr::LayerKeyName(layer1, L"localstruct",   k, _countof(k)); DlssNrIniWriteInt(k, l.pctStruct);
    dlssnr::LayerKeyName(layer1, L"skinstructure", k, _countof(k)); DlssNrIniWriteInt(k, l.pctSkin);
    dlssnr::LayerKeyName(layer1, L"automask",      k, _countof(k)); DlssNrIniWriteInt(k, l.autoMask ? 1 : 0);
}
static void DlssNrApply(bool en, int st, int pI, int pT, int pS, int pSk, bool mask, bool persist) {
    Engine& e = Engine::Instance();
    e.SetOptions(en, st, pI / 100.0f, pT / 100.0f, pS / 100.0f, pSk / 100.0f, mask);
    DlssNrRefreshSinks(persist);
    if (!persist) return;
    DlssNrIniWriteInt(L"enabled", en ? 1 : 0);
    DlssNrIniWriteInt(L"layers", e.OptLayerCount());
    DlssNrWriteLayerKeys(e.OptSelLayer() + 1, e.OptSel());
}
static void DlssNrWriteLayers() {
    Engine& e = Engine::Instance();
    const int n = e.OptLayerCount();
    DlssNrIniWriteInt(L"layers", n);
    for (int i = 0; i < n; ++i) DlssNrWriteLayerKeys(i + 1, e.OptLayer(i));
}
static void DlssNrApplyEnabled(bool en, bool p) { Engine::Instance().SetEnabled(en); DlssNrRefreshSinks(p); if (p) DlssNrIniWriteInt(L"enabled", en ? 1 : 0); }
static void DlssNrApplyProcUps(int m, bool p)   { m = dlssnr::LayerClampInt(m, 0, 2); Engine::Instance().SetProcUps(m); if (p) DlssNrIniWriteInt(L"procups", m); DlssNrRefreshSinks(p); }
static void DlssNrApplyExtrap(int v, bool p)    { v = dlssnr::LayerClampInt(v, 100, 400); Engine::Instance().SetExtrap(v); if (p) DlssNrIniWriteInt(L"extrap", v); DlssNrRefreshSinks(p); }
static void DlssNrApplyHdrProtect(int v, bool p){ v = dlssnr::LayerClampInt(v, 0, 100); Engine::Instance().SetHdrProtect(v); if (p) DlssNrIniWriteInt(L"hdrprotect", v); DlssNrRefreshSinks(p); }
static void DlssNrApplyDrop(bool on, bool p)    { Engine::Instance().SetDropFrames(on); if (p) DlssNrIniWriteInt(L"dropframes", on ? 1 : 0); }
static void DlssNrApplyProcScale(bool en, int v, bool p) {
    v = dlssnr::LayerClampInt(v, 25, 100); Engine::Instance().SetProcScale(en, v);
    if (p) { DlssNrIniWriteInt(L"procenable", en ? 1 : 0); DlssNrIniWriteInt(L"procscale", v); }
}
static void DlssNrApplyResCap(int m, bool p) {
    m = dlssnr::ClampResCapMode(m); Engine::Instance().SetResCapMode(m);
    if (p) DlssNrIniWriteInt(L"rescap", m);
    DlssNrRefreshSinks(p);
}
static void DlssNrApplyResCapMultiply(bool on, bool p) {
    Engine::Instance().SetResCapMultiply(on);
    if (p) DlssNrIniWriteInt(L"rescapmul", on ? 1 : 0);
    DlssNrRefreshSinks(p);
}
static bool DlssNrModelAvailable(int preset, const dlssnr::DllWeight* w, int n) {
    if (preset == 0) return true;
    const char* need = dlssnr::ModelResource(preset);
    if (!need || !need[0]) return true;
    for (int i = 0; i < n; ++i) if (strcmp(w[i].name, need) == 0) return true;
    return false;
}
static void DlssNrFormatModelName(int preset, int lang, wchar_t* buf, int cch) {
    if (const auto* m = dlssnr::ModelFind(preset)) { wcsncpy_s(buf, (size_t)cch, lang == 1 ? m->en : m->zh, _TRUNCATE); return; }
    _snwprintf_s(buf, (size_t)cch, _TRUNCATE, lang == 1 ? L"Preset %d" : L"预设 %d", preset);
}
static void DlssNrApplyModel(int pr, bool p) { pr = dlssnr::ModelClamp(pr); Engine::Instance().SetModel(pr); if (p) DlssNrIniWriteInt(L"model", pr); }
static void DlssNrApplyFlow(int m, bool p) {
    m = dlssnr::LayerClampInt(m, 0, 2);
    if (m == 2 && Engine::Instance().Ready() && !dlssnr::NvofAvailable()) {
        wchar_t why[200] = L"", msg[512];
        const char* st = dlssnr::NvofStatus();
        MultiByteToWideChar(CP_ACP, 0, st ? st : "", -1, why, _countof(why));
        _snwprintf_s(msg, _countof(msg), _TRUNCATE,
                     T(L"本机硬件光流（NVOF）不可用，已保持原选择。\n\n%s", L"Hardware optical flow (NVOF) unavailable.\n\n%s"), why);
        MessageBoxW(nullptr, msg, L"DLSSNR", MB_OK | MB_ICONINFORMATION);
        return;
    }
    Engine::Instance().SetFlow(m); if (p) DlssNrIniWriteInt(L"flow", m); DlssNrRefreshSinks(p);
}
typedef gui::Panel DlssNrSettings;
static void HostReadSnapshot(void*, gui::PanelSnapshot* out) {
    if (!out) return;
    if (g_uiLang < 0) DlssNrLoadLang();
    if (g_uiSkin < 0) DlssNrLoadSkin();
    Engine& e = Engine::Instance();
    const dlssnr::LayerCfg l = e.OptSel();
    out->enabled = e.OptEnabled(); out->layerCount = e.OptLayerCount(); out->selLayer = e.OptSelLayer();
    out->style = l.style; out->extrapPct = e.OptExtrap();
    out->pctIntensity = l.pctIntensity; out->pctTone = l.pctTone; out->pctStruct = l.pctStruct;
    out->pctSkin = l.pctSkin; out->autoMask = l.autoMask != 0;
    out->dropFrames = e.OptDropFrames(); out->procEnabled = e.OptProcEnabled(); out->procScale = e.OptProcScale();
    out->resCapMode = e.OptResCapMode(); out->resCapMultiply = e.OptResCapMultiply();
    out->procUps = e.OptProcUps(); out->modelPreset = e.OptModel(); out->flowMode = e.OptFlow();
    out->hdrProtectPct = e.OptHdrProtect();
    out->lang = g_uiLang; out->skin = g_uiSkin; out->autoShow = DlssNrAutoshow(); out->compareOpen = DlssNrPreviewWant();
    out->isMockData = false;
    out->connected = g_shared && (int)g_shared->heartbeat > 0;
    out->engineReady = g_shared && g_shared->engineReady != 0;
    out->engineFailed = g_shared && g_shared->engineGaveUp != 0;
    out->lastReason = g_shared ? (int)g_shared->lastReason : 1;
    out->videoW = g_shared ? (int)g_shared->videoW : 0; out->videoH = g_shared ? (int)g_shared->videoH : 0;
    out->inputBpp = g_shared ? (int)g_shared->inputBpp : 0;
    out->appliedScale = e.Ready() ? e.AppliedScale() : e.ProcScalePct();
    out->appliedW = e.Ready() ? e.AppliedW() : 0; out->appliedH = e.Ready() ? e.AppliedH() : 0;
    out->appliedModel = e.AppliedModel(); out->modelFellBack = e.ModelFellBack(); out->activeLayers = dlssnr::ActiveLayers();
    const bool haveMs = g_shared && g_shared->engineReady && g_shared->lastProcessMs > 0.0f;
    out->hasValidMs = haveMs; out->lastMs = haveMs ? (double)g_shared->lastProcessMs : 0.0;
    out->frameBudgetMs = e.FrameIntervalMs(); out->lagMs = g_shared ? (double)g_shared->dropLagMs : 0.0;
    out->framesSeen = g_shared ? (long)g_shared->framesSeen : 0; out->framesProc = g_shared ? (long)g_shared->framesProcessed : 0;
    out->framesPass = g_shared ? (long)g_shared->framesPassthrough : 0; out->framesDrop = g_shared ? (long)g_shared->framesDropped : 0;
    out->pid = g_shared ? (long)g_shared->pid : (long)GetCurrentProcessId();
    dlssnr::DllVersion(out->dllVersion, _countof(out->dllVersion));
    if (!out->dllVersion[0]) wcscpy_s(out->dllVersion, L"\x2014");
    dlssnr::DllWeight wts[dlssnr::kDllWeightMax];
    const int nw = dlssnr::DllWeights(wts, dlssnr::kDllWeightMax);
    if (nw > 0) {
        wchar_t acc[128] = L"";
        for (int i = 0; i < nw; ++i) {
            wchar_t nm[32] = L"";
            if (wts[i].preset >= 0) DlssNrFormatModelName(wts[i].preset, g_uiLang, nm, _countof(nm));
            else MultiByteToWideChar(CP_ACP, 0, wts[i].name, -1, nm, _countof(nm));
            if (i > 0) wcsncat_s(acc, L", ", _TRUNCATE); wcsncat_s(acc, nm, _TRUNCATE);
        }
        wcsncpy_s(out->availModels, acc, _TRUNCATE);
    } else wcscpy_s(out->availModels, L"\x2014");
    DlssNrFormatModelName(out->modelPreset, g_uiLang, out->modelLabelReq, _countof(out->modelLabelReq));
    DlssNrFormatModelName(out->appliedModel, g_uiLang, out->modelLabelApp, _countof(out->modelLabelApp));
    if (out->connected) {
        const int tf = e.TransferFunc();
        if (tf != dlssnr::kTransferSdr)
            _snwprintf_s(out->colorSpaceLabel, _countof(out->colorSpaceLabel), _TRUNCATE, L"%s %s \x00B7 %s (%s)",
                         Engine::ColorMatrixNameW(e.ColorMatrix()), e.ColorFullRange() ? L"Full" : L"Limited",
                         Engine::TransferNameW(tf), e.ColorExplicit() ? T(L"流声明", L"stream") : T(L"推断", L"inferred"));
        else
            _snwprintf_s(out->colorSpaceLabel, _countof(out->colorSpaceLabel), _TRUNCATE, L"%s %s (%s)",
                         Engine::ColorMatrixNameW(e.ColorMatrix()), e.ColorFullRange() ? L"Full" : L"Limited",
                         e.ColorExplicit() ? T(L"流声明", L"stream") : T(L"推断", L"inferred"));
    } else wcscpy_s(out->colorSpaceLabel, L"\x2014");
    if (out->engineFailed)      wcsncpy_s(out->errorText, T(L"引擎初始化失败（请检查日志）", L"Engine init failed (see log)"), _TRUNCATE);
    else if (out->lastReason==5)wcsncpy_s(out->errorText, T(L"引擎推理错误，已直通", L"Inference error, passing through"), _TRUNCATE);
    else out->errorText[0] = 0;
}
static gui::PanelHost DlssNrMakePanelHost() {
    gui::PanelHost h{};
    h.readSnapshot = &HostReadSnapshot;
    h.setEnabled = [](void*, bool on) { DlssNrApplyEnabled(on, true); };
    h.setLayerCount = [](void*, int n) {
        Engine& e = Engine::Instance(); int old = e.OptLayerCount(); e.SetLayerCount(n);
        if (n > old) e.SetSelLayer(n - 1); DlssNrWriteLayers(); DlssNrRefreshSinks(true);
    };
    h.setSelLayer = [](void*, int i) { Engine::Instance().SetSelLayer(i); };
    h.setStyle = [](void*, int st) { auto& e = Engine::Instance(); auto l = e.OptSel(); DlssNrApply(e.OptEnabled(), st, l.pctIntensity, l.pctTone, l.pctStruct, l.pctSkin, l.autoMask != 0, true); };
    h.setLayerSliders = [](void*, int pI, int pT, int pS, int pSk, bool mk, bool c) { auto& e = Engine::Instance(); DlssNrApply(e.OptEnabled(), e.OptStyle(), pI, pT, pS, pSk, mk, c); };
    h.setExtrap     = [](void*, int v, bool c) { DlssNrApplyExtrap(v, c); };
    h.resetLayer    = [](void*) { auto& e = Engine::Instance(); auto d = dlssnr::LayerDefault(); DlssNrApply(e.OptEnabled(), d.style, d.pctIntensity, d.pctTone, d.pctStruct, d.pctSkin, d.autoMask != 0, true); };
    h.setDropFrames = [](void*, bool on) { DlssNrApplyDrop(on, true); };
    h.setProcScale  = [](void*, bool en, int v, bool c) { DlssNrApplyProcScale(en, v, c); };
    h.setResCapMode = [](void*, int m) { DlssNrApplyResCap(m, true); };
    h.setResCapMul  = [](void*, bool on) { DlssNrApplyResCapMultiply(on, true); };
    h.setProcUps    = [](void*, int m) { DlssNrApplyProcUps(m, true); };
    h.setModel      = [](void*, int p) { DlssNrApplyModel(p, true); };
    h.setFlow       = [](void*, int m) { DlssNrApplyFlow(m, true); };
    h.setHdrProtect = [](void*, int v, bool c) { DlssNrApplyHdrProtect(v, c); };
    h.resetAll = [](void*) {
        Engine::Instance().SetLayerCount(1); auto d = dlssnr::LayerDefault();
        DlssNrApply(true, d.style, d.pctIntensity, d.pctTone, d.pctStruct, d.pctSkin, d.autoMask != 0, true);
        DlssNrApplyDrop(true, true); DlssNrApplyProcScale(false, 50, true); DlssNrApplyExtrap(100, true);
        DlssNrApplyResCap(0, true); DlssNrApplyResCapMultiply(true, true);
        DlssNrApplyProcUps(2, true); DlssNrApplyFlow(0, true); DlssNrApplyHdrProtect(90, true); DlssNrApplyModel(0, true);
    };
    h.setCompareActive = [](void*, bool on) { DlssNrPreviewSetWant(on); };
    h.getCompareSeq    = [](void*) -> LONG  { return DlssNrPreviewSeq(); };
    h.lockCompareFrame = [](void*, gui::CompareFrameView* out) -> bool {
        if (!out) return false;
        DlssNrPreviewLock();
        out->seq = DlssNrPreviewSeq(); out->frozen = DlssNrPreviewFrozen();
        out->playerPaused = DlssNrPreviewPlayerPaused(); out->enabled = Engine::Instance().OptEnabled();
        DlssNrPreviewEnsureViewLocked(&out->origBgr, &out->procBgr, &out->w, &out->h, &out->frameId, &out->pts100ns,
                                      &out->hasPts, &out->processed, &out->reInferred, &out->paramRev,
                                      &out->ringIndex, &out->ringCount, &out->colorMatrix, &out->fullRange, &out->transferFunc);
        static const wchar_t* kSdr[6] = { L"BT.709 Limited", L"BT.601 Limited", L"BT.2020 Limited", L"BT.709 Full", L"BT.601 Full", L"BT.2020 Full" };
        static const wchar_t* kPq[3]  = { L"BT.709 PQ (TM)", L"BT.601 PQ (TM)", L"BT.2020 PQ (TM)" };
        static const wchar_t* kHlg[3] = { L"BT.709 HLG (TM)", L"BT.601 HLG (TM)", L"BT.2020 HLG (TM)" };
        const int mi = (out->colorMatrix >= 0 && out->colorMatrix <= 2) ? out->colorMatrix : 0;
        out->colorSpace = out->transferFunc == dlssnr::kTransferPq ? kPq[mi] : (out->transferFunc == dlssnr::kTransferHlg ? kHlg[mi] : kSdr[mi + (out->fullRange ? 3 : 0)]);
        return true;
    };
    h.unlockCompareFrame = [](void*) { DlssNrPreviewUnlock(); };
    h.setCompareFrozen   = [](void*, bool f) { DlssNrPreviewSetFrozen(f); };
    h.selectCompareIndex = [](void*, int i)  { DlssNrPreviewSelectIndex(i); };
    h.stepCompareFrame   = [](void*, int d)  { if (DlssNrPreviewStepRing(d)) DlssNrDispatchGraphAction(kGraphActStepOne); };
    h.reinferCompareFrame= [](void*)         { DlssNrPreviewSetFrozen(true); DlssNrDispatchGraphAction(kGraphActReinfer); };
    h.togglePlayerPause  = [](void*)         { DlssNrDispatchGraphAction(kGraphActTogglePause); };
    h.setLang = [](void*, int l) { g_uiLang = (l == 1) ? 1 : 0; wchar_t ini[MAX_PATH]; DlssNrIniPath(ini, MAX_PATH); WritePrivateProfileStringW(L"DLSSNR", L"lang", g_uiLang == 1 ? L"en" : L"zh", ini); };
    h.setSkin = [](void*, int s) { g_uiSkin = (s < 0 || s >= gui::kSkinCount) ? gui::kSkinDefault : s; DlssNrIniWriteInt(L"skin", g_uiSkin); };
    h.setAutoShow = [](void*, bool on) { DlssNrIniWriteInt(L"autoshow", on ? 1 : 0); };
    h.openLog    = [](void*) { wchar_t p[MAX_PATH]; _snwprintf_s(p, _countof(p), _TRUNCATE, L"%s\\%s", g_dir, kLogName); ShellExecuteW(nullptr, L"open", L"notepad.exe", p, nullptr, SW_SHOWNORMAL); };
    h.openIni    = [](void*) { wchar_t p[MAX_PATH]; DlssNrIniPath(p, MAX_PATH); ShellExecuteW(nullptr, L"open", L"notepad.exe", p, nullptr, SW_SHOWNORMAL); };
    h.openFolder = [](void*) { ShellExecuteW(nullptr, L"open", g_dir, nullptr, nullptr, SW_SHOWNORMAL); };
    h.recheck    = [](void*) { DlssNrRefreshSinks(true); };
    h.showAbout  = [](void*, HWND o) { MessageBoxW(o, T(L"DLSS Neural Render (DLSSNR)\nDirectShow 滤镜 + 原生控制面板 V3。\n引擎 nvngx_dlssnr.dll 需自行准备。", L"DLSS Neural Render (DLSSNR)\nDirectShow filter + native Control Panel V3.\nnvngx_dlssnr.dll is not distributed here."), L"DLSSNR", MB_OK | MB_ICONINFORMATION); };
    h.loadPrefInt = [](void*, const wchar_t* k, int d) { return DlssNrIniReadInt(k, d); };
    h.savePrefInt = [](void*, const wchar_t* k, int v) { DlssNrIniWriteInt(k, v); };
    h.isModelAvailable = [](void*, int pr) { dlssnr::DllWeight w[dlssnr::kDllWeightMax]; return DlssNrModelAvailable(pr, w, dlssnr::DllWeights(w, dlssnr::kDllWeightMax)); };
    h.formatModelLabel = [](void*, int pr, int l, wchar_t* b, int c) { DlssNrFormatModelName(pr, l, b, c); };
    return h;
}
static int  DlssNrWantWidth(bool)     { gui::Theme th; th.Init(gui::QueryDpi(nullptr), g_uiLang == 1); return th.defaultW; }
static int  DlssNrWantHeight(bool st) { gui::Theme th; th.Init(gui::QueryDpi(nullptr), g_uiLang == 1); return th.Dip(st ? 620 : 580); }
static void DlssNrPush(HWND, bool p)  { auto& e = Engine::Instance(); auto l = e.OptSel(); DlssNrApply(e.OptEnabled(), l.style, l.pctIntensity, l.pctTone, l.pctStruct, l.pctSkin, l.autoMask != 0, p); }
static HWND g_settingsWnd = nullptr;
static HWND DlssNrCreateSettings(HWND parent, bool st) {
    if (g_uiLang < 0) DlssNrLoadLang(); if (g_uiSkin < 0) DlssNrLoadSkin();
    return gui::Panel::Create(parent, st, DlssNrMakePanelHost(), g_hModule);
}
static void DlssNrRaisePanel(HWND h, bool act) {
    if (!h || !IsWindow(h)) return;
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    ShowWindow(h, act ? SW_SHOW : SW_SHOWNOACTIVATE);
    const UINT fl = SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | (act ? 0u : SWP_NOACTIVATE);
    if (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, fl);
    else { SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, fl); SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, fl); }
    if (act) SetForegroundWindow(h);
}
static HWND DlssNrShowSettingsWindow(bool act = true) {
    if (!g_settingsWnd || !IsWindow(g_settingsWnd)) g_settingsWnd = DlssNrCreateSettings(nullptr, true);
    if (g_settingsWnd) DlssNrRaisePanel(g_settingsWnd, act);
    return g_settingsWnd;
}
static bool DlssNrSettingsVisible() { return g_settingsWnd && IsWindow(g_settingsWnd) && IsWindowVisible(g_settingsWnd) && !IsIconic(g_settingsWnd); }
static HICON DlssNrMakeIcon(int sz) {
    HDC scr = GetDC(nullptr), mem = CreateCompatibleDC(scr);
    BITMAPV5HEADER bh{}; bh.bV5Size = sizeof(bh); bh.bV5Width = sz; bh.bV5Height = -sz; bh.bV5Planes = 1; bh.bV5BitCount = 32;
    bh.bV5Compression = BI_BITFIELDS; bh.bV5RedMask = 0xFF0000; bh.bV5GreenMask = 0xFF00; bh.bV5BlueMask = 0xFF; bh.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr; HBITMAP col = CreateDIBSection(scr, (BITMAPINFO*)&bh, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!col) { DeleteDC(mem); ReleaseDC(nullptr, scr); return nullptr; }
    HGDIOBJ ob = SelectObject(mem, col);
    RECT r = { 0, 0, sz, sz }; HBRUSH bg = CreateSolidBrush(RGB(18, 52, 86)); FillRect(mem, &r, bg); DeleteObject(bg);
    SetBkMode(mem, TRANSPARENT); SetTextColor(mem, RGB(255, 255, 255));
    HFONT f = CreateFontW(-(sz * 13 / 16), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    HGDIOBJ of = SelectObject(mem, f); DrawTextW(mem, L"N", 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, of); DeleteObject(f); SelectObject(mem, ob); DeleteDC(mem); ReleaseDC(nullptr, scr);
    for (int i = 0; i < sz * sz; ++i) ((BYTE*)bits)[i * 4 + 3] = 255;
    HBITMAP msk = CreateBitmap(sz, sz, 1, 1, nullptr);
    ICONINFO ii{ TRUE, 0, 0, msk, col }; HICON ic = CreateIconIndirect(&ii);
    DeleteObject(col); DeleteObject(msk); return ic;
}
enum {
    IDM_DLS_ENABLE = 1, IDM_DLS_SETTINGS, IDM_DLS_OPENLOG, IDM_DLS_ABOUT, IDM_DLS_HIDE, IDM_DLS_AUTOSHOW, IDM_DLS_DROP,
    IDM_DLS_STYLE = 100, IDM_DLS_INT = 200, IDM_DLS_TONE = 300, IDM_DLS_STRUCT = 400, IDM_DLS_SKIN = 500,
    IDM_DLS_AUTOMASK = 600, IDM_DLS_LAYERCOUNT = 700, IDM_DLS_SELLAYER = 720, IDM_DLS_MODEL = 740,
};
#define DLS_WM_TRAY (WM_APP + 20)
#define DLS_WM_QUIT (WM_APP + 21)
class DlssNrTray {
public:
    static DlssNrTray& Instance() { static DlssNrTray* t = new DlssNrTray(); return *t; }
    void FilterAdded()   { if (InterlockedIncrement(&m_filters) == 1) { m_autoShown = false; Start(); } }
    void FilterRemoved() { if (InterlockedDecrement(&m_filters) <= 0) { InterlockedExchange(&m_filters, 0); Stop(); } }
private:
    volatile LONG m_filters = 0; HANDLE m_thread = nullptr, m_evtQuit = nullptr;
    HWND m_hwnd = nullptr; HICON m_icon = nullptr; bool m_hidden = false; volatile bool m_autoShown = false;
    CRITICAL_SECTION m_lock{};
    DlssNrTray() { InitializeCriticalSection(&m_lock); m_evtQuit = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
    void Start() {
        EnterCriticalSection(&m_lock);
        if (!m_thread && m_evtQuit) { ResetEvent(m_evtQuit); m_hidden = false; m_thread = CreateThread(nullptr, 0, &ThreadProc, this, 0, nullptr); }
        LeaveCriticalSection(&m_lock);
    }
    void Stop() {
        EnterCriticalSection(&m_lock);
        if (m_thread) {
            SetEvent(m_evtQuit); if (m_hwnd) PostMessageW(m_hwnd, DLS_WM_QUIT, 0, 0);
            WaitForSingleObject(m_thread, 5000); CloseHandle(m_thread); m_thread = nullptr; m_hwnd = nullptr;
        }
        LeaveCriticalSection(&m_lock);
    }
    static DWORD WINAPI ThreadProc(LPVOID s) { ((DlssNrTray*)s)->Run(); return 0; }
    void Run() {
        INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES }; InitCommonControlsEx(&icc);
        WNDCLASSEXW wc{ sizeof(wc) }; wc.lpfnWndProc = Proc; wc.hInstance = g_hModule; wc.lpszClassName = L"DlssNrTrayWnd"; RegisterClassExW(&wc);
        m_hwnd = CreateWindowExW(0, L"DlssNrTrayWnd", L"DLSSNR", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, g_hModule, this);
        if (!m_hwnd) return;
        if (WaitForSingleObject(m_evtQuit, 0) == WAIT_OBJECT_0) { DestroyWindow(m_hwnd); m_hwnd = nullptr; return; }
        int s = GetSystemMetrics(SM_CXSMICON); m_icon = DlssNrMakeIcon(s > 0 ? s : 16);
        NOTIFYICONDATAW nid{ sizeof(nid), m_hwnd, 1, NIF_ICON | NIF_MESSAGE | NIF_TIP, DLS_WM_TRAY, m_icon };
        wcsncpy_s(nid.szTip, L"DLSSNR", _TRUNCATE); Shell_NotifyIconW(NIM_ADD, &nid);
        UpdateTip(); SetTimer(m_hwnd, 1, 500, nullptr);
        for (;;) {
            DWORD w = MsgWaitForMultipleObjects(1, &m_evtQuit, FALSE, INFINITE, QS_ALLINPUT);
            if (w != WAIT_OBJECT_0 + 1) break;
            MSG msg; while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { w = WAIT_OBJECT_0; break; }
                TranslateMessage(&msg); DispatchMessageW(&msg);
            }
            if (w == WAIT_OBJECT_0) break;
        }
        if (g_settingsWnd && IsWindow(g_settingsWnd) && GetWindowThreadProcessId(g_settingsWnd, nullptr) == GetCurrentThreadId()) {
            DestroyWindow(g_settingsWnd); g_settingsWnd = nullptr;
        }
        Shell_NotifyIconW(NIM_DELETE, &nid);
        if (m_icon) { DestroyIcon(m_icon); m_icon = nullptr; }
    }
    void UpdateTip() {
        if (!m_hwnd || m_hidden) return;
        Engine& e = Engine::Instance();
        const wchar_t* eng = !g_shared ? T(L"未连接", L"n/a") : (g_shared->engineReady ? T(L"就绪", L"ready") : (g_shared->engineGaveUp ? T(L"失败", L"failed") : T(L"加载中", L"loading")));
        NOTIFYICONDATAW nid{ sizeof(nid), m_hwnd, 1, NIF_TIP };
        _snwprintf_s(nid.szTip, _countof(nid.szTip), _TRUNCATE, T(L"DLSSNR  %s  引擎 %s  %dx%d", L"DLSSNR  %s  engine %s  %dx%d"),
                     e.OptEnabled() ? T(L"已启用", L"on") : T(L"已关闭", L"off"), eng, g_shared ? (int)g_shared->videoW : 0, g_shared ? (int)g_shared->videoH : 0);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
    void AutoShowTick() {
        if (m_autoShown || !DlssNrAutoshow()) return;
        const bool has = Engine::Instance().Ready() || (g_shared && (g_shared->engineReady || g_shared->heartbeat > 0 || g_shared->videoW > 0));
        if (!has) return;
        m_autoShown = true;
        if (!DlssNrSettingsVisible()) DlssNrShowSettingsWindow(false);
    }
    void AppendPctMenu(HMENU p, const wchar_t* title, int base, int cur, const int* vals) {
        HMENU sub = CreatePopupMenu();
        for (int i = 0; i < kDlssNrPctCount; ++i) { wchar_t t[16]; _snwprintf_s(t, _countof(t), _TRUNCATE, L"%d%%", vals[i]); AppendMenuW(sub, MF_STRING | (vals[i] == cur ? MF_CHECKED : 0), (UINT_PTR)(base + i), t); }
        AppendMenuW(p, MF_POPUP, (UINT_PTR)sub, title);
    }
    void ShowMenu() {
        Engine& e = Engine::Instance(); HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING | (e.OptEnabled() ? MF_CHECKED : 0), IDM_DLS_ENABLE, T(L"启用 DLSSNR", L"Enable DLSSNR"));
        HMENU lc = CreatePopupMenu(), sel = CreatePopupMenu(), st = CreatePopupMenu(), md = CreatePopupMenu();
        for (int i = 1; i <= (int)dlssnr::kMaxLayers; ++i) { wchar_t t[32]; _snwprintf_s(t, _countof(t), _TRUNCATE, g_uiLang == 1 ? L"%d" : L"%d 层", i); AppendMenuW(lc, MF_STRING | (e.OptLayerCount() == i ? MF_CHECKED : 0), (UINT_PTR)(IDM_DLS_LAYERCOUNT + i - 1), t); }
        for (int i = 0; i < gui::MinI(e.OptLayerCount(), (int)dlssnr::kMaxLayers); ++i) { wchar_t t[32]; _snwprintf_s(t, _countof(t), _TRUNCATE, g_uiLang == 1 ? L"Layer %d" : L"第 %d 层", i + 1); AppendMenuW(sel, MF_STRING | (e.OptSelLayer() == i ? MF_CHECKED : 0), (UINT_PTR)(IDM_DLS_SELLAYER + i), t); }
        static const wchar_t* sZh[4] = { L"默认", L"自然", L"电影", L"风格3" }, * sEn[4] = { L"Default", L"Natural", L"Cinema", L"Style 3" };
        for (int i = 0; i < 4; ++i) AppendMenuW(st, MF_STRING | (e.OptStyle() == i ? MF_CHECKED : 0), (UINT_PTR)(IDM_DLS_STYLE + i), (g_uiLang == 1 ? sEn : sZh)[i]);
        dlssnr::DllWeight wts[dlssnr::kDllWeightMax]; const int nw = dlssnr::DllWeights(wts, dlssnr::kDllWeightMax);
        for (int id = 0; id <= (int)dlssnr::kMaxModelPreset; ++id) {
            if (id == kDlssNrModelBtnCustom) AppendMenuW(md, MF_SEPARATOR, 0, nullptr);
            wchar_t lbl[32]; DlssNrFormatModelName(id, g_uiLang, lbl, _countof(lbl));
            bool can = (id == 0 || id >= kDlssNrModelBtnCustom || DlssNrModelAvailable(id, wts, nw));
            AppendMenuW(md, MF_STRING | (e.OptModel() == id ? MF_CHECKED : 0) | (can ? 0 : MF_GRAYED), (UINT_PTR)(IDM_DLS_MODEL + id), lbl);
        }
        AppendMenuW(m, MF_POPUP, (UINT_PTR)lc,  T(L"层数", L"Layers"));
        AppendMenuW(m, MF_POPUP, (UINT_PTR)sel, T(L"编辑层", L"Edit layer"));
        AppendMenuW(m, MF_POPUP, (UINT_PTR)st,  T(L"风格", L"Style"));
        AppendMenuW(m, MF_POPUP, (UINT_PTR)md,  T(L"模型", L"Model"));
        AppendPctMenu(m, T(L"强度", L"Intensity"), IDM_DLS_INT, DlssNrPctMax(e.OptIntensity(), 100), kDlssNrPct100);
        AppendPctMenu(m, T(L"局部色调", L"Local tone"), IDM_DLS_TONE, DlssNrPctMax(e.OptTone(), 200), kDlssNrPct200);
        AppendPctMenu(m, T(L"局部结构", L"Local structure"), IDM_DLS_STRUCT, DlssNrPctMax(e.OptStruct(), 200), kDlssNrPct200);
        AppendPctMenu(m, T(L"皮肤结构", L"Skin structure"), IDM_DLS_SKIN, DlssNrPctMax(e.OptSkin(), 200), kDlssNrPct200);
        AppendMenuW(m, MF_STRING | (e.OptAutoMask() ? MF_CHECKED : 0), IDM_DLS_AUTOMASK, T(L"自动遮罩", L"Auto mask"));
        AppendMenuW(m, MF_STRING | (e.OptDropFrames() ? MF_CHECKED : 0), IDM_DLS_DROP, T(L"丢帧保同步", L"Drop late frames"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, IDM_DLS_SETTINGS, T(L"打开控制面板…", L"Open control panel…"));
        AppendMenuW(m, MF_STRING | (DlssNrAutoshow() ? MF_CHECKED : 0), IDM_DLS_AUTOSHOW, T(L"播放时自动显示控制面板", L"Show panel on playback"));
        AppendMenuW(m, MF_STRING, IDM_DLS_OPENLOG, T(L"打开日志", L"Open log"));
        AppendMenuW(m, MF_STRING, IDM_DLS_ABOUT, T(L"关于 DLSSNR", L"About DLSSNR"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, IDM_DLS_HIDE, T(L"隐藏图标", L"Hide icon"));
        POINT pt{}; GetCursorPos(&pt); SetForegroundWindow(m_hwnd);
        int cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, m_hwnd, nullptr);
        DestroyMenu(m); PostMessageW(m_hwnd, WM_NULL, 0, 0);
        if (cmd) ApplyCommand(cmd);
    }
    void ApplyCommand(int c) {
        Engine& e = Engine::Instance();
        auto p = [&](float v) { return DlssNrPctMax(v, 200); };
        if (c == IDM_DLS_ENABLE)   { DlssNrApplyEnabled(!e.OptEnabled(), true); UpdateTip(); }
        else if (c == IDM_DLS_AUTOMASK) DlssNrApply(e.OptEnabled(), e.OptStyle(), p(e.OptIntensity()), p(e.OptTone()), p(e.OptStruct()), p(e.OptSkin()), !e.OptAutoMask(), true);
        else if (c == IDM_DLS_DROP)     DlssNrApplyDrop(!e.OptDropFrames(), true);
        else if (c >= IDM_DLS_LAYERCOUNT && c < IDM_DLS_LAYERCOUNT + (int)dlssnr::kMaxLayers) { e.SetLayerCount(c - IDM_DLS_LAYERCOUNT + 1); DlssNrWriteLayers(); DlssNrRefreshSinks(true); UpdateTip(); }
        else if (c >= IDM_DLS_SELLAYER   && c < IDM_DLS_SELLAYER   + (int)dlssnr::kMaxLayers) e.SetSelLayer(c - IDM_DLS_SELLAYER);
        else if (c >= IDM_DLS_MODEL      && c <= IDM_DLS_MODEL     + (int)dlssnr::kMaxModelPreset) DlssNrApplyModel(c - IDM_DLS_MODEL, true);
        else if (c == IDM_DLS_SETTINGS) DlssNrShowSettingsWindow(true);
        else if (c == IDM_DLS_AUTOSHOW) { bool n = !DlssNrAutoshow(); DlssNrIniWriteInt(L"autoshow", n ? 1 : 0); m_autoShown = n; }
        else if (c == IDM_DLS_OPENLOG)  { wchar_t path[MAX_PATH]; _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s", g_dir, kLogName); ShellExecuteW(nullptr, L"open", L"notepad.exe", path, nullptr, SW_SHOWNORMAL); }
        else if (c == IDM_DLS_HIDE)     { NOTIFYICONDATAW nid{ sizeof(nid), m_hwnd, 1 }; Shell_NotifyIconW(NIM_DELETE, &nid); m_hidden = true; }
        else if (c == IDM_DLS_ABOUT)    MessageBoxW(m_hwnd, T(L"DLSS Neural Render (DLSSNR)\nDirectShow 滤镜 + 控制面板 V3。", L"DLSS Neural Render (DLSSNR)\nDirectShow filter + Control Panel V3."), L"DLSSNR", MB_OK | MB_ICONINFORMATION);
        else if (c >= IDM_DLS_STYLE && c < IDM_DLS_STYLE + 4) DlssNrApply(e.OptEnabled(), c - IDM_DLS_STYLE, p(e.OptIntensity()), p(e.OptTone()), p(e.OptStruct()), p(e.OptSkin()), e.OptAutoMask(), true);
        else if (c >= IDM_DLS_SKIN  && c < IDM_DLS_SKIN  + 5) DlssNrApply(e.OptEnabled(), e.OptStyle(), p(e.OptIntensity()), p(e.OptTone()), p(e.OptStruct()), kDlssNrPct200[c - IDM_DLS_SKIN], e.OptAutoMask(), true);
        else {
            struct { int b, i; const int* v; } g[3] = { {IDM_DLS_INT,0,kDlssNrPct100}, {IDM_DLS_TONE,1,kDlssNrPct200}, {IDM_DLS_STRUCT,2,kDlssNrPct200} };
            for (auto& x : g) if (c >= x.b && c < x.b + 5) {
                int v[3] = { p(e.OptIntensity()), p(e.OptTone()), p(e.OptStruct()) }; v[x.i] = x.v[c - x.b];
                DlssNrApply(e.OptEnabled(), e.OptStyle(), v[0], v[1], v[2], p(e.OptSkin()), e.OptAutoMask(), true);
            }
        }
    }
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        auto* s = (DlssNrTray*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (m == WM_CREATE) { SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams); return 0; }
        if (m == WM_TIMER && s) { s->UpdateTip(); s->AutoShowTick(); return 0; }
        if (m == DLS_WM_TRAY && s) { UINT e = LOWORD(l); if (e == WM_RBUTTONUP || e == WM_CONTEXTMENU) s->ShowMenu(); else if (e == WM_LBUTTONDBLCLK) DlssNrShowSettingsWindow(true); return 0; }
        if (m == DLS_WM_QUIT) { DestroyWindow(h); return 0; }
        if (m == WM_DESTROY)  { KillTimer(h, 1); PostQuitMessage(0); return 0; }
        return DefWindowProcW(h, m, w, l);
    }
};
