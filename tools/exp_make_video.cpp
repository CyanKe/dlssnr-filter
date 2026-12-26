// ===========================================================================
// exp_make_video.cpp -- turns the four motion-vector strategies into watchable
//                       comparison clips instead of numbers.
//
// The SAME synthetic scene is pushed through the real nvngx_dlssnr.dll chain
// once per strategy (a full pass each, because every strategy owns its own
// temporal history):
//
//   1. Baseline  MV = (0,0)              (guidance probe)
//   2. Scheme A  HLSL pyramid flow
//   3. Scheme B  hardware NVOF
//   4. Oracle    MV = (-4,-2)            (constant probe: upper bound on pure pan)
//
// Scene: textured camera pan (+4,+2 px/frame) + a completely STATIC greyscale HUD
// with 1-pixel detail + a counter-moving foreground object (-5,+1) + per-frame
// noise and a slow luminance "pull". Wrong motion vectors show up as shimmer on
// the parts that should be rock steady.
//
// Two clips are written, both 2x2 grids so all four results sit in one video:
//
//   cmp_flow_grid.mp4      full frame per tile (960x540), downscaled 2:1
//   cmp_flow_hud_zoom.mp4  the static HUD ROI at exactly 3:1 (960x270 tiles) --
//                          this is where a wrong motion vector is obvious
//
// Build & run: tools\run_exp_video.bat
// ===========================================================================
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>
#include <math.h>
#include <string>
#include <vector>
#include <algorithm>

#include "../src/dlssnr_engine.h"

// ---- scene geometry --------------------------------------------------------
static const int W = 1920, H = 1080;
static const int FPS      = 25;
static const int N_FRAMES = 160;           // 6.4 s of footage
static const int VX = 4, VY = 2;           // camera pan, px per frame

static const int HUD_X0 = 120, HUD_Y0 = 100, HUD_X1 = 420, HUD_Y1 = 190;
static const int HUD_W  = HUD_X1 - HUD_X0;      // 300
static const int HUD_H  = HUD_Y1 - HUD_Y0;      //  90

static const int FG_W = 280, FG_H = 240;
static const int FG_X0 = 1180, FG_Y0 = 340;
static const int FG_VX = -5, FG_VY = 1;

// Tile sizes: the full-frame tile is a 2:1 downscale, the zoom tile is the HUD
// ROI at exactly 3:1 (900x270 inside a 960-wide tile).
static const int DW = 960, DH = 540;
static const int ZW = 960, ZH = 270;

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

// ---- scene -----------------------------------------------------------------
static void RenderFrame(std::vector<uint8_t>& y, std::vector<uint8_t>& uv, int f) {
    const double ox = -(double)f * VX, oy = -(double)f * VY;
    const double breathe = 1.0 + 0.025 * sin(f * 0.28);

    y.resize((size_t)W * H);
    uv.resize((size_t)W * (H / 2));

    const int fgX0 = FG_X0 + f * FG_VX, fgY0 = FG_Y0 + f * FG_VY;
    const int fgX1 = fgX0 + FG_W,       fgY1 = fgY0 + FG_H;

    uint32_t rng = 0x9E3779B9u ^ ((uint32_t)(f + 1) * 2654435761u);

    for (int py = 0; py < H; ++py) {
        for (int px = 0; px < W; ++px) {
            const double wx = px + ox, wy = py + oy;
            // Deliberately moire-free: soft shading + hard edges (panning bands and a
            // solid block) + per-frame grain. Hard edges are what a wrong motion
            // vector smears, and the grain is what the denoiser has to clean up.
            const double ph = wx - 240.0 * floor(wx / 240.0);
            double val = (90.0
                        + 24.0 * sin(wx * 0.028 + 0.4)
                        + 16.0 * cos(wy * 0.037 - 0.9)
                        + 12.0 * (double)py / (double)H
                        + (ph < 26.0 ? 16.0 : 0.0)) * breathe;

            // Screen-static test pattern: a thin border and a small logo block. They
            // never move, so anything that crawls there is temporal instability.
            const bool border = (px < 3 || px >= W - 3 || py < 3 || py >= H - 3);
            const bool logo   = (px >= 1600 && px < 1760 && py >= 60 && py < 140);
            const bool inHud = (px >= HUD_X0 && px < HUD_X1 && py >= HUD_Y0 && py < HUD_Y1);
            const bool inFg  = !inHud && px >= fgX0 && px < fgX1 && py >= fgY0 && py < fgY1;

            const bool block = (wx > 1300.0 && wx < 1750.0 && wy > 620.0 && wy < 980.0);
            if (border) { val = 214.0; }
            else if (block) { val = 122.0; }
            else if (logo) {
                const int lx = px - 1600, ly = py - 60;
                val = (((lx / 8 + ly / 8) & 1) ? 196.0 : 40.0);
            }

            if (inHud) {
                const int lx = px - HUD_X0, ly = py - HUD_Y0;
                const bool border   = (lx < 2 || lx >= HUD_W - 2 || ly < 2 || ly >= HUD_H - 2);
                const bool hairline = (ly == 8 && (lx & 1));       // 1-pixel alternate
                const int  barH     = 40 + (int)(22.0 * sin(lx * 0.09) + 12.0 * cos(lx * 0.31));
                const bool bar      = (ly > HUD_H - 6 - barH);
                val = border ? 205.0 : (hairline ? 236.0 : (bar ? 186.0 : 22.0));
            } else if (inFg) {
                const int lx = px - fgX0, ly = py - fgY0;
                val = 132.0 + 34.0 * sin(lx / 9.0) * cos(ly / 8.0)
                    + (((lx / 16 + ly / 16) & 1) ? 18.0 : -18.0);
            }

            if (!inHud && !border && !logo) {
                rng = rng * 1664525u + 1013904223u;
                val += (double)((int)((rng >> 16) % 21u) - 10);
            }
            y[(size_t)py * W + px] = ClampU8(val);
        }
    }

    const int cw = W / 2, ch = H / 2;
    for (int cy = 0; cy < ch; ++cy) {
        for (int cx = 0; cx < cw; ++cx) {
            const double wx = cx * 2 + ox, wy = cy * 2 + oy;
            // The overlay is a pure greyscale UI element: neutral chroma there so
            // the zoom clip shows luminance shimmer and nothing else.
            const int px0 = cx * 2, py0 = cy * 2;
            const bool inHud = (px0 >= HUD_X0 && px0 + 1 < HUD_X1 &&
                                py0 >= HUD_Y0 && py0 + 1 < HUD_Y1) ||
                               (px0 >= 1600 && px0 + 1 < 1760 && py0 >= 60 && py0 + 1 < 140);
            uv[((size_t)cy * cw + cx) * 2 + 0] = inHud ? 128 : ClampU8(128 + 14 * sin(wx / 210.0));
            uv[((size_t)cy * cw + cx) * 2 + 1] = inHud ? 128 : ClampU8(128 + 14 * cos(wy / 190.0));
        }
    }
}

// ---- a tile of video -------------------------------------------------------
struct Plane {
    int w = 0, h = 0;
    std::vector<uint8_t> Y, U, V;
    void Init(int cw, int chh) {
        w = cw; h = chh;
        Y.assign((size_t)w * h, 16);
        U.assign((size_t)(w / 2) * (h / 2), 128);
        V.assign((size_t)(w / 2) * (h / 2), 128);
    }
    void Clear() {
        std::fill(Y.begin(), Y.end(), (uint8_t)16);
        std::fill(U.begin(), U.end(), (uint8_t)128);
        std::fill(V.begin(), V.end(), (uint8_t)128);
    }
};

// Full frame -> tile by 2:1 box averaging (luma and chroma).
static void FillDown2(Plane& t, const std::vector<uint8_t>& sy, const std::vector<uint8_t>& suv) {
    for (int dy = 0; dy < t.h; ++dy)
        for (int dx = 0; dx < t.w; ++dx) {
            const int s = (dy * 2) * W + dx * 2;
            const int v = sy[(size_t)s] + sy[(size_t)s + 1] +
                          sy[(size_t)s + W] + sy[(size_t)s + W + 1];
            t.Y[(size_t)dy * t.w + dx] = (uint8_t)((v + 2) >> 2);
        }
    const int cw2 = t.w / 2, ch2 = t.h / 2;
    for (int dy = 0; dy < ch2; ++dy)
        for (int dx = 0; dx < cw2; ++dx) {
            const int s = ((dy * 2) * cw2 * 2 + dx * 2) * 2;
            const int u = suv[(size_t)s] + suv[(size_t)s + 2] +
                          suv[(size_t)s + (size_t)cw2 * 4] + suv[(size_t)s + (size_t)cw2 * 4 + 2];
            const int vv = suv[(size_t)s + 1] + suv[(size_t)s + 3] +
                           suv[(size_t)s + (size_t)cw2 * 4 + 1] + suv[(size_t)s + (size_t)cw2 * 4 + 3];
            const size_t o = (size_t)dy * cw2 + dx;
            t.U[o] = (uint8_t)((u + 2) >> 2);
            t.V[o] = (uint8_t)((vv + 2) >> 2);
        }
}

// A luma ROI at 3:1 nearest, centred horizontally in the tile.
static void FillRoi3(Plane& t, const std::vector<uint8_t>& sy, const std::vector<uint8_t>& suv,
                     int roiX, int roiY, int roiW, int roiH) {
    const int ow = roiW * 3, oh = roiH * 3;
    const int ox = (t.w - ow) / 2, oy = (t.h - oh) / 2;
    for (int dy = 0; dy < oh; ++dy) {
        const int srow = roiY + dy / 3;
        for (int dx = 0; dx < ow; ++dx) {
            const int sx = roiX + dx / 3;
            t.Y[(size_t)(oy + dy) * t.w + (ox + dx)] = sy[(size_t)srow * W + sx];
        }
    }
    const int cw2 = roiW / 2, ch2 = roiH / 2;
    const int cOx = ox / 2, cOy = oy / 2;
    for (int dy = 0; dy < ch2 * 3; ++dy) {
        const int srow = roiY / 2 + dy / 3;
        for (int dx = 0; dx < cw2 * 3; ++dx) {
            const int sx = roiX / 2 + dx / 3;
            const size_t s = ((size_t)srow * (W / 2) + sx) * 2;
            const size_t o = (size_t)(cOy + dy) * (t.w / 2) + (cOx + dx);
            t.U[o] = suv[s];
            t.V[o] = suv[s + 1];
        }
    }
}

// Temporal difference of the HUD ROI, amplified: this is the flicker metric drawn
// as a picture -- black means "rock steady", crawling bright edges mean shimmer.
static void FillRoiDiff3(Plane& t, const std::vector<uint8_t>& cur,
                         const std::vector<uint8_t>& prev,
                         int roiX, int roiY, int roiW, int roiH, int gain) {
    const int ow = roiW * 3, oh = roiH * 3;
    const int ox = (t.w - ow) / 2, oy = (t.h - oh) / 2;
    for (int dy = 0; dy < oh; ++dy) {
        const int srow = roiY + dy / 3;
        for (int dx = 0; dx < ow; ++dx) {
            const int sx = roiX + dx / 3;
            const size_t s = (size_t)srow * W + sx;
            int d = std::abs((int)cur[s] - (int)prev[s]) * gain;
            if (d > 255) d = 255;
            // Keep a dim copy of the picture underneath, so the eye can tell WHERE
            // the shimmer is; the amplified difference is added on top of it.
            int v = (int)(cur[s] * 0.30) + d;
            if (v > 255) v = 255;
            t.Y[(size_t)(oy + dy) * t.w + (ox + dx)] = (uint8_t)v;
        }
    }
}

// ---- GDI label burn-in -----------------------------------------------------
static HDC g_screen = nullptr;

static void DrawLabel(Plane& t, int x0, int y0, const wchar_t* text, int px) {
    if (!g_screen) g_screen = GetDC(nullptr);
    const int bw = 760, bh = 96;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = bw;
    bi.bmiHeader.biHeight      = -bh;          // top-down
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(g_screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) return;
    HDC dc = CreateCompatibleDC(g_screen);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    memset(bits, 0, (size_t)bw * bh * 4);
    HFONT font = CreateFontW(-px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT rc = { 4, 4, bw - 4, bh - 4 };
    DrawTextW(dc, text, -1, &rc, DT_LEFT | DT_SINGLELINE);
    SIZE sz{};
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
    SelectObject(dc, oldFont);
    DeleteObject(font);

    const int boxW = std::min<int>((int)sz.cx + 22, t.w - x0 - 2);
    const int boxH = std::min<int>(px + 14, t.h - y0 - 2);
    for (int py = 0; py < boxH; ++py)
        for (int pxx = 0; pxx < boxW; ++pxx)
            t.Y[(size_t)(y0 + py) * t.w + (x0 + pxx)] =
                (uint8_t)(t.Y[(size_t)(y0 + py) * t.w + (x0 + pxx)] * 0.30);

    const uint32_t* src = (const uint32_t*)bits;
    for (int py = 0; py < boxH; ++py) {
        for (int pxx = 0; pxx < boxW; ++pxx) {
            const uint32_t v = src[(size_t)py * bw + pxx];
            const int lum = (int)(((v >> 16) & 0xFF) * 0.30 + ((v >> 8) & 0xFF) * 0.60 +
                                  (v & 0xFF) * 0.10);
            if (lum <= 8) continue;
            uint8_t& dst = t.Y[(size_t)(y0 + py) * t.w + (x0 + pxx)];
            const double a = lum / 255.0;
            dst = (uint8_t)(dst * (1.0 - a) + 246.0 * a);
        }
    }
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

// ---- Y4M writer ------------------------------------------------------------
static FILE* OpenY4M(const char* path, int w, int h) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f) return nullptr;
    fprintf(f, "YUV4MPEG2 W%d H%d F%d:1 Ip A1:1 C420mpeg2\n", w, h, FPS);
    return f;
}

static void WriteY4M(FILE* f, const Plane& t) {
    fputs("FRAME\n", f);
    fwrite(t.Y.data(), 1, t.Y.size(), f);
    fwrite(t.U.data(), 1, t.U.size(), f);
    fwrite(t.V.data(), 1, t.V.size(), f);
}

// ---- main ------------------------------------------------------------------
struct ModeCase {
    const wchar_t*        label;
    int                   flowMode;
    dlssnr::GuidanceProbe probe;
};

static int Encode(const char* ffmpeg, const char* outDir, const char* prefix,
                  const char* outName) {
    char in[4][512], out[512];
    for (int i = 0; i < 4; ++i)
        _snprintf_s(in[i], sizeof(in[i]), _TRUNCATE, "%s\\%s%d.y4m", outDir, prefix, i);
    _snprintf_s(out, sizeof(out), _TRUNCATE, "%s\\%s", outDir, outName);

    const char* graph =
        "[0:v][1:v]hstack=inputs=2[t];[2:v][3:v]hstack=inputs=2[b];"
        "[t][b]vstack=inputs=2[v]";
    const char* argv[] = {
        ffmpeg, "-y", "-hide_banner", "-loglevel", "error",
        "-i", in[0], "-i", in[1], "-i", in[2], "-i", in[3],
        "-filter_complex", graph,
        "-map", "[v]",
        "-c:v", "libx264", "-preset", "medium", "-crf", "18",
        "-pix_fmt", "yuv420p", "-g", "50", "-movflags", "+faststart",
        out, nullptr
    };
    printf("  encoding %s ...\n", outName);
    // _spawnvp, not system(): the filter graph must reach ffmpeg verbatim, and
    // cmd.exe would try to reinterpret the quotes around the graph.
    const intptr_t rc = _spawnvp(_P_WAIT, ffmpeg, argv);
    if (rc != 0) {
        printf("FAIL: ffmpeg exited with %d\n", (int)rc);
        return 1;
    }
    for (int i = 0; i < 4; ++i) remove(in[i]);
    return 0;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);

    std::wstring appDir = (argc > 1) ? Widen(argv[1]) : L"app";
    const char* outDir  = (argc > 2) ? argv[2] : "out";
    const char* ffmpeg  = (argc > 3) ? argv[3] : "ffmpeg";
    CreateDirectoryA(outDir, nullptr);

    char logPath[512];
    _snprintf_s(logPath, sizeof(logPath), _TRUNCATE, "%s\\exp_make_video.log", outDir);
    if (!dlssnr::Init(W, H, appDir.c_str(), logPath)) {
        printf("FAIL: dlssnr::Init failed (see %s)\n", logPath);
        return 2;
    }
    if (!dlssnr::NvofAvailable()) {
        printf("FAIL: hardware NVOF unavailable: %s\n", dlssnr::NvofStatus());
        dlssnr::Shutdown();
        return 3;
    }

    wchar_t ver[32] = L"";
    dlssnr::DllVersion(ver, _countof(ver));
    printf("Rendering %d frames @ %d fps, DLL=%ls\nNVOF: %s\n",
           N_FRAMES, FPS, ver[0] ? ver : L"?", dlssnr::NvofStatus());

    ModeCase cases[4] = {
        { L"1. Baseline  MV=(0,0)",          dlssnr::kFlowOff,  {  0.0f,  0.0f, 1.0f, 1.0f, 0.0f, 1 } },
        { L"2. Scheme A  HLSL \u5149\u6D41", dlssnr::kFlowHlsl, {  0.0f,  0.0f, 1.0f, 1.0f, 0.0f, 1 } },
        { L"3. Scheme B  NVOF \u786C\u4EF6", dlssnr::kFlowNvof, {  0.0f,  0.0f, 1.0f, 1.0f, 0.0f, 1 } },
        { L"4. Oracle  MV=(-4,-2)",          dlssnr::kFlowOff,  { -4.0f, -2.0f, 1.0f, 1.0f, 0.0f, 1 } },
    };

    dlssnr::Options opt;
    opt.layerCount            = 1;
    opt.layers[0].style       = 1;
    opt.layers[0].intensity   = 1.0f;
    opt.layers[0].localTone   = 1.0f;
    opt.layers[0].localStruct = 1.0f;
    opt.layers[0].skinStruct  = 0.0f;
    opt.layers[0].autoMask    = 0;
    opt.autoSceneReset        = true;

    std::vector<uint8_t> inY, inUV, outY((size_t)W * H), outUV((size_t)W * (H / 2));
    std::vector<uint8_t> prevOutY((size_t)W * H, 0);
    Plane tileDown, tileZoom, tileFlick;
    tileDown.Init(DW, DH);
    tileZoom.Init(ZW, ZH);
    tileFlick.Init(ZW, ZH);

    for (int m = 0; m < 4; ++m) {
        char downPath[512], zoomPath[512], flickPath[512];
        _snprintf_s(downPath, sizeof(downPath), _TRUNCATE, "%s\\tile%d.y4m", outDir, m);
        _snprintf_s(zoomPath, sizeof(zoomPath), _TRUNCATE, "%s\\zoom%d.y4m", outDir, m);
        _snprintf_s(flickPath, sizeof(flickPath), _TRUNCATE, "%s\\flick%d.y4m", outDir, m);
        FILE* fd = OpenY4M(downPath, DW, DH);
        FILE* fz = OpenY4M(zoomPath, ZW, ZH);
        FILE* ff = OpenY4M(flickPath, ZW, ZH);
        if (!fd || !fz || !ff) {
            printf("FAIL: cannot create the y4m tiles in %s\n", outDir);
            return 4;
        }

        dlssnr::Options o = opt;
        o.flowMode = cases[m].flowMode;
        dlssnr::SetOptions(o);
        if (o.flowMode == dlssnr::kFlowOff) dlssnr::SetGuidanceProbe(cases[m].probe);

        printf("  [%d/4] flowMode=%d\n", m + 1, cases[m].flowMode);
        for (int f = 0; f < N_FRAMES; ++f) {
            RenderFrame(inY, inUV, f);
            if (!dlssnr::ProcessNv12(inY.data(), W, inUV.data(), W,
                                     outY.data(), W, outUV.data(), W, f == 0)) {
                printf("FAIL: ProcessNv12 frame %d mode %d\n", f, m);
                return 5;
            }
            tileDown.Clear();
            tileZoom.Clear();
            tileFlick.Clear();
            FillDown2(tileDown, outY, outUV);
            FillRoi3(tileZoom, outY, outUV, HUD_X0, HUD_Y0, HUD_W, HUD_H);
            if (f > 0) FillRoiDiff3(tileFlick, outY, prevOutY, HUD_X0, HUD_Y0, HUD_W, HUD_H, 20);
            DrawLabel(tileDown, 16, 14, cases[m].label, 30);
            DrawLabel(tileZoom, 16, 10, cases[m].label, 28);
            DrawLabel(tileFlick, 16, 10, cases[m].label, 28);
            DrawLabel(tileFlick, 16, ZH - 42, L"\u0394Y = |out(t) - out(t-1)| x20", 20);
            WriteY4M(fd, tileDown);
            WriteY4M(fz, tileZoom);
            WriteY4M(ff, tileFlick);
            prevOutY = outY;
        }
        fclose(fd);
        fclose(fz);
        fclose(ff);
    }

    dlssnr::Shutdown();

    int rc = 0;
    rc |= Encode(ffmpeg, outDir, "tile",  "cmp_flow_grid.mp4");
    rc |= Encode(ffmpeg, outDir, "zoom",  "cmp_flow_hud_zoom.mp4");
    rc |= Encode(ffmpeg, outDir, "flick", "cmp_flow_flicker.mp4");
    if (rc == 0)
        printf("done:\n  %s\\cmp_flow_grid.mp4\n  %s\\cmp_flow_hud_zoom.mp4\n"
               "  %s\\cmp_flow_flicker.mp4\n", outDir, outDir, outDir);
    return rc;
}
