// ===========================================================================
// verify_engine_paths.cpp -- freeze the engine's OUTPUT so a shader refactor can
//                            be checked byte-for-byte instead of by eye.
//
// For each configuration it pushes ONE deterministic synthetic frame through
// ProcessNv12 (reset=1, so no temporal history leaks between configurations) and
// prints an FNV-1a hash of the NV12 out plus mean|out-in|.
//
//   tools\run_verify_paths.bat            -> the hash table
//   tools\run_verify_paths.bat bench      -> median ms/frame, 1080p and 4K
//
// BASELINE (2026-12-09, before the pack/fusion refactor; all seven must keep
// matching after a change that claims to be behaviour-preserving):
//   native-reset             Y=ed8e3a84cb321fa1  UV=4af6c2432c49d295
//   native-reset-extrap180   Y=b9f32f933f3c5bf0  UV=a108469cef05a8e4
//   scale50-classic          Y=8324d677c648f5f6  UV=5121b401ad6f4e37
//   scale50-ratio            Y=c9a7bc0843ab32a7  UV=50dc1e1d6df15b9a
//   scale50-edge             Y=31aee167de93e1b2  UV=e7126de1b9ab6735
//   scale50-edge-extrap180   Y=8b7d4a2aa75d590d  UV=2595f4a78637921e
//   scale75-edge             Y=daf7b66d86c92f64  UV=2a208cbf9dc2dd43
// ===========================================================================
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <string>
#include <vector>
#include <algorithm>

#include "../src/dlssnr_engine.h"

static int W = 1920, H = 1080;   // mutable so --bench can also run 4K

static std::wstring Widen(const char* s) {
    if (!s || !s[0]) return std::wstring();
    const int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s, -1, &w[0], n);
    w.resize((size_t)n - 1);
    return w;
}

static inline uint8_t ClampU8(double v) {
    const int i = (int)(v + 0.5);
    return (uint8_t)(i < 0 ? 0 : (i > 255 ? 255 : i));
}

// Deterministic, noise-free, full-band content: gradients, hard edges and a fine
// checker. No RNG, so the same build always produces the same input.
static void MakeFrame(std::vector<uint8_t>& y, std::vector<uint8_t>& uv) {
    y.resize((size_t)W * H);
    uv.resize((size_t)W * (H / 2));
    for (int py = 0; py < H; ++py) {
        for (int px = 0; px < W; ++px) {
            double v = 100.0
                     + 22.0 * sin(px * 0.021 + 0.4)
                     + 18.0 * cos(py * 0.017 - 0.9)
                     + 10.0 * sin((px + py) * 0.05);
            if (((px / 64) + (py / 64)) & 1) v += 26.0;         // 64 px checker
            if (px > 700 && px < 760) v = 30.0;                 // hard black bar
            if (py > 500 && py < 512) v = 235.0;                // hard white bar
            if (px > 1500 && py > 800) v = 60.0 + (px % 2) * 150.0;  // 1-px stripes
            y[(size_t)py * W + px] = ClampU8(v);
        }
    }
    const int cw = W / 2, ch = H / 2;
    for (int cy = 0; cy < ch; ++cy)
        for (int cx = 0; cx < cw; ++cx) {
            uv[((size_t)cy * cw + cx) * 2 + 0] = ClampU8(128 + 40 * sin(cx / 90.0));
            uv[((size_t)cy * cw + cx) * 2 + 1] = ClampU8(128 + 40 * cos(cy / 70.0));
        }
}

// FNV-1a over the bytes: dependency-free and plenty to detect a single changed bit.
static uint64_t Hash(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

static double MeanAbsDiff(const uint8_t* a, const uint8_t* b, size_t n) {
    double s = 0.0;
    for (size_t i = 0; i < n; ++i) s += fabs((double)a[i] - (double)b[i]);
    return n ? s / (double)n : 0.0;
}

struct Cfg { const char* name; int scale; int ups; int extrap; bool flow; };

static double NowMs() {
    LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

// --bench: median ms/frame for one configuration, 40 frames, same synthetic frame.
static int Bench(const std::wstring& appDir, int scale, int ups) {
    std::vector<uint8_t> inY, inUV;
    MakeFrame(inY, inUV);
    std::vector<uint8_t> outY((size_t)W * H), outUV((size_t)W * (H / 2));
    dlssnr::Shutdown();
    if (!dlssnr::Init(W, H, appDir.c_str(), "build\\verify_engine_paths.log", scale, 0)) {
        printf("bench: INIT FAILED\n"); return 1;
    }
    dlssnr::Options o;
    o.layerCount = 1; o.layers[0].style = 1;
    o.layers[0].intensity = 1.0f; o.layers[0].localTone = 1.0f;
    o.layers[0].localStruct = 1.0f; o.layers[0].skinStruct = 0.0f;
    o.layers[0].autoMask = 0; o.autoSceneReset = false; o.procUps = ups; o.extrapPct = 100;
    dlssnr::SetOptions(o);
    // warm up (model load / clocks), then measure
    for (int i = 0; i < 8; ++i)
        dlssnr::ProcessNv12(inY.data(), W, inUV.data(), W, outY.data(), W, outUV.data(), W, i == 0);
    std::vector<double> t;
    for (int i = 0; i < 40; ++i) {
        const double t0 = NowMs();
        dlssnr::ProcessNv12(inY.data(), W, inUV.data(), W, outY.data(), W, outUV.data(), W, false);
        t.push_back(NowMs() - t0);
    }
    std::sort(t.begin(), t.end());
    printf("bench scale=%d%% ups=%d  median=%.3f ms  p10=%.3f  p90=%.3f  (%d frames)\n",
           dlssnr::ProcScalePercent(), ups, t[t.size() / 2], t[t.size() / 10],
           t[t.size() * 9 / 10], (int)t.size());
    dlssnr::Shutdown();
    return 0;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::wstring appDir = (argc > 1) ? Widen(argv[1]) : L"app";
    const char* label = (argc > 2) ? argv[2] : "run";
    if (argc > 2 && strcmp(argv[2], "bench") == 0) {
        int rc = 0;
        rc |= Bench(appDir, 100, 0);
        rc |= Bench(appDir, 50, 2);
        rc |= Bench(appDir, 50, 0);    // classic: the only path the sampler changes
        W = 3840; H = 2160;            // and again at 4K
        rc |= Bench(appDir, 100, 0);
        rc |= Bench(appDir, 50, 2);
        rc |= Bench(appDir, 50, 0);
        return rc;
    }

    std::vector<uint8_t> inY, inUV;
    MakeFrame(inY, inUV);
    std::vector<uint8_t> outY((size_t)W * H), outUV((size_t)W * (H / 2));

    const Cfg cfgs[] = {
        { "native-reset",             100, 0, 100, false },
        { "native-reset-extrap180",   100, 0, 180, false },
        { "scale50-classic",           50, 0, 100, false },
        { "scale50-ratio",             50, 1, 100, false },
        { "scale50-edge",              50, 2, 100, false },
        { "scale50-edge-extrap180",    50, 2, 180, false },
        { "scale75-edge",              75, 2, 100, false },
    };

    printf("== verify_paths %s ==\n", label);
    for (const Cfg& c : cfgs) {
        dlssnr::Shutdown();
        if (!dlssnr::Init(W, H, appDir.c_str(), "build\\verify_engine_paths.log", c.scale, 0)) {
            printf("%-26s INIT FAILED\n", c.name);
            continue;
        }
        dlssnr::Options o;
        o.layerCount = 1;
        o.layers[0].style = 1;
        o.layers[0].intensity = 1.0f;
        o.layers[0].localTone = 1.0f;
        o.layers[0].localStruct = 1.0f;
        o.layers[0].skinStruct = 0.0f;
        o.layers[0].autoMask = 0;
        o.autoSceneReset = false;
        o.procUps = c.ups;
        o.extrapPct = c.extrap;
        o.flowMode = c.flow ? dlssnr::kFlowHlsl : dlssnr::kFlowOff;
        dlssnr::SetOptions(o);

        if (!dlssnr::ProcessNv12(inY.data(), W, inUV.data(), W,
                                 outY.data(), W, outUV.data(), W, true)) {
            printf("%-26s PROCESS FAILED\n", c.name);
            continue;
        }
        const uint64_t hy = Hash(outY.data(), outY.size());
        const uint64_t huv = Hash(outUV.data(), outUV.size());
        const double dY = MeanAbsDiff(outY.data(), inY.data(), outY.size());
        printf("%-26s applied=%3d%%  Y=%016llx  UV=%016llx  meanAbsDiffY=%6.3f\n",
               c.name, dlssnr::ProcScalePercent(),
               (unsigned long long)hy, (unsigned long long)huv, dY);
    }
    dlssnr::Shutdown();
    return 0;
}
