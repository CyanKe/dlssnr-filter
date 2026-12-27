// dlssnr_dshow_d3d12_bridge.inl -- appended to dlssnr_dshow.cpp.
// Thin C ABI for DlssNrRenderer64.ax. The renderer loads this DLL dynamically;
// it never links against it. The existing Engine lock serializes direct frames
// with the V3 option worker and any reconfiguration.
#include "dlssnr_engine_d3d12_internal.h"

static volatile LONG g_d3d12Attached = 0;

extern "C" int __stdcall DlssNrD3D12_Attach(void) {
    InitModuleDir(g_hModule);
    OpenShared();
    Engine& eng = Engine::Instance();
    eng.NewSession();
    eng.SeedOptionsOnce(ReadConfig());
    eng.SetDirectSubrectMode(true);
    if (InterlockedIncrement(&g_d3d12Attached) == 1) DlssNrTray::Instance().FilterAdded();
    LogRaw("d3d12 renderer: attached (engine reused, single-feature dynamic Subrect enabled)");
    return 1;
}

extern "C" void __stdcall DlssNrD3D12_Detach(void) {
    const LONG n = InterlockedDecrement(&g_d3d12Attached);
    if (n <= 0) {
        InterlockedCompareExchange(&g_d3d12Attached, 0, n);
        Engine::Instance().SetDirectSubrectMode(false);
        DlssNrTray::Instance().FilterRemoved();
    }
    LogRaw("d3d12 renderer: detached");
}

extern "C" int __stdcall DlssNrD3D12_GetObjects(void** ppDevice, void** ppQueue) {
    if (!ppDevice || !ppQueue) return 0;
    *ppDevice = nullptr; *ppQueue = nullptr;
    Engine& eng = Engine::Instance();
    eng.LockEngine();
    const bool ok = (eng.Ready() || eng.PassthroughReady()) && dlssnr::D3D12GetObjects(ppDevice, ppQueue);
    eng.UnlockEngine();
    return ok ? 1 : 0;
}

extern "C" int __stdcall DlssNrD3D12_GetState(int* outW, int* outH, int* outIs10, int* outReady, int* outEnabled) {
    Engine& eng = Engine::Instance();
    eng.LockEngine();
    if (outW) *outW = eng.Width(); if (outH) *outH = eng.Height();
    if (outIs10) *outIs10 = eng.Is10Bit() ? 1 : 0;
    if (outReady) *outReady = (eng.Ready() || eng.PassthroughReady()) ? 1 : 0;
    if (outEnabled) *outEnabled = eng.OptEnabled() ? 1 : 0;
    eng.UnlockEngine();
    return 1;
}

extern "C" LONG __stdcall DlssNrD3D12_GetParamRevision() {
    return Engine::Instance().ParameterRevision();
}

extern "C" void __stdcall DlssNrD3D12_GetColorState(int* outTransfer, float* outPeakNits, int* outHdrProtect) {
    Engine& eng = Engine::Instance();
    if (outTransfer) *outTransfer = eng.TransferFunc();
    if (outPeakNits) *outPeakNits = eng.HdrPeakNits();
    if (outHdrProtect) *outHdrProtect = eng.OptHdrProtect();
}

extern "C" int __stdcall DlssNrD3D12_PreviewWanted() { if (!g_prevOn) { const char* e = getenv("DLSSNR_TEST_PREVIEW"); if (e && atoi(e)) DlssNrPreviewSetWant(true); } return DlssNrPreviewWant() ? 1 : 0; }
extern "C" int __stdcall DlssNrD3D12_PreviewCount() { return g_prevCount; }
extern "C" void __stdcall DlssNrD3D12_PreviewSetPaused(int paused) { g_prevPlayerPaused = (paused != 0); }
extern "C" void __stdcall DlssNrD3D12_PreviewPush(const void* origY, int yStride, const void* origUV, int uvStride,
                                                    int w, int h, int is10, const void* procBgr, int procStride,
                                                    int64_t pts, int paramRev, int matrix, int full, int tf) {
    if (!DlssNrPreviewWant() || !origY || !origUV || !procBgr || w <= 0 || h <= 0) return;
    static std::vector<BYTE> s_prevYuv;
    static std::vector<BYTE> s_prevOrigBgr;
    const int bpp = is10 ? 2 : 1;
    const size_t stride = (size_t)w * (size_t)bpp;
    const size_t ch = (size_t)((h + 1) / 2);
    const BYTE* yuvSrc = nullptr;
    int yuvStride = (int)stride;
    if (yStride == uvStride && yStride >= (int)stride &&
        (const BYTE*)origUV == (const BYTE*)origY + (size_t)yStride * (size_t)h) {
        yuvSrc = (const BYTE*)origY;
        yuvStride = yStride;
    } else {
        s_prevYuv.resize(stride * (size_t)h + stride * ch);
        for (int y = 0; y < h; ++y)
            memcpy(s_prevYuv.data() + (size_t)y * stride, (const BYTE*)origY + (size_t)y * yStride, stride);
        BYTE* duv = s_prevYuv.data() + stride * (size_t)h;
        for (int y = 0; y < (int)ch; ++y)
            memcpy(duv + (size_t)y * stride, (const BYTE*)origUV + (size_t)y * uvStride, stride);
        yuvSrc = s_prevYuv.data();
    }
    s_prevOrigBgr.resize((size_t)w * (size_t)h * 3u);
    PreviewYuvToBgr24(yuvSrc, w, h, yuvStride, yuvStride, s_prevOrigBgr.data(), is10 != 0, matrix, full != 0, tf);
    DlssNrPreviewFrame(s_prevOrigBgr.data(), (const BYTE*)procBgr, w, h, 3, false, false, false,
                       w * 3, procStride, pts, true, true, paramRev, matrix, full != 0, tf);
}

extern "C" int __stdcall DlssNrD3D12_ReadbackLastYuv(void* outY, int outYStride, void* outUV, int outUVStride,
                                                     int width, int height, int is10Bit) {
    Engine& eng = Engine::Instance();
    eng.LockEngine();
    const bool ok = dlssnr::D3D12ReadbackLastYuv(outY, outYStride, outUV, outUVStride, width, height, is10Bit != 0);
    eng.UnlockEngine();
    return ok ? 1 : 0;
}

extern "C" int __stdcall DlssNrD3D12_WaitIdle(void) {
    Engine& eng = Engine::Instance();
    eng.LockEngine();
    const bool ok = dlssnr::D3D12WaitIdle();
    eng.UnlockEngine();
    return ok ? 1 : 0;
}

extern "C" void __stdcall DlssNrD3D12_SetDisplayCaps(int monW, int monH, int winW, int winH, int minimized) {
    dlssnr::D3D12SetDisplayCaps(monW, monH, winW, winH, minimized != 0);
}

extern "C" int __stdcall DlssNrD3D12_RenderFrame(const void* y, int yStride, const void* uv, int uvStride,
                                                  int width, int height, int is10Bit, int reset,
                                                  void* swapChain3, void* frameWaitable,
                                                  unsigned syncInterval, unsigned presentFlags,
                                                  double expectedPeriodMs, DlssNrD3D12FrameStats* out) {
    Engine& eng = Engine::Instance();
    int rc = 0;
    eng.LockEngine();
    const bool ready = eng.Ready();
    const bool canDraw = (ready || eng.PassthroughReady()) &&
                         eng.Width() == width && eng.Height() == height && swapChain3 != nullptr;
    if (canDraw)
        rc = dlssnr::D3D12ProcessToSwapChain(y, yStride, uv, uvStride, width, height,
                                             is10Bit != 0, reset != 0, swapChain3, frameWaitable,
                                             syncInterval, presentFlags, expectedPeriodMs, out);
    eng.UnlockEngine();
    if (rc == 1 && ready) {
        const double gpu = dlssnr::LastGpuMs();
        if (gpu > 0.0) eng.RecordProcessMs(gpu);
    }
    if (g_shared) {
        InterlockedIncrement(&g_shared->heartbeat);
        InterlockedIncrement(&g_shared->framesSeen);
        if (rc == 1 && ready) InterlockedIncrement(&g_shared->framesProcessed);
        else                  InterlockedIncrement(&g_shared->framesPassthrough);
        g_shared->engineReady = ready ? 1 : 0;
        g_shared->engineW = eng.Width(); g_shared->engineH = eng.Height();
        g_shared->videoW = width; g_shared->videoH = height;
        g_shared->lastProcessMs = eng.LastProcessMs();
        g_shared->enabled = eng.OptEnabled() ? 1 : 0;
        g_shared->layersRequested = eng.OptLayerCount(); g_shared->layersActive = dlssnr::ActiveLayers();
        g_shared->modelRequested = eng.OptModel(); g_shared->modelApplied = dlssnr::ModelPreset();
        g_shared->pid = (long)GetCurrentProcessId();
    }
    return rc;
}
