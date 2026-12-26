// DlssNrProbe.h -- opt-in timing probe for the DLSSNR zero-copy (plan A) path.
//
// Enabled by setting DLSSNR_PROBE=1 in the player's environment.  It only reads
// timestamps (QPC for CPU wall time, D3D11 timestamp queries for the D3D11 GPU
// work) and appends 60-frame averages to dlssnr_probe.log next to this DLL.
// Nothing in the render path changes when the variable is absent.
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include <string.h>

namespace dlssnr_probe {

inline bool Enabled() {
    static int state = -1;
    if (state < 0) {
        wchar_t v[8] = {};
        state = (GetEnvironmentVariableW(L"DLSSNR_PROBE", v, 8) > 0 && v[0] == L'1') ? 1 : 0;
    }
    return state != 0;
}

inline double NowMs() {
    static LARGE_INTEGER freq{};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
}

enum Field {
    FPeriod, FCopy, FPreRender, FRenderTotal, FSampleTail, FAfterSample,
    FRenderPre, FProcessTotal, FRenderPostTotal,
    FProcessPre, FBridgeTotal, FProcessTail,
    FBridgeCopy, FBridgeSignal, FBridgeFn, FBridgeWait,
    FPostDraw, FVBlank, FSync, FPresent,
    FSchedWait, FVpSubmit,
    FReceiveGap, FReceivePre,
    FCopyMeta, FCopyD3Qi, FCopyD3Flag, FCopyGet, FCopySetInput, FCopyFinish, FCopyCpuPath,
    FBridgeSigCall, FBridgeFlush,
    FPssGetTime, FPssFrameDur, FPssBeforeCopy, FProbeBoundary,
    FGpuVp, FGpuCpin, FGpuOut, FGpuPost,
    FCount
};

struct State {
    double sum[(int)FCount]{};
    int    cnt[(int)FCount]{};
    double prevEntry = 0.0;
    double prevExit  = 0.0;
    bool   havePrev  = false;
    int    frames    = 0;
    FILE*  file      = nullptr;

    enum { kSlots = 16, kStamps = 6 };
    ID3D11Device*        dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11Query* ts[kSlots][kStamps]{};
    ID3D11Query* dj[kSlots]{};
    bool inflight[kSlots]{};
    int  used[kSlots]{};
    int  write  = 0;
    int  active = -1;
};

inline State& St() { static State s; return s; }

inline void Add(Field f, double ms) {
    if (!Enabled() || ms < 0.0) return;
    State& s = St();
    s.sum[(int)f] += ms;
    s.cnt[(int)f]++;
}

inline void ResetGpuQueries() {
    State& s = St();
    for (int i = 0; i < State::kSlots; ++i) {
        for (int k = 0; k < State::kStamps; ++k)
            if (s.ts[i][k]) { s.ts[i][k]->Release(); s.ts[i][k] = nullptr; }
        if (s.dj[i]) { s.dj[i]->Release(); s.dj[i] = nullptr; }
        s.inflight[i] = false;
        s.used[i] = 0;
    }
    s.dev = nullptr;
    s.ctx = nullptr;
    s.write = 0;
    s.active = -1;
}

inline void HarvestGpu() {
    State& s = St();
    if (!s.ctx) return;
    for (int i = 0; i < State::kSlots; ++i) {
        if (!s.inflight[i]) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
        HRESULT hr = s.ctx->GetData(s.dj[i], &d, sizeof(d), D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_FALSE) continue;
        if (hr == S_OK && !d.Disjoint && d.Frequency > 0 && s.used[i] >= State::kStamps) {
            UINT64 t[State::kStamps]{};
            bool ok = true;
            for (int k = 0; k < State::kStamps; ++k) {
                if (s.ctx->GetData(s.ts[i][k], &t[k], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
                    ok = false;
            }
            if (ok) {
                const double kMs = 1000.0 / (double)d.Frequency;
                Add(FGpuVp,    (double)(t[1] - t[0]) * kMs);
                Add(FGpuCpin,  (double)(t[2] - t[1]) * kMs);
                Add(FGpuOut,   (double)(t[4] - t[3]) * kMs);
                Add(FGpuPost,  (double)(t[5] - t[4]) * kMs);
            }
        }
        s.inflight[i] = false;
    }
}

inline void FlushWindow() {
    State& s = St();
    if (!s.file) {
        HMODULE h = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                (LPCWSTR)&Enabled, &h) || !h)
            return;
        wchar_t path[MAX_PATH]{};
        if (!GetModuleFileNameW(h, path, MAX_PATH)) return;
        wchar_t* slash = wcsrchr(path, L'\\');
        if (!slash) return;
        if (wcscpy_s(slash + 1, MAX_PATH - (size_t)(slash + 1 - path),
                     L"dlssnr_probe.log") != 0)
            return;
        if (_wfopen_s(&s.file, path, L"a") != 0 || !s.file) { s.file = nullptr; return; }
    }
    auto A = [&](Field f) {
        const int i = (int)f;
        return s.cnt[i] ? s.sum[i] / s.cnt[i] : 0.0;
    };
    const double topSum = A(FCopy) + A(FPreRender) + A(FRenderTotal) + A(FSampleTail) + A(FAfterSample);
    const double rSum   = A(FRenderPre) + A(FProcessTotal) + A(FRenderPostTotal);
    const double pSum   = A(FProcessPre) + A(FBridgeTotal) + A(FProcessTail);
    fprintf(s.file,
        "[dlssnr-probe] n=%d period=%.3f fps=%.1f | copy=%.3f preR=%.3f render=%.3f tail=%.3f after=%.3f sched=%.3f | "
        "rpre=%.3f proc=%.3f rpost=%.3f | procpre=%.3f bridge=%.3f proctail=%.3f vpsub=%.3f | "
        "br_copy=%.3f br_sig=%.3f br_fn=%.3f br_wait=%.3f | draw=%.3f vbl=%.3f sync=%.3f present=%.3f | "
        "recvgap=%.3f recvpre=%.3f | "
        "checks top=%.3f (d=%.3f) r=%.3f (d=%.3f) p=%.3f (d=%.3f)\n",
        s.frames, A(FPeriod), A(FPeriod) > 0.0 ? 1000.0 / A(FPeriod) : 0.0,
        A(FCopy), A(FPreRender), A(FRenderTotal), A(FSampleTail), A(FAfterSample), A(FSchedWait),
        A(FRenderPre), A(FProcessTotal), A(FRenderPostTotal),
        A(FProcessPre), A(FBridgeTotal), A(FProcessTail), A(FVpSubmit),
        A(FBridgeCopy), A(FBridgeSignal), A(FBridgeFn), A(FBridgeWait),
        A(FPostDraw), A(FVBlank), A(FSync), A(FPresent),
        A(FReceiveGap), A(FReceivePre),
        topSum, topSum - A(FPeriod), rSum, rSum - A(FRenderTotal), pSum, pSum - A(FProcessTotal));
    fprintf(s.file,
        "[dlssnr-probe-d11gpu] n=%d vp=%.3f cpin=%.3f out=%.3f post=%.3f samples=%d/%d/%d/%d\n",
        s.frames, A(FGpuVp), A(FGpuCpin), A(FGpuOut), A(FGpuPost),
        s.cnt[(int)FGpuVp], s.cnt[(int)FGpuCpin], s.cnt[(int)FGpuOut], s.cnt[(int)FGpuPost]);
    fprintf(s.file,
        "[dlssnr-probe-extra] n=%d copy_meta=%.3f copy_d3qi=%.3f copy_d3flag=%.3f copy_get=%.3f copy_set=%.3f copy_finish=%.3f copy_cpupath=%.3f "
        "sig_call=%.3f flush=%.3f | pss_gettime=%.3f pss_framedur=%.3f pss_beforecopy=%.3f "
        "probe_boundary=%.3f\n",
        s.frames, A(FCopyMeta), A(FCopyD3Qi), A(FCopyD3Flag), A(FCopyGet), A(FCopySetInput), A(FCopyFinish), A(FCopyCpuPath),
        A(FBridgeSigCall), A(FBridgeFlush),
        A(FPssGetTime), A(FPssFrameDur), A(FPssBeforeCopy), A(FProbeBoundary));
    fflush(s.file);
    memset(s.sum, 0, sizeof(s.sum));
    memset(s.cnt, 0, sizeof(s.cnt));
    s.frames = 0;
}

inline void FrameBoundary(double t) {
    if (!Enabled()) return;
    State& s = St();
    if (s.havePrev) {
        s.sum[(int)FPeriod] += t - s.prevEntry;        s.cnt[(int)FPeriod]++;
        s.sum[(int)FAfterSample] += t - s.prevExit;    s.cnt[(int)FAfterSample]++;
        ++s.frames;
    } else {
        s.havePrev = true;
    }
    s.prevEntry = t;
    HarvestGpu();
    if (s.frames >= 60) FlushWindow();
}

inline void EndSample(double t) {
    if (Enabled()) St().prevExit = t;
}

struct SampleScope {
    const bool on;
    double entry;
    SampleScope() : on(Enabled()), entry(0.0) {
        if (on) {
            const double boundaryStart = NowMs();
            FrameBoundary(boundaryStart);
            entry = NowMs();
            Add(FProbeBoundary, entry - boundaryStart);
            St().prevEntry = entry;
        }
    }
    ~SampleScope() { if (on) EndSample(NowMs()); }
};

inline void GpuBegin(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    if (!Enabled() || !dev || !ctx) return;
    State& s = St();
    if (s.dev != dev || s.ctx != ctx) {
        ResetGpuQueries();
        s.dev = dev; s.ctx = ctx;
        bool ok = true;
        for (int i = 0; i < State::kSlots && ok; ++i) {
            D3D11_QUERY_DESC qd{};
            qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
            if (FAILED(dev->CreateQuery(&qd, &s.dj[i]))) { ok = false; break; }
            qd.Query = D3D11_QUERY_TIMESTAMP;
            for (int k = 0; k < State::kStamps; ++k) {
                if (FAILED(dev->CreateQuery(&qd, &s.ts[i][k]))) { ok = false; break; }
            }
        }
        if (!ok) { ResetGpuQueries(); return; }
    }
    HarvestGpu();
    const int slot = s.write;
    if (s.inflight[slot]) return;          // ring full: skip this frame rather than stall
    s.active = slot;
    s.used[slot] = 0;
    ctx->Begin(s.dj[slot]);
}

inline void GpuStamp(ID3D11DeviceContext* ctx, int index) {
    if (!Enabled()) return;
    State& s = St();
    const int slot = s.active;
    if (slot < 0 || ctx != s.ctx || index < 0 || index >= State::kStamps) return;
    ctx->End(s.ts[slot][index]);
    if (s.used[slot] < index + 1) s.used[slot] = index + 1;
}

inline void GpuEnd(ID3D11DeviceContext* ctx) {
    if (!Enabled()) return;
    State& s = St();
    const int slot = s.active;
    if (slot < 0 || ctx != s.ctx) return;
    ctx->End(s.dj[slot]);
    s.inflight[slot] = true;
    s.active = -1;
    s.write = (slot + 1) % State::kSlots;
}

}  // namespace dlssnr_probe
