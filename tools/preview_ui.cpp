// ===========================================================================
// preview_ui.cpp -- Standalone V3 GUI interactive preview & screenshot dumper
//
// Builds in ~1 second without NGX/DirectShow. Strictly isolated test harness:
//   build\preview_ui.exe                -> opens interactive V3 panel window
//   build\preview_ui.exe --dump <dir>   -> captures all V3 verification states
//                                          as 24-bit BMP images + layout audit
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <vector>

#include "../src/dlssnr_layers.h"
#include "../src/dlssnr_models.h"
#include "../src/gui_panel.h"

struct MockFramePair {
    std::vector<BYTE> orig;
    std::vector<BYTE> proc;
    uint64_t frameId   = 0;
    int64_t  pts100ns  = 0;
    bool     reInferred = false;
};

struct MockBackend {
    bool enabled      = true;
    int  layerCount   = 3;
    int  selLayer     = 0;
    dlssnr::LayerCfg layers[dlssnr::kMaxLayers];
    int  extrapPct    = 180;
    bool dropFrames   = true;
    bool procEnabled  = true;
    int  procScale    = 50;
    int  procUps      = 2;
    int  modelPreset   = 2; // CC-S
    int  flowMode      = 0;
    int  hdrProtectPct = 90;
    int  lang         = 0; // 0=zh, 1=en
    int  skin         = 0; // 0=Default, 1=NVIDIA, 2=Anthropic, 3=Claude, 4=Gemini, 5=DeepSeek
    bool autoShow     = true;
    bool compareOpen  = false;
    bool mockActive   = true;
    int  collapseMask = 0;
    int  topmost      = 0;

    // Synthetic paired frame ring buffer for Studio Compare verification
    static const int kMockW = 640;
    static const int kMockH = 360;
    static const int kRingN = 12;
    MockFramePair ring[kRingN];
    int  ringIdx      = kRingN - 1;
    bool cmpFrozen    = false;
    LONG cmpSeq       = 1;

    static inline BYTE ClampB(int v) { return (BYTE)(v < 0 ? 0 : (v > 255 ? 255 : v)); }

    void BuildMockProc(MockFramePair& fp, int fi, bool reInf) {
        const dlssnr::LayerCfg& l = layers[selLayer];
        const float gain = enabled ? ((float)l.pctIntensity / 100.0f) * ((float)extrapPct / 100.0f) : 0.0f;
        const float tone = (float)l.pctTone / 100.0f;
        const float strc = (float)l.pctStruct / 100.0f;
        fp.proc.resize((size_t)kMockW * kMockH * 3);
        for (int y = 0; y < kMockH; ++y) {
            for (int x = 0; x < kMockW; ++x) {
                const size_t o = ((size_t)y * kMockW + x) * 3;
                // Clean underlying mountain + sky + moving geometric block
                const float fx = (float)x / (float)kMockW;
                const float fy = (float)y / (float)kMockH;
                int b0 = (int)(168 - 35 * fy), g0 = (int)(152 - 28 * fy), r0 = (int)(138 - 22 * fy);
                const float h1 = 0.62f - 0.32f * fabsf(fx - 0.25f) * 2.2f + 0.04f * sinf(fx * 18.0f);
                const float h2 = 0.56f - 0.36f * fabsf(fx - 0.68f) * 2.0f;
                const float h3 = 0.78f - 0.14f * sinf(fx * 6.5f + 0.6f);
                if (fy > h1) { r0 = 104; g0 = 122; b0 = 136; }
                if (fy > h2) { r0 = 76;  g0 = 96;  b0 = 106; }
                if (fy > h3) { r0 = 42;  g0 = 60;  b0 = 64;  }
                // Moving square marker for frame-stepping visibility
                const int bx0 = 80 + fi * 18, by0 = 195;
                if (x >= bx0 && x < bx0 + 44 && y >= by0 && y < by0 + 44) {
                    const bool chk = (((x - bx0) / 8 + (y - by0) / 8) & 1) != 0;
                    r0 = chk ? 210 : 58; g0 = chk ? 180 : 72; b0 = chk ? 132 : 84;
                }
                if (!enabled || gain <= 0.01f) {
                    fp.proc[o + 0] = fp.orig[o + 0];
                    fp.proc[o + 1] = fp.orig[o + 1];
                    fp.proc[o + 2] = fp.orig[o + 2];
                } else {
                    // Denoised + subtle local contrast & edge punch
                    const int edgeBoost = (int)((sinf(fx * 60.0f) * cosf(fy * 45.0f)) * 7.0f * strc * gain);
                    const int dTone = (int)((tone - 1.0f) * 24.0f);
                    fp.proc[o + 0] = ClampB(b0 + edgeBoost + dTone);
                    fp.proc[o + 1] = ClampB(g0 + edgeBoost + dTone + (int)(6.0f * gain));
                    fp.proc[o + 2] = ClampB(r0 + edgeBoost + dTone + (int)(4.0f * gain));
                }
            }
        }
        fp.reInferred = reInf;
    }

    void InitMockFrames() {
        for (int fi = 0; fi < kRingN; ++fi) {
            MockFramePair& fp = ring[fi];
            fp.frameId  = (uint64_t)(120 + fi);
            fp.pts100ns = (int64_t)(2000 + fi * 16) * 10000LL; // 00:02.000 + 16ms/frame
            fp.orig.resize((size_t)kMockW * kMockH * 3);
            uint32_t rng = 0x9E3779B9u ^ (uint32_t)(fi * 2654435761u);
            for (int y = 0; y < kMockH; ++y) {
                for (int x = 0; x < kMockW; ++x) {
                    const size_t o = ((size_t)y * kMockW + x) * 3;
                    const float fx = (float)x / (float)kMockW;
                    const float fy = (float)y / (float)kMockH;
                    int b0 = (int)(168 - 35 * fy), g0 = (int)(152 - 28 * fy), r0 = (int)(138 - 22 * fy);
                    const float h1 = 0.62f - 0.32f * fabsf(fx - 0.25f) * 2.2f + 0.04f * sinf(fx * 18.0f);
                    const float h2 = 0.56f - 0.36f * fabsf(fx - 0.68f) * 2.0f;
                    const float h3 = 0.78f - 0.14f * sinf(fx * 6.5f + 0.6f);
                    if (fy > h1) { r0 = 104; g0 = 122; b0 = 136; }
                    if (fy > h2) { r0 = 76;  g0 = 96;  b0 = 106; }
                    if (fy > h3) { r0 = 42;  g0 = 60;  b0 = 64;  }
                    const int bx0 = 80 + fi * 18, by0 = 195;
                    if (x >= bx0 && x < bx0 + 44 && y >= by0 && y < by0 + 44) {
                        const bool chk = (((x - bx0) / 8 + (y - by0) / 8) & 1) != 0;
                        r0 = chk ? 210 : 58; g0 = chk ? 180 : 72; b0 = chk ? 132 : 84;
                    }
                    rng = rng * 1664525u + 1013904223u;
                    const int noise = (int)((rng >> 16) % 21u) - 10;
                    fp.orig[o + 0] = ClampB(b0 + noise);
                    fp.orig[o + 1] = ClampB(g0 + noise);
                    fp.orig[o + 2] = ClampB(r0 + noise);
                }
            }
            BuildMockProc(fp, fi, false);
        }
    }

    MockBackend() {
        for (int i = 0; i < (int)dlssnr::kMaxLayers; ++i) layers[i] = dlssnr::LayerDefault();
        layers[1].style = 1; layers[1].pctIntensity = 75;
        layers[2].style = 2; layers[2].pctTone = 130;
        InitMockFrames();
    }
};

static void FormatModel(int preset, int lang, wchar_t* buf, int cch) {
    const dlssnr::ModelInfo* m = dlssnr::ModelFind(preset);
    if (m) wcsncpy_s(buf, (size_t)cch, lang == 1 ? m->en : m->zh, _TRUNCATE);
    else   _snwprintf_s(buf, (size_t)cch, _TRUNCATE, lang == 1 ? L"Preset %d" : L"预设 %d", preset);
}

static gui::PanelHost MakeMockHost(MockBackend* mb) {
    gui::PanelHost h{};
    h.ctx = mb;
    h.readSnapshot = [](void* ctx, gui::PanelSnapshot* out) {
        MockBackend* m = (MockBackend*)ctx;
        const dlssnr::LayerCfg& l = m->layers[m->selLayer];
        out->enabled      = m->enabled;
        out->layerCount   = m->layerCount;
        out->selLayer     = m->selLayer;
        out->style        = l.style;
        out->extrapPct    = m->extrapPct;
        out->pctIntensity = l.pctIntensity;
        out->pctTone      = l.pctTone;
        out->pctStruct    = l.pctStruct;
        out->pctSkin      = l.pctSkin;
        out->autoMask     = l.autoMask != 0;
        out->dropFrames   = m->dropFrames;
        out->procEnabled  = m->procEnabled;
        out->procScale    = m->procScale;
        out->procUps      = m->procUps;
        out->modelPreset   = m->modelPreset;
        out->flowMode      = m->flowMode;
        out->hdrProtectPct = m->hdrProtectPct;
        out->lang         = m->lang;
        out->skin         = m->skin;
        out->autoShow     = m->autoShow;
        out->compareOpen  = m->compareOpen;
        out->isMockData   = true; // explicitly labeled as test/mock data
        out->connected    = m->mockActive;
        out->engineReady  = m->mockActive;
        out->engineFailed = false;
        out->lastReason   = m->enabled ? 0 : 2;
        out->videoW       = m->mockActive ? 1920 : 0;
        out->videoH       = m->mockActive ? 1080 : 0;
        out->inputBpp     = m->mockActive ? 1 : 0;
        out->appliedScale = m->procEnabled ? m->procScale : 100;
        out->appliedW     = m->mockActive ? (1920 * out->appliedScale / 100) : 0;
        out->appliedH     = m->mockActive ? (1080 * out->appliedScale / 100) : 0;
        out->appliedModel = m->modelPreset;
        out->activeLayers = m->mockActive ? m->layerCount : 0;
        out->hasValidMs    = m->mockActive;
        out->lastMs        = m->mockActive ? 8.32 : 0.0;
        out->frameBudgetMs = m->mockActive ? (1000.0 / 60.0) : 0.0;
        out->fps           = m->mockActive ? 60.0 : 0.0;
        out->lagMs        = m->mockActive ? 0.2 : 0.0;
        out->framesSeen   = m->mockActive ? 1420 : 0;
        out->framesProc   = m->mockActive ? 1418 : 0;
        out->framesPass   = m->mockActive ? 2 : 0;
        out->framesDrop   = 0;
        out->pid          = (long)GetCurrentProcessId();
        wcscpy_s(out->dllVersion, L"310.9.16.0");
        wcscpy_s(out->availModels, L"HT, CC-S");
        wcscpy_s(out->colorSpaceLabel, m->mockActive ? (m->lang == 1 ? L"BT.709 Limited (stream)" : L"BT.709 Limited (流声明)") : L"\x2014");
        FormatModel(m->modelPreset, m->lang, out->modelLabelReq, _countof(out->modelLabelReq));
        FormatModel(out->appliedModel, m->lang, out->modelLabelApp, _countof(out->modelLabelApp));
    };
    h.setEnabled = [](void* c, bool on) { ((MockBackend*)c)->enabled = on; };
    h.setLayerCount = [](void* c, int n) {
        MockBackend* m = (MockBackend*)c;
        n = dlssnr::LayerClampCount(n);
        if (n > m->layerCount) {
            for (int i = m->layerCount; i < n; ++i) m->layers[i] = m->layers[m->layerCount - 1];
            m->selLayer = n - 1;
        }
        m->layerCount = n;
        if (m->selLayer >= n) m->selLayer = n - 1;
    };
    h.setSelLayer = [](void* c, int i) {
        MockBackend* m = (MockBackend*)c;
        m->selLayer = gui::ClampI(i, 0, m->layerCount - 1);
    };
    h.setStyle = [](void* c, int st) {
        MockBackend* m = (MockBackend*)c;
        m->layers[m->selLayer].style = gui::ClampI(st, 0, 3);
    };
    h.setLayerSliders = [](void* c, int pI, int pT, int pS, int pK, bool mask, bool) {
        MockBackend* m = (MockBackend*)c;
        dlssnr::LayerCfg& l = m->layers[m->selLayer];
        l.pctIntensity = pI; l.pctTone = pT; l.pctStruct = pS; l.pctSkin = pK; l.autoMask = mask ? 1 : 0;
    };
    h.setExtrap = [](void* c, int p, bool) { ((MockBackend*)c)->extrapPct = p; };
    h.resetLayer = [](void* c) {
        MockBackend* m = (MockBackend*)c;
        m->layers[m->selLayer] = dlssnr::LayerDefault();
    };
    h.setDropFrames = [](void* c, bool on) { ((MockBackend*)c)->dropFrames = on; };
    h.setProcScale  = [](void* c, bool en, int p, bool) {
        MockBackend* m = (MockBackend*)c; m->procEnabled = en; m->procScale = p;
    };
    h.setProcUps = [](void* c, int u) { ((MockBackend*)c)->procUps = u; };
    h.setModel      = [](void* c, int p) { ((MockBackend*)c)->modelPreset = p; };
    h.setFlow       = [](void* c, int f) { ((MockBackend*)c)->flowMode = f; };
    h.setHdrProtect = [](void* c, int hp, bool) { ((MockBackend*)c)->hdrProtectPct = hp; };
    h.resetAll   = [](void* c) { *static_cast<MockBackend*>(c) = MockBackend(); };
    h.setCompareActive = [](void* c, bool on) {
        MockBackend* m = (MockBackend*)c; m->compareOpen = on;
    };
    h.getCompareSeq = [](void* c) -> LONG {
        return ((MockBackend*)c)->cmpSeq;
    };
    h.lockCompareFrame = [](void* c, gui::CompareFrameView* out) -> bool {
        MockBackend* m = (MockBackend*)c;
        if (!out || !m->mockActive) return false;
        const int idx = gui::ClampI(m->ringIdx, 0, MockBackend::kRingN - 1);
        const MockFramePair& fp = m->ring[idx];
        out->origBgr      = fp.orig.data();
        out->procBgr      = fp.proc.data();
        out->w            = MockBackend::kMockW;
        out->h            = MockBackend::kMockH;
        out->seq          = m->cmpSeq;
        out->frameId      = fp.frameId;
        out->pts100ns     = fp.pts100ns;
        out->hasPts       = true;
        out->processed    = m->enabled;
        out->reInferred   = fp.reInferred;
        out->ringIndex    = idx;
        out->ringCount    = MockBackend::kRingN;
        out->frozen       = m->cmpFrozen;
        out->playerPaused = false;
        out->enabled      = m->enabled;
        out->colorSpace   = L"BT.709";
        return true;
    };
    h.unlockCompareFrame = [](void*) {};
    h.setCompareFrozen = [](void* c, bool fr) {
        MockBackend* m = (MockBackend*)c; m->cmpFrozen = fr; ++m->cmpSeq;
    };
    h.selectCompareIndex = [](void* c, int idx) {
        MockBackend* m = (MockBackend*)c;
        m->ringIdx = gui::ClampI(idx, 0, MockBackend::kRingN - 1);
        m->cmpFrozen = true;
        ++m->cmpSeq;
    };
    h.stepCompareFrame = [](void* c, int delta) {
        MockBackend* m = (MockBackend*)c;
        m->ringIdx = gui::ClampI(m->ringIdx + delta, 0, MockBackend::kRingN - 1);
        m->cmpFrozen = true;
        ++m->cmpSeq;
    };
    h.reinferCompareFrame = [](void* c) {
        MockBackend* m = (MockBackend*)c;
        m->cmpFrozen = true;
        m->BuildMockProc(m->ring[m->ringIdx], m->ringIdx, true);
        ++m->cmpSeq;
    };
    h.onChanged = [](void* c) {
        MockBackend* m = (MockBackend*)c;
        if (m->compareOpen) {
            m->BuildMockProc(m->ring[m->ringIdx], m->ringIdx, true);
            ++m->cmpSeq;
        }
    };
    h.setLang     = [](void* c, int l) { ((MockBackend*)c)->lang = l; };
    h.setSkin     = [](void* c, int s) { ((MockBackend*)c)->skin = s; };
    h.setAutoShow = [](void* c, bool on) { ((MockBackend*)c)->autoShow = on; };
    h.loadPrefInt = [](void* c, const wchar_t* k, int defVal) -> int {
        MockBackend* m = (MockBackend*)c;
        if (wcscmp(k, L"uicollapse") == 0) return m->collapseMask;
        if (wcscmp(k, L"topmost") == 0)    return m->topmost;
        return defVal;
    };
    h.savePrefInt = [](void* c, const wchar_t* k, int v) {
        MockBackend* m = (MockBackend*)c;
        if (wcscmp(k, L"uicollapse") == 0) m->collapseMask = v;
        if (wcscmp(k, L"topmost") == 0)    m->topmost = v;
    };
    h.isModelAvailable = [](void*, int p) -> bool { return p <= 2 || p >= 3; };
    h.formatModelLabel = [](void*, int p, int l, wchar_t* b, int cch) { FormatModel(p, l, b, cch); };
    return h;
}

static bool SaveSceneBmp(gui::Panel& p, const wchar_t* path) {
    const int w = p.scene.clientW, h = p.scene.clientH;
    if (w <= 0 || h <= 0) return false;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = -h;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) { DeleteDC(dc); ReleaseDC(nullptr, screen); return false; }
    HGDIOBJ old = SelectObject(dc, bmp);
    p.PaintAll(dc);
    SelectObject(dc, old);

    const int stride = ((w * 3) + 3) & ~3;
    const DWORD imgSize = (DWORD)(stride * h);
    BITMAPFILEHEADER fh = {};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + imgSize;
    bi.bmiHeader.biHeight = h; // standard bottom-up BMP on disk

    FILE* f = nullptr;
    _wfopen_s(&f, path, L"wb");
    bool ok = false;
    if (f) {
        fwrite(&fh, sizeof(fh), 1, f);
        fwrite(&bi.bmiHeader, sizeof(bi.bmiHeader), 1, f);
        const unsigned char* src = (const unsigned char*)bits;
        for (int row = h - 1; row >= 0; --row) {
            fwrite(src + (size_t)row * stride, 1, (size_t)stride, f);
        }
        fclose(f);
        ok = true;
    }
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

static void AuditSceneGeometry(const char* name, const gui::Panel& p) {
    int sliderTrackL = -1, sliderTrackR = -1, sliderValR = -1, sliderRstL = -1;
    int sliderCount = 0;
    bool alignOk = true;
    for (int i = 0; i < p.scene.count; ++i) {
        const gui::Item& it = p.scene.items[i];
        if (it.kind == gui::kItemSliderRow || it.kind == gui::kItemCompactSlider) {
            ++sliderCount;
            if (sliderTrackL < 0) {
                sliderTrackL = it.rcA.left;
                sliderTrackR = it.rcA.right;
                sliderValR   = it.rcB.right;
                sliderRstL   = it.rcC.left;
            } else if (it.rcA.left != sliderTrackL || it.rcA.right != sliderTrackR ||
                       it.rcB.right != sliderValR  || it.rcC.left != sliderRstL) {
                alignOk = false;
            }
        }
    }
    printf("  %-26s  size=%dx%d  items=%2d  sliders=%d  align=%s\n",
           name, p.scene.clientW, p.scene.clientH, p.scene.count,
           sliderCount, (sliderCount == 0 || alignOk) ? "EXACT" : "MISMATCH!");
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDPIAware();
    MockBackend mb;
    HWND hwnd = gui::Panel::Create(nullptr, true, MakeMockHost(&mb), GetModuleHandleW(nullptr));
    if (!hwnd) { printf("FAIL: Panel::Create failed\n"); return 1; }

    if (argc >= 3 && wcscmp(argv[1], L"--dump") == 0) {
        ShowWindow(hwnd, SW_HIDE);
        CreateDirectoryW(argv[2], nullptr);
        gui::Panel* p = (gui::Panel*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        // Seed a realistic wavy curve ONLY in this mock preview harness
        for (int i = 0; i < 45; ++i) {
            p->hist[i] = 8.1f + 0.6f * sinf(i * 0.35f) + 0.25f * cosf(i * 0.9f);
        }
        p->histHead = 45; p->histCount = 45;

        auto dumpCase = [&](const char* tag, const wchar_t* fname, int pg, bool s0, bool s1,
                            int lang, UINT dpi, int forceW, bool mockOn, bool compact = false,
                            int skin = 0, bool compare = false, int cmpMode = 0, int cmpZoom = 0) {
            mb.lang = lang;
            mb.skin = skin;
            mb.mockActive = mockOn;
            mb.compareOpen = compare;
            p->page = pg;
            p->compactMode = compact;
            p->compareMode = compare;
            p->cmpView.mode = cmpMode;
            p->cmpView.SetZoomPct(cmpZoom);
            p->cmpView.splitFrac = 0.50f;
            p->cmpView.panX = 0.42f;
            p->cmpView.panY = 0.58f;
            p->secOpen[0] = s0;
            p->secOpen[1] = s1;
            p->userResized = false;
            p->savedPanelW = 0;
            p->comparePaneW = 0;
            p->th.SetSkin(skin);
            p->th.Init(dpi, lang == 1);
            p->customW = forceW > 0 ? forceW : (compact ? p->th.Dip(316) : p->th.defaultW);
            p->RefreshSnapshot(false);
            if (!mockOn) { p->histCount = 0; p->histHead = 0; }
            else if (p->histCount == 0) { p->histCount = 45; p->histHead = 45; }
            p->RebuildScene(true);
            AuditSceneGeometry(tag, *p);
            wchar_t path[MAX_PATH];
            _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s", argv[2], fname);
            SaveSceneBmp(*p, path);
        };

        printf("V3 GUI Visual & Geometry Audit:\n");
        dumpCase("1. Params both collapsed",  L"01_params_collapsed.bmp",      0, false, false, 0, 96,  0, true);
        dumpCase("2. Params perf expanded",   L"02_params_perf_open.bmp",      0, true,  false, 0, 96,  0, true);
        dumpCase("3. Params engine expanded", L"03_params_engine_open.bmp",    0, false, true,  0, 96,  0, true);
        dumpCase("4. Params both expanded",   L"04_params_both_open.bmp",      0, true,  true,  0, 96,  0, true);
        dumpCase("5. Status (mock curve)",    L"05_status_mock.bmp",           1, false, false, 0, 96,  0, true);
        dumpCase("6. Status (idle/waiting)",  L"06_status_waiting.bmp",        1, false, false, 0, 96,  0, false);
        dumpCase("7. English both expanded",  L"07_params_en_both_open.bmp",   0, true,  true,  1, 96,  0, true);
        dumpCase("8. 150% DPI (144 DPI)",     L"08_params_dpi150.bmp",         0, true,  false, 0, 144, 0, true);
        dumpCase("9. Narrow min width",       L"09_params_narrow.bmp",         0, false, false, 0, 96,  380, true);
        dumpCase("10. Compact mode (ZH)",     L"10_compact_zh.bmp",            0, false, false, 0, 96,  0, true, true);
        dumpCase("11. Compact mode (EN)",     L"11_compact_en.bmp",            0, false, false, 1, 96,  0, true, true);
        dumpCase("12. Compact 150% DPI",      L"12_compact_dpi150.bmp",        0, false, false, 0, 144, 0, true, true);
        dumpCase("13. Skin: NVIDIA",          L"13_skin_nvidia.bmp",           0, false, false, 0, 96,  0, true, false, gui::kSkinNvidia);
        dumpCase("14. Skin: Anthropic",       L"14_skin_anthropic.bmp",        0, false, false, 0, 96,  0, true, false, gui::kSkinAnthropic);
        dumpCase("15. Skin: Claude",          L"15_skin_claude.bmp",           0, false, false, 0, 96,  0, true, false, gui::kSkinClaude);
        dumpCase("16. Skin: Gemini",          L"16_skin_gemini.bmp",           0, false, false, 0, 96,  0, true, false, gui::kSkinGemini);
        dumpCase("17. Skin: DeepSeek",        L"17_skin_deepseek.bmp",         0, false, false, 0, 96,  0, true, false, gui::kSkinDeepSeek);
        dumpCase("18. Compact NVIDIA",        L"18_compact_nvidia.bmp",        0, false, false, 0, 96,  0, true, true,  gui::kSkinNvidia);
        dumpCase("19. Compact Claude",        L"19_compact_claude.bmp",        0, false, false, 0, 96,  0, true, true,  gui::kSkinClaude);
        dumpCase("20. Studio Wipe (Fit)",     L"20_studio_wipe.bmp",           0, false, false, 0, 96,  0, true, false, gui::kSkinDefault, true, gui::kCmpWipe, gui::kZoomFit);
        dumpCase("21. Studio SBS (200%)",     L"21_studio_sbs_200.bmp",        0, false, false, 0, 96,  0, true, false, gui::kSkinDefault, true, gui::kCmpSideBySide, gui::kZoom200);
        dumpCase("22. Studio A/B Toggle",     L"22_studio_ab.bmp",             0, false, false, 0, 96,  0, true, false, gui::kSkinDefault, true, gui::kCmpAB, gui::kZoomFit);
        dumpCase("23. Studio Diff Map",       L"23_studio_diff.bmp",           0, false, false, 0, 96,  0, true, false, gui::kSkinDefault, true, gui::kCmpDiff, gui::kZoomFit);
        dumpCase("24. Studio NVIDIA",         L"24_studio_nvidia.bmp",         0, false, false, 0, 96,  0, true, false, gui::kSkinNvidia,  true, gui::kCmpWipe, gui::kZoomFit);
        dumpCase("25. Studio Claude",         L"25_studio_claude.bmp",         0, false, false, 0, 96,  0, true, false, gui::kSkinClaude,  true, gui::kCmpWipe, gui::kZoomFit);

        DestroyWindow(hwnd);
        printf("Saved 25 screenshots to %ls\n", argv[2]);
        return 0;
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
