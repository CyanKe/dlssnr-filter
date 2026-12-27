// dlssnr_logic.h -- Pure, testable core state machines shared between
// dlssnr_dshow.cpp and tools/property_tests.cpp (single source of truth):
//   * Geometry / stride / overflow-safe buffer sizing
//   * Engine rebuild-latch state machine (counts failures only, keyed on config)
//   * Late-frame drop policy state machine (with prefill absorption & spike recovery)
//   * DirectShow registration descriptor builder (verifiable without HKCR write)
#pragma once
#include <windows.h>
#include <dshow.h>
#include <stdint.h>
namespace dlssnr {
static constexpr int kMaxVideoDim = 16384; // prevents 32-bit SampleSize overflow (16384^2*4 < INT32_MAX)
inline bool IsValidVideoGeometry(int w, int h) {
    const int ah = (h < 0) ? -h : h;
    return w > 0 && ah > 0 && w <= kMaxVideoDim && ah <= kMaxVideoDim;
}
inline int StrideOf(int w, int bpp) { return ((w * bpp + 3) & ~3); }
// Guaranteed >= uvRowBytes for ALL w >= 1 (even and odd) for both NV12 (bpp=1) and P010 (bpp=2).
inline size_t YuvPlaneBufferBytes(int w, int h, bool isP010) {
    const int ah = (h < 0) ? -h : h;
    if (w <= 0 || ah <= 0) return 0;
    const size_t stride = (size_t)StrideOf(w, isP010 ? 2 : 1);
    return stride * (size_t)(ah + (ah + 1) / 2);
}
// Accepts downstream renderer padded-stride media types (e.g. EVR/VMR9 2048x-1080
// with rcSource 1920x1080) while enforcing exact visible dimensions and RGB orientation.
inline bool MatchOutputShape(int inW, int inH, bool inYuv,
                             int outBmiW, int outBmiH, int outRcW, int outRcH) {
    const int inVisW = inW < 0 ? -inW : inW, inVisH = inH < 0 ? -inH : inH;
    const int outBufW = outBmiW < 0 ? -outBmiW : outBmiW, outBufH = outBmiH < 0 ? -outBmiH : outBmiH;
    if (!IsValidVideoGeometry(inVisW, inVisH) || !IsValidVideoGeometry(outBufW, outBufH)) return false;
    const int outVisW = (outRcW > 0) ? outRcW : outBufW;
    const int outVisH = (outRcH > 0) ? outRcH : outBufH;
    if (outVisW != inVisW || outVisH != inVisH) return false;
    if (outBufW < inVisW || outBufH < inVisH) return false;
    if (!inYuv && ((inH < 0) != (outBmiH < 0))) return false;
    return true;
}
// Guarantees m_gpuQ + m_delivQ can never starve downstream GetBuffer() even if a
// renderer allocator grants fewer than 6 surfaces (returns 0 -> use sync path).
inline int SafeDelivCap(int allocBufs, int pipeSlots, int maxCap) {
    if (allocBufs <= pipeSlots) return 0;
    const int cap = allocBufs - pipeSlots;
    return cap > maxCap ? maxCap : cap;
}
// ---- Rebuild latch (regression guard: counts FAILURES only, keyed on tuple) ----
struct RebuildLatch {
    static constexpr int kMaxTries = 3;
    int  tryW = 0, tryH = 0, tryScale = -1, tryModel = -1, try10Bit = -1;
    int  tries = 0;
    bool gaveUp = false;
    void Reset() {
        tryW = tryH = 0;
        tryScale = tryModel = try10Bit = -1;
        tries = 0;
        gaveUp = false;
    }
    bool SameKey(int w, int h, int scale, int model, int bit10) const {
        return tryW == w && tryH == h && tryScale == scale &&
               tryModel == model && try10Bit == bit10;
    }
    // Returns false if latched (gave up on this exact key).
    bool BeginAttempt(int w, int h, int scale, int model, int bit10) {
        if (SameKey(w, h, scale, model, bit10)) {
            if (tries >= kMaxTries) { gaveUp = true; return false; }
            return true;
        }
        tryW = w; tryH = h; tryScale = scale; tryModel = model; try10Bit = bit10;
        tries = 0;
        gaveUp = false;
        return true;
    }
    void RecordResult(bool ok) {
        if (ok) { tries = 0; gaveUp = false; }
        else    { ++tries; if (tries >= kMaxTries) gaveUp = true; }
    }
};
// ---- Late-frame drop policy (100 ns ticks = REFERENCE_TIME) ----------------
struct DropPolicy {
    static constexpr long           kMaxConsecDrops = 12;
    static constexpr REFERENCE_TIME kReanchorTicks  = 20000000; // 2.0 s
    static constexpr REFERENCE_TIME kFallbackIv     = 166667;   // 1/60 s
    bool           seedValid     = false;
    REFERENCE_TIME seedClock     = 0;
    REFERENCE_TIME seedStream    = 0;
    REFERENCE_TIME minLag        = 0;
    REFERENCE_TIME lastTs        = 0;
    REFERENCE_TIME frameInterval = 0;
    bool           lastTsValid   = false;
    long           consecDrops   = 0;
    float          lastLagMs     = 0.0f;
    REFERENCE_TIME lastDoneClock = 0;
    bool           lastDoneValid = false;
    void ForgetAnchor() {
        seedValid = false; minLag = 0; lastDoneValid = false; consecDrops = 0;
    }
    void Reanchor(REFERENCE_TIME now, REFERENCE_TIME ts) {
        seedValid = true; seedClock = now; seedStream = ts;
        minLag = 0; consecDrops = 0; lastDoneValid = false;
    }
    void MarkDone(REFERENCE_TIME doneClock) {
        lastDoneClock = doneClock;
        lastDoneValid = true;
    }
    REFERENCE_TIME EffectiveInterval(REFERENCE_TIME declaredIv) const {
        if (frameInterval > 0) return frameInterval;
        return (declaredIv >= 10000) ? declaredIv : kFallbackIv;
    }
    REFERENCE_TIME BudgetTicks(double engineCostMs, REFERENCE_TIME declaredIv, int maxLagMs) const {
        const REFERENCE_TIME cost = (engineCostMs > 0.0) ? (REFERENCE_TIME)(engineCostMs * 10000.0) : 0;
        const REFERENCE_TIME autoBudget = cost + EffectiveInterval(declaredIv);
        if (maxLagMs <= 0) return autoBudget;
        const REFERENCE_TIME want = (REFERENCE_TIME)maxLagMs * 10000;
        return (want > autoBudget) ? want : autoBudget;
    }
    // Returns true to drop the frame. Sets *reanchored if a clock jump occurred.
    bool Decide(REFERENCE_TIME now, REFERENCE_TIME ts, bool discontinuity,
                double engineCostMs, REFERENCE_TIME declaredIv, int maxLagMs,
                bool* reanchored = nullptr) {
        if (reanchored) *reanchored = false;
        if (lastTsValid && ts > lastTs) {
            const REFERENCE_TIME d = ts - lastTs;
            if (d >= 10000 && d <= 10000000)
                frameInterval = (frameInterval <= 0) ? d : (REFERENCE_TIME)((frameInterval * 7 + d) / 8);
        }
        lastTs = ts; lastTsValid = true;
        if (!seedValid || discontinuity) {
            Reanchor(now, ts);
            return false;
        }
        const REFERENCE_TIME lag = (now - seedClock) - (ts - seedStream);
        const REFERENCE_TIME absorbCap = (lag < 0) ? lag : 0;
        if (lastDoneValid && now > lastDoneClock && minLag < absorbCap) {
            const REFERENCE_TIME raised = minLag + (now - lastDoneClock);
            minLag = (raised < absorbCap) ? raised : absorbCap;
        }
        if (lag < minLag) minLag = lag;
        const REFERENCE_TIME rel = lag - minLag;
        lastLagMs = (float)((double)rel / 10000.0);
        if (rel > kReanchorTicks) {
            if (reanchored) *reanchored = true;
            Reanchor(now, ts);
            return false;
        }
        if (consecDrops >= kMaxConsecDrops) {
            // Recovery from sub-2s forward-PTS glitches: after hitting the starvation
            // ceiling, re-anchor when the GPU is actually faster than the stream so we
            // don't loop 12-drop/1-keep forever.
            const REFERENCE_TIME iv = EffectiveInterval(declaredIv);
            if (engineCostMs > 0.0 && (REFERENCE_TIME)(engineCostMs * 10000.0) < iv) {
                if (reanchored) *reanchored = true;
                Reanchor(now, ts);
            } else {
                consecDrops = 0;
            }
            return false;
        }
        const REFERENCE_TIME cost = (engineCostMs > 0.0) ? (REFERENCE_TIME)(engineCostMs * 10000.0) : 0;
        const bool drop = (rel + cost > BudgetTicks(engineCostMs, declaredIv, maxLagMs));
        if (drop) {
            ++consecDrops;
            lastDoneClock = now;
            lastDoneValid = true;
        } else {
            consecDrops = 0;
        }
        return drop;
    }
};
// ---- DirectShow registration descriptor (testable without HKCR writes) -----
struct RegDesc {
    REGPINTYPES   inTypes[4];
    REGPINTYPES   outTypes[4];
    REGFILTERPINS2 pins[2];
    REGFILTER2    rf2;
};
inline void BuildFilterRegDesc(RegDesc& d, const GUID* p010Subtype) {
    ZeroMemory(&d, sizeof(d));
    const GUID* subs[4] = { p010Subtype, &MEDIASUBTYPE_NV12, &MEDIASUBTYPE_RGB24, &MEDIASUBTYPE_RGB32 };
    for (int i = 0; i < 4; ++i) {
        d.inTypes[i]  = { &MEDIATYPE_Video, subs[i] };
        d.outTypes[i] = { &MEDIATYPE_Video, subs[i] };
    }
    d.pins[0].dwFlags     = 0;
    d.pins[0].cInstances  = 1;
    d.pins[0].nMediaTypes = 4;
    d.pins[0].lpMediaType = d.inTypes;
    d.pins[1].dwFlags     = REG_PINFLAG_B_OUTPUT;
    d.pins[1].cInstances  = 1;
    d.pins[1].nMediaTypes = 4;
    d.pins[1].lpMediaType = d.outTypes;
    d.rf2.dwVersion = 2;
    d.rf2.dwMerit   = MERIT_DO_NOT_USE;
    d.rf2.cPins2    = 2;
    d.rf2.rgPins2   = d.pins;
}
// ---- Zero-copy D3D11<->D3D12 shared-texture format & fast-path rules -------
// DXGI_FORMAT values: FP16=10, R10G10B10A2=24, RGBA8=28, BGRA8=87.
// BGRA8 is valid as D3D12 SRV (input) but not reliably as typed UAV (output), so output maps to RGBA8.
inline int ZeroCopyOutFormat(int inDxgiFmt) {
    if (inDxgiFmt == 87) return 28;
    if (inDxgiFmt == 28 || inDxgiFmt == 24 || inDxgiFmt == 10) return inDxgiFmt;
    return 0;
}
inline bool ZeroCopyFastInEligible(int scalePct, bool isHdr, int inDxgiFmt, bool is10Bit) {
    const int fmtWork = is10Bit ? 24 : 28;
    return (scalePct == 100) && !isHdr && (inDxgiFmt == fmtWork);
}
inline bool ZeroCopyFastOutEligible(int scalePct, bool isHdr, int extrapPct, int outDxgiFmt, bool is10Bit) {
    const int fmtWork = is10Bit ? 24 : 28;
    return (scalePct == 100) && !isHdr && (extrapPct == 100) && (outDxgiFmt == fmtWork);
}
// ---- Adaptive display/window resolution cap + 16px alignment + 500ms debounce ----
enum AdaptiveResMode { kResCapVideo = 0, kResCapMonitor = 1, kResCapWindow = 2 };
inline int ClampResCapMode(int m) { return m < 0 ? 0 : (m > 2 ? 2 : m); }
inline int Align16NearestClamp(int v, int lo, int hi) {
    if (hi < lo) return hi > 0 ? hi : lo;
    if (v <= lo) return lo;
    if (v >= hi) return hi;
    int a = (v + 8) & ~15;
    if (a < lo) a = (lo + 15) & ~15;
    if (a > hi) a = hi & ~15;
    if (a < lo) a = lo;
    if (a > hi) a = hi;
    return a;
}
struct AdaptiveProcSize {
    int  w      = 0;
    int  h      = 0;
    bool capped = false;
};
// Computes effective NGX Subrect processing size:
//  * Never upscales above source video (1080p on 4K stays 1080p).
//  * In Monitor/Window cap modes (unless manual procEnabled with multiply=false),
//    enforces 720p floor when source >= 1280x720 and aligns arbitrary sizes to 16px
//    (preserving exact 1920x1080 when 16:9 matches a 1080p cap).
inline AdaptiveProcSize ComputeAdaptiveProcSize(int vidW, int vidH, int resCapMode, bool resCapMultiply,
                                                bool procEnabled, int procScalePct,
                                                int monW, int monH, int winW, int winH) {
    AdaptiveProcSize out{};
    if (!IsValidVideoGeometry(vidW, vidH)) return out;
    resCapMode = ClampResCapMode(resCapMode);
    if (procScalePct < 25) procScalePct = 25;
    if (procScalePct > 100) procScalePct = 100;

    int capW = vidW, capH = vidH;
    if (resCapMode == kResCapMonitor) {
        if (monW > 0 && monH > 0) { capW = monW; capH = monH; }
    } else if (resCapMode == kResCapWindow) {
        if (winW > 0 && winH > 0) { capW = winW; capH = winH; }
        else if (monW > 0 && monH > 0) { capW = monW; capH = monH; }
    }
    double capScale = 1.0;
    if (resCapMode != kResCapVideo && capW > 0 && capH > 0) {
        const double sx = (double)capW / (double)vidW;
        const double sy = (double)capH / (double)vidH;
        const double s = sx < sy ? sx : sy;
        if (s < 1.0) capScale = s;
    }

    double effScale = 1.0;
    bool usedCap = false;
    if (resCapMode == kResCapVideo) {
        effScale = procEnabled ? ((double)procScalePct / 100.0) : 1.0;
    } else if (procEnabled && !resCapMultiply) {
        // Original procscale mode: manual scale applies directly to source video.
        effScale = (double)procScalePct / 100.0;
    } else if (procEnabled && resCapMultiply) {
        // Multiply mode: cap first, then multiply by manual procscale.
        effScale = capScale * ((double)procScalePct / 100.0);
        usedCap = (capScale < 0.9995);
    } else {
        effScale = capScale;
        usedCap = (capScale < 0.9995);
    }

    // 720p minimum floor for adaptive cap modes (when source video itself is >= 720p).
    if (resCapMode != kResCapVideo && !(procEnabled && !resCapMultiply) && vidW >= 1280 && vidH >= 720) {
        const double minSx = 1280.0 / (double)vidW;
        const double minSy = 720.0  / (double)vidH;
        const double minS = (minSx > minSy ? minSx : minSy);
        if (effScale < minS) effScale = minS;
    }

    if (effScale >= 0.9995) {
        out.w = vidW; out.h = vidH; out.capped = false;
        return out;
    }
    const int rw = (int)(vidW * effScale + 0.5);
    const int rh = (int)(vidH * effScale + 0.5);
    const int d1080W = rw > 1920 ? (rw - 1920) : (1920 - rw);
    const int d1080H = rh > 1080 ? (rh - 1080) : (1080 - rh);
    if (d1080W <= 2 && d1080H <= 2 && vidW >= 1920 && vidH >= 1080) {
        out.w = 1920; out.h = 1080; out.capped = usedCap;
        return out;
    }
    const int minW = (vidW >= 1280 && vidH >= 720 && resCapMode != kResCapVideo && !(procEnabled && !resCapMultiply)) ? 1280 : 16;
    const int minH = (vidW >= 1280 && vidH >= 720 && resCapMode != kResCapVideo && !(procEnabled && !resCapMultiply)) ? 720 : 16;
    int aw = Align16NearestClamp(rw, minW, vidW);
    int ah = Align16NearestClamp(rh, minH, vidH);
    if (aw >= vidW - 8 && ah >= vidH - 8) { aw = vidW; ah = vidH; usedCap = false; }
    out.w = aw; out.h = ah; out.capped = usedCap;
    return out;
}
struct ResizeDebouncer {
    int    activeW = 0, activeH = 0;
    int    pendingW = 0, pendingH = 0;
    double pendingSinceMs = 0.0;
    bool   hasPending = false;
    bool   initialized = false;
    void Reset() {
        activeW = activeH = pendingW = pendingH = 0;
        pendingSinceMs = 0.0; hasPending = false; initialized = false;
    }
    void CommitImmediate(int w, int h) {
        activeW = w; activeH = h;
        pendingW = pendingH = 0;
        pendingSinceMs = 0.0; hasPending = false; initialized = (w > 0 && h > 0);
    }
    // Returns true when activeW/activeH changed.
    bool Update(int wantW, int wantH, bool minimized, double nowMs, double debounceMs = 500.0) {
        if (minimized || wantW <= 0 || wantH <= 0) {
            hasPending = false;
            return false;
        }
        if (!initialized) {
            CommitImmediate(wantW, wantH);
            return true;
        }
        if (wantW == activeW && wantH == activeH) {
            hasPending = false;
            return false;
        }
        if (!hasPending || wantW != pendingW || wantH != pendingH) {
            pendingW = wantW; pendingH = wantH;
            pendingSinceMs = nowMs; hasPending = true;
            return false;
        }
        if (nowMs - pendingSinceMs >= debounceMs) {
            activeW = pendingW; activeH = pendingH;
            hasPending = false;
            return true;
        }
        return false;
    }
};
} // namespace dlssnr
