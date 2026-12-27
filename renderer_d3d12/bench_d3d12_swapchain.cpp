// bench_d3d12_swapchain.cpp -- Phase 0 gate for Plan B.
//
// This is an independent, single-device D3D12 benchmark.  It deliberately
// includes the existing engine translation unit so that it exercises the
// exact same ID3D12Device / direct queue, conversion PSOs and NGX feature as
// dlssnr_dshow.dll.  No DirectShow/VFW code is involved.
//
// Path per simulated 60 Hz frame:
//   CPU -> upload heap -> CopyTextureRegion -> nv12_to_rgba -> NGX DLSSNR
//       -> CopyResource -> IDXGISwapChain3 back buffer -> Present(1, 0)
//
// Exit codes: 0 gate passed, 2 gate failed, 3 setup/runtime error.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <shellapi.h>
#include <avrt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <string>
#include <vector>
#include <algorithm>

#include "../src/dlssnr_engine.cpp"

using Microsoft::WRL::ComPtr;

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "avrt.lib")

static constexpr int kSwapBuffers = 4;
static constexpr int kTsPerFrame = 5;
// Match SubmitFrame's two in-flight NGX frames.  Four immediately-recorded
// generations made NGX raise inside EvaluateFeature on frame 3.
static constexpr int kSlots = dlssnr::kPipeSlots;

struct Config {
    int    width = 3840;
    int    height = 2160;
    int    seconds = 180;
    int    warmupSec = 15;       // excludes a one-time ~10s post-start stall
    int    targetFps = 60;
    int    maxLatency = 3;
    double periodGateMs = 16.70;
    double residualGateMs = 1.20;
    double lateFactor = 1.5;
    bool   p010 = false;
    bool   fullscreen = false;   // MUST be requested explicitly; default is windowed
    bool   invisible = false;    // hidden-window diagnostics: no desktop takeover
    int    windowW = 0, windowH = 0;
    bool   uncapped = false;
    bool   noGate = false;
    bool   debug = false;
    bool   prime = false;
    bool   verbose = false;
    bool   mmcss = false;
    bool   quiet = false;        // suppress periodic progress prints only
    bool   correctedGate = false; // user-approved: residual is an uncapped throughput criterion
    std::wstring csvPrefix;
    std::wstring engineLog;
    std::wstring engineDir;
};

struct FrameMetric {
    double startMs = 0.0;
    double periodMs = 0.0;
    double waitableMs = 0.0;
    double waitSlotMs = 0.0;
    double uploadMs = 0.0;
    double recordMs = 0.0;
    double evalCpuMs = 0.0;
    unsigned long long evalThreadCycles = 0;
    double presentMs = 0.0;
    double loopMs = 0.0;
    double dmaMs = 0.0;
    double convertMs = 0.0;
    double ngxMs = 0.0;
    double presentPassMs = 0.0;
    double gpuHwMs = 0.0;
    double gpuPreMs = 0.0;
    bool   gpuValid = false;
    bool   ok = true;
    bool   late = false;
    bool   overBudget = false;
};

struct WindowStats {
    int    firstFrame = 0;
    int    frames = 0;
    double period = 0.0, fps = 0.0;
    double dma = 0.0, convert = 0.0, pre = 0.0, ngx = 0.0, pass = 0.0, gpuHw = 0.0;
    double residual = 0.0;
    double upload = 0.0, record = 0.0, evalCpu = 0.0, evalThreadCycles = 0.0, present = 0.0;
    double waitable = 0.0, waitSlot = 0.0, sched = 0.0;
    double maxFramePeriod = 0.0;
    int    lateDrops = 0;
    int    overBudget = 0;
};

static Config C;
static HWND g_hwnd = nullptr;
static bool g_quit = false;
static FILE* g_console = nullptr;

static double QpcMs() {
    static LARGE_INTEGER freq = {};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
}

static void Print(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fflush(stdout);
}

static LRESULT CALLBACK BenchWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CLOSE:
        g_quit = true;
        return 0;
    case WM_DESTROY:
        g_quit = true;
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) g_quit = true;
        return 0;
    case WM_SETCURSOR:
        SetCursor(nullptr);
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static bool WideToUtf8(const std::wstring& in, std::string& out) {
    int n = WideCharToMultiByte(CP_UTF8, 0, in.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return false;
    out.resize((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, in.c_str(), -1, &out[0], n, nullptr, nullptr);
    out.pop_back();
    return true;
}

static std::wstring ExeDir() {
    wchar_t p[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
    if (!n || n >= MAX_PATH) return L".";
    wchar_t* slash = wcsrchr(p, L'\\');
    if (slash) *slash = L'\0';
    return p;
}

static std::wstring JoinPath(const std::wstring& a, const wchar_t* b) {
    if (!a.empty() && (a.back() == L'\\' || a.back() == L'/')) return a + b;
    return a + L"\\" + b;
}

static bool ParseInt(const wchar_t* s, int& out) {
    if (!s || !*s) return false;
    wchar_t* end = nullptr;
    long v = wcstol(s, &end, 10);
    if (!end || *end) return false;
    out = (int)v;
    return true;
}

static void Usage() {
    Print("bench_d3d12_swapchain [options]\n"
          "  --nv12 | --p010        input/output format (default NV12)\n"
          "  --seconds N            measured frames = N * target-fps (default 180)\n"
          "  --warmup N             warmup seconds (default 15; hides one-time ~10s stall)\n"
          "  --latency N            SetMaximumFrameLatency (default 3)\n"
          "  --target-fps N         target refresh/fps gate (default 60)\n"
          "  --windowed             bordered window (default; no desktop takeover)\n"
          "  --fullscreen           borderless topmost fullscreen (requires explicit opt-in)\n"
          "  --window-size WxH      outer window size in windowed mode (e.g. 640x360)\n"
          "  --invisible            keep the diagnostic window hidden (never for the gate)\n"
          "  --uncapped             Present(0, ALLOW_TEARING) throughput diagnostic, not the 60 Hz gate\n"
          "  --no-gate              report measurements without returning exit 2 on gate failure\n"
          "  --csv PREFIX           output prefix for .frames.csv/.windows.csv/.summary.txt\n"
          "  --engine-dir DIR       directory holding nvngx_dlssnr.dll (default ..\\app beside exe)\n"
          "  --engine-log FILE      engine diagnostic log path\n"
          "  --period-gate MS       default 16.70\n"
          "  --residual-gate MS     default 1.20\n"
          "  --late-factor F        late-drop threshold = F * (1000/target-fps), default 1.5\n"
          "  --debug                request the D3D12 debug layer when available\n"
          "  --verbose              print first-frame NGX trace details\n"
          "  --mmcss                use MMCSS 'Games' critical scheduling on the render thread\n"
          "  --quiet                suppress periodic progress prints (spike diagnosis)\n"
          "  --corrected-gate       user-approved lock gate: omit literal period-gpu_hw; residual is from uncapped\n"
          "  --help\n");
}

static bool ParseArgs(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        auto need = [&](const wchar_t* name) -> const wchar_t* {
            if (i + 1 >= argc) { Print("missing value for %ls\n", name); return nullptr; }
            return argv[++i];
        };
        if (a == L"--help" || a == L"-h") { Usage(); return false; }
        else if (a == L"--p010") C.p010 = true;
        else if (a == L"--nv12") C.p010 = false;
        else if (a == L"--windowed") C.fullscreen = false;
        else if (a == L"--fullscreen") C.fullscreen = true;
        else if (a == L"--invisible") C.invisible = true;
        else if (a == L"--window-size") {
            const wchar_t* v = need(L"--window-size");
            if (!v) return false;
            const wchar_t* x = wcschr(v, L'x');
            if (!x) x = wcschr(v, L'X');
            if (!x) return false;
            wchar_t left[32] = {};
            size_t n = (size_t)(x - v);
            if (n == 0 || n >= _countof(left)) return false;
            wmemcpy(left, v, n);
            if (!ParseInt(left, C.windowW) || !ParseInt(x + 1, C.windowH) || C.windowW < 200 || C.windowH < 120) return false;
        }
        else if (a == L"--uncapped") C.uncapped = true;
        else if (a == L"--no-gate") C.noGate = true;
        else if (a == L"--debug") C.debug = true;
        else if (a == L"--prime") C.prime = true;
        else if (a == L"--verbose") C.verbose = true;
        else if (a == L"--mmcss") C.mmcss = true;
        else if (a == L"--quiet") C.quiet = true;
        else if (a == L"--corrected-gate") C.correctedGate = true;
        else if (a == L"--seconds") { const wchar_t* v = need(L"--seconds"); if (!v || !ParseInt(v, C.seconds)) return false; }
        else if (a == L"--warmup") { const wchar_t* v = need(L"--warmup"); if (!v || !ParseInt(v, C.warmupSec)) return false; }
        else if (a == L"--latency") { const wchar_t* v = need(L"--latency"); if (!v || !ParseInt(v, C.maxLatency)) return false; }
        else if (a == L"--target-fps") { const wchar_t* v = need(L"--target-fps"); if (!v || !ParseInt(v, C.targetFps)) return false; }
        else if (a == L"--csv") { const wchar_t* v = need(L"--csv"); if (!v) return false; C.csvPrefix = v; }
        else if (a == L"--engine-dir") { const wchar_t* v = need(L"--engine-dir"); if (!v) return false; C.engineDir = v; }
        else if (a == L"--engine-log") { const wchar_t* v = need(L"--engine-log"); if (!v) return false; C.engineLog = v; }
        else if (a == L"--period-gate") { const wchar_t* v = need(L"--period-gate"); if (!v) return false; C.periodGateMs = wcstod(v, nullptr); }
        else if (a == L"--residual-gate") { const wchar_t* v = need(L"--residual-gate"); if (!v) return false; C.residualGateMs = wcstod(v, nullptr); }
        else if (a == L"--late-factor") { const wchar_t* v = need(L"--late-factor"); if (!v) return false; C.lateFactor = wcstod(v, nullptr); }
        else { Print("unknown option: %ls\n", a.c_str()); Usage(); return false; }
    }
    if (C.seconds <= 0 || C.warmupSec <= 0 || C.targetFps <= 0 || C.maxLatency < 1 || C.maxLatency > 4) {
        Print("invalid numeric option\n");
        return false;
    }
    if (C.width < 256 || C.height < 256) return false;
    return true;
}

static void MakeDefaultPaths() {
    const std::wstring dir = ExeDir();
    if (C.engineDir.empty()) C.engineDir = JoinPath(dir, L"..\\app");
    wchar_t full[MAX_PATH] = {};
    if (GetFullPathNameW(C.engineDir.c_str(), MAX_PATH, full, nullptr)) C.engineDir = full;
    if (C.engineLog.empty()) C.engineLog = JoinPath(dir, L"bench_d3d12_swapchain_engine.log");
    if (C.csvPrefix.empty()) {
        C.csvPrefix = JoinPath(dir, C.p010 ? L"bench_d3d12_swapchain_p010" : L"bench_d3d12_swapchain_nv12");
        if (C.uncapped) C.csvPrefix += L"_uncapped";
    }
}

static bool QueryMonitorMode(HMONITOR mon, MONITORINFOEXW& mi, DEVMODEW& dm) {
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;
    dm.dmSize = sizeof(dm);
    return EnumDisplaySettingsExW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm, 0) != FALSE;
}

static bool PumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) g_quit = true;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return !g_quit;
}

static bool WaitFenceTimed(ID3D12Fence* fence, HANDLE eventHandle, uint64_t value, DWORD timeoutMs, bool& timedOut) {
    timedOut = false;
    if (fence->GetCompletedValue() >= value) return true;
    HRESULT hr = fence->SetEventOnCompletion(value, eventHandle);
    if (FAILED(hr)) return false;
    DWORD w = WaitForSingleObject(eventHandle, timeoutMs);
    if (w == WAIT_OBJECT_0) return fence->GetCompletedValue() >= value;
    if (w == WAIT_TIMEOUT) { timedOut = true; return false; }
    return false;
}

struct BenchState {
    ComPtr<IDXGISwapChain3> swap;
    ComPtr<ID3D12Resource> bb[kSwapBuffers];
    D3D12_RESOURCE_STATES bbState[kSwapBuffers] = {};
    HANDLE frameWait = nullptr;
    ID3D12QueryHeap* queryHeap = nullptr;
    ID3D12Resource* tsReadback = nullptr;
    uint64_t* tsMap = nullptr;
    uint64_t tsFreq = 0;
    int slotFrame[kSlots] = {};
    uint64_t slotFv[kSlots] = {};
    std::vector<uint8_t> srcY, srcUV;
    bool tearingSupported = false;
    bool colorSpaceSupported = false;
    int refreshHz = 0;
    int monW = 0, monH = 0;
    bool fullscreen = false;
    uint64_t presentNonS_OK = 0;
    uint64_t presentOccluded = 0;
};

static BenchState B;
static std::vector<FrameMetric> g_metrics;
static uint64_t g_signedFence = 0;

static bool CreateBenchWindow(int width, int height, MONITORINFOEXW& mi, int& monW, int& monH, int& refreshHz) {
    HMONITOR mon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    DEVMODEW dm{};
    if (!QueryMonitorMode(mon, mi, dm)) { Print("GetMonitorInfo/EnumDisplaySettings failed: %u\n", GetLastError()); return false; }
    monW = (int)(mi.rcMonitor.right - mi.rcMonitor.left);
    monH = (int)(mi.rcMonitor.bottom - mi.rcMonitor.top);
    refreshHz = (int)dm.dmDisplayFrequency;
    B.refreshHz = refreshHz;
    B.monW = monW; B.monH = monH;

    Print("monitor: %ls %dx%d @ %d Hz; requested swap chain %dx%d; desktop/work area %ldx%ld\n",
          mi.szDevice, monW, monH, refreshHz, width, height,
          mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top);

    RECT wr{};
    DWORD style = WS_POPUP;
    DWORD exStyle = WS_EX_APPWINDOW | WS_EX_TOPMOST;
    if (!C.fullscreen) {
        style = WS_OVERLAPPEDWINDOW;
        exStyle = WS_EX_APPWINDOW;
        RECT work = mi.rcWork;
        int ww = C.windowW > 0 ? C.windowW : width;
        int wh = C.windowH > 0 ? C.windowH : height;
        if (ww > work.right - work.left) ww = work.right - work.left;
        if (wh > work.bottom - work.top) wh = work.bottom - work.top;
        wr = { work.left + ((work.right - work.left) - ww) / 2,
               work.top + ((work.bottom - work.top) - wh) / 2,
               work.left + ((work.right - work.left) + ww) / 2,
               work.top + ((work.bottom - work.top) + wh) / 2 };
    } else {
        wr = mi.rcMonitor;
    }
    B.fullscreen = C.fullscreen;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = BenchWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = nullptr;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"DlssNrPhase0BenchWindow";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Print("RegisterClassExW failed: %u\n", GetLastError());
        return false;
    }
    g_hwnd = CreateWindowExW(exStyle, wc.lpszClassName, L"DLSSNR Phase 0 - D3D12 SwapChain 4K60",
                             style | (C.invisible ? 0 : WS_VISIBLE), wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top,
                             nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_hwnd) { Print("CreateWindowExW failed: %u\n", GetLastError()); return false; }

    if (!C.invisible) {
        ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(g_hwnd);
        if (C.fullscreen) {
            SetForegroundWindow(g_hwnd);
            SetFocus(g_hwnd);
            SetWindowPos(g_hwnd, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                         monW, monH, SWP_SHOWWINDOW | SWP_FRAMECHANGED);
        }
    }
    PumpMessages();
    return true;
}

static bool CreateBenchSwapChain() {
    HRESULT hr = E_FAIL;
    ComPtr<IDXGIFactory4> factory;
    hr = CreateDXGIFactory2(C.debug ? DXGI_CREATE_FACTORY_DEBUG : 0u, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) { Print("CreateDXGIFactory failed 0x%08X\n", (unsigned)hr); return false; }
    ComPtr<IDXGIFactory5> f5;
    if (SUCCEEDED(factory.As(&f5))) {
        BOOL allow = FALSE;
        if (SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow))))
            B.tearingSupported = allow != FALSE;
    }

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = (UINT)C.width;
    sd.Height = (UINT)C.height;
    sd.Format = C.p010 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.Stereo = FALSE;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = kSwapBuffers;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    if (B.tearingSupported) sd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

    ComPtr<IDXGISwapChain1> sc1;
    hr = factory->CreateSwapChainForHwnd(dlssnr::g.queue, g_hwnd, &sd, nullptr, nullptr, &sc1);
    if (FAILED(hr)) { Print("CreateSwapChainForHwnd failed 0x%08X\n", (unsigned)hr); return false; }
    hr = factory->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER);
    if (FAILED(hr)) Print("warning: MakeWindowAssociation failed 0x%08X\n", (unsigned)hr);
    hr = sc1.As(&B.swap);
    if (FAILED(hr)) { Print("Query IDXGISwapChain3 failed 0x%08X\n", (unsigned)hr); return false; }

    hr = B.swap->SetMaximumFrameLatency((UINT)C.maxLatency);
    if (FAILED(hr)) { Print("SetMaximumFrameLatency failed 0x%08X\n", (unsigned)hr); return false; }
    B.frameWait = B.swap->GetFrameLatencyWaitableObject();
    if (!B.frameWait) { Print("GetFrameLatencyWaitableObject failed: %u\n", GetLastError()); return false; }

    DXGI_COLOR_SPACE_TYPE cs = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    UINT csSup = 0;
    hr = B.swap->CheckColorSpaceSupport(cs, &csSup);
    if (SUCCEEDED(hr) && (csSup & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) {
        hr = B.swap->SetColorSpace1(cs);
        B.colorSpaceSupported = SUCCEEDED(hr);
    }
    Print("swap chain: buffers=%d format=%d latency=%d tearing=%d colorSpaceSupport=%d\n",
          kSwapBuffers, (int)sd.Format, C.maxLatency, B.tearingSupported ? 1 : 0, B.colorSpaceSupported ? 1 : 0);
    if (!B.colorSpaceSupported) Print("warning: SetColorSpace1(G22 P709) was not accepted; color gate not satisfied\n");

    DXGI_SWAP_CHAIN_DESC1 got{};
    if (SUCCEEDED(B.swap->GetDesc1(&got))) {
        Print("swap desc: %ux%u fmt=%d count=%u flags=0x%X\n", got.Width, got.Height,
              (int)got.Format, got.BufferCount, got.Flags);
    }
    for (UINT i = 0; i < kSwapBuffers; ++i) {
        hr = B.swap->GetBuffer(i, IID_PPV_ARGS(&B.bb[i]));
        if (FAILED(hr) || !B.bb[i]) { Print("GetBuffer(%u) failed 0x%08X\n", i, (unsigned)hr); return false; }
        B.bbState[i] = D3D12_RESOURCE_STATE_PRESENT;
    }
    return true;
}

static bool CreateBenchQueries() {
    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = kSlots * kTsPerFrame;
    HRESULT hr = dlssnr::g.dev->CreateQueryHeap(&qd, IID_PPV_ARGS(&B.queryHeap));
    if (FAILED(hr)) { Print("CreateQueryHeap failed 0x%08X\n", (unsigned)hr); return false; }
    hr = dlssnr::g.queue->GetTimestampFrequency(&B.tsFreq);
    if (FAILED(hr) || !B.tsFreq) { Print("GetTimestampFrequency failed 0x%08X\n", (unsigned)hr); return false; }
    B.tsReadback = dlssnr::CreateBuf(dlssnr::g.dev, (UINT64)kSlots * kTsPerFrame * sizeof(uint64_t),
                                      D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!B.tsReadback) { Print("timestamp readback allocation failed\n"); return false; }
    D3D12_RANGE none{ 0, 0 };
    hr = B.tsReadback->Map(0, &none, (void**)&B.tsMap);
    if (FAILED(hr) || !B.tsMap) { Print("timestamp Map failed 0x%08X\n", (unsigned)hr); return false; }
    Print("GPU timestamps: frequency=%llu Hz\n", (unsigned long long)B.tsFreq);
    return true;
}

static bool BuildBenchInput() {
    const int w = C.width, h = C.height, cw = (w + 1) / 2, ch = (h + 1) / 2;
    if (C.p010) {
        B.srcY.resize((size_t)w * h * 2);
        B.srcUV.resize((size_t)cw * ch * 4);
        uint16_t* y = (uint16_t*)B.srcY.data();
        uint16_t* uv = (uint16_t*)B.srcUV.data();
        for (int yy = 0; yy < h; ++yy) {
            for (int xx = 0; xx < w; ++xx) {
                int v = 64 + (xx * 760) / (w - 1) + ((yy * 100) / (h - 1));
                if (v > 940) v = 940;
                y[(size_t)yy * w + xx] = (uint16_t)(v << 6);
            }
        }
        for (size_t i = 0; i < (size_t)cw * ch; ++i) uv[i] = (uint16_t)(512u << 6);
    } else {
        B.srcY.resize((size_t)w * h);
        B.srcUV.resize((size_t)cw * ch * 2);
        uint8_t* y = B.srcY.data();
        uint8_t* uv = B.srcUV.data();
        for (int yy = 0; yy < h; ++yy) {
            for (int xx = 0; xx < w; ++xx) {
                int v = 16 + (xx * 200) / (w - 1) + ((yy * 30) / (h - 1));
                y[(size_t)yy * w + xx] = (uint8_t)(v > 235 ? 235 : v);
            }
        }
        memset(uv, 128, (size_t)cw * ch * 2);
    }
    if (B.srcY.empty() || B.srcUV.empty()) { Print("input allocation failed\n"); return false; }
    Print("input: %s %dx%d (Y=%zu bytes, UV=%zu bytes), system memory\n",
          C.p010 ? "P010" : "NV12", w, h, B.srcY.size(), B.srcUV.size());
    return true;
}

static void InitializeEngine() {
    std::string engineDirA, engineLogA;
    if (!WideToUtf8(C.engineDir, engineDirA) || !WideToUtf8(C.engineLog, engineLogA)) {
        Print("path conversion failed\n");
        return;
    }
    dlssnr::Options o{};             // one 100% layer, no extrapolation, SDR BT.709 limited
    o.layerCount = 1;
    o.extrapPct = 100;
    o.procUps = 2;
    o.flowMode = 0;
    o.autoSceneReset = true;
    o.colorMatrix = 0;
    o.fullRange = false;
    o.transferFunc = 0;
    dlssnr::SetOptions(o);
    Print("engine: init %dx%d is10=%d dir=%s log=%s\n", C.width, C.height, C.p010 ? 1 : 0,
          engineDirA.c_str(), engineLogA.c_str());
    if (!dlssnr::Init(C.width, C.height, C.engineDir.c_str(), engineLogA.c_str(), 100, 0, C.p010)) {
        Print("dlssnr::Init failed\n");
        return;
    }
    Print("engine: ready=%d proc=%dx%d layers=%d preset=%d 10bit=%d\n",
          dlssnr::Ready() ? 1 : 0, dlssnr::ProcWidth(), dlssnr::ProcHeight(),
          dlssnr::ActiveLayers(), dlssnr::ModelPreset(), dlssnr::Is10Bit() ? 1 : 0);
}

// Wait for the previous occupant of command slot s, then harvest its GPU
// timestamps.  Returns false on hang/device failure.
static bool WaitAndHarvestSlot(int s, bool& timedOut) {
    timedOut = false;
    if (B.slotFrame[s] < 0) return true;
    const uint64_t fv = B.slotFv[s];
    if (!WaitFenceTimed(dlssnr::g.fence, dlssnr::g.slotEvent[s], fv, 5000, timedOut)) return false;
    const int fi = B.slotFrame[s];
    const uint64_t* t = B.tsMap + (size_t)s * kTsPerFrame;
    if (fi >= 0 && fi < (int)g_metrics.size() && t[4] > t[0]) {
        const double k = 1000.0 / (double)B.tsFreq;
        FrameMetric& m = g_metrics[(size_t)fi];
        m.dmaMs         = (t[1] > t[0]) ? (double)(t[1] - t[0]) * k : 0.0;
        m.convertMs     = (t[2] > t[1]) ? (double)(t[2] - t[1]) * k : 0.0;
        m.gpuPreMs      = (t[2] > t[0]) ? (double)(t[2] - t[0]) * k : 0.0;
        m.ngxMs         = (t[3] > t[2]) ? (double)(t[3] - t[2]) * k : 0.0;
        m.presentPassMs = (t[4] > t[3]) ? (double)(t[4] - t[3]) * k : 0.0;
        m.gpuHwMs       = (double)(t[4] - t[0]) * k;
        m.gpuValid      = m.gpuHwMs > 0.0 && m.gpuHwMs < 1000.0;
    }
    B.slotFrame[s] = -1;
    B.slotFv[s] = 0;
    dlssnr::g.slotFence[s] = 0;
    return true;
}

struct FrameTiming {
    double tStart, tAfterPump, tAfterWaitable, tAfterSlot, tAfterUpload;
    double tAfterRecord, tAfterPresent, tEnd;
    double evalCpu;
    unsigned long long evalThreadCycles;
};

static unsigned long long ThreadCycles() {
    ULONG64 cycles = 0;
    if (!QueryThreadCycleTime(GetCurrentThread(), &cycles)) return 0;
    return (unsigned long long)cycles;
}

static bool RecordAndPresent(int frameIndex, FrameTiming& tm) {
    auto& G = dlssnr::g;
    const int s = frameIndex % kSlots;
    tm.tStart = QpcMs();
    if (!PumpMessages()) return false;
    tm.tAfterPump = QpcMs();
    DWORD w = WaitForSingleObject(B.frameWait, 3000);
    if (w != WAIT_OBJECT_0) {
        Print("frame %d: frame-latency waitable timeout/error (%lu, err=%lu)\n", frameIndex, w, GetLastError());
        return false;
    }
    tm.tAfterWaitable = QpcMs();
    bool to = false;
    if (!WaitAndHarvestSlot(s, to)) {
        Print("frame %d: GPU slot wait failed (%s)\n", frameIndex, to ? "timeout" : "device error");
        return false;
    }
    tm.tAfterSlot = QpcMs();
    g_metrics[(size_t)frameIndex].waitableMs = tm.tAfterWaitable - tm.tAfterPump;
    g_metrics[(size_t)frameIndex].waitSlotMs = tm.tAfterSlot - tm.tAfterWaitable;

    const UINT W = (UINT)G.w, H = (UINT)G.h, SW = (UINT)G.sw, SH = (UINT)G.sh;
    const UINT cw = (UINT)G.cw, ch = (UINT)G.ch;
    const bool is10 = G.is10Bit;
    const UINT yRowBytes = W * (is10 ? 2u : 1u);
    const UINT uvRowBytes = cw * (is10 ? 4u : 2u);
    if (!G.upYMap[s] || !G.upUVMap[s]) { Print("upload map missing\n"); return false; }
    dlssnr::CopyRowsToUpload(B.srcY.data(), C.width, G.upYMap[s], G.yPitch, yRowBytes, H);
    dlssnr::CopyRowsToUpload(B.srcUV.data(), C.width * (is10 ? 2 : 1), G.upUVMap[s], G.uvPitch, uvRowBytes, ch);
#if defined(_M_X64) || defined(_M_IX86)
    _mm_sfence();
#endif
    tm.tAfterUpload = QpcMs();
    const double tRec0 = tm.tAfterUpload;

    ID3D12CommandAllocator* al = G.alloc[s];
    ID3D12GraphicsCommandList* cl = G.cmd[s];
    HRESULT hr = al->Reset();
    if (FAILED(hr)) { Print("allocator reset 0x%08X\n", (unsigned)hr); return false; }
    hr = cl->Reset(al, nullptr);
    if (FAILED(hr)) { Print("command list reset 0x%08X\n", (unsigned)hr); return false; }

    const UINT tsBase = (UINT)s * kTsPerFrame;
    cl->EndQuery(B.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 0);

    ID3D12DescriptorHeap* heaps[] = { G.heap };
    cl->SetDescriptorHeaps(1, heaps);
    cl->SetComputeRootSignature(G.rootSig);
    const dlssnr::Options opt = G.opt;
    const float gain = opt.extrapPct / 100.0f;
    const float hdrProtect = opt.hdrProtectPct / 100.0f;
    UINT dims[8] = { W, H, SW, SH, 0, (UINT)opt.procUps,
                     ((UINT)(opt.colorMatrix & 3)) | (opt.fullRange ? 4u : 0u) |
                     (((UINT)(opt.transferFunc & 3)) << 3) | (is10 ? 32u : 0u), 0 };
    memcpy(&dims[4], &gain, 4);
    memcpy(&dims[7], &hdrProtect, 4);
    cl->SetComputeRoot32BitConstants(0, 8, dims, 0);

    const dlssnr::BarrierSpec upPre[] = {
        { G.yTex,  D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
        { G.uvTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
    };
    dlssnr::BarrierBatch(cl, upPre, _countof(upPre));
    dlssnr::CopyToTex(cl, G.yTex,  G.upY[s],  W,  H,  G.yPitch,  is10 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM);
    dlssnr::CopyToTex(cl, G.uvTex, G.upUV[s], cw, ch, G.uvPitch, is10 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM);
    const dlssnr::BarrierSpec upPost[] = {
        { G.yTex,  D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
        { G.uvTex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
        { G.texA,  D3D12_RESOURCE_STATE_COMMON,    D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
    };
    dlssnr::BarrierBatch(cl, upPost, _countof(upPost));
    cl->EndQuery(B.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 1);

    cl->SetPipelineState(G.psoToRgba);
    cl->SetComputeRootDescriptorTable(1, dlssnr::DescGpu(dlssnr::kDescSrvY));
    cl->SetComputeRootDescriptorTable(2, dlssnr::DescGpu(dlssnr::kDescSrvUV));
    cl->SetComputeRootDescriptorTable(3, dlssnr::DescGpu(dlssnr::kDescUavA));
    cl->SetComputeRootDescriptorTable(4, dlssnr::DescGpu(dlssnr::kDescUavA));
    cl->Dispatch(((SW + 1) / 2 + 7) / 8, ((SH + 1) / 2 + 7) / 8, 1);

    const dlssnr::BarrierSpec ngxPre[] = {
        { G.texA, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
        { G.texB, D3D12_RESOURCE_STATE_COMMON,           D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
    };
    dlssnr::BarrierBatch(cl, ngxPre, _countof(ngxPre));
    cl->EndQuery(B.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 2);

    G.params->Set("DLSSNR.Color", G.texA);
    G.params->Set("DLSSNR.Output", G.texB);
    G.params->Set("DLSSNR.Reset", frameIndex == 0 ? 1 : 0);
    dlssnr::SetLayerParams(opt.layers[0]);
    if (C.verbose && frameIndex < 16) Print("eval[%d]: s=%d reset=%d color=%p output=%p feature=%p params=%p\n",
                              frameIndex, s, frameIndex == 0 ? 1 : 0, (void*)G.texA, (void*)G.texB,
                              (void*)G.features[0], (void*)G.params);
    const double tEval0 = QpcMs();
    const unsigned long long evalCycles0 = ThreadCycles();
    NVSDK_NGX_Result nr = G.fnEval(cl, G.features[0], G.params, nullptr);
    tm.evalThreadCycles = ThreadCycles() - evalCycles0;
    if (C.verbose && frameIndex < 16) Print("eval[%d] returned 0x%08X\n", frameIndex, (unsigned)nr);
    tm.evalCpu = QpcMs() - tEval0;
    if (nr != NVSDK_NGX_Result_Success) {
        Print("NGX EvaluateFeature failed 0x%08X at frame %d\n", (unsigned)nr, frameIndex);
        cl->Close();
        return false;
    }
    cl->EndQuery(B.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 3);

    const UINT bi = B.swap->GetCurrentBackBufferIndex();
    if (bi >= kSwapBuffers) { Print("bad backbuffer index %u\n", bi); return false; }
    const dlssnr::BarrierSpec outPre[] = {
        { G.texB, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
        { B.bb[bi].Get(), B.bbState[bi], D3D12_RESOURCE_STATE_COPY_DEST },
    };
    dlssnr::BarrierBatch(cl, outPre, _countof(outPre));
    cl->CopyResource(B.bb[bi].Get(), G.texB);
    B.bbState[bi] = D3D12_RESOURCE_STATE_COPY_DEST;
    const dlssnr::BarrierSpec outPost[] = {
        { B.bb[bi].Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT },
        { G.texB,         D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON },
        { G.texA,         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { G.yTex,         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { G.uvTex,        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
    };
    dlssnr::BarrierBatch(cl, outPost, _countof(outPost));
    B.bbState[bi] = D3D12_RESOURCE_STATE_PRESENT;
    cl->EndQuery(B.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 4);
    cl->ResolveQueryData(B.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase, kTsPerFrame,
                         B.tsReadback, (UINT64)tsBase * sizeof(uint64_t));
    hr = cl->Close();
    if (FAILED(hr)) { Print("command list close 0x%08X\n", (unsigned)hr); return false; }

    ID3D12CommandList* lists[] = { cl };
    G.queue->ExecuteCommandLists(1, lists);
    const uint64_t fv = ++G.fenceValue;
    hr = G.queue->Signal(G.fence, fv);
    if (FAILED(hr)) { Print("queue signal 0x%08X\n", (unsigned)hr); return false; }
    G.slotFence[s] = fv;
    B.slotFv[s] = fv;
    B.slotFrame[s] = frameIndex;
    g_signedFence = fv;
    tm.tAfterRecord = QpcMs();

    UINT sync = C.uncapped ? 0u : 1u;
    UINT flags = C.uncapped && B.tearingSupported ? DXGI_PRESENT_ALLOW_TEARING : 0u;
    hr = B.swap->Present(sync, flags);
    tm.tAfterPresent = QpcMs();
    tm.tEnd = QpcMs();
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
        hr == DXGI_ERROR_ACCESS_LOST || hr == E_OUTOFMEMORY) {
        Print("Present failed 0x%08X at frame %d\n", (unsigned)hr, frameIndex);
        return false;
    }
    if (FAILED(hr)) {
        Print("Present returned 0x%08X at frame %d\n", (unsigned)hr, frameIndex);
        return false;
    }
    if (hr != S_OK) {
        ++B.presentNonS_OK;
        if (hr == DXGI_STATUS_OCCLUDED) ++B.presentOccluded;
    }
    return true;
}

static WindowStats ComputeWindow(int first, int count) {
    WindowStats w;
    w.firstFrame = first;
    w.frames = count;
    if (count <= 0) return w;
    int gpuCount = 0;
    for (int k = 0; k < count; ++k) {
        const FrameMetric& m = g_metrics[(size_t)first + k];
        w.period += m.periodMs;
        w.upload += m.uploadMs;
        w.record += m.recordMs;
        w.evalCpu += m.evalCpuMs;
        w.evalThreadCycles += (double)m.evalThreadCycles;
        w.present += m.presentMs;
        w.waitable += m.waitableMs;
        w.waitSlot += m.waitSlotMs;
        w.dma += m.dmaMs;
        w.convert += m.convertMs;
        w.pre += m.gpuPreMs;
        w.ngx += m.ngxMs;
        w.pass += m.presentPassMs;
        w.gpuHw += m.gpuHwMs;
        if (m.gpuValid) ++gpuCount;
        w.maxFramePeriod = (std::max)(w.maxFramePeriod, m.periodMs);
        if (m.late) ++w.lateDrops;
        if (m.overBudget) ++w.overBudget;
    }
    const double inv = 1.0 / count;
    w.period *= inv; w.upload *= inv; w.record *= inv; w.evalCpu *= inv; w.evalThreadCycles *= inv; w.present *= inv;
    w.waitable *= inv; w.waitSlot *= inv; w.dma *= inv; w.convert *= inv; w.pre *= inv;
    w.ngx *= inv; w.pass *= inv; w.gpuHw *= inv;
    w.fps = w.period > 0 ? 1000.0 / w.period : 0.0;
    w.residual = w.period - w.gpuHw;
    w.sched = w.period - w.waitable - w.waitSlot - w.upload - w.record - w.present;
    if (gpuCount != count) w.gpuHw = 0.0;
    return w;
}

static void PrintWindow(const WindowStats& w) {
    Print("win %4d f=%d avg=%.3f fps=%.2f gpu=%.3f (dma=%.3f cv=%.3f ngx=%.3f pass=%.3f) | "
          "resid=%.3f up=%.3f rec=%.3f eval=%.3f present=%.3f wait=%.3f slot=%.3f sched=%.3f | max=%.3f late=%d over=%d\n",
          w.firstFrame, w.frames, w.period, w.fps, w.gpuHw, w.dma, w.convert, w.ngx, w.pass,
          w.residual, w.upload, w.record, w.evalCpu, w.present, w.waitable, w.waitSlot, w.sched,
          w.maxFramePeriod, w.lateDrops, w.overBudget);
}

static bool WriteOutputs(const WindowStats& all, const std::vector<WindowStats>& wins,
                         double maxWindowPeriod, double maxRollingPeriod,
                         int targetFrames, int warmupFrames, bool runtimeOk, bool gatePeriod,
                         bool gateLate, bool gateResidual, bool gateFrames, bool gateColour,
                         bool gateEligible, bool gatePresent, bool gatePass,
                         const std::vector<std::wstring>& errors) {
    const std::wstring framePath = C.csvPrefix + L".frames.csv";
    const std::wstring winPath = C.csvPrefix + L".windows.csv";
    const std::wstring sumPath = C.csvPrefix + L".summary.txt";
    FILE* f = nullptr;
    if (_wfopen_s(&f, framePath.c_str(), L"w") == 0 && f) {
        fprintf(f, "frame,period_ms,waitable_ms,wait_slot_ms,upload_cpu_ms,record_cpu_ms,eval_cpu_ms,eval_thread_cycles,present_cpu_ms,"
                   "dma_gpu_ms,convert_gpu_ms,pre_gpu_ms,ngx_gpu_ms,present_pass_gpu_ms,gpu_hw_ms,late,over_budget,valid_gpu\n");
        for (size_t i = 0; i < g_metrics.size(); ++i) {
            const FrameMetric& m = g_metrics[i];
            fprintf(f, "%zu,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%llu,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%d,%d\n",
                    i, m.periodMs, m.waitableMs, m.waitSlotMs, m.uploadMs, m.recordMs, m.evalCpuMs,
                    m.evalThreadCycles, m.presentMs, m.dmaMs, m.convertMs, m.gpuPreMs, m.ngxMs,
                    m.presentPassMs, m.gpuHwMs, m.late ? 1 : 0, m.overBudget ? 1 : 0, m.gpuValid ? 1 : 0);
        }
        fclose(f);
    }
    if (_wfopen_s(&f, winPath.c_str(), L"w") == 0 && f) {
        fprintf(f, "first_frame,frames,period_ms,fps,gpu_hw_ms,dma_ms,convert_ms,pre_ms,ngx_ms,present_pass_ms,"
                   "residual_ms,upload_cpu_ms,record_cpu_ms,eval_cpu_ms,present_cpu_ms,waitable_ms,wait_slot_ms,"
                   "sched_ms,max_frame_ms,late_drops,over_budget\n");
        for (size_t i = 0; i < wins.size(); ++i) {
            const WindowStats& w = wins[i];
            fprintf(f, "%d,%d,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%d\n",
                    w.firstFrame, w.frames, w.period, w.fps, w.gpuHw, w.dma, w.convert, w.pre, w.ngx,
                    w.pass, w.residual, w.upload, w.record, w.evalCpu, w.present, w.waitable, w.waitSlot,
                    w.sched, w.maxFramePeriod, w.lateDrops, w.overBudget);
        }
        fclose(f);
    }
    if (_wfopen_s(&f, sumPath.c_str(), L"w") == 0 && f) {
        fprintf(f, "mode=%s\n", C.p010 ? "P010" : "NV12");
        fprintf(f, "resolution=%dx%d\n", C.width, C.height);
        fprintf(f, "present=%s\n", C.uncapped ? "Present(0,ALLOW_TEARING) throughput diagnostic" : "Present(1,0)");
        fprintf(f, "swap_buffers=%d\n", kSwapBuffers);
        fprintf(f, "max_frame_latency=%d\n", C.maxLatency);
        fprintf(f, "refresh_hz=%d\n", B.refreshHz);
        fprintf(f, "tearing_flag_supported=%d\n", B.tearingSupported ? 1 : 0);
        fprintf(f, "color_space_g22_p709_set=%d\n", B.colorSpaceSupported ? 1 : 0);
        fprintf(f, "warmup_frames=%d\n", warmupFrames);
        fprintf(f, "measured_frames=%d\n", targetFrames);
        fprintf(f, "steady_frames_observed=%d\n", all.frames);
        fprintf(f, "all.period_ms=%.6f\n", all.period);
        fprintf(f, "all.fps=%.6f\n", all.fps);
        fprintf(f, "all.gpu_hw_ms=%.6f\n", all.gpuHw);
        fprintf(f, "all.dma_ms=%.6f\n", all.dma);
        fprintf(f, "all.convert_ms=%.6f\n", all.convert);
        fprintf(f, "all.gpu_pre_ms=%.6f\n", all.pre);
        fprintf(f, "all.ngx_ms=%.6f\n", all.ngx);
        fprintf(f, "all.present_pass_ms=%.6f\n", all.pass);
        fprintf(f, "all.residual_period_minus_gpu_ms=%.6f\n", all.residual);
        fprintf(f, "all.upload_cpu_ms=%.6f\n", all.upload);
        fprintf(f, "all.record_cpu_ms=%.6f\n", all.record);
        fprintf(f, "all.eval_cpu_ms=%.6f\n", all.evalCpu);
        fprintf(f, "all.eval_thread_cycles_avg=%.0f\n", all.evalThreadCycles);
        fprintf(f, "scheduler=%s\n", C.mmcss ? "mmcss-games-critical" : "highest-priority");
        fprintf(f, "all.present_cpu_ms=%.6f\n", all.present);
        fprintf(f, "all.waitable_ms=%.6f\n", all.waitable);
        fprintf(f, "all.wait_slot_ms=%.6f\n", all.waitSlot);
        fprintf(f, "all.sched_ms=%.6f\n", all.sched);
        fprintf(f, "all.max_frame_period_ms=%.6f\n", all.maxFramePeriod);
        fprintf(f, "all.late_drops=%d\n", all.lateDrops);
        fprintf(f, "all.over_budget_frames=%d\n", all.overBudget);
        fprintf(f, "all.present_non_s_ok=%llu\n", (unsigned long long)B.presentNonS_OK);
        fprintf(f, "all.present_occluded=%llu\n", (unsigned long long)B.presentOccluded);
        fprintf(f, "windows=%zu\n", wins.size());
        fprintf(f, "windows.max_avg_period_ms=%.6f\n", maxWindowPeriod);
        fprintf(f, "windows.max_rolling60_avg_period_ms=%.6f\n", maxRollingPeriod);
        fprintf(f, "gates.runtime_ok=%d\n", runtimeOk ? 1 : 0);
        fprintf(f, "gates.period_window_avg<=%.2f=%d\n", C.periodGateMs, gatePeriod ? 1 : 0);
        fprintf(f, "gates.late_drops_zero=%d\n", gateLate ? 1 : 0);
        fprintf(f, "gates.period_minus_gpu<=%.2f=%d\n", C.residualGateMs, gateResidual ? 1 : 0);
        fprintf(f, "gates.frames_complete=%d\n", gateFrames ? 1 : 0);
        fprintf(f, "gates.colour_space_set=%d\n", gateColour ? 1 : 0);
        fprintf(f, "gates.eligible_fullscreen_vsync=%d\n", gateEligible ? 1 : 0);
        fprintf(f, "gates.present_no_occlusion=%d\n", gatePresent ? 1 : 0);
        fprintf(f, "gates.corrected_gate_mode=%d\n", C.correctedGate ? 1 : 0);
        fprintf(f, "gates.full_gate_pass=%d\n", gatePass ? 1 : 0);
        for (size_t i = 0; i < errors.size(); ++i) fprintf(f, "error=%ls\n", errors[i].c_str());
        fclose(f);
    }
    Print("wrote: %ls\n       %ls\n       %ls\n", framePath.c_str(), winPath.c_str(), sumPath.c_str());
    return true;
}

static int BenchMain() {
    SetProcessDPIAware();
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring exeW = exe;
    Print("bench_d3d12_swapchain: exe=%ls\n", exeW.c_str());
    Print("process priority=%lu, thread priority=%d\n",
          (unsigned long)GetPriorityClass(GetCurrentProcess()), (int)GetThreadPriority(GetCurrentThread()));

    if (C.debug) {
        ComPtr<ID3D12Debug> dbg;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) { dbg->EnableDebugLayer(); Print("D3D12 debug layer enabled\n"); }
        else Print("warning: D3D12 debug layer unavailable\n");
    }

    // Query monitor before creating the HWND; the window is sized from it.
    HMONITOR primary = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW qmi{}; DEVMODEW qdm{};
    if (!QueryMonitorMode(primary, qmi, qdm)) { Print("display query failed\n"); return 3; }
    const int mw = (int)(qmi.rcMonitor.right - qmi.rcMonitor.left);
    const int mh = (int)(qmi.rcMonitor.bottom - qmi.rcMonitor.top);
    const int hz = (int)qdm.dmDisplayFrequency;
    Print("display query: %ls %dx%d @ %d Hz\n", qmi.szDevice, mw, mh, hz);
    if (C.fullscreen && (mw != C.width || mh != C.height)) {
        Print("FULLSCREEN GATE INVALID: monitor is %dx%d, requested %dx%d; use windowed diagnostics without --fullscreen\n",
              mw, mh, C.width, C.height);
        return 3;
    }
    if (C.fullscreen && !C.uncapped && hz != C.targetFps) {
        Print("60 HZ GATE INVALID: current monitor mode is %d Hz, target is %d Hz\n", hz, C.targetFps);
        return 3;
    }

    MONITORINFOEXW mi{};
    int monW = 0, monH = 0, refreshHz = 0;
    if (!CreateBenchWindow(C.width, C.height, mi, monW, monH, refreshHz)) return 3;

    InitializeEngine();
    if (!dlssnr::Ready()) return 3;
    if (!CreateBenchSwapChain()) return 3;
    if (!CreateBenchQueries()) return 3;
    if (!BuildBenchInput()) return 3;
    if (C.prime) {
        const int stride = C.width * (C.p010 ? 2 : 1);
        std::vector<uint8_t> outY(B.srcY.size()), outUV(B.srcUV.size());
        Print("prime: calling existing dlssnr::SubmitFrame once...\n");
        const int ps = dlssnr::SubmitFrame(B.srcY.data(), stride, B.srcUV.data(), stride, true, C.p010);
        Print("prime: SubmitFrame returned slot=%d\n", ps);
        if (ps < 0) return 3;
        const bool pc = dlssnr::CompleteFrame(ps, outY.data(), stride, outUV.data(), stride);
        Print("prime: CompleteFrame returned %d\n", pc ? 1 : 0);
        if (!pc) return 3;
    }

    // Ask the scheduler for a latency-oriented render thread.  This is logged
    // and is the realistic configuration for a video renderer worker.
    const int oldPri = GetThreadPriority(GetCurrentThread());
    HANDLE mmHandle = nullptr;
    DWORD mmTaskIndex = 0;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    if (C.mmcss) {
        mmHandle = AvSetMmThreadCharacteristicsW(L"Games", &mmTaskIndex);
        if (mmHandle) {
            const BOOL mmOk = AvSetMmThreadPriority(mmHandle, AVRT_PRIORITY_CRITICAL);
            Print("mmcss: Games task-index=%lu priority-critical=%d\n", (unsigned long)mmTaskIndex, mmOk ? 1 : 0);
        } else {
            Print("mmcss: AvSetMmThreadCharacteristics failed err=%lu\n", GetLastError());
        }
    }
    Print("thread priority: %d -> %d (mmcss=%d)\n", oldPri, (int)GetThreadPriority(GetCurrentThread()), mmHandle ? 1 : 0);

    const int warmupFrames = C.warmupSec * C.targetFps;
    const int targetFrames = C.seconds * C.targetFps;
    const int totalFrames = warmupFrames + targetFrames;
    g_metrics.resize((size_t)totalFrames);
    for (int s = 0; s < kSlots; ++s) B.slotFrame[s] = -1;
    const double expected = 1000.0 / (double)C.targetFps;
    const double lateThreshold = expected * C.lateFactor;

    Print("run: warmup=%d frames, measured=%d frames, target=%.2f fps (%.3f ms), late threshold=%.3f ms\n",
          warmupFrames, targetFrames, (double)C.targetFps, expected, lateThreshold);
    Print("gates: every 60-frame window avg <= %.2f ms; late_drops == 0; mean(period-gpu_hw) <= %.2f ms\n",
          C.periodGateMs, C.residualGateMs);

    bool runtimeOk = true;
    std::vector<std::wstring> errors;
    int completed = 0;
    for (int fi = 0; fi < totalFrames; ++fi) {
        FrameMetric& m = g_metrics[(size_t)fi];
        FrameTiming tm{};
        if (!RecordAndPresent(fi, tm)) { runtimeOk = false; break; }
        m.startMs = tm.tStart;
        m.uploadMs = tm.tAfterUpload - tm.tAfterSlot;
        m.recordMs = tm.tAfterRecord - tm.tAfterUpload;
        m.evalCpuMs = tm.evalCpu;
        m.evalThreadCycles = tm.evalThreadCycles;
        m.presentMs = tm.tAfterPresent - tm.tAfterRecord;
        m.loopMs = tm.tEnd - tm.tStart;
        if (fi > 0) {
            m.periodMs = m.startMs - g_metrics[(size_t)fi - 1].startMs;
        } else {
            m.periodMs = m.loopMs;
        }
        m.late = fi >= warmupFrames && m.periodMs > lateThreshold;
        m.overBudget = fi >= warmupFrames && m.periodMs > C.periodGateMs;
        completed = fi + 1;
        if (!C.quiet && (fi + 1) % 300 == 0) {
            Print("progress: frame %d/%d (warmup %d) elapsed=%.1f s\n", fi + 1, totalFrames,
                  warmupFrames, (tm.tStart - (g_metrics[0].startMs)) / 1000.0);
        }
    }

    bool drainTo = false;
    for (int s = 0; s < kSlots; ++s) {
        bool to = false;
        if (!WaitAndHarvestSlot(s, to)) {
            if (runtimeOk) Print("drain slot %d failed (%s)\n", s, to ? "timeout" : "device error");
            runtimeOk = false; drainTo = drainTo || to;
        }
    }
    if (!drainTo && runtimeOk) {
        // One final signal/event wait proves the queue is idle and captures any
        // error that did not surface at Present time.
        if (SUCCEEDED(dlssnr::g.queue->Signal(dlssnr::g.fence, ++dlssnr::g.fenceValue))) {
            bool to = false;
            if (!WaitFenceTimed(dlssnr::g.fence, dlssnr::g.fenceEvent, dlssnr::g.fenceValue, 5000, to)) {
                runtimeOk = false;
            }
        } else runtimeOk = false;
    }

    if (completed < totalFrames) errors.push_back(L"frame loop ended before target frame count");
    if (!runtimeOk) errors.push_back(L"runtime error, hang, timeout or Present failure");
    if (!B.colorSpaceSupported) errors.push_back(L"DXGI color space G22/P709 was not accepted");

    int measured = 0;
    WindowStats all{};
    std::vector<WindowStats> wins;
    double maxWindowPeriod = 0.0, maxRolling = 0.0;
    bool gateFrames = completed == totalFrames;
    if (completed >= warmupFrames && totalFrames > warmupFrames) {
        measured = totalFrames - warmupFrames;
        all = ComputeWindow(warmupFrames, measured);
        for (int st = warmupFrames; st + 60 <= totalFrames; st += 60) {
            WindowStats w = ComputeWindow(st, 60);
            wins.push_back(w);
            maxWindowPeriod = (std::max)(maxWindowPeriod, w.period);
        }
        // Rolling 60-frame window, diagnostic only.
        double sum = 0.0;
        for (int i = 0; i < measured; ++i) {
            sum += g_metrics[(size_t)warmupFrames + i].periodMs;
            if (i >= 60) sum -= g_metrics[(size_t)warmupFrames + i - 60].periodMs;
            if (i >= 59) maxRolling = (std::max)(maxRolling, sum / 60.0);
        }
    } else {
        gateFrames = false;
    }

    for (size_t i = 0; i < wins.size(); ++i) PrintWindow(wins[i]);
    const bool gatePeriod = gateFrames && maxWindowPeriod <= C.periodGateMs;
    const bool gateLate = gateFrames && all.lateDrops == 0;
    const bool gateResidual = gateFrames && all.gpuHw > 0.0 && all.residual <= C.residualGateMs;
    const bool gateColour = B.colorSpaceSupported;
    const bool gateEligible = C.fullscreen && !C.invisible && !C.uncapped;
    const bool gatePresent = gateEligible && B.presentNonS_OK == 0;
    // The literal period-gpu_hw comparison cannot be used when a 60 Hz swapchain
    // is deliberately locked: it measures vsync slack, not renderer overhead.
    // --corrected-gate (explicitly approved by the user) gates the locked run on
    // period/FPS/late_drop/colour/present only; residual <= 1.2 ms is checked by
    // the separate uncapped throughput diagnostic instead.
    const bool gateLock = gateEligible && runtimeOk && gateFrames && gatePeriod && gateLate && gateColour && gatePresent;
    const bool pass = C.correctedGate ? gateLock : (gateLock && gateResidual);

    Print("\n===== PHASE 0 SUMMARY =====\n");
    Print("mode=%s size=%dx%d measured=%d/%d elapsed_s=%.3f\n",
          C.p010 ? "P010" : "NV12", C.width, C.height, measured, targetFrames,
          measured > 0 ? (g_metrics[(size_t)totalFrames - 1].startMs - g_metrics[(size_t)warmupFrames - 1].startMs) / 1000.0 : 0.0);
    Print("period=%.4f ms  fps=%.3f  gpu_hw=%.4f  (dma=%.4f convert=%.4f ngx=%.4f pass=%.4f)\n",
          all.period, all.fps, all.gpuHw, all.dma, all.convert, all.ngx, all.pass);
    Print("residual(period-gpu_hw)=%.4f ms  upload=%.4f rec=%.4f eval_cpu=%.4f present=%.4f\n",
          all.residual, all.upload, all.record, all.evalCpu, all.present);
    Print("waitable=%.4f wait_slot=%.4f sched=%.4f max_frame=%.4f\n",
          all.waitable, all.waitSlot, all.sched, all.maxFramePeriod);
    Print("60f-window max avgs: nonoverlap=%.4f rolling=%.4f; late_drops=%d; over_budget_frames=%d\n",
          maxWindowPeriod, maxRolling, all.lateDrops, all.overBudget);
    Print("gates: eligible=%d runtime=%d frames=%d period=%d late=%d residual<=%.2f=%d colour=%d present=%d\n",
          gateEligible ? 1 : 0, runtimeOk ? 1 : 0, gateFrames ? 1 : 0, gatePeriod ? 1 : 0,
          gateLate ? 1 : 0, C.residualGateMs, gateResidual ? 1 : 0, gateColour ? 1 : 0, gatePresent ? 1 : 0);
    Print("present: non-S_OK=%llu occluded=%llu\n", (unsigned long long)B.presentNonS_OK,
          (unsigned long long)B.presentOccluded);
    if (gateEligible) Print("PHASE 0 FULLSCREEN 4K60 GATE%s: %s\n",
                             C.correctedGate ? " (user-approved corrected criterion)" : "", pass ? "PASS" : "FAIL");
    else if (C.uncapped) Print("UNCAPPED THROUGHPUT DIAGNOSTIC (not the vsync 60 Hz gate)\n");
    else Print("DIAGNOSTIC ONLY: windowed/hidden sample is NOT eligible for the Phase 0 gate\n");

    WriteOutputs(all, wins, maxWindowPeriod, maxRolling, targetFrames, warmupFrames, runtimeOk,
                 gatePeriod, gateLate, gateResidual, gateFrames, gateColour,
                 gateEligible, gatePresent, pass, errors);
    Print("===== END SUMMARY =====\n");

    // All GPU work has been drained.  Release only what this bench owns;
    // engine device/NGX core persist for process lifetime and are not unloaded.
    if (mmHandle) AvRevertMmThreadCharacteristics(mmHandle);
    SetThreadPriority(GetCurrentThread(), oldPri);
    dlssnr::Shutdown();
    if (B.tsMap && B.tsReadback) B.tsReadback->Unmap(0, nullptr);
    B.queryHeap->Release(); B.queryHeap = nullptr;
    B.tsReadback->Release(); B.tsReadback = nullptr;
    for (int i = 0; i < kSwapBuffers; ++i) B.bb[i].Reset();
    B.swap.Reset();
    if (g_hwnd) { DestroyWindow(g_hwnd); g_hwnd = nullptr; }
    if (C.uncapped || C.noGate) return (runtimeOk && gateFrames) ? 0 : 3;
    return pass ? 0 : 2;
}

int main() {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) { Print("CommandLineToArgvW failed\n"); return 3; }
    const bool parsed = ParseArgs(argc, argv);
    if (!parsed) { LocalFree(argv); return 0; }
    if (C.warmupSec <= 0) { Print("warmup must be > 0\n"); return 3; }
    MakeDefaultPaths();
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    const int rc = BenchMain();
    LocalFree(argv);
    return rc;
}
