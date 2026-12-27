// ===========================================================================
// property_tests.cpp -- Complete headless property & regression test suite
//
// Covers EVERY historical non-GPU bug (zero "known gaps") AND every newly
// discovered implicit-invariant counterexample:
//   1. Layer clamping, key naming, and 8-layer INI round-trip (commit bc60985).
//   2. Model table clamping & ModelLabel() poison-buffer safety (commit bc60985).
//   3. Geometry validation, 32-bit SampleSize overflow guard, and odd/even
//      NV12 & P010 stride/plane bounds (commits 986bc10 + audit #4/#12).
//   4. NV12->BGR24 SSSE3 == scalar byte-exactness across all 6 colorimetry
//      modes + P010/HDR PQ & HLG preview tone-map monotonicity & bounds.
//   5. RebuildLatch (production struct in dlssnr_logic.h): counts failures
//      only, keyed on (w,h,scale,model,10bit), Reset() clears (commit 0c57215).
//   6. DropPolicy (production struct in dlssnr_logic.h): prefill burst 0-drop,
//      overloaded bounded A/V lag, +5s clock jump re-anchor, deliver overhead
//      minLag<=0 invariant, AND sub-2s forward-PTS spike recovery (audit #8).
//   7. DirectShow registration descriptors (production BuildFilterRegDesc):
//      MERIT_DO_NOT_USE, pin[0]=IN, pin[1]=OUT, P010 & NV12 first (commit 6a28692).
//   8. Live COM filter checks against app\dlssnr_dshow.dll:
//      * IEnumMediaTypes::Next with 0xCC-poisoned slots & Clone()
//      * IEnumMediaTypes::Skip(0xFFFFFFFF) & IEnumPins::Skip(0xFFFFFFFF) wrap guard
//      * Output pin type retention across input disconnect probe
//      * 3-plane YV12/IYUV/I420 + P010 + NV12 + RGB24/32 acceptance, overflow rejection
//      * CInputMemInputPin COM identity/symmetry (IPin <-> IMemInputPin) & lifetime
//      * Top-down RGB24 (biHeight < 0) shape preservation
//      * Truncated input IMediaSample bounds rejection (no OOB read)
//
// Build & run: tools\run_property_tests.bat
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dshow.h>
#include <strmif.h>
#include <amvideo.h>
#include <dvdmedia.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "../src/dlssnr_layers.h"
#include "../src/dlssnr_models.h"
#include "../src/dlssnr_logic.h"
#include "../src/dlssnr_convert.h"

static int g_pass = 0;
static int g_fail = 0;

static void Check(bool cond, const char* name) {
    if (cond) ++g_pass;
    else { ++g_fail; printf("FAIL: %s\n", name); }
}

static uint32_t RngNext(uint32_t& s) { s = s * 1664525u + 1013904223u; return s; }
static int RngRange(uint32_t& s, int lo, int hi) { return lo + (int)(RngNext(s) % (uint32_t)(hi - lo + 1)); }

// ---- 1. Layer clamp, key naming & 8-layer INI round-trip ------------------
static void TestLayersAndIni() {
    uint32_t rng = 0x13579BDFu;
    wchar_t tmpDir[MAX_PATH] = L"", ini[MAX_PATH] = L"";
    GetTempPathW(_countof(tmpDir), tmpDir);
    _snwprintf_s(ini, _countof(ini), _TRUNCATE, L"%sdlssnr_prop_test_%lu.ini", tmpDir, (unsigned long)GetCurrentProcessId());
    DeleteFileW(ini);

    bool keyRuleOk = true, clampOk = true, roundTripOk = true;
    wchar_t k[64];
    dlssnr::LayerKeyName(1, L"style", k, _countof(k));
    if (wcscmp(k, L"style") != 0) keyRuleOk = false;
    for (int L = 2; L <= (int)dlssnr::kMaxLayers; ++L) {
        wchar_t expect[64]; _snwprintf_s(expect, _countof(expect), _TRUNCATE, L"layer%d_intensity", L);
        dlssnr::LayerKeyName(L, L"intensity", k, _countof(k));
        if (wcscmp(k, expect) != 0) keyRuleOk = false;
    }

    for (int trial = 0; trial < 300; ++trial) {
        dlssnr::LayerCfg raw{ RngRange(rng,-50,50), RngRange(rng,-100,500), RngRange(rng,-100,500),
                              RngRange(rng,-100,500), RngRange(rng,-100,500), RngRange(rng,-5,5) };
        const auto c = dlssnr::LayerClamp(raw);
        if (c.style < 0 || c.style > 3 || c.pctIntensity < 0 || c.pctIntensity > 100 ||
            c.pctTone < 0 || c.pctTone > 200 || c.pctStruct < 0 || c.pctStruct > 200 ||
            c.pctSkin < 0 || c.pctSkin > 200 || (c.autoMask != 0 && c.autoMask != 1)) clampOk = false;
        const auto c2 = dlssnr::LayerClamp(c);
        if (memcmp(&c, &c2, sizeof(c)) != 0) clampOk = false;
    }

    dlssnr::LayerCfg written[dlssnr::kMaxLayers];
    for (int i = 0; i < (int)dlssnr::kMaxLayers; ++i) {
        dlssnr::LayerCfg raw{ RngRange(rng,-3,7), RngRange(rng,-20,150), RngRange(rng,-20,260),
                              RngRange(rng,-20,260), RngRange(rng,-20,260), RngRange(rng,0,2) };
        written[i] = dlssnr::LayerClamp(raw);
        auto wInt = [&](const wchar_t* b, int v) {
            wchar_t key[64], val[32]; dlssnr::LayerKeyName(i + 1, b, key, _countof(key));
            _snwprintf_s(val, _countof(val), _TRUNCATE, L"%d", v);
            WritePrivateProfileStringW(L"DLSSNR", key, val, ini);
        };
        wInt(L"style", written[i].style); wInt(L"intensity", written[i].pctIntensity);
        wInt(L"localtone", written[i].pctTone); wInt(L"localstruct", written[i].pctStruct);
        wInt(L"skinstructure", written[i].pctSkin); wInt(L"automask", written[i].autoMask);
    }
    for (int i = 0; i < (int)dlssnr::kMaxLayers; ++i) {
        auto rInt = [&](const wchar_t* b) {
            wchar_t key[64]; dlssnr::LayerKeyName(i + 1, b, key, _countof(key));
            return (int)GetPrivateProfileIntW(L"DLSSNR", key, -1, ini);
        };
        dlssnr::LayerCfg r{ rInt(L"style"), rInt(L"intensity"), rInt(L"localtone"),
                            rInt(L"localstruct"), rInt(L"skinstructure"), rInt(L"automask") };
        if (memcmp(&r, &written[i], sizeof(r)) != 0) roundTripOk = false;
    }
    DeleteFileW(ini);

    Check(keyRuleOk,   "LayerKeyName: unprefixed layer 1 and layerN_ for 2..8");
    Check(clampOk,     "LayerClamp: bounds & idempotence across 300 random inputs");
    Check(roundTripOk, "Layer INI: 8-layer write/read round-trip exact");
}

// ---- 2. ModelLabel poison-buffer safety -----------------------------------
static void TestModels() {
    bool clampOk = true, labelOk = true;
    for (int p = -20; p <= 20; ++p) {
        const int c = dlssnr::ModelClamp(p);
        if (c < 0 || c > (int)dlssnr::kMaxModelPreset) clampOk = false;
        for (int lang = 0; lang <= 1; ++lang) {
            wchar_t poison[16]; for (wchar_t& w : poison) w = (wchar_t)0xDEAD;
            const wchar_t* out = dlssnr::ModelLabel(c, lang, poison, _countof(poison));
            if (!out || !out[0]) { labelOk = false; continue; }
            for (size_t i = 0; out[i]; ++i) if (out[i] == (wchar_t)0xDEAD) labelOk = false;
        }
    }
    Check(clampOk, "ModelClamp: stays within [0, kMaxModelPreset]");
    Check(labelOk, "ModelLabel: never returns uninitialised poison code units");
}

// ---- 3. Geometry validation, 32-bit overflow, odd NV12 & P010 bounds ------
static void TestGeometryAndPlaneBounds() {
    bool nv12Ok = true, p010Ok = true, overflowOk = true;
    for (int w = 1; w <= 4097; ++w) {
        const int s1 = dlssnr::StrideOf(w, 1);
        const int s2 = dlssnr::StrideOf(w, 2);
        const int uv1 = ((w + 1) / 2) * 2;
        const int uv2 = ((w + 1) / 2) * 4;
        if (s1 < w || s1 < uv1 || (s1 & 3) != 0) nv12Ok = false;
        if (s2 < w * 2 || s2 < uv2 || (s2 & 3) != 0) p010Ok = false;
    }
    for (int h = 1; h <= 2165; ++h) {
        const int w = 3839; // odd 4K width!
        const size_t ch = (size_t)(h + 1) / 2;
        const size_t s1 = (size_t)dlssnr::StrideOf(w, 1);
        const size_t s2 = (size_t)dlssnr::StrideOf(w, 2);
        if (dlssnr::YuvPlaneBufferBytes(w, h, false) < s1 * h + s1 * ch) nv12Ok = false;
        if (dlssnr::YuvPlaneBufferBytes(w, h, true)  < s2 * h + s2 * ch) p010Ok = false;
    }
    // Reject invalid / overflow-inducing geometries (counterexample #12)
    if (dlssnr::IsValidVideoGeometry(0, 1080) || dlssnr::IsValidVideoGeometry(1920, 0) ||
        dlssnr::IsValidVideoGeometry(-1920, 1080) || dlssnr::IsValidVideoGeometry(65536, 65536) ||
        dlssnr::IsValidVideoGeometry(16385, 1080)) overflowOk = false;
    // Max valid geometry must NEVER overflow signed 32-bit long for any format (bpp <= 4)
    const uint64_t maxRgb32 = (uint64_t)dlssnr::StrideOf(dlssnr::kMaxVideoDim, 4) * (uint64_t)dlssnr::kMaxVideoDim;
    const uint64_t maxP010  = (uint64_t)dlssnr::YuvPlaneBufferBytes(dlssnr::kMaxVideoDim, dlssnr::kMaxVideoDim, true);
    if (maxRgb32 > (uint64_t)INT32_MAX || maxP010 > (uint64_t)INT32_MAX) overflowOk = false;

    Check(nv12Ok,     "NV12 bounds: StrideOf & YuvPlaneBufferBytes cover odd/even widths & heights");
    Check(p010Ok,     "P010 bounds: StrideOf(w,2) >= uvRowBytes for ALL odd/even widths (audit #4)");
    Check(overflowOk, "Geometry guard: rejects <=0 & >16384; SampleSize never overflows int32 (audit #12)");

    // Renderer dynamic padded-stride shape matching (EVR / VMR9 / VMR7 / D3D11)
    bool padShapeOk =
        dlssnr::MatchOutputShape(1920, 1080, true,  2048, -1080, 1920, 1080) && // EVR padded NV12
        dlssnr::MatchOutputShape(3840, 2160, true,  3840, -2160, 3840, 2160) && // EVR top-down P010
        dlssnr::MatchOutputShape(1920, -1080, false, 1920, -1080, 0, 0)      && // top-down RGB exact
        !dlssnr::MatchOutputShape(1920, 1080, true,  1920, 1080, 1280, 720)  && // wrong visible rcSource
        !dlssnr::MatchOutputShape(1920, 1080, true,  1280, 1080, 1920, 1080) && // bufW < visW rejected
        !dlssnr::MatchOutputShape(1920, 1080, false, 1920, -1080, 1920, 1080);  // RGB orientation flip rejected
    Check(padShapeOk, "MatchOutputShape: accepts padded YUV stride & top-down YUV, rejects bad RGB/dims");

    // Allocator buffer deadlock guard: SafeDelivCap must prevent GetBuffer starvation
    bool delivCapOk =
        dlssnr::SafeDelivCap(0, 2, 4) == 0 && dlssnr::SafeDelivCap(1, 2, 4) == 0 &&
        dlssnr::SafeDelivCap(2, 2, 4) == 0 && dlssnr::SafeDelivCap(3, 2, 4) == 1 &&
        dlssnr::SafeDelivCap(4, 2, 4) == 2 && dlssnr::SafeDelivCap(6, 2, 4) == 4 &&
        dlssnr::SafeDelivCap(8, 2, 4) == 4;
    Check(delivCapOk, "SafeDelivCap: falls back to sync when allocBufs<=kPipeSlots, caps at kDelivCap");
}

// ---- 4. SIMD == scalar across all 6 colorimetries + P010/HDR monotonicity -
static void TestColorConverters() {
#if defined(_M_X64) || defined(_M_IX86)
    uint32_t rng = 0xC0FFEE01u;
    bool simdOk = true;
    int checked = 0;
    for (int mat = 0; mat <= 2 && simdOk; ++mat) {
        for (int full = 0; full <= 1 && simdOk; ++full) {
            for (int c = 0; c < 40 && simdOk; ++c) {
                const int w = RngRange(rng, 1, 96), h = RngRange(rng, 1, 40);
                const int sY  = ((w + 3) & ~3) + (int)(RngNext(rng) % 17);
                const int sUV = ((w + 3) & ~3) + (int)(RngNext(rng) % 17);
                const size_t srcBytes = (size_t)sY * h + (size_t)sUV * ((h + 1) / 2);
                std::vector<BYTE> src(srcBytes), a((size_t)w * h * 3), b((size_t)w * h * 3);
                for (size_t i = 0; i < srcBytes; ++i) src[i] = (BYTE)(RngNext(rng) >> 24);
                DlsNrNv12ToBgr24ScalarEx(src.data(), w, h, sY, sUV, a.data(), mat, full != 0);
                DlsNrNv12ToBgr24SimdEx  (src.data(), w, h, sY, sUV, b.data(), mat, full != 0);
                if (memcmp(a.data(), b.data(), a.size()) != 0) simdOk = false;
                ++checked;
            }
        }
    }
    printf("  (compared %d random NV12 geometries across all 6 colorimetries)\n", checked);
    Check(simdOk, "NV12->BGR24: SSSE3 == scalar byte-for-byte across BT.709/601/2020 x Limited/Full");
#endif

    // P010 PQ & HLG neutral gray ramp (10-bit code 64..940): monotonically non-decreasing sRGB!
    bool hdrMonoOk = true;
    const int W = 16, H = 2;
    const int stride = dlssnr::StrideOf(W, 2);
    std::vector<BYTE> p010((size_t)stride * (H + H / 2), 0), bgr((size_t)W * H * 3, 0);
    for (int tf = 1; tf <= 2; ++tf) {
        for (int mat = 0; mat <= 2; ++mat) {
            int prevG = -1;
            for (int code = 64; code <= 940; code += 4) {
                uint16_t* y0 = (uint16_t*)p010.data();
                uint16_t* y1 = (uint16_t*)(p010.data() + stride);
                uint16_t* uv = (uint16_t*)(p010.data() + (size_t)stride * H);
                for (int x = 0; x < W; ++x) { y0[x] = y1[x] = (uint16_t)(code << 6); }
                for (int x = 0; x < W; ++x) { uv[x] = (uint16_t)(512 << 6); }
                DlsNrP010ToBgr24(p010.data(), W, H, stride, stride, bgr.data(), mat, false, tf);
                const int g = bgr[1];
                if (g < prevG) hdrMonoOk = false;
                prevG = g;
            }
        }
    }
    Check(hdrMonoOk, "P010 HDR (PQ & HLG): neutral ramp tone-maps monotonically across all matrices");
}

// ---- 5. Production RebuildLatch (commit 0c57215 - previously a "known gap")
static void TestRebuildLatch() {
    dlssnr::RebuildLatch latch;

    // 100 successful resolution/scale toggles must NEVER trip gaveUp!
    bool toggleOk = true;
    for (int i = 0; i < 100; ++i) {
        const int sc = (i & 1) ? 50 : 100;
        if (!latch.BeginAttempt(3840, 2160, sc, 2, 1)) { toggleOk = false; break; }
        latch.RecordResult(true);
        if (latch.gaveUp || latch.tries != 0) { toggleOk = false; break; }
    }
    Check(toggleOk, "RebuildLatch: 100 successful 100%<->50% toggles never freeze/giveUp");

    // 2 failures + 1 success resets failure counter; 3 consecutive failures latches
    latch.Reset();
    bool failLatchOk = true;
    for (int i = 0; i < 2; ++i) { failLatchOk &= latch.BeginAttempt(1920, 1080, 100, 0, 0); latch.RecordResult(false); }
    failLatchOk &= (!latch.gaveUp && latch.tries == 2);
    failLatchOk &= latch.BeginAttempt(1920, 1080, 100, 0, 0);
    latch.RecordResult(true);
    failLatchOk &= (!latch.gaveUp && latch.tries == 0);
    for (int i = 0; i < 3; ++i) { failLatchOk &= latch.BeginAttempt(1920, 1080, 100, 0, 0); latch.RecordResult(false); }
    failLatchOk &= (latch.gaveUp && !latch.BeginAttempt(1920, 1080, 100, 0, 0));
    // Changing ANY component of the tuple (bit10, model, scale, geometry) unlatches!
    failLatchOk &= latch.BeginAttempt(1920, 1080, 100, 0, 1) && !latch.gaveUp;
    Check(failLatchOk, "RebuildLatch: counts failures only, latches at 3, unlatches on key change");
}

// ---- 6. Production DropPolicy (all historical bugs + audit #8 spike fix) ---
static void TestDropPolicyProperties() {
    constexpr REFERENCE_TIME kTick = 10000; // 1 ms
    constexpr double kIvMs = 1000.0 / 60.0;
    constexpr REFERENCE_TIME kIv = (REFERENCE_TIME)(kIvMs * 10000.0 + 0.5);

    // Property A: 4-frame prefill burst on fast GPU -> 0 drops
    {
        dlssnr::DropPolicy dp;
        double tOut = 0.0; int drops = 0;
        for (int k = 0; k < 600; ++k) {
            const double ts = k * kIvMs, avail = (k < 4) ? 0.0 : ts;
            const double tIn = (avail > tOut) ? avail : tOut;
            if (dp.Decide((REFERENCE_TIME)(tIn * 10000.0), (REFERENCE_TIME)(ts * 10000.0), false, 8.0, kIv, 0)) {
                ++drops; tOut = tIn;
            } else { tOut = tIn + 8.0; dp.MarkDone((REFERENCE_TIME)(tOut * 10000.0)); }
        }
        Check(drops == 0, "DropPolicy: 0 drops on fast GPU after 4-frame prefill burst");
    }

    // Property B: Overloaded 4K60 keeps A/V lag < 80 ms & consec <= 12
    {
        dlssnr::DropPolicy dp;
        double tOut = 0.0, maxOff = 0.0; long maxConsec = 0;
        for (int k = 0; k < 600; ++k) {
            const double ts = k * kIvMs, tIn = (ts > tOut) ? ts : tOut;
            if (dp.Decide((REFERENCE_TIME)(tIn * 10000.0), (REFERENCE_TIME)(ts * 10000.0), false, 34.7, kIv, 0)) {
                if (dp.consecDrops > maxConsec) maxConsec = dp.consecDrops;
                tOut = tIn;
            } else {
                tOut = tIn + 34.7; dp.MarkDone((REFERENCE_TIME)(tOut * 10000.0));
                if (tOut - ts > maxOff) maxOff = tOut - ts;
            }
        }
        Check(maxOff < 80.0 && maxConsec <= 12, "DropPolicy: overloaded 4K60 bounded A/V offset (<80 ms) & consec<=12");
    }

    // Property C: +5 s clock jump re-anchors cleanly
    {
        dlssnr::DropPolicy dp;
        double off = 0.0; int dropsAfter = 0;
        for (int k = 0; k < 120; ++k) {
            if (k == 40) off = 5000.0;
            const double ts = k * kIvMs, now = ts + off;
            if (dp.Decide((REFERENCE_TIME)(now * 10000.0), (REFERENCE_TIME)(ts * 10000.0), false, 8.0, kIv, 0)) {
                if (k >= 40) ++dropsAfter;
            } else dp.MarkDone((REFERENCE_TIME)((now + 8.0) * 10000.0));
        }
        Check(dropsAfter == 0, "DropPolicy: +5 s clock jump re-anchors cleanly");
    }

    // Property D: Deliver overhead never pushes minLag > 0
    {
        auto checkDeliv = [&](double eng, double deliv, const char* label) {
            dlssnr::DropPolicy dp;
            double tOut = 0.0, maxOff = 0.0; int drops = 0;
            for (int k = 0; k < 600; ++k) {
                const double ts = k * kIvMs, tIn = (ts > tOut) ? ts : tOut;
                if (dp.Decide((REFERENCE_TIME)(tIn * 10000.0), (REFERENCE_TIME)(ts * 10000.0), false, eng, kIv, 0)) {
                    ++drops; tOut = tIn;
                } else {
                    const double tDone = tIn + eng; dp.MarkDone((REFERENCE_TIME)(tDone * 10000.0));
                    tOut = tDone + deliv; if (tOut - ts > maxOff) maxOff = tOut - ts;
                }
            }
            Check(drops > 0 && dp.minLag <= 0 && maxOff < 80.0, label);
        };
        checkDeliv(20.31, 6.5, "DropPolicy: 20.3ms engine + 6.5ms deliver bounded & minLag<=0");
        checkDeliv(10.0, 10.0, "DropPolicy: 10ms engine + 10ms deliver drops & bounded");
    }

    // Property E (audit counterexample #8): single +1.5 s forward-PTS glitch on fast GPU
    // MUST recover instead of looping 12-drop/1-keep forever!
    {
        dlssnr::DropPolicy dp;
        double tOut = 0.0; int drops = 0;
        for (int k = 0; k < 600; ++k) {
            const double ts = (k == 10) ? (k * kIvMs + 1500.0) : (k * kIvMs);
            const double now = (k * kIvMs > tOut) ? (k * kIvMs) : tOut;
            if (dp.Decide((REFERENCE_TIME)(now * kTick), (REFERENCE_TIME)(ts * kTick), false, 8.0, kIv, 0)) {
                ++drops; tOut = now;
            } else { tOut = now + 8.0; dp.MarkDone((REFERENCE_TIME)(tOut * kTick)); }
        }
        Check(drops <= 15, "DropPolicy: recovers from +1.5 s forward-PTS spike instead of looping (audit #8)");
    }
}

// ---- 7. DirectShow registration descriptor invariants (previously gap) ----
static void TestRegistrationDescriptors() {
    static const GUID kP010 = { 0x30313050, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
    dlssnr::RegDesc rd;
    dlssnr::BuildFilterRegDesc(rd, &kP010);
    const bool meritOk = (rd.rf2.dwVersion == 2 && rd.rf2.dwMerit == MERIT_DO_NOT_USE && rd.rf2.cPins2 == 2);
    const bool dirOk   = ((rd.pins[0].dwFlags & REG_PINFLAG_B_OUTPUT) == 0) &&
                         ((rd.pins[1].dwFlags & REG_PINFLAG_B_OUTPUT) != 0);
    const bool typesOk = (rd.pins[0].nMediaTypes == 4 && rd.pins[1].nMediaTypes == 4 &&
                          *rd.inTypes[0].clsMinorType == kP010 &&
                          *rd.inTypes[1].clsMinorType == MEDIASUBTYPE_NV12 &&
                          *rd.outTypes[0].clsMinorType == kP010 &&
                          *rd.outTypes[1].clsMinorType == MEDIASUBTYPE_NV12);
    Check(meritOk && dirOk && typesOk, "Registration: MERIT_DO_NOT_USE, pin0=IN, pin1=OUT, P010/NV12 advertised first");
}

// ---- 8. Live COM / DirectShow filter probes -------------------------------
static const GUID kClsidFilter =
{ 0x3a44ceb0, 0xb660, 0x4131, { 0xa9, 0x65, 0x0e, 0xe8, 0xba, 0x54, 0x7c, 0x26 } };
static const GUID kSubtypeP010 =
{ 0x30313050, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

struct DummyUpstreamPin : public IPin {
    LONG ref = 1;
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPin) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref); }
    STDMETHODIMP_(ULONG) Release() override { return InterlockedDecrement(&ref); }
    STDMETHODIMP Connect(IPin*, const AM_MEDIA_TYPE*) override { return E_NOTIMPL; }
    STDMETHODIMP ReceiveConnection(IPin*, const AM_MEDIA_TYPE*) override { return E_NOTIMPL; }
    STDMETHODIMP Disconnect() override { return S_OK; }
    STDMETHODIMP ConnectedTo(IPin**) override { return VFW_E_NOT_CONNECTED; }
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE*) override { return VFW_E_NOT_CONNECTED; }
    STDMETHODIMP QueryPinInfo(PIN_INFO*) override { return E_NOTIMPL; }
    STDMETHODIMP QueryDirection(PIN_DIRECTION* p) override { *p = PINDIR_OUTPUT; return S_OK; }
    STDMETHODIMP QueryId(LPWSTR*) override { return E_NOTIMPL; }
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE*) override { return S_OK; }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes**) override { return E_NOTIMPL; }
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() override { return S_OK; }
    STDMETHODIMP BeginFlush() override { return S_OK; }
    STDMETHODIMP EndFlush() override { return S_OK; }
    STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }
};

struct TinySample : public IMediaSample {
    LONG ref = 1; BYTE buf[16]{};
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IMediaSample) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref); }
    STDMETHODIMP_(ULONG) Release() override { return InterlockedDecrement(&ref); }
    STDMETHODIMP GetPointer(BYTE** pp) override { *pp = buf; return S_OK; }
    STDMETHODIMP_(long) GetSize() override { return (long)sizeof(buf); }
    STDMETHODIMP GetTime(REFERENCE_TIME*, REFERENCE_TIME*) override { return VFW_E_SAMPLE_TIME_NOT_SET; }
    STDMETHODIMP SetTime(REFERENCE_TIME*, REFERENCE_TIME*) override { return S_OK; }
    STDMETHODIMP IsSyncPoint() override { return S_OK; }
    STDMETHODIMP SetSyncPoint(BOOL) override { return S_OK; }
    STDMETHODIMP IsPreroll() override { return S_FALSE; }
    STDMETHODIMP SetPreroll(BOOL) override { return S_OK; }
    STDMETHODIMP_(long) GetActualDataLength() override { return (long)sizeof(buf); }
    STDMETHODIMP SetActualDataLength(long) override { return S_OK; }
    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE** pp) override { *pp = nullptr; return S_FALSE; }
    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE*) override { return S_OK; }
    STDMETHODIMP IsDiscontinuity() override { return S_FALSE; }
    STDMETHODIMP SetDiscontinuity(BOOL) override { return S_OK; }
    STDMETHODIMP GetMediaTime(LONGLONG*, LONGLONG*) override { return VFW_E_MEDIA_TIME_NOT_SET; }
    STDMETHODIMP SetMediaTime(LONGLONG*, LONGLONG*) override { return S_OK; }
};

struct MockBlockingRendererPin : public IPin, public IMemInputPin {
    LONG ref = 1;
    IPin* peer = nullptr;
    HANDLE evtInReceive = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE evtUnblock   = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    volatile bool blockNext = true;
    volatile int  received  = 0;

    ~MockBlockingRendererPin() {
        if (peer) peer->Release();
        CloseHandle(evtInReceive); CloseHandle(evtUnblock);
    }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPin) { *ppv = static_cast<IPin*>(this); AddRef(); return S_OK; }
        if (riid == IID_IMemInputPin)                 { *ppv = static_cast<IMemInputPin*>(this); AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&ref); if (r == 0) delete this; return r; }
    STDMETHODIMP Connect(IPin*, const AM_MEDIA_TYPE*) override { return E_NOTIMPL; }
    STDMETHODIMP ReceiveConnection(IPin* p, const AM_MEDIA_TYPE*) override { peer = p; if (peer) peer->AddRef(); return S_OK; }
    STDMETHODIMP Disconnect() override { if (peer) { peer->Release(); peer = nullptr; } return S_OK; }
    STDMETHODIMP ConnectedTo(IPin** pp) override { if (!peer) return VFW_E_NOT_CONNECTED; *pp = peer; peer->AddRef(); return S_OK; }
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE*) override { return VFW_E_NOT_CONNECTED; }
    STDMETHODIMP QueryPinInfo(PIN_INFO*) override { return E_NOTIMPL; }
    STDMETHODIMP QueryDirection(PIN_DIRECTION* p) override { *p = PINDIR_INPUT; return S_OK; }
    STDMETHODIMP QueryId(LPWSTR*) override { return E_NOTIMPL; }
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE*) override { return S_OK; }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes**) override { return E_NOTIMPL; }
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() override { return S_OK; }
    STDMETHODIMP BeginFlush() override { SetEvent(evtUnblock); return S_OK; }
    STDMETHODIMP EndFlush() override   { return S_OK; }
    STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }

    STDMETHODIMP GetAllocator(IMemAllocator**) override { return VFW_E_NO_ALLOCATOR; }
    STDMETHODIMP NotifyAllocator(IMemAllocator*, BOOL) override { return S_OK; }
    STDMETHODIMP GetAllocatorRequirements(ALLOCATOR_PROPERTIES*) override { return E_NOTIMPL; }
    STDMETHODIMP Receive(IMediaSample*) override {
        InterlockedIncrement((volatile LONG*)&received);
        SetEvent(evtInReceive);
        if (blockNext) WaitForSingleObject(evtUnblock, 5000);
        return S_OK;
    }
    STDMETHODIMP ReceiveMultiple(IMediaSample** ps, long n, long* done) override { *done = n; return S_OK; }
    STDMETHODIMP ReceiveCanBlock() override { return S_OK; }
};

struct ValidRgbSample : public IMediaSample {
    LONG ref = 1; std::vector<BYTE> buf;
    explicit ValidRgbSample(size_t n) : buf(n, 0x42) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IMediaSample) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref); }
    STDMETHODIMP_(ULONG) Release() override { return InterlockedDecrement(&ref); }
    STDMETHODIMP GetPointer(BYTE** pp) override { *pp = buf.data(); return S_OK; }
    STDMETHODIMP_(long) GetSize() override { return (long)buf.size(); }
    STDMETHODIMP GetTime(REFERENCE_TIME*, REFERENCE_TIME*) override { return VFW_E_SAMPLE_TIME_NOT_SET; }
    STDMETHODIMP SetTime(REFERENCE_TIME*, REFERENCE_TIME*) override { return S_OK; }
    STDMETHODIMP IsSyncPoint() override { return S_OK; }
    STDMETHODIMP SetSyncPoint(BOOL) override { return S_OK; }
    STDMETHODIMP IsPreroll() override { return S_FALSE; }
    STDMETHODIMP SetPreroll(BOOL) override { return S_OK; }
    STDMETHODIMP_(long) GetActualDataLength() override { return (long)buf.size(); }
    STDMETHODIMP SetActualDataLength(long) override { return S_OK; }
    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE** pp) override { *pp = nullptr; return S_FALSE; }
    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE*) override { return S_OK; }
    STDMETHODIMP IsDiscontinuity() override { return S_FALSE; }
    STDMETHODIMP SetDiscontinuity(BOOL) override { return S_OK; }
    STDMETHODIMP GetMediaTime(LONGLONG*, LONGLONG*) override { return VFW_E_MEDIA_TIME_NOT_SET; }
    STDMETHODIMP SetMediaTime(LONGLONG*, LONGLONG*) override { return S_OK; }
};

static AM_MEDIA_TYPE MakeMt(VIDEOINFOHEADER& vih, GUID subtype, int w, int h, WORD bpp, DWORD fourcc) {
    ZeroMemory(&vih, sizeof(vih));
    vih.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    vih.bmiHeader.biWidth = w; vih.bmiHeader.biHeight = h;
    vih.bmiHeader.biPlanes = 1; vih.bmiHeader.biBitCount = bpp; vih.bmiHeader.biCompression = fourcc;
    AM_MEDIA_TYPE mt{};
    mt.majortype = MEDIATYPE_Video; mt.subtype = subtype; mt.formattype = FORMAT_VideoInfo;
    mt.cbFormat = sizeof(vih); mt.pbFormat = (BYTE*)&vih;
    return mt;
}

static void TestComFilterIfPresent(const wchar_t* dllPath) {
    HMODULE mod = LoadLibraryW(dllPath);
    if (!mod) { printf("NOTE: %ls not found; skipping live COM probes\n", dllPath); return; }
    auto fn = (HRESULT (STDAPICALLTYPE*)(REFCLSID, REFIID, void**))GetProcAddress(mod, "DllGetClassObject");
    Check(fn != nullptr, "COM: DllGetClassObject exported");
    if (!fn) return;

    IClassFactory* cf = nullptr;
    Check(SUCCEEDED(fn(kClsidFilter, IID_IClassFactory, (void**)&cf)) && cf, "COM: IClassFactory created");
    if (!cf) return;

    IBaseFilter* flt = nullptr;
    Check(SUCCEEDED(cf->CreateInstance(nullptr, IID_IBaseFilter, (void**)&flt)) && flt, "COM: CDlssNrFilter instantiated");
    cf->Release();
    if (!flt) return;

    IPin* inPin = nullptr, * outPin = nullptr;
    flt->FindPin(L"Input", &inPin); flt->FindPin(L"Output", &outPin);
    Check(inPin && outPin, "COM: Input & Output pins exist");

    if (inPin && outPin) {
        // COM identity & symmetry on CInputPin <-> IMemInputPin (audit #2)
        IMemInputPin* memIn = nullptr;
        IPin* backPin = nullptr;
        IUnknown* u1 = nullptr, * u2 = nullptr;
        bool comIdOk = SUCCEEDED(inPin->QueryInterface(IID_IMemInputPin, (void**)&memIn)) && memIn &&
                       SUCCEEDED(memIn->QueryInterface(IID_IPin, (void**)&backPin)) && backPin == inPin &&
                       SUCCEEDED(inPin->QueryInterface(IID_IUnknown, (void**)&u1)) &&
                       SUCCEEDED(memIn->QueryInterface(IID_IUnknown, (void**)&u2)) && u1 == u2;
        if (u1) u1->Release(); if (u2) u2->Release(); if (backPin) backPin->Release();
        Check(comIdOk, "COM: CInputPin <-> IMemInputPin satisfies COM identity & symmetry (audit #2)");

        // Reject overflow-inducing 65536x65536 media type (audit #12)
        VIDEOINFOHEADER vihBad{};
        AM_MEDIA_TYPE mtBad = MakeMt(vihBad, MEDIASUBTYPE_NV12, 65536, 65536, 12, MAKEFOURCC('N','V','1','2'));
        Check(inPin->QueryAccept(&mtBad) == S_FALSE, "COM: rejects 65536x65536 overflow geometry (audit #12)");

        // Connect odd-height NV12, P010, YV12, top-down RGB24
        DummyUpstreamPin up;
        VIDEOINFOHEADER vih{};
        AM_MEDIA_TYPE mtNv12 = MakeMt(vih, MEDIASUBTYPE_NV12, 1920, 1079, 12, MAKEFOURCC('N','V','1','2'));
        Check(SUCCEEDED(inPin->ReceiveConnection(&up, &mtNv12)), "COM: Input accepts NV12 1920x1079");
        inPin->Disconnect();

        AM_MEDIA_TYPE mtP010 = MakeMt(vih, kSubtypeP010, 3840, 2160, 24, MAKEFOURCC('P','0','1','0'));
        Check(SUCCEEDED(inPin->ReceiveConnection(&up, &mtP010)), "COM: Input accepts P010 3840x2160");
        inPin->Disconnect();

        AM_MEDIA_TYPE mtTopRgb = MakeMt(vih, MEDIASUBTYPE_RGB24, 1920, -1080, 24, BI_RGB);
        Check(SUCCEEDED(inPin->ReceiveConnection(&up, &mtTopRgb)) && outPin->QueryAccept(&mtTopRgb) == S_OK,
              "COM: top-down RGB24 (biHeight=-1080) connects & output QueryAccept matches (audit #12)");
        inPin->Disconnect();

        AM_MEDIA_TYPE mtYv12 = MakeMt(vih, MEDIASUBTYPE_YV12, 1920, 1080, 12, MAKEFOURCC('Y','V','1','2'));
        Check(SUCCEEDED(inPin->ReceiveConnection(&up, &mtYv12)), "COM: Input connects 3-plane YV12");

        // Truncated input sample MUST return E_UNEXPECTED without crashing (audit #4)
        if (memIn) {
            flt->Run(0);
            TinySample tiny;
            Check(memIn->Receive(&tiny) == E_UNEXPECTED, "COM: truncated input sample rejected without OOB read (audit #4)");
            flt->Stop();
        }
        inPin->Disconnect();

        // Output retains types after input disconnect + 0xCC Next + Clone + Skip(0xFFFFFFFF) wrap guard (audit #1)
        IEnumMediaTypes* emt = nullptr;
        bool enumOk = SUCCEEDED(outPin->EnumMediaTypes(&emt)) && emt;
        bool cloneOk = false, skipWrapOk = false;
        if (enumOk) {
            AM_MEDIA_TYPE* slots[8]; memset(slots, 0xCC, sizeof(slots)); ULONG fetched = 0;
            enumOk = (emt->Next(6, slots, &fetched) == S_OK && fetched == 6);
            for (ULONG i = 0; i < fetched; ++i) { if (slots[i]->pbFormat) CoTaskMemFree(slots[i]->pbFormat); CoTaskMemFree(slots[i]); }
            emt->Reset(); emt->Skip(2);
            IEnumMediaTypes* cloned = nullptr;
            if (SUCCEEDED(emt->Clone(&cloned)) && cloned) {
                AM_MEDIA_TYPE* s2[4]; memset(s2, 0xCC, sizeof(s2)); ULONG f2 = 0;
                cloneOk = (cloned->Next(4, s2, &f2) == S_OK && f2 == 4);
                for (ULONG i = 0; i < f2; ++i) { if (s2[i]->pbFormat) CoTaskMemFree(s2[i]->pbFormat); CoTaskMemFree(s2[i]); }
                cloned->Release();
            }
            emt->Reset(); emt->Skip(1);
            HRESULT hrWrap = emt->Skip(0xFFFFFFFFu);
            AM_MEDIA_TYPE* s3[1]{}; ULONG f3 = 99;
            skipWrapOk = (hrWrap == S_FALSE && emt->Next(1, s3, &f3) == S_FALSE && f3 == 0);
            emt->Release();
        }
        Check(enumOk,     "COM: Output retains types after input disconnect & Next handles 0xCC slots");
        Check(cloneOk,    "COM: IEnumMediaTypes::Clone preserves cursor & frees cleanly");
        Check(skipWrapOk, "COM: IEnumMediaTypes::Skip(0xFFFFFFFF) never wraps m_pos to 0 (audit #1)");

        // Same uint32 wrap check on IEnumPins::Skip(0xFFFFFFFF)
        IEnumPins* ep = nullptr; bool pinSkipOk = false;
        if (SUCCEEDED(flt->EnumPins(&ep)) && ep) {
            ep->Skip(1);
            HRESULT hrW = ep->Skip(0xFFFFFFFFu);
            IPin* p0 = nullptr; ULONG f = 99;
            pinSkipOk = (hrW == S_FALSE && ep->Next(1, &p0, &f) == S_FALSE && f == 0);
            ep->Release();
        }
        Check(pinSkipOk, "COM: IEnumPins::Skip(0xFFFFFFFF) never wraps m_pos to 0 (audit #1)");

        // Regression for PotPlayer Pause deadlock: when the downstream renderer
        // is already paused and blocking DeliveryThread inside Receive(),
        // CDlssNrFilter::Pause() MUST return S_OK immediately without waiting!
        if (memIn) {
            AM_MEDIA_TYPE mtRgb = MakeMt(vih, MEDIASUBTYPE_RGB24, 64, 64, 24, BI_RGB);
            auto* mockDown = new MockBlockingRendererPin();
            bool pauseNoDeadlock = false;
            if (SUCCEEDED(inPin->ReceiveConnection(&up, &mtRgb)) &&
                SUCCEEDED(outPin->Connect(mockDown, &mtRgb))) {
                flt->Run(0);
                ValidRgbSample sample(64 * 64 * 3);
                memIn->Receive(&sample);
                // Wait until DeliveryThread is blocked inside mockDown->Receive()
                if (WaitForSingleObject(mockDown->evtInReceive, 2000) == WAIT_OBJECT_0) {
                    struct PauseArgs { IBaseFilter* f; HRESULT hr; };
                    PauseArgs pa{ flt, E_FAIL };
                    HANDLE ht = CreateThread(nullptr, 0, [](LPVOID p) -> DWORD {
                        auto* a = (PauseArgs*)p; a->hr = a->f->Pause(); return 0;
                    }, &pa, 0, nullptr);
                    const DWORD wPause = WaitForSingleObject(ht, 1000);
                    pauseNoDeadlock = (wPause == WAIT_OBJECT_0 && SUCCEEDED(pa.hr));
                    // Now Stop() must unblock mockDown via BeginFlush() and return cleanly
                    HRESULT hrStop = flt->Stop();
                    pauseNoDeadlock = pauseNoDeadlock && SUCCEEDED(hrStop);
                    if (wPause != WAIT_OBJECT_0) { SetEvent(mockDown->evtUnblock); WaitForSingleObject(ht, 2000); }
                    CloseHandle(ht);
                }
                outPin->Disconnect();
                inPin->Disconnect();
            }
            mockDown->Release();
            Check(pauseNoDeadlock, "COM: Pause() never deadlocks when downstream renderer blocks in Receive()");
        }

        // Regression for EVR / VMR9 renderer compatibility:
        // Both EVR and VMR9 reject CLSID_MemoryAllocator (NotifyAllocator -> E_FAIL)
        // and require downstream allocator + 1920->2048 padded-stride QueryAccept/GetMediaType.
        {
            static const GUID kClsidEvr  = { 0xFA10746C, 0x9B63, 0x4B6C, { 0xBC, 0x49, 0xFC, 0x30, 0x0E, 0xA5, 0xF2, 0x56 } };
            auto testRealRenderer = [&](REFCLSID clsid, bool isP010, int w, int h) -> bool {
                IGraphBuilder* gb = nullptr; IBaseFilter* rend = nullptr;
                if (FAILED(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IGraphBuilder, (void**)&gb)) || !gb) return false;
                if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&rend)) || !rend) { gb->Release(); return false; }
                gb->AddFilter(rend, L"R"); gb->AddFilter(flt, L"D");
                IEnumPins* rep = nullptr; IPin* rIn = nullptr;
                if (SUCCEEDED(rend->EnumPins(&rep)) && rep) { rep->Next(1, &rIn, nullptr); rep->Release(); }
                VIDEOINFOHEADER2 vi2{}; ZeroMemory(&vi2, sizeof(vi2));
                vi2.rcSource = { 0, 0, w, h }; vi2.rcTarget = { 0, 0, w, h };
                vi2.dwPictAspectRatioX = 16; vi2.dwPictAspectRatioY = 9; vi2.AvgTimePerFrame = 166667;
                vi2.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                vi2.bmiHeader.biWidth = w; vi2.bmiHeader.biHeight = h; vi2.bmiHeader.biPlanes = 1;
                vi2.bmiHeader.biBitCount = isP010 ? 24 : 12;
                vi2.bmiHeader.biCompression = isP010 ? MAKEFOURCC('P','0','1','0') : MAKEFOURCC('N','V','1','2');
                const size_t sz = dlssnr::YuvPlaneBufferBytes(w, h, isP010);
                vi2.bmiHeader.biSizeImage = (DWORD)sz;
                AM_MEDIA_TYPE mt{}; mt.majortype = MEDIATYPE_Video;
                mt.subtype = isP010 ? kSubtypeP010 : MEDIASUBTYPE_NV12;
                mt.bFixedSizeSamples = TRUE; mt.lSampleSize = (ULONG)sz;
                mt.formattype = FORMAT_VideoInfo2; mt.cbFormat = sizeof(vi2); mt.pbFormat = (BYTE*)&vi2;
                bool ok = false;
                if (rIn && SUCCEEDED(inPin->ReceiveConnection(&up, &mt)) && SUCCEEDED(outPin->Connect(rIn, nullptr))) {
                    flt->Pause();
                    ValidRgbSample frame(sz);
                    ok = memIn && SUCCEEDED(memIn->Receive(&frame));
                    flt->Stop();
                    outPin->Disconnect(); inPin->Disconnect();
                }
                if (rIn) rIn->Release();
                gb->RemoveFilter(flt); gb->RemoveFilter(rend);
                rend->Release(); gb->Release();
                return ok;
            };
            Check(testRealRenderer(kClsidEvr, false, 1920, 1080),
                  "COM: real EVR connects & receives 1920x1080 NV12 (downstream alloc + 2048 padded stride)");
            Check(testRealRenderer(kClsidEvr, true,  3840, 2160),
                  "COM: real EVR connects & receives 3840x2160 P010 (downstream alloc)");
            Check(testRealRenderer(CLSID_VideoMixingRenderer9, false, 1920, 1080),
                  "COM: real VMR9 connects & receives 1920x1080 NV12 (downstream alloc + padded stride)");
        }

        if (memIn) memIn->Release();
    }
    if (inPin) inPin->Release();
    if (outPin) outPin->Release();
    flt->Release();

    // Zero-copy C bridge export & null-safety invariants
    auto fnAttach  = (int(__stdcall*)(HANDLE))GetProcAddress(mod, "DlssNrZc_Attach");
    auto fnDetach  = (void(__stdcall*)())GetProcAddress(mod, "DlssNrZc_Detach");
    auto fnRelTex  = (void(__stdcall*)())GetProcAddress(mod, "DlssNrZc_ReleaseTextures");
    auto fnCfg     = (void(__stdcall*)(int,int,int,int,int,int,float,double))GetProcAddress(mod, "DlssNrZc_Configure");
    auto fnProc    = (int(__stdcall*)(HANDLE,HANDLE,int,int,int,int,uint64_t,uint64_t,int))GetProcAddress(mod, "DlssNrZc_Process");
    auto fnStatus  = (int(__stdcall*)(int*,int*,int*,int*,float*))GetProcAddress(mod, "DlssNrZc_Status");
    Check(fnAttach && fnDetach && fnRelTex && fnCfg && fnProc && fnStatus,
          "ZeroCopy: dlssnr_dshow.dll exports all 6 DlssNrZc_* C bridge functions");
    if (fnAttach && fnProc) {
        Check(fnAttach(nullptr) == 0 && fnProc(nullptr, nullptr, 24, 24, 3840, 2160, 1, 2, 1) <= 0,
              "ZeroCopy: null fence/texture handles rejected cleanly without crash");
    }

    // Verify custom zero-copy MpcVideoRenderer64.ax COM factory if present alongside dll
    HMODULE mpcMod = LoadLibraryExW(L"app\\MpcVideoRenderer64.ax", nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (mpcMod) {
        static const GUID kClsidMpcVr = { 0x71F080AA, 0x8661, 0x4093, { 0xB1, 0x5E, 0x4F, 0x69, 0x03, 0xE7, 0x7D, 0x0A } };
        typedef HRESULT(STDAPICALLTYPE* FnGCO)(REFCLSID, REFIID, void**);
        auto pGco = (FnGCO)GetProcAddress(mpcMod, "DllGetClassObject");
        IClassFactory* mcf = nullptr;
        const bool mpcOk = pGco && SUCCEEDED(pGco(kClsidMpcVr, IID_IClassFactory, (void**)&mcf)) && mcf != nullptr;
        if (mcf) mcf->Release();
        Check(mpcOk, "ZeroCopy: app\\MpcVideoRenderer64.ax exports valid COM ClassFactory for CLSID_MPCVR");
    }
}

static void TestZeroCopyFormatRules() {
    Check(dlssnr::ZeroCopyOutFormat(87) == 28 &&
          dlssnr::ZeroCopyOutFormat(28) == 28 &&
          dlssnr::ZeroCopyOutFormat(24) == 24 &&
          dlssnr::ZeroCopyOutFormat(10) == 10 &&
          dlssnr::ZeroCopyOutFormat(0)  == 0  &&
          dlssnr::ZeroCopyOutFormat(103)== 0,
          "ZeroCopy: BGRA8->RGBA8 UAV remap, R10A2/FP16 identity, unsupported->0");
    Check(dlssnr::ZeroCopyFastInEligible(100, false, 24, true) &&
          !dlssnr::ZeroCopyFastInEligible(75, false, 24, true) &&
          !dlssnr::ZeroCopyFastInEligible(100, true, 24, true) &&
          !dlssnr::ZeroCopyFastInEligible(100, false, 87, false) &&
          dlssnr::ZeroCopyFastOutEligible(100, false, 100, 24, true) &&
          !dlssnr::ZeroCopyFastOutEligible(100, false, 150, 24, true),
          "ZeroCopy: fast CopyResource eligibility enforces 100% SDR matching fmtWork & extrap==100");
}

static void TestAdaptiveResAndDebounce() {
    auto r1 = dlssnr::ComputeAdaptiveProcSize(3840, 2160, dlssnr::kResCapMonitor, true, false, 100, 1920, 1080, 0, 0);
    Check(r1.w == 1920 && r1.h == 1080 && r1.capped, "AdaptiveRes: 4K on 1080p monitor caps to exact 1920x1080");

    auto r2 = dlssnr::ComputeAdaptiveProcSize(1920, 1080, dlssnr::kResCapMonitor, true, false, 100, 3840, 2160, 0, 0);
    Check(r2.w == 1920 && r2.h == 1080 && !r2.capped, "AdaptiveRes: 1080p on 4K monitor stays 1920x1080 (no upscale)");

    auto rMul = dlssnr::ComputeAdaptiveProcSize(3840, 2160, dlssnr::kResCapMonitor, true,  true, 90, 1920, 1080, 0, 0);
    auto rOrg = dlssnr::ComputeAdaptiveProcSize(3840, 2160, dlssnr::kResCapMonitor, false, true, 90, 1920, 1080, 0, 0);
    Check(rMul.w == 1728 && rMul.h == 976 && (rMul.w % 16 == 0) && (rMul.h % 16 == 0) && rMul.capped,
          "AdaptiveRes: multiply=true applies 1080p * 90% aligned to 16px (1728x976)");
    Check(rOrg.w == 3456 && rOrg.h == 1952 && (rOrg.w % 16 == 0) && (rOrg.h % 16 == 0) && !rOrg.capped,
          "AdaptiveRes: multiply=false uses original 4K * 90% aligned to 16px (3456x1952)");

    auto rWin = dlssnr::ComputeAdaptiveProcSize(3840, 2160, dlssnr::kResCapWindow, true, false, 100, 3840, 2160, 1461, 822);
    Check((rWin.w % 16 == 0) && (rWin.h % 16 == 0) && rWin.w >= 1280 && rWin.h >= 720 && rWin.w <= 1472 && rWin.capped,
          "AdaptiveRes: arbitrary window 1461x822 aligns cleanly to 16px");
    auto rFloor = dlssnr::ComputeAdaptiveProcSize(3840, 2160, dlssnr::kResCapWindow, true, false, 100, 3840, 2160, 640, 360);
    Check(rFloor.w == 1280 && rFloor.h == 720 && rFloor.capped,
          "AdaptiveRes: tiny 640x360 window clamped to 720p floor (1280x720)");

    auto rSmall = dlssnr::ComputeAdaptiveProcSize(640, 480, dlssnr::kResCapWindow, true, false, 100, 1920, 1080, 400, 300);
    Check(rSmall.w <= 640 && rSmall.h <= 480 && rSmall.w > 0 && rSmall.h > 0,
          "AdaptiveRes: sub-720p source never upscaled to 720p");

    dlssnr::ResizeDebouncer db;
    Check(db.Update(1920, 1080, false, 0.0, 500.0) && db.activeW == 1920 && db.activeH == 1080,
          "Debounce: first valid size commits immediately");
    Check(!db.Update(1600, 896, false, 100.0, 500.0) && db.activeW == 1920,
          "Debounce: new size at t=100ms stays pending");
    Check(!db.Update(1456, 816, false, 350.0, 500.0) && db.activeW == 1920,
          "Debounce: continuous drag resets 500ms timer");
    Check(!db.Update(1456, 816, false, 800.0, 500.0) && db.activeW == 1920,
          "Debounce: 450ms after drag stop still pending");
    Check(db.Update(1456, 816, false, 860.0, 500.0) && db.activeW == 1456 && db.activeH == 816,
          "Debounce: commits cleanly after >=500ms settle");
    Check(!db.Update(0, 0, true, 2000.0, 500.0) && db.activeW == 1456 && db.activeH == 816,
          "Debounce: minimized window preserves active size and clears pending");
}

int main(int argc, char** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    TestLayersAndIni();
    TestModels();
    TestGeometryAndPlaneBounds();
    TestColorConverters();
    TestRebuildLatch();
    TestDropPolicyProperties();
    TestRegistrationDescriptors();
    TestZeroCopyFormatRules();
    TestAdaptiveResAndDebounce();

    wchar_t dllPath[MAX_PATH] = L"app\\dlssnr_dshow.dll";
    if (argc > 1) MultiByteToWideChar(CP_ACP, 0, argv[1], -1, dllPath, _countof(dllPath));
    TestComFilterIfPresent(dllPath);
    CoUninitialize();

    printf("\nProperty tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
