// ===========================================================================
// exp_antiflicker.cpp -- Phase-2 Optical Flow (Scheme A vs B) & Auto Scene-Cut
//                        Reset Benchmark
//
// Compares four motion-vector strategies head-to-head on real nvngx_dlssnr.dll:
//   - Baseline: MV = (0, 0)
//   - Scheme A: Built-in 4-level HLSL pyramid optical flow (zero dependencies)
//   - Scheme B: Hardware NVIDIA Optical Flow (nvofapi64.dll on RTX OFA)
//   - Oracle:   Exact constant MV = (-vx, -vy) (upper bound on pure pan)
//
// Across three scenarios:
//   1. Pure panning camera (+4, +2) + static HUD (against Oracle)
//   2. Complex multi-motion: panning BG (+4, +2) + counter-moving FG object
//      (-5, +1) + static HUD (0, 0) -- measures bgMcMAD, fgMcMAD, hudMAD, ms
//   3. Automatic scene-cut detection -> DLSSNR.Reset=1 without manual reset
//
// Build & run: tools\run_exp_antiflicker.bat
// ===========================================================================
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

#include "../src/dlssnr_engine.h"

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
    int i = (int)(v + 0.5);
    return (uint8_t)(i < 0 ? 0 : (i > 255 ? 255 : i));
}

static double SceneLuma(double wx, double wy, int sceneId) {
    if (sceneId == 0) {
        double base = 115.0 + 35.0 * sin(wx / 73.0) * cos(wy / 61.0);
        int tx = ((int)floor(wx / 48.0)) & 1;
        int ty = ((int)floor(wy / 48.0)) & 1;
        if (sin(wx / 220.0) > -0.2) {
            base += ((tx ^ ty) ? 28.0 : -28.0);
            base += 16.0 * sin((wx + wy) / 7.5);
        }
        return base;
    }
    return 52.0 + 18.0 * cos(wx / 90.0) + 12.0 * sin(wy / 55.0);
}

static const int kHudX0 = 120, kHudY0 = 100, kHudX1 = 420, kHudY1 = 190;

// Counter-moving foreground object geometry (moves by fgVx=-5, fgVy=+1 per frame).
static const int kFgW = 280, kFgH = 240;
static const int kFgStartX = 1180, kFgStartY = 340;
static const int kFgVx = -5, kFgVy = 1;

static void RenderFrame(std::vector<uint8_t>& y, std::vector<uint8_t>& uv,
                        std::vector<uint8_t>& cleanY,
                        int W, int H, int frameIdx, int vx, int vy,
                        int sceneId, int noiseAmp, bool drawHud, bool drawFgObj) {
    y.resize((size_t)W * H);
    cleanY.resize((size_t)W * H);
    uv.resize((size_t)W * (H / 2));

    const double ox = -(double)frameIdx * vx;
    const double oy = -(double)frameIdx * vy;
    const int fgX0 = kFgStartX + frameIdx * kFgVx;
    const int fgY0 = kFgStartY + frameIdx * kFgVy;
    const int fgX1 = fgX0 + kFgW;
    const int fgY1 = fgY0 + kFgH;

    uint32_t rng = 0x9E3779B9u ^ ((uint32_t)(frameIdx + 1) * 2654435761u) ^ ((uint32_t)sceneId * 97u);

    for (int py = 0; py < H; ++py) {
        for (int px = 0; px < W; ++px) {
            double val;
            bool inHud = drawHud && (px >= kHudX0 && px < kHudX1 && py >= kHudY0 && py < kHudY1);
            bool inFg  = !inHud && drawFgObj && (px >= fgX0 && px < fgX1 && py >= fgY0 && py < fgY1);
            if (inHud) {
                bool bar = (((px - kHudX0) % 16) < 6) && (((py - kHudY0) % 18) < 10);
                val = bar ? 225.0 : 32.0;
            } else if (inFg) {
                int lx = px - fgX0, ly = py - fgY0;
                val = 148.0 + 34.0 * sin(lx / 18.0) * cos(ly / 15.0)
                    + (((lx / 24 + ly / 24) & 1) ? 24.0 : -24.0);
            } else {
                val = SceneLuma(px + ox, py + oy, sceneId);
            }
            cleanY[(size_t)py * W + px] = ClampU8(val);

            if (!inHud && noiseAmp > 0) {
                rng = rng * 1664525u + 1013904223u;
                int n = (int)((rng >> 16) % (uint32_t)(2 * noiseAmp + 1)) - noiseAmp;
                val += n;
            }
            y[(size_t)py * W + px] = ClampU8(val);
        }
    }
    const int cw = W / 2, ch = H / 2;
    for (int cy = 0; cy < ch; ++cy) {
        for (int cx = 0; cx < cw; ++cx) {
            double wx = cx * 2 + ox, wy = cy * 2 + oy;
            int u = (sceneId == 0) ? (int)(128 + 18 * sin(wx / 110.0)) : 146;
            int v = (sceneId == 0) ? (int)(128 + 18 * cos(wy / 100.0)) : 112;
            uv[((size_t)cy * cw + cx) * 2 + 0] = ClampU8(u);
            uv[((size_t)cy * cw + cx) * 2 + 1] = ClampU8(v);
        }
    }
}

struct Metrics {
    double bgMcMad  = 0.0;
    double bgMcP95  = 0.0;
    double fgMcMad  = 0.0;
    double errClean = 0.0;
    double hudMad   = 0.0;
    double patchStd = 0.0;
    double msFrame  = 0.0;
};

static Metrics RunScenario(int W, int H, int vx, int vy, int nFrames, int warmFrames,
                           bool drawFgObj, const dlssnr::Options& opt,
                           const dlssnr::GuidanceProbe& probe) {
    dlssnr::SetOptions(opt);
    if (opt.flowMode == dlssnr::kFlowOff) dlssnr::SetGuidanceProbe(probe);

    // Pre-render frames so timing measures pure ProcessNv12 GPU+staging cost.
    std::vector<std::vector<uint8_t>> inYs(nFrames), inUVs(nFrames), cleanYs(nFrames);
    for (int f = 0; f < nFrames; ++f)
        RenderFrame(inYs[f], inUVs[f], cleanYs[f], W, H, f, vx, vy, 0, 14, true, drawFgObj);

    std::vector<uint8_t> outY((size_t)W * H), outUV((size_t)W * (H / 2)), prevOutY;
    std::vector<double> patchMeans, times;
    std::vector<int> hist(256, 0);
    long long histCount = 0;
    double sumBg = 0.0, sumFg = 0.0, sumErr = 0.0, sumHud = 0.0;
    int measured = 0;

    // Background ROI clear of HUD & foreground object
    const int mx0 = 500, my0 = 240, mx1 = 920, my1 = H - 180;

    for (int f = 0; f < nFrames; ++f) {
        auto t0 = std::chrono::steady_clock::now();
        if (!dlssnr::ProcessNv12(inYs[f].data(), W, inUVs[f].data(), W,
                                 outY.data(), W, outUV.data(), W, f == 0)) {
            printf("FAIL: ProcessNv12 at frame %d\n", f);
            return Metrics{};
        }
        double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();

        if (f >= warmFrames && !prevOutY.empty()) {
            times.push_back(ms);
            // 1. Background motion-compensated flicker
            double fBg = 0.0, fErr = 0.0;
            long long cnt = 0;
            for (int py = my0; py < my1; ++py) {
                for (int px = mx0; px < mx1; ++px) {
                    const int d = abs((int)outY[(size_t)py * W + px] -
                                      (int)prevOutY[(size_t)(py - vy) * W + (px - vx)]);
                    fBg += d;
                    ++hist[d];
                    ++histCount;
                    fErr += abs((int)outY[(size_t)py * W + px] -
                                (int)cleanYs[f][(size_t)py * W + px]);
                    ++cnt;
                }
            }
            sumBg  += fBg / (double)cnt;
            sumErr += fErr / (double)cnt;

            // 2. Counter-moving foreground object motion-compensated flicker
            if (drawFgObj) {
                const int fx0 = kFgStartX + f * kFgVx + 16;
                const int fy0 = kFgStartY + f * kFgVy + 16;
                const int fx1 = kFgStartX + f * kFgVx + kFgW - 16;
                const int fy1 = kFgStartY + f * kFgVy + kFgH - 16;
                double fFg = 0.0;
                long long fcnt = 0;
                for (int py = fy0; py < fy1; ++py) {
                    for (int px = fx0; px < fx1; ++px) {
                        fFg += abs((int)outY[(size_t)py * W + px] -
                                   (int)prevOutY[(size_t)(py - kFgVy) * W + (px - kFgVx)]);
                        ++fcnt;
                    }
                }
                sumFg += fFg / (double)fcnt;
            }

            // 3. Static HUD stability
            double fHud = 0.0;
            long long hcnt = 0;
            for (int py = kHudY0; py < kHudY1; ++py)
                for (int px = kHudX0; px < kHudX1; ++px) {
                    fHud += abs((int)outY[(size_t)py * W + px] -
                                (int)prevOutY[(size_t)py * W + px]);
                    ++hcnt;
                }
            sumHud += fHud / (double)hcnt;

            // 4. Tracked moving patch mean std (tone breathing)
            const int tx0 = 560 + f * vx, ty0 = 400 + f * vy;
            double psum = 0.0;
            for (int dy = 0; dy < 128; ++dy)
                for (int dx = 0; dx < 128; ++dx)
                    psum += outY[(size_t)(ty0 + dy) * W + (tx0 + dx)];
            patchMeans.push_back(psum / (128.0 * 128.0));
            ++measured;
        }
        prevOutY = outY;
    }

    Metrics m;
    if (measured > 0) {
        m.bgMcMad  = sumBg / measured;
        m.fgMcMad  = sumFg / measured;
        m.errClean = sumErr / measured;
        m.hudMad   = sumHud / measured;
    }
    long long acc = 0, target = (long long)(histCount * 0.95);
    for (int i = 0; i < 256; ++i) {
        acc += hist[i];
        if (acc >= target) { m.bgMcP95 = (double)i; break; }
    }
    if (!patchMeans.empty()) {
        double mean = 0.0;
        for (double v : patchMeans) mean += v;
        mean /= (double)patchMeans.size();
        double var = 0.0;
        for (double v : patchMeans) var += (v - mean) * (v - mean);
        m.patchStd = sqrt(var / (double)patchMeans.size());
    }
    if (!times.empty()) {
        std::sort(times.begin(), times.end());
        m.msFrame = times[times.size() / 2];
    }
    return m;
}

int main(int argc, char** argv) {
    // Unbuffered stdout/stderr: this benchmark deliberately crashes/aborts in some
    // experiments, and with the default block buffering every printf before the
    // crash is lost when stdout is a pipe or a redirected file.
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);

    const int W = 1920, H = 1080;
    const int VX = 4, VY = 2;
    const int N_FRAMES = 44;
    const int WARM = 16;

    std::wstring appDir = (argc > 1) ? Widen(argv[1]) : L"app";
    if (!dlssnr::Init(W, H, appDir.c_str(), "build\\exp_antiflicker.log")) {
        printf("FAIL: dlssnr::Init failed (see exp_antiflicker.log)\n");
        return 2;
    }
    wchar_t ver[32] = L"";
    dlssnr::DllVersion(ver, _countof(ver));
    printf("Phase-2 Optical Flow & Auto Scene-Cut Benchmark (%dx%d, DLL=%ls, model=%d)\n",
           W, H, ver[0] ? ver : L"?", dlssnr::ModelPreset());
    printf("NVOF hardware status: %s\n\n", dlssnr::NvofStatus());

    // Diagnostic hook: initialise NGX/NVOF and tear down again without ever
    // executing optical flow (isolates registration lifetime bugs from
    // execute-path bugs).
    char* initOnlyEnv = nullptr; size_t initOnlyLen = 0;
    if (_dupenv_s(&initOnlyEnv, &initOnlyLen, "DLSSNR_INIT_ONLY") == 0 && initOnlyEnv) {
        free(initOnlyEnv);
        printf("[diag] INIT_ONLY: skipping scenarios (init/teardown smoke test)\n");
        dlssnr::Shutdown();
        printf("[diag] INIT_ONLY: clean shutdown\n");
        return 0;
    }

    dlssnr::Options baseOpt;
    baseOpt.layerCount = 1;
    baseOpt.layers[0].style = 1;
    baseOpt.layers[0].intensity = 1.0f;
    baseOpt.layers[0].localTone = 1.0f;
    baseOpt.layers[0].localStruct = 1.0f;
    baseOpt.layers[0].skinStruct = 0.0f;
    baseOpt.layers[0].autoMask = 0;
    baseOpt.autoSceneReset = true;

    // Warm up GPU clocks for ~3 seconds so ms/frame comparisons are apples-to-apples.
    {
        std::vector<uint8_t> wy, wuv, wcl, oy((size_t)W * H), ouv((size_t)W * (H / 2));
        RenderFrame(wy, wuv, wcl, W, H, 0, VX, VY, 0, 14, true, false);
        dlssnr::SetOptions(baseOpt);
        auto tw = std::chrono::steady_clock::now();
        int wf = 0;
        while (std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - tw).count() < 3000.0) {
            dlssnr::ProcessNv12(wy.data(), W, wuv.data(), W, oy.data(), W, ouv.data(), W, wf == 0);
            ++wf;
        }
    }

    struct ModeCase { const char* name; int flowMode; dlssnr::GuidanceProbe probe; };
    ModeCase panCases[] = {
        { "1. Baseline (MV=0)",       dlssnr::kFlowOff,  {  0.0f,  0.0f, 1.0f, 1.0f, 0.0f, 1 } },
        { "2. Scheme A (HLSL flow)",  dlssnr::kFlowHlsl, {  0.0f,  0.0f, 1.0f, 1.0f, 0.0f, 1 } },
        { "3. Scheme B (NVOF hw)",    dlssnr::kFlowNvof, {  0.0f,  0.0f, 1.0f, 1.0f, 0.0f, 1 } },
        { "4. Oracle MV=(-4,-2) px",  dlssnr::kFlowOff,  { -4.0f, -2.0f, 1.0f, 1.0f, 0.0f, 1 } },
    };

    // ---- Scenario 1: Pure Pan + Static HUD ---------------------------------
    printf("=== Scenario 1: Pan (+4,+2) + Static HUD (lower is better) ===\n");
    printf("%-26s  %7s  %5s  %8s  %7s  %8s  %8s\n",
           "method", "mcMAD", "mcP95", "errClean", "hudMAD", "patchStd", "ms/frame");
    printf("--------------------------------------------------------------------------------\n");
    for (const auto& c : panCases) {
        if (c.flowMode == dlssnr::kFlowNvof && !dlssnr::NvofAvailable()) {
            printf("%-26s  [SKIPPED: %s]\n", c.name, dlssnr::NvofStatus());
            continue;
        }
        dlssnr::Options o = baseOpt;
        o.flowMode = c.flowMode;
        Metrics m = RunScenario(W, H, VX, VY, N_FRAMES, WARM, false, o, c.probe);
        printf("%-26s  %7.3f  %5.1f  %8.3f  %7.3f  %8.4f  %7.2f ms\n",
               c.name, m.bgMcMad, m.bgMcP95, m.errClean, m.hudMad, m.patchStd, m.msFrame);
    }

    // ---- Scenario 2: Multi-Motion (BG +4,+2 | FG -5,+1 | HUD 0,0) ----------
    printf("\n=== Scenario 2: Multi-Motion (BG +4,+2 | Counter-FG -5,+1 | HUD 0,0) ===\n");
    printf("%-26s  %7s  %7s  %7s  %8s  %8s\n",
           "method", "bgMAD", "fgMAD", "hudMAD", "errClean", "ms/frame");
    printf("-----------------------------------------------------------------------------\n");
    for (int i = 0; i < 3; ++i) {
        const auto& c = panCases[i];
        if (c.flowMode == dlssnr::kFlowNvof && !dlssnr::NvofAvailable()) {
            printf("%-26s  [SKIPPED: %s]\n", c.name, dlssnr::NvofStatus());
            continue;
        }
        dlssnr::Options o = baseOpt;
        o.flowMode = c.flowMode;
        Metrics m = RunScenario(W, H, VX, VY, N_FRAMES, WARM, true, o, c.probe);
        printf("%-26s  %7.3f  %7.3f  %7.3f  %8.3f  %7.2f ms\n",
               c.name, m.bgMcMad, m.fgMcMad, m.hudMad, m.errClean, m.msFrame);
    }

    // ---- Scenario 3: Automatic Scene-Cut Reset (NO manual reset on cut!) ---
    printf("\n=== Scenario 3: Auto Scene-Cut Reset (Scene 0 -> Scene 1 at frame 15, manual reset=0) ===\n");
    std::vector<uint8_t> inY, inUV, cleanY, outY((size_t)W * H), outUV((size_t)W * (H / 2));
    std::vector<uint8_t> refCutY((size_t)W * H);
    {
        dlssnr::Options o = baseOpt;
        o.flowMode = dlssnr::kFlowOff;
        dlssnr::SetOptions(o);
        dlssnr::SetGuidanceProbe({});
        for (int f = 5; f <= 15; ++f) {
            RenderFrame(inY, inUV, cleanY, W, H, f, VX, VY, 1, 14, false, false);
            dlssnr::ProcessNv12(inY.data(), W, inUV.data(), W, refCutY.data(), W, outUV.data(), W, f == 5);
        }
    }
    struct CutCase { const char* name; int flowMode; bool autoReset; };
    CutCase cutCases[] = {
        { "Baseline, autoReset=OFF", dlssnr::kFlowOff,  false },
        { "Baseline, autoReset=ON",  dlssnr::kFlowOff,  true  },
        { "Scheme A, autoReset=ON",  dlssnr::kFlowHlsl, true  },
        { "Scheme B, autoReset=ON",  dlssnr::kFlowNvof, true  },
    };
    for (const auto& cc : cutCases) {
        if (cc.flowMode == dlssnr::kFlowNvof && !dlssnr::NvofAvailable()) {
            printf("  %-26s  [SKIPPED]\n", cc.name);
            continue;
        }
        dlssnr::Options o = baseOpt;
        o.flowMode = cc.flowMode;
        o.autoSceneReset = cc.autoReset;
        dlssnr::SetOptions(o);
        if (cc.flowMode == dlssnr::kFlowOff) dlssnr::SetGuidanceProbe({});
        double cutMad = 0.0;
        float cutSad = 0.0f;
        bool cutTriggered = false;
        int falseCuts = 0;
        for (int f = 0; f <= 15; ++f) {
            const int sc = (f < 15) ? 0 : 1;
            RenderFrame(inY, inUV, cleanY, W, H, f, VX, VY, sc, 14, false, false);
            dlssnr::ProcessNv12(inY.data(), W, inUV.data(), W, outY.data(), W, outUV.data(), W, f == 0);
            if (f > 0 && f < 15 && dlssnr::LastSceneCut()) ++falseCuts;
            if (f == 15) {
                cutSad = dlssnr::LastSceneSad();
                cutTriggered = dlssnr::LastSceneCut();
                double s = 0.0;
                for (size_t i = 0; i < outY.size(); ++i) s += abs((int)outY[i] - (int)refCutY[i]);
                cutMad = s / (double)outY.size();
            }
        }
        printf("  %-26s  cutSAD=%5.1f  detected=%-3s  falseCuts=%d  cut[+0] MAD=%.3f\n",
               cc.name, cutSad, cutTriggered ? "YES" : "NO", falseCuts, cutMad);
    }

    dlssnr::Shutdown();
    return 0;
}

