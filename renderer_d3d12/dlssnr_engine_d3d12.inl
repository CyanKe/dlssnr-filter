// dlssnr_engine_d3d12.inl -- direct SwapChain path appended to dlssnr_engine.cpp.
// All code lives in renderer_d3d12/; src/dlssnr_engine.cpp only includes it.
// Uses the existing device/queue, upload heaps, PSOs, descriptors and NGX
// feature so there is still exactly one NGX core per process.
// Supports zero-rebuild dynamic Subrect hot-resize (90% / arbitrary 16px
// Monitor & Window adaptive caps with 500ms debounce) + edge-aware EditJoint
// (sigma_s=0.9) composite that eliminates 2px neural checkerboard artifacts.

#include "dlssnr_logic.h"

namespace {

static const char* kSrcDirectScaleOut = R"HLSL(
RWTexture2D<float4> uDirectOut : register(u2);

// Separable 5x5 edge-aware joint bilateral filter on the Log2 edit field:
// sigma_s = 0.9 px in smooth regions (eliminates 2px neural checkerboard &
// static boiling), sigma_r = 0.5 EV luminance guide (preserves crisp edges).
static const float kInv2Log2E_S09 = -0.8905525064f; // -1 / (2 * 0.9^2) * log2(e)

float3 EditJointDirect(float2 pos, float guideFull) {
    const int2 last = int2(SW, SH) - 1;
    const int2 center = (int2)floor(pos + 0.5f);
    float wx[5], wy[5];
    [unroll] for (int i = 0; i < 5; ++i) {
        const float dx = (float)(center.x + i - 2) - pos.x;
        const float dy = (float)(center.y + i - 2) - pos.y;
        wx[i] = exp2(dx * dx * kInv2Log2E_S09);
        wy[i] = exp2(dy * dy * kInv2Log2E_S09);
    }
    float3 joint = 0.0f, spatial = 0.0f;
    float jointW = 0.0f, spatialW = 0.0f;
    [unroll] for (int j = 0; j < 5; ++j) {
        const int ty = clamp(center.y + j - 2, 0, last.y);
        const float wY = wy[j];
        [unroll] for (int i = 0; i < 5; ++i) {
            const float ws = wY * wx[i];
            const float4 s = sPack.Load(int3(clamp(center.x + i - 2, 0, last.x), ty, 0));
            const float dr = guideFull - s.w;
            const float wj = ws * exp2(dr * dr * kInv2Log2E);
            joint   += wj * s.xyz; jointW   += wj;
            spatial += ws * s.xyz; spatialW += ws;
        }
    }
    return jointW > 1e-6f ? (joint / jointW) : (spatial / spatialW);
}

[numthreads(8,8,1)]
void direct_scale_out(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const float2 pos = (float2(tid.xy) + 0.5f) * (float2(SW, SH) / float2(W, H)) - 0.5f;
    const uint hmat = Color & 3u, htf = (Color >> 3) & 3u;
    if (htf != 0u) {
        const bool hfull = (Color & 4u) != 0u, his10 = (Color & 32u) != 0u;
        const float3 origEnc = YuvFloatToRgb(sY.Load(int3(tid.xy, 0)), sUV.Load(int3(tid.xy >> 1, 0)), hmat, hfull, his10);
        const float3 linOrig = (htf == 1u) ? PqToLinear(origEnc) : HlgToLinear(origEnc);
        const float3 pFull = HdrLinearToProxy(linOrig);
        float3 hc;
        if (Mode == 0u) {
            hc = ApplyHdrRatio(linOrig, saturate(FetchBilinear(sRGB, pos).rgb), pFull, htf);
        } else {
            const float3 e = (Mode >= 2u) ? EditJointDirect(pos, log2(max(Lum(pFull), kFloor)))
                                          : EditBilinear(pos);
            hc = ApplyHdrRatio(linOrig, saturate(pFull * exp2(e)), pFull, htf);
        }
        uDirectOut[tid.xy] = float4(hc, 1.0f);
        return;
    }
    float3 c;
    if (Mode == 0u) {
        c = FetchBilinear(sRGB, pos).rgb;
        if (Gain != 1.0f) c = saturate(c + (Gain - 1.0f) * (c - FetchBilinear(sOrig, pos).rgb));
        c = saturate(c);
    } else {
        const uint mat = Color & 3u;
        const bool full = (Color & 4u) != 0u, is10 = (Color & 32u) != 0u;
        const float  yVal = sY.Load(int3(tid.xy, 0));
        const float2 uvVal = sUV.Load(int3(tid.xy >> 1, 0));
        const float3 orig = YuvFloatToRgb(yVal, uvVal, mat, full, is10);
        const float3 e = (Mode >= 2u) ? EditJointDirect(pos, log2(max(Lum(orig), kFloor)))
                                      : EditBilinear(pos);
        c = saturate(orig * exp2(e));
        if (Gain != 1.0f) c = saturate(c + (Gain - 1.0f) * (c - orig));
    }
    uDirectOut[tid.xy] = float4(c, 1.0f);
}
)HLSL";

struct DirectPendingStat {
    DlssNrD3D12FrameStats s;
    bool valid;
};

struct DirectLogState {
    int      slot = 0;
    uint64_t fence[2] = { 0, 0 };
    HANDLE   waitEvent = nullptr;
    double   lastEntryMs = 0.0;
    DirectPendingStat pending[2] = {};
    int      probe = -1;
    int      aggCount = 0;
    int      periodCount = 0;
    double   aggPeriod = 0, aggWait = 0, aggSlotWait = 0, aggUpload = 0, aggRecord = 0, aggEval = 0, aggPresent = 0, aggSched = 0;
    double   aggDma = 0, aggConvert = 0, aggPre = 0, aggNgx = 0, aggPass = 0, aggGpu = 0;
    int      aggGpuCount = 0, aggLate = 0;
    // Dynamic Subrect hot-resize + EditJoint state
    SRWLOCK  capLock = SRWLOCK_INIT;
    int      monW = 0, monH = 0, winW = 0, winH = 0;
    bool     minimized = false;
    dlssnr::ResizeDebouncer debouncer;
    int      lastOptSig = -1;
    int      lastSubW = 0, lastSubH = 0;
    volatile LONG activeSubW = 0, activeSubH = 0;
    volatile LONG passthroughReady = 0;
    bool     hasGpuFrame = false;
    ID3D12PipelineState* psoScaleOut = nullptr;
};

static DirectLogState g_direct{};

static bool DirectProbe() {
    if (g_direct.probe < 0) {
        char v[16] = {};
        DWORD n = GetEnvironmentVariableA("DLSSNR_PROBE", v, _countof(v));
        g_direct.probe = (n > 0 && atoi(v) != 0) ? 1 : 0;
    }
    return g_direct.probe != 0;
}

static bool DirectWaitEvent(uint64_t value) {
    if (value == 0) return true;
    if (!g.fence) return false;
    if (g.fence->GetCompletedValue() >= value) return true;
    if (!g_direct.waitEvent) g_direct.waitEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_direct.waitEvent) return false;
    if (FAILED(g.fence->SetEventOnCompletion(value, g_direct.waitEvent))) return false;
    const DWORD w = WaitForSingleObject(g_direct.waitEvent, 8000);
    return w == WAIT_OBJECT_0 && g.fence->GetCompletedValue() >= value;
}

static void DirectResetAggregate() {
    g_direct.aggCount = g_direct.periodCount = g_direct.aggGpuCount = g_direct.aggLate = 0;
    g_direct.aggPeriod = g_direct.aggWait = g_direct.aggSlotWait = g_direct.aggUpload = 0.0;
    g_direct.aggRecord = g_direct.aggEval = g_direct.aggPresent = g_direct.aggSched = 0.0;
    g_direct.aggDma = g_direct.aggConvert = g_direct.aggPre = g_direct.aggNgx = 0.0;
    g_direct.aggPass = g_direct.aggGpu = 0.0;
}

static bool EnsureDirectScalePso(bool needScaleIn, bool needEdit) {
    if (!g.dev || !g.rootSig || !g.fnD3DCompile) return false;
    if (needScaleIn && !g.psoToRgbaScale) {
        const std::string srcIn = std::string(kHlslCommon) + kSrcToRgba;
        if (!CompilePso(srcIn.c_str(), "nv12_to_rgba_scale_blk", &g.psoToRgbaScale, "nv12_to_rgba_scale_blk")) return false;
    }
    if (needEdit && !g.psoEditPack) {
        const std::string srcOut = std::string(kHlslCommon) + kSrcFromRgba;
        if (!CompilePso(srcOut.c_str(), "edit_pack", &g.psoEditPack, "edit_pack")) return false;
    }
    if (!g_direct.psoScaleOut) {
        const std::string src = std::string(kHlslCommon) + kSrcFromRgba + kSrcDirectScaleOut;
        if (!CompilePso(src.c_str(), "direct_scale_out", &g_direct.psoScaleOut, "direct_scale_out")) return false;
    }
    return true;
}

static bool EnsureDirectEditPack() {
    if (g.editPack) return true;
    if (!g.dev || !g.heap || g.w <= 0 || g.h <= 0) return false;
    g.editPack = CreateTex(g.dev, DXGI_FORMAT_R16G16B16A16_FLOAT, (UINT)g.w, (UINT)g.h, true);
    if (!g.editPack) { ELog("d3d12 direct: editPack allocation failed (%dx%d)", g.w, g.h); return false; }
    MakeSrv(g.editPack, DXGI_FORMAT_R16G16B16A16_FLOAT, kDescSrvEditPack);
    MakeUav(g.editPack, DXGI_FORMAT_R16G16B16A16_FLOAT, kDescUavEditPack);
    return true;
}

static void DirectSetSubrectParams(uint32_t subW, uint32_t subH) {
    if (!g.params) return;
    const char* prefixes[4] = {
        "DLSSNR.ColorSubrect", "DLSSNR.OutputSubrect",
        "DLSSNR.MVecSubrect",  "DLSSNR.DepthSubrect"
    };
    for (const char* p : prefixes) {
        char k[48];
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%sBaseX",  p); g.params->Set(k, 0u);
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%sBaseY",  p); g.params->Set(k, 0u);
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%sWidth",  p); g.params->Set(k, subW);
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%sHeight", p); g.params->Set(k, subH);
    }
}

static void DirectHarvestSlot(int s) {
    DirectPendingStat& p = g_direct.pending[s];
    if (!p.valid) return;
    if (g.tsMap && g.tsFreq > 0) {
        const uint64_t* t = g.tsMap + (size_t)s * 5;
        if (t[4] > t[0]) {
            const double k = 1000.0 / (double)g.tsFreq;
            p.s.dmaGpuMs = (t[1] > t[0]) ? (double)(t[1] - t[0]) * k : 0.0;
            p.s.convertGpuMs = (t[2] > t[1]) ? (double)(t[2] - t[1]) * k : 0.0;
            p.s.preGpuMs = (t[2] > t[0]) ? (double)(t[2] - t[0]) * k : 0.0;
            p.s.ngxGpuMs = (t[3] > t[2]) ? (double)(t[3] - t[2]) * k : 0.0;
            p.s.presentPassGpuMs = (t[4] > t[3]) ? (double)(t[4] - t[3]) * k : 0.0;
            p.s.gpuHwMs = (double)(t[4] - t[0]) * k;
            p.s.gpuValid = p.s.gpuHwMs > 0.0 && p.s.gpuHwMs < 1000.0;
            if (p.s.gpuValid) g.lastGpuMs = p.s.gpuHwMs;
        }
    }
    ++g_direct.aggCount;
    g_direct.aggWait += p.s.waitableMs; g_direct.aggSlotWait += p.s.slotWaitMs;
    g_direct.aggUpload += p.s.uploadMs; g_direct.aggRecord += p.s.recordMs;
    g_direct.aggEval += p.s.evalMs; g_direct.aggPresent += p.s.presentMs;
    g_direct.aggSched += p.s.schedMs;
    if (p.s.gpuValid) {
        ++g_direct.aggGpuCount;
        g_direct.aggDma += p.s.dmaGpuMs; g_direct.aggConvert += p.s.convertGpuMs;
        g_direct.aggPre += p.s.preGpuMs; g_direct.aggNgx += p.s.ngxGpuMs;
        g_direct.aggPass += p.s.presentPassGpuMs; g_direct.aggGpu += p.s.gpuHwMs;
    }
    if (p.s.periodMs > 0.0) { g_direct.aggPeriod += p.s.periodMs; ++g_direct.periodCount; }
    if (p.s.lateDrop) ++g_direct.aggLate;

    if (g_direct.aggCount >= 60) {
        if (DirectProbe()) {
            const double inv = 1.0 / (g_direct.aggCount > 0 ? g_direct.aggCount : 1);
            const double per = g_direct.periodCount ? g_direct.aggPeriod / g_direct.periodCount : 0.0;
            const int gc = g_direct.aggGpuCount ? g_direct.aggGpuCount : 1;
            const int sw = (int)g_direct.activeSubW, sh = (int)g_direct.activeSubH;
            ELog("d3d12 direct (%df avg %dx%d net %dx%d %s): period=%.2f (%.1f fps) upload_cpu=%.2f rec_cpu=%.2f eval_cpu=%.2f gpu_hw=%.2f (pre=%.2f ngx=%.2f post=0.00 present_pass=%.2f) present_ms=%.2f sched_ms=%.2f wait_ms=%.2f late_drops=%d",
                 g_direct.aggCount, g.w, g.h, sw > 0 ? sw : g.w, sh > 0 ? sh : g.h, g.is10Bit ? "P010" : "NV12", per,
                 per > 0.0 ? 1000.0 / per : 0.0, g_direct.aggUpload * inv, g_direct.aggRecord * inv,
                 g_direct.aggEval * inv, g_direct.aggGpu / gc, g_direct.aggPre / gc,
                 g_direct.aggNgx / gc, g_direct.aggPass / gc, g_direct.aggPresent * inv,
                 g_direct.aggSched * inv, g_direct.aggWait * inv, g_direct.aggLate);
        }
        DirectResetAggregate();
    }
    p.valid = false;
}

} // anonymous namespace

static bool g_directOriginalCompare = false;
void D3D12SetOriginalCompare(bool on) { g_directOriginalCompare = on; }

void D3D12SetDisplayCaps(int monW, int monH, int winW, int winH, bool minimized) {
    AcquireSRWLockExclusive(&g_direct.capLock);
    g_direct.monW = monW > 0 ? monW : 0;
    g_direct.monH = monH > 0 ? monH : 0;
    g_direct.winW = winW > 0 ? winW : 0;
    g_direct.winH = winH > 0 ? winH : 0;
    g_direct.minimized = minimized;
    ReleaseSRWLockExclusive(&g_direct.capLock);
}

bool D3D12ActiveSubrect(int* outW, int* outH) {
    const LONG sw = InterlockedCompareExchange(&g_direct.activeSubW, 0, 0);
    const LONG sh = InterlockedCompareExchange(&g_direct.activeSubH, 0, 0);
    if (sw <= 0 || sh <= 0) return false;
    if (outW) *outW = (int)sw;
    if (outH) *outH = (int)sh;
    return true;
}

bool D3D12NgxCoreReady() { return g_ngxInited; }

bool D3D12PassthroughReady() {
    return InterlockedCompareExchange(&g_direct.passthroughReady, 0, 0) != 0 &&
           g.dev != nullptr && g.queue != nullptr && g.yTex != nullptr && g.texA != nullptr && g.heap != nullptr;
}

bool D3D12PreparePassthrough(int width, int height, const wchar_t* moduleDir, const char* logPath, bool is10Bit) {
    if (!g_logCsInit) { InitializeCriticalSection(&g_logCs); g_logCsInit = true; }
    if (logPath && logPath[0]) strncpy_s(g_logPath, sizeof(g_logPath), logPath, _TRUNCATE);
    if (!g_dirW[0] && moduleDir && moduleDir[0]) wcsncpy_s(g_dirW, moduleDir, _TRUNCATE);
    if (!g_dirW[0] || width <= 0 || height <= 0) return false;
    const double t0 = EngNowMs();
    if (!g.dev && !CreateDeviceQueueAndCmd()) return false;
    const double tDev = EngNowMs();
    if (!EnsureRootSigAndCompiler()) return false;
    if (!g.psoToRgba) {
        const std::string srcIn = std::string(kHlslCommon) + kSrcToRgba;
        if (!CompilePso(srcIn.c_str(), "nv12_to_rgba", &g.psoToRgba, "nv12_to_rgba")) return false;
    }
    const double tPso = EngNowMs();
    if (!D3D12WaitIdle()) return false;
    InterlockedExchange(&g_direct.passthroughReady, 0);
    g_direct.hasGpuFrame = false;
    Shutdown();
    if (!CreateFrameResources(width, height, width, height, is10Bit)) return false;
    const double tRes = EngNowMs();
    g.scalePct = 100;
    InterlockedExchange(&g_direct.passthroughReady, 1);
    ELog("d3d12 direct: instant passthrough ready at %dx%d (%s) in %.0fms (dev=%.0f pso=%.0f res=%.0f); warming NGX in background",
         width, height, is10Bit ? "P010" : "NV12", tRes - t0, tDev - t0, tPso - tDev, tRes - tPso);
    return true;
}

bool D3D12WarmupNgxCoreUnlocked() {
    static INIT_ONCE s_csOnce = INIT_ONCE_STATIC_INIT;
    static CRITICAL_SECTION s_ngxCs{};
    InitOnceExecuteOnce(&s_csOnce, [](PINIT_ONCE, PVOID p, PVOID*) -> BOOL {
        InitializeCriticalSection((CRITICAL_SECTION*)p); return TRUE;
    }, &s_ngxCs, nullptr);
    EnterCriticalSection(&s_ngxCs);
    const double t0 = EngNowMs();
    HANDLE cur = GetCurrentThread();
    const int prevPrio = GetThreadPriority(cur);
    SetThreadPriority(cur, THREAD_PRIORITY_BELOW_NORMAL);
    const bool ngxOk = TryInitNgx();
    if (ngxOk) EnsureDirectScalePso(true, true);
    if (prevPrio != THREAD_PRIORITY_ERROR_RETURN) SetThreadPriority(cur, prevPrio);
    ELog("d3d12 direct: background NGX warmup %s in %.0fms", ngxOk ? "done" : "failed", EngNowMs() - t0);
    LeaveCriticalSection(&s_ngxCs);
    return ngxOk;
}

bool D3D12FinishNgxInit(int width, int height, bool is10Bit, int modelPreset) {
    if (!g_ngxInited || !g.dev || !g.queue) return false;
    if (!D3D12WaitIdle()) return false;
    if (!D3D12PassthroughReady() || g.w != width || g.h != height || g.is10Bit != is10Bit) {
        InterlockedExchange(&g_direct.passthroughReady, 0);
        g_direct.hasGpuFrame = false;
        Shutdown();
        if (!CreateFrameResources(width, height, width, height, is10Bit)) return false;
        g.scalePct = 100;
        InterlockedExchange(&g_direct.passthroughReady, 1);
    }
    g.modelPreset = ModelClamp(modelPreset);
    g.modelFellBack = false;
    if (g.modelPreset != 0) {
        const char* need = ModelResource(g.modelPreset);
        if (need && need[0] && !DllCarriesWeight(need)) {
            ELog("model: preset %d needs %s (absent) -> default (0)", g.modelPreset, need);
            g.modelPreset = 0; g.modelFellBack = true;
        }
    }
    AcquireSRWLockShared(&g_optLock);
    const Options optSnap = g.opt;
    ReleaseSRWLockShared(&g_optLock);
    if (!EnsureFeatures(optSnap.layerCount, optSnap)) return false;
    g.scalePct = 100;
    g.ready = true;
    wchar_t ver[32] = L""; DllVersion(ver, _countof(ver));
    const char* res = ModelResource(g.modelPreset);
    ELog("engine ready at %dx%d (net %dx%d, scale 100%%, %s, preset %d%s%s, dll %ls) [async cold-init]",
         width, height, width, height, is10Bit ? "P010" : "NV12",
         g.modelPreset, res[0] ? "->" : "", res[0] ? res : "(default)", ver[0] ? ver : L"?");
    return true;
}

bool D3D12GetObjects(void** ppDevice, void** ppQueue) {
    if (!ppDevice || !ppQueue) return false;
    *ppDevice = nullptr; *ppQueue = nullptr;
    if (!g.dev || !g.queue) return false;
    g.dev->AddRef(); g.queue->AddRef();
    *ppDevice = g.dev; *ppQueue = g.queue;
    return true;
}

bool D3D12WaitIdle() {
    bool ok = true;
    for (int s = 0; s < 2; ++s) {
        if (g_direct.fence[s]) {
            if (!DirectWaitEvent(g_direct.fence[s])) ok = false;
            if (ok) DirectHarvestSlot(s);
            g_direct.fence[s] = 0;
        } else {
            DirectHarvestSlot(s);
        }
        g_direct.pending[s].valid = false;
    }
    g_direct.slot = 0;
    g_direct.lastEntryMs = 0.0;
    g_direct.lastSubW = 0; g_direct.lastSubH = 0;
    g_direct.lastOptSig = -1;
    g_direct.debouncer.Reset();
    InterlockedExchange(&g_direct.activeSubW, 0);
    InterlockedExchange(&g_direct.activeSubH, 0);
    DirectResetAggregate();
    return ok;
}

bool D3D12ReadbackLastYuv(void* outY, int outYStride, void* outUV, int outUVStride,
                          int width, int height, bool is10Bit) {
    if (!g_direct.hasGpuFrame || !outY || !outUV || !g.dev || !g.queue || !g.fence ||
        !g.yTex || !g.uvTex || !g.rbY[0] || !g.rbUV[0] || !g.rbYMap[0] || !g.rbUVMap[0] ||
        !g.alloc[0] || !g.cmd[0] || width != g.w || height != g.h || is10Bit != g.is10Bit) return false;
    if (!D3D12WaitIdle()) return false;
    ID3D12CommandAllocator* al = g.alloc[0];
    ID3D12GraphicsCommandList* cl = g.cmd[0];
    if (FAILED(al->Reset()) || FAILED(cl->Reset(al, nullptr))) return false;
    const BarrierSpec pre[] = {
        { g.yTex,  D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE },
        { g.uvTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE },
    };
    BarrierBatch(cl, pre, _countof(pre));
    CopyFromTex(cl, g.rbY[0],  g.yTex,  (UINT)g.w,  (UINT)g.h,  g.yPitch,
                is10Bit ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM);
    CopyFromTex(cl, g.rbUV[0], g.uvTex, (UINT)g.cw, (UINT)g.ch, g.uvPitch,
                is10Bit ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM);
    const BarrierSpec post[] = {
        { g.yTex,  D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON },
        { g.uvTex, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON },
    };
    BarrierBatch(cl, post, _countof(post));
    if (FAILED(cl->Close())) return false;
    ID3D12CommandList* lists[] = { cl };
    g.queue->ExecuteCommandLists(1, lists);
    const uint64_t fv = ++g.fenceValue;
    if (FAILED(g.queue->Signal(g.fence, fv)) || !DirectWaitEvent(fv)) return false;
    const UINT yRowBytes  = (UINT)g.w  * (is10Bit ? 2u : 1u);
    const UINT uvRowBytes = (UINT)g.cw * (is10Bit ? 4u : 2u);
    CopyRowsFromReadback(g.rbYMap[0],  g.yPitch,  (uint8_t*)outY,  outYStride,  yRowBytes,  (UINT)g.h);
    CopyRowsFromReadback(g.rbUVMap[0], g.uvPitch, (uint8_t*)outUV, outUVStride, uvRowBytes, (UINT)g.ch);
    return true;
}

int D3D12ProcessToSwapChain(const void* inY, int inYStride, const void* inUV, int inUVStride,
                            int width, int height, bool is10Bit, bool reset,
                            void* swapChain3, void* frameWaitable,
                            unsigned syncInterval, unsigned presentFlags,
                            double expectedPeriodMs, DlssNrD3D12FrameStats* out) {
    const bool ngxReady = g.ready;
    const bool reuseLast = (inY == nullptr && inUV == nullptr);
    if ((!ngxReady && !D3D12PassthroughReady()) || !g.dev || !g.queue || !g.fence || !swapChain3 ||
        (!reuseLast && (!inY || !inUV)) || (reuseLast && !g_direct.hasGpuFrame) ||
        width != g.w || height != g.h || is10Bit != g.is10Bit) return 0;

    Options opt;
    AcquireSRWLockShared(&g_optLock);
    opt = g.opt;
    ReleaseSRWLockShared(&g_optLock);
    const bool bypass = !ngxReady || !opt.enabled || g_directOriginalCompare;
    const bool extrap = !bypass && opt.extrapPct != 100;
    // Dynamic Subrect handles ALL scaling (90%/75%/50%/Monitor/Window) on the single full-size Feature!
    const bool unsupported = !bypass && (g.scalePct != 100 || opt.layerCount < 1 || opt.layerCount > kMaxLayers);
    static int s_lastUnsupportedSig = -1;
    static int s_lastBypass = -1;
    bool bypassJustEnded = false;
    if ((int)bypass != s_lastBypass) {
        bypassJustEnded = (s_lastBypass == 1 && !bypass);
        s_lastBypass = bypass ? 1 : 0;
        ELog("d3d12 direct: %s",
             !ngxReady ? "warming NGX -> instant original passthrough"
                       : (bypass ? "enabled=0 or compare -> original passthrough (NGX skipped)" : "NGX enabled"));
    }
    if (unsupported) {
        const int sig = (g.scalePct & 255) | ((opt.layerCount & 15) << 8) |
                        ((opt.transferFunc & 7) << 12) | ((opt.extrapPct & 0x3FF) << 15) |
                        ((opt.flowMode & 7) << 25);
        if (sig != s_lastUnsupportedSig) {
            s_lastUnsupportedSig = sig;
            ELog("d3d12 direct: unsupported V3 config (scale=%d layers=%d tf=%d extrap=%d flow=%d) - keeping last frame",
                 g.scalePct, opt.layerCount, opt.transferFunc, opt.extrapPct, opt.flowMode);
        }
        return -3;
    }
    if (s_lastUnsupportedSig != -1) {
        s_lastUnsupportedSig = -1;
        ELog("d3d12 direct: supported V3 config restored");
    }
    if (!bypass && !EnsureFeatures(opt.layerCount, opt)) return -1;

    IDXGISwapChain3* swap = (IDXGISwapChain3*)swapChain3;
    auto nowMs = []() -> double {
        static LARGE_INTEGER f = {};
        if (!f.QuadPart) QueryPerformanceFrequency(&f);
        LARGE_INTEGER t{}; QueryPerformanceCounter(&t);
        return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
    };

    const double tEntry = nowMs();

    // Resolve effective dynamic Subrect size (Monitor / Window / manual procscale)
    int monW = 0, monH = 0, winW = 0, winH = 0;
    bool minimized = false;
    AcquireSRWLockShared(&g_direct.capLock);
    monW = g_direct.monW; monH = g_direct.monH;
    winW = g_direct.winW; winH = g_direct.winH;
    minimized = g_direct.minimized;
    ReleaseSRWLockShared(&g_direct.capLock);

    const auto want = dlssnr::ComputeAdaptiveProcSize(
        g.w, g.h, opt.resCapMode, opt.resCapMultiply,
        opt.procEnabled, opt.procScalePct, monW, monH, winW, winH);
    const int optSig = (opt.procEnabled ? 1 : 0) | ((opt.procScalePct & 255) << 1) |
                       ((opt.resCapMode & 3) << 9) | ((opt.resCapMultiply ? 1 : 0) << 11);
    const bool winMinimized = (opt.resCapMode == dlssnr::kResCapWindow) && minimized;
    const bool immediate = (optSig != g_direct.lastOptSig) ||
                           (opt.resCapMode != dlssnr::kResCapWindow) ||
                           !g_direct.debouncer.initialized;
    if (immediate) {
        if (!winMinimized && want.w > 0 && want.h > 0)
            g_direct.debouncer.CommitImmediate(want.w, want.h);
        else if (!g_direct.debouncer.initialized)
            g_direct.debouncer.CommitImmediate(g.w, g.h);
        g_direct.lastOptSig = optSig;
    } else {
        g_direct.debouncer.Update(want.w, want.h, winMinimized, tEntry, 500.0);
    }

    int subW = g_direct.debouncer.activeW > 0 ? g_direct.debouncer.activeW : g.w;
    int subH = g_direct.debouncer.activeH > 0 ? g_direct.debouncer.activeH : g.h;
    if (subW > g.w) subW = g.w;
    if (subH > g.h) subH = g.h;
    InterlockedExchange(&g_direct.activeSubW, (LONG)subW);
    InterlockedExchange(&g_direct.activeSubH, (LONG)subH);

    const bool scaled = !bypass && (subW < g.w || subH < g.h);
    const bool subChanged = !bypass && (subW != g_direct.lastSubW || subH != g_direct.lastSubH);
    if (subChanged) {
        ELog("d3d12 direct: dynamic Subrect hot-resize %dx%d -> %dx%d (capMode=%d mul=%d proc=%d/%d%% ups=%d)",
             g_direct.lastSubW > 0 ? g_direct.lastSubW : g.w,
             g_direct.lastSubH > 0 ? g_direct.lastSubH : g.h,
             subW, subH, opt.resCapMode, opt.resCapMultiply ? 1 : 0,
             opt.procEnabled ? 1 : 0, opt.procScalePct, opt.procUps);
        g_direct.lastSubW = subW;
        g_direct.lastSubH = subH;
    }
    const bool effectiveReset = reset || subChanged || bypassJustEnded;
    const bool isHdr = opt.transferFunc != kTransferSdr;
    const bool useScaleOut = scaled || isHdr;
    const bool useEdit = scaled && (opt.procUps >= 1 || isHdr);

    if (useScaleOut) {
        if (!EnsureDirectScalePso(scaled, useEdit)) return -1;
        if (useEdit && !EnsureDirectEditPack()) return -1;
    }

    DlssNrD3D12FrameStats st{};
    st.periodMs = (g_direct.lastEntryMs > 0.0 && tEntry > g_direct.lastEntryMs)
                    ? (tEntry - g_direct.lastEntryMs) : 0.0;
    g_direct.lastEntryMs = tEntry;
    st.lateDrop = (expectedPeriodMs > 0.0 && st.periodMs > expectedPeriodMs * 1.5) ? 1 : 0;

    if (frameWaitable) {
        const DWORD w = WaitForSingleObject((HANDLE)frameWaitable, 3000);
        if (w != WAIT_OBJECT_0) return -1;
    }
    const double tAfterWait = nowMs();
    st.waitableMs = tAfterWait - tEntry;

    const int s = g_direct.slot;
    if (g_direct.fence[s]) {
        if (!DirectWaitEvent(g_direct.fence[s])) return -1;
        g_direct.fence[s] = 0;
    }
    DirectHarvestSlot(s);
    const double tAfterSlot = nowMs();
    st.slotWaitMs = tAfterSlot - tAfterWait;

    const UINT W = (UINT)g.w, H = (UINT)g.h;
    const UINT SW = bypass ? W : (UINT)subW;
    const UINT SH = bypass ? H : (UINT)subH;
    const UINT cw = (UINT)g.cw, ch = (UINT)g.ch;
    const UINT yRowBytes = W * (is10Bit ? 2u : 1u);
    const UINT uvRowBytes = cw * (is10Bit ? 4u : 2u);
    if (!reuseLast) {
        if (!g.upYMap[s] || !g.upUVMap[s]) return -1;
        CopyRowsToUpload((const uint8_t*)inY, inYStride, g.upYMap[s], g.yPitch, yRowBytes, H);
        CopyRowsToUpload((const uint8_t*)inUV, inUVStride, g.upUVMap[s], g.uvPitch, uvRowBytes, ch);
#if defined(_M_X64) || defined(_M_IX86)
        _mm_sfence();
#endif
    }
    const double tAfterUpload = nowMs();
    st.uploadMs = tAfterUpload - tAfterSlot;

    ID3D12CommandAllocator* al = g.alloc[s];
    ID3D12GraphicsCommandList* cl = g.cmd[s];
    HRESULT hr = al->Reset();
    if (FAILED(hr)) return -1;
    hr = cl->Reset(al, nullptr);
    if (FAILED(hr)) return -1;
    const UINT tsBase = (UINT)s * 5;
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 0);

    ID3D12DescriptorHeap* heaps[] = { g.heap };
    cl->SetDescriptorHeaps(1, heaps);
    cl->SetComputeRootSignature(g.rootSig);
    const float gain = opt.extrapPct / 100.0f;
    const float hdrProtect = opt.hdrProtectPct / 100.0f;
    const uint32_t tfField = bypass ? 0u : (((UINT)(opt.transferFunc & 3)) << 3);
    UINT dims[8] = { W, H, SW, SH, 0, (UINT)opt.procUps,
                     ((UINT)(opt.colorMatrix & 3)) | (opt.fullRange ? 4u : 0u) |
                     tfField | (is10Bit ? 32u : 0u), 0 };
    memcpy(&dims[4], &gain, 4);
    memcpy(&dims[7], &hdrProtect, 4);
    cl->SetComputeRoot32BitConstants(0, 8, dims, 0);

    if (reuseLast) {
        const BarrierSpec reusePre[] = {
            { g.yTex,  D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.uvTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.texA,  D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
        };
        BarrierBatch(cl, reusePre, _countof(reusePre));
        if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 1);
    } else {
        const BarrierSpec upPre[] = {
            { g.yTex,  D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
            { g.uvTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
        };
        BarrierBatch(cl, upPre, _countof(upPre));
        CopyToTex(cl, g.yTex, g.upY[s], W, H, g.yPitch,
                  is10Bit ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM);
        CopyToTex(cl, g.uvTex, g.upUV[s], cw, ch, g.uvPitch,
                  is10Bit ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM);
        const BarrierSpec upPost[] = {
            { g.yTex,  D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.uvTex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.texA,  D3D12_RESOURCE_STATE_COMMON,    D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
        };
        BarrierBatch(cl, upPost, _countof(upPost));
        if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 1);
    }

    // Area-average downscale directly into [0..SW, 0..SH) of texA when scaled, else 1:1 fast convert
    cl->SetPipelineState(scaled ? g.psoToRgbaScale : g.psoToRgba);
    cl->SetComputeRootDescriptorTable(1, DescGpu(kDescSrvY));
    cl->SetComputeRootDescriptorTable(2, DescGpu(kDescSrvUV));
    cl->SetComputeRootDescriptorTable(3, DescGpu(kDescUavA));
    cl->SetComputeRootDescriptorTable(4, DescGpu(kDescUavA));
    cl->Dispatch(((SW + 1) / 2 + 7) / 8, ((SH + 1) / 2 + 7) / 8, 1);
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 2);

    const DXGI_FORMAT fmtWork = is10Bit ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    double evalCpu = 0.0;
    ID3D12Resource* src = g.texA;
    ID3D12Resource* dst = g.texB;
    const bool needOrigProxy = !bypass && (opt.layerCount > 1) && (extrap || isHdr || (scaled && opt.procUps >= 1));

    if (bypass) {
        if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 3);
    } else {
        if (needOrigProxy) {
            const BarrierSpec cpPre[] = {
                { g.texA,    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
                { g.texOrig, D3D12_RESOURCE_STATE_COMMON,           D3D12_RESOURCE_STATE_COPY_DEST },
            };
            BarrierBatch(cl, cpPre, _countof(cpPre));
            if (scaled) {
                D3D12_TEXTURE_COPY_LOCATION srcLoc{}, dstLoc{};
                D3D12_BOX box{ 0, 0, 0, SW, SH, 1 };
                srcLoc.pResource = g.texA;    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                dstLoc.pResource = g.texOrig; dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                cl->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, &box);
            } else {
                cl->CopyResource(g.texOrig, g.texA);
            }
            const BarrierSpec cpPost[] = {
                { g.texA,    D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
                { g.texOrig, D3D12_RESOURCE_STATE_COPY_DEST,   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            };
            BarrierBatch(cl, cpPost, _countof(cpPost));
        }

        // Optical flow (HLSL) must run after the the SWxSH subrect upload and
        // before NGX. The flow pyramid is full-size; RecordHlslOpticalFlow
        // upsamples its result into the current dynamic SWxSH subrect.
        if (opt.flowMode != kFlowOff) {
            if (!EnsureFlowPyramid()) { cl->Close(); return -1; }
            if (opt.flowMode == kFlowNvof && !g.nvofFallbackLogged) {
                g.nvofFallbackLogged = true;
                ELog("d3d12 direct: NVOF selected; dynamic Subrect direct path uses HLSL flow fallback");
            }
            RecordHlslOpticalFlow(cl, W, H, SW, SH, effectiveReset);
            g.params->Set("DLSSNR.MVecScaleX", 1.0f);
            g.params->Set("DLSSNR.MVecScaleY", 1.0f);
            cl->SetComputeRoot32BitConstants(0, 8, dims, 0);
        }

        // Always sync Subrect parameters before NGX evaluation (fast <1ms CC active resize)
        DirectSetSubrectParams(SW, SH);

        for (int k = 0; k < opt.layerCount; ++k) {
            const BarrierSpec stepB[] = {
                { src, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
                { dst, (k == 0) ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
            };
            BarrierBatch(cl, stepB, _countof(stepB));
            g.params->Set("DLSSNR.Color",  src);
            g.params->Set("DLSSNR.Output", dst);
            if (k == 0) g.params->Set("DLSSNR.Reset", effectiveReset ? 1 : 0);
            SetLayerParams(opt.layers[k]);
            const double e0 = nowMs();
            const NVSDK_NGX_Result r = g.fnEval(cl, g.features[k], g.params, nullptr);
            evalCpu += nowMs() - e0;
            if (r != NVSDK_NGX_Result_Success) {
                ELog("d3d12 direct: EvaluateFeature layer %d (%ux%u) failed 0x%08X", k, SW, SH, (unsigned)r);
                cl->Close();
                return -1;
            }
            ID3D12Resource* tmp = src; src = dst; dst = tmp;
        }
        if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 3);
    }

    const UINT bi = swap->GetCurrentBackBufferIndex();
    if (bi >= 64) { cl->Close(); return -1; }
    ID3D12Resource* bb = nullptr;
    hr = swap->GetBuffer(bi, IID_PPV_ARGS(&bb));
    if (FAILED(hr) || !bb) { cl->Close(); return -1; }

    if (bypass) {
        const BarrierSpec outPre[] = {
            { g.texA, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
            { bb,     D3D12_RESOURCE_STATE_PRESENT,          D3D12_RESOURCE_STATE_COPY_DEST },
        };
        BarrierBatch(cl, outPre, _countof(outPre));
        cl->CopyResource(bb, g.texA);
        const BarrierSpec outPost[] = {
            { bb,      D3D12_RESOURCE_STATE_COPY_DEST,                 D3D12_RESOURCE_STATE_PRESENT },
            { g.texA,  D3D12_RESOURCE_STATE_COPY_SOURCE,               D3D12_RESOURCE_STATE_COMMON },
            { g.yTex,  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
            { g.uvTex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        };
        BarrierBatch(cl, outPost, _countof(outPost));
    } else if (useScaleOut) {
        // Scaled / Adaptive Subrect / HDR output:
        //  * procUps >= 1 (default 2 = Edge-aware EditJoint sigma_s=0.9):
        //      edit_pack(SWxSH) -> direct_scale_out(WxH -> texOrig) -> CopyResource(bb, texOrig)
        //  * procUps == 0 (Classic bilinear):
        //      direct_scale_out(WxH -> outRes) -> CopyResource(bb, outRes)
        const int lastSrv = (src == g.texA) ? kDescSrvA : kDescSrvB;
        const int origSrv = needOrigProxy ? kDescSrvOrig : ((dst == g.texA) ? kDescSrvA : kDescSrvB);
        if (useEdit) {
            const BarrierSpec epPre[] = {
                { src,        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
                { g.editPack, D3D12_RESOURCE_STATE_COMMON,           D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
            };
            BarrierBatch(cl, epPre, _countof(epPre));
            cl->SetPipelineState(g.psoEditPack);
            cl->SetComputeRootDescriptorTable(1, DescGpu(lastSrv));
            cl->SetComputeRootDescriptorTable(2, DescGpu(origSrv));
            cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavEditPack));
            cl->Dispatch((SW + 7) / 8, (SH + 7) / 8, 1);

            MakeUav(g.texOrig, fmtWork, kDescUavZcOut);
            const BarrierSpec scPre[] = {
                { g.editPack, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
                { g.texOrig,  needOrigProxy ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON,
                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
            };
            BarrierBatch(cl, scPre, _countof(scPre));
            if (isHdr && dims[5] == 0) {
                UINT od[8]; memcpy(od, dims, sizeof(od)); od[5] = 1u;
                cl->SetComputeRoot32BitConstants(0, 8, od, 0);
            }
            cl->SetPipelineState(g_direct.psoScaleOut);
            cl->SetComputeRootDescriptorTable(1, DescGpu(lastSrv));
            cl->SetComputeRootDescriptorTable(2, DescGpu(origSrv));
            cl->SetComputeRootDescriptorTable(5, DescGpu(kDescSrvY));
            cl->SetComputeRootDescriptorTable(6, DescGpu(kDescSrvUV));
            cl->SetComputeRootDescriptorTable(7, DescGpu(kDescSrvEditPack));
            cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavZcOut));
            cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1);

            const BarrierSpec outPre[] = {
                { g.texOrig, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
                { bb,        D3D12_RESOURCE_STATE_PRESENT,          D3D12_RESOURCE_STATE_COPY_DEST },
            };
            BarrierBatch(cl, outPre, _countof(outPre));
            cl->CopyResource(bb, g.texOrig);
            const BarrierSpec outPost[] = {
                { bb,         D3D12_RESOURCE_STATE_COPY_DEST,                 D3D12_RESOURCE_STATE_PRESENT },
                { g.texOrig,  D3D12_RESOURCE_STATE_COPY_SOURCE,               D3D12_RESOURCE_STATE_COMMON },
                { g.editPack, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { src,        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { dst,        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { g.yTex,     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { g.uvTex,    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
            };
            BarrierBatch(cl, outPost, _countof(outPost));
        } else {
            // Classic bilinear upscale from [0..SW, 0..SH)
            ID3D12Resource* outRes = needOrigProxy ? dst : g.texOrig;
            MakeUav(outRes, fmtWork, kDescUavZcOut);
            const BarrierSpec scPre[] = {
                { src,    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
                { outRes, needOrigProxy ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
            };
            BarrierBatch(cl, scPre, _countof(scPre));
            cl->SetPipelineState(g_direct.psoScaleOut);
            cl->SetComputeRootDescriptorTable(1, DescGpu(lastSrv));
            cl->SetComputeRootDescriptorTable(2, DescGpu(origSrv));
            cl->SetComputeRootDescriptorTable(5, DescGpu(kDescSrvY));
            cl->SetComputeRootDescriptorTable(6, DescGpu(kDescSrvUV));
            cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavZcOut));
            if (isHdr) { UINT od[8]; memcpy(od, dims, sizeof(od)); od[5] = 0u; cl->SetComputeRoot32BitConstants(0, 8, od, 0); }
            cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1);

            const BarrierSpec outPre[] = {
                { outRes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
                { bb,     D3D12_RESOURCE_STATE_PRESENT,          D3D12_RESOURCE_STATE_COPY_DEST },
            };
            BarrierBatch(cl, outPre, _countof(outPre));
            cl->CopyResource(bb, outRes);
            if (needOrigProxy) {
                const BarrierSpec outPost[] = {
                    { bb,        D3D12_RESOURCE_STATE_COPY_DEST,                 D3D12_RESOURCE_STATE_PRESENT },
                    { dst,       D3D12_RESOURCE_STATE_COPY_SOURCE,               D3D12_RESOURCE_STATE_COMMON },
                    { src,       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                    { g.texOrig, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                    { g.yTex,    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                    { g.uvTex,   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                };
                BarrierBatch(cl, outPost, _countof(outPost));
            } else {
                const BarrierSpec outPost[] = {
                    { bb,        D3D12_RESOURCE_STATE_COPY_DEST,                 D3D12_RESOURCE_STATE_PRESENT },
                    { g.texOrig, D3D12_RESOURCE_STATE_COPY_SOURCE,               D3D12_RESOURCE_STATE_COMMON },
                    { src,       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                    { dst,       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                    { g.yTex,    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                    { g.uvTex,   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                };
                BarrierBatch(cl, outPost, _countof(outPost));
            }
        }
    } else if (extrap) {
        if (!g.psoZcOut && !EnsureZcPsos()) { bb->Release(); cl->Close(); return -1; }
        const int lastSrv = (src == g.texA) ? kDescSrvA : kDescSrvB;
        const int origSrv = (opt.layerCount == 1)
            ? ((dst == g.texA) ? kDescSrvA : kDescSrvB) : kDescSrvOrig;
        ID3D12Resource* exOut = (opt.layerCount == 1) ? g.texOrig : dst;
        MakeUav(exOut, fmtWork, kDescUavZcOut);
        const BarrierSpec zcPre[] = {
            { src,   D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { exOut, (opt.layerCount == 1) ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
        };
        BarrierBatch(cl, zcPre, _countof(zcPre));
        cl->SetPipelineState(g.psoZcOut);
        cl->SetComputeRootDescriptorTable(1, DescGpu(lastSrv));
        cl->SetComputeRootDescriptorTable(2, DescGpu(origSrv));
        cl->SetComputeRootDescriptorTable(7, DescGpu(lastSrv));
        cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavZcOut));
        cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1);

        const BarrierSpec outPre[] = {
            { exOut, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
            { bb,    D3D12_RESOURCE_STATE_PRESENT,          D3D12_RESOURCE_STATE_COPY_DEST },
        };
        BarrierBatch(cl, outPre, _countof(outPre));
        cl->CopyResource(bb, exOut);
        if (opt.layerCount == 1) {
            const BarrierSpec outPostZ[] = {
                { bb,        D3D12_RESOURCE_STATE_COPY_DEST,                 D3D12_RESOURCE_STATE_PRESENT },
                { g.texOrig, D3D12_RESOURCE_STATE_COPY_SOURCE,               D3D12_RESOURCE_STATE_COMMON },
                { src,       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { dst,       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { g.yTex,    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { g.uvTex,   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
            };
            BarrierBatch(cl, outPostZ, _countof(outPostZ));
        } else {
            const BarrierSpec outPostM[] = {
                { bb,        D3D12_RESOURCE_STATE_COPY_DEST,                 D3D12_RESOURCE_STATE_PRESENT },
                { dst,       D3D12_RESOURCE_STATE_COPY_SOURCE,               D3D12_RESOURCE_STATE_COMMON },
                { src,       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { g.texOrig, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { g.yTex,    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { g.uvTex,   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
            };
            BarrierBatch(cl, outPostM, _countof(outPostM));
        }
    } else {
        // 100% native SDR fast path (zero extra shaders, identical to Phase 1 59.992 FPS path)
        const BarrierSpec outPre[] = {
            { src, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
            { bb,  D3D12_RESOURCE_STATE_PRESENT,          D3D12_RESOURCE_STATE_COPY_DEST },
        };
        BarrierBatch(cl, outPre, _countof(outPre));
        cl->CopyResource(bb, src);
        const BarrierSpec outPost[] = {
            { bb,      D3D12_RESOURCE_STATE_COPY_DEST,                 D3D12_RESOURCE_STATE_PRESENT },
            { src,     D3D12_RESOURCE_STATE_COPY_SOURCE,               D3D12_RESOURCE_STATE_COMMON },
            { dst,     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
            { g.yTex,  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
            { g.uvTex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        };
        BarrierBatch(cl, outPost, _countof(outPost));
    }

    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 4);
    if (g.tsHeap && g.tsBuf)
        cl->ResolveQueryData(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase, 5, g.tsBuf,
                             (UINT64)tsBase * sizeof(uint64_t));
    hr = cl->Close();
    if (FAILED(hr)) { bb->Release(); return -1; }

    ID3D12CommandList* lists[] = { cl };
    g.queue->ExecuteCommandLists(1, lists);
    const uint64_t fv = ++g.fenceValue;
    hr = g.queue->Signal(g.fence, fv);
    if (FAILED(hr)) { bb->Release(); return -1; }
    g_direct.fence[s] = fv;
    g_direct.slot = 1 - s;
    g.slotFence[s] = fv;
    if (!reuseLast) g_direct.hasGpuFrame = true;

    const double tAfterRecord = nowMs();
    st.recordMs = tAfterRecord - tAfterUpload;
    st.evalMs = evalCpu;

    hr = swap->Present(syncInterval, presentFlags);
    const double tAfterPresent = nowMs();
    st.presentMs = tAfterPresent - tAfterRecord;
    st.schedMs = st.periodMs - st.waitableMs - st.slotWaitMs - st.uploadMs - st.recordMs - st.presentMs;
    bb->Release();
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
        hr == DXGI_ERROR_ACCESS_LOST || hr == E_OUTOFMEMORY) return -2;
    if (FAILED(hr)) return -1;

    g_direct.pending[s].s = st;
    g_direct.pending[s].valid = true;
    if (out) {
        *out = st;
        if (out->gpuHwMs <= 0.0 && g.lastGpuMs > 0.0) { out->gpuHwMs = g.lastGpuMs; out->gpuValid = 1; }
    }
    return 1;
}
