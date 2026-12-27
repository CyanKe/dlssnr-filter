// dlssnr_engine.cpp -- D3D12 + NGX DLSSNR engine (async double-buffered pipeline).
#include "dlssnr_engine.h"
#include "../renderer_d3d12/dlssnr_engine_d3d12_internal.h"
#include "dlssnr_models.h"
#include "dlssnr_nvof.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winver.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#if defined(_M_X64) || defined(_M_IX86)
#include <emmintrin.h>
#endif
#include "nvsdk_ngx.h"
#include "nvsdk_ngx_helpers.h"
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "version.lib")
namespace dlssnr {
namespace {
typedef NVSDK_NGX_Result(NVSDK_CONV* FnInitExt)(
    unsigned long long, const wchar_t*, ID3D12Device*, NVSDK_NGX_Version,
    const NVSDK_NGX_Parameter*);
typedef NVSDK_NGX_Result(NVSDK_CONV* FnCreateFeature)(
    ID3D12GraphicsCommandList*, NVSDK_NGX_Feature, NVSDK_NGX_Parameter*,
    NVSDK_NGX_Handle**);
typedef NVSDK_NGX_Result(NVSDK_CONV* FnEvaluateFeature)(
    ID3D12GraphicsCommandList*, const NVSDK_NGX_Handle*,
    const NVSDK_NGX_Parameter*, PFN_NVSDK_NGX_ProgressCallback);
typedef NVSDK_NGX_Result(NVSDK_CONV* FnReleaseFeature)(NVSDK_NGX_Handle*);
typedef HRESULT(WINAPI* FnD3DCompile)(LPCVOID, SIZE_T, LPCSTR,
    const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
    ID3DBlob**, ID3DBlob**);
// ---------------------------------------------------------------------- log
static char             g_logPath[MAX_PATH] = {0};
static CRITICAL_SECTION g_logCs;
static bool             g_logCsInit = false;
static SRWLOCK          g_optLock   = SRWLOCK_INIT;
static void ELog(const char* fmt, ...) {
    if (!g_logPath[0] || !g_logCsInit) return;
    char line[512];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    EnterCriticalSection(&g_logCs);
    FILE* f = nullptr;
    if (fopen_s(&f, g_logPath, "a") == 0 && f) { fprintf(f, "[engine] %s\n", line); fclose(f); }
    LeaveCriticalSection(&g_logCs);
}
static double EngNowMs() {
    static LARGE_INTEGER freq{};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
}
// --------------------------------------------------------- D3D12 utilities
static bool WaitForFence(ID3D12Fence* f, HANDLE ev, uint64_t v) {
    if (!f || !ev) return false;
    if (f->GetCompletedValue() >= v) return true;
    if (FAILED(f->SetEventOnCompletion(v, ev))) return false;
    return WaitForSingleObject(ev, INFINITE) == WAIT_OBJECT_0;
}
struct BarrierSpec {
    ID3D12Resource*       res;
    D3D12_RESOURCE_STATES before;
    D3D12_RESOURCE_STATES after;
};
static void BarrierBatch(ID3D12GraphicsCommandList* c, const BarrierSpec* specs, UINT count) {
    D3D12_RESOURCE_BARRIER b[8];
    UINT n = 0;
    for (UINT i = 0; i < count; ++i) {
        if (!specs[i].res || specs[i].before == specs[i].after) continue;
        D3D12_RESOURCE_BARRIER& d = b[n++];
        d.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        d.Flags                  = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        d.Transition.pResource   = specs[i].res;
        d.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        d.Transition.StateBefore = specs[i].before;
        d.Transition.StateAfter  = specs[i].after;
        if (n == _countof(b)) { c->ResourceBarrier(n, b); n = 0; }
    }
    if (n) c->ResourceBarrier(n, b);
}
static ID3D12Resource* CreateTex(ID3D12Device* dev, DXGI_FORMAT fmt, UINT w, UINT h, bool uav) {
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.Format = fmt; d.SampleDesc.Count = 1;
    d.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
    ID3D12Resource* t = nullptr;
    return SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&t))) ? t : nullptr;
}
static ID3D12Resource* CreateBuf(ID3D12Device* dev, UINT64 size, D3D12_HEAP_TYPE type,
                                 D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.Format = DXGI_FORMAT_UNKNOWN; d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* t = nullptr;
    return SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
        state, nullptr, IID_PPV_ARGS(&t))) ? t : nullptr;
}
static UINT Align256(UINT v) { return (v + 255u) & ~255u; }
// Non-temporal streaming copy into Write-Combined D3D12 Upload Heap memory:
// avoids polluting CPU caches and maximizes PCIe WC write bursts.
static void CopyBytesWC(uint8_t* dst, const uint8_t* src, size_t n) {
#if defined(_M_X64) || defined(_M_IX86)
    if ((((uintptr_t)dst) & 15u) == 0 && n >= 64) {
        size_t i = 0;
        for (; i + 64 <= n; i += 64) {
            __m128i v0 = _mm_loadu_si128((const __m128i*)(src + i +  0));
            __m128i v1 = _mm_loadu_si128((const __m128i*)(src + i + 16));
            __m128i v2 = _mm_loadu_si128((const __m128i*)(src + i + 32));
            __m128i v3 = _mm_loadu_si128((const __m128i*)(src + i + 48));
            _mm_stream_si128((__m128i*)(dst + i +  0), v0);
            _mm_stream_si128((__m128i*)(dst + i + 16), v1);
            _mm_stream_si128((__m128i*)(dst + i + 32), v2);
            _mm_stream_si128((__m128i*)(dst + i + 48), v3);
        }
        if (i < n) memcpy(dst + i, src + i, n - i);
        return;
    }
#endif
    memcpy(dst, src, n);
}
static void CopyRowsToUpload(const uint8_t* src, int srcStride, uint8_t* dst, UINT dstPitch,
                             UINT rowBytes, UINT rows) {
    if ((UINT)srcStride == dstPitch) {
        CopyBytesWC(dst, src, (size_t)dstPitch * rows);
        return;
    }
    for (UINT y = 0; y < rows; ++y)
        CopyBytesWC(dst + (size_t)y * dstPitch, src + (size_t)y * srcStride, rowBytes);
}
static void CopyRowsFromReadback(const uint8_t* src, UINT srcPitch, uint8_t* dst, int dstStride,
                                 UINT rowBytes, UINT rows) {
    if ((UINT)dstStride == srcPitch) {
        memcpy(dst, src, (size_t)srcPitch * rows);
        return;
    }
    for (UINT y = 0; y < rows; ++y)
        memcpy(dst + (size_t)y * dstStride, src + (size_t)y * srcPitch, rowBytes);
}
// ---------------------------------------------- caller-compatibility IAT hook
static HMODULE g_callerModule = nullptr;
static DWORD(WINAPI* g_origGetModuleFileNameW)(HMODULE, LPWSTR, DWORD) = nullptr;
static DWORD WINAPI HookedGetModuleFileNameW(HMODULE module, LPWSTR filename, DWORD size) {
    if (module == g_callerModule) {
        const wchar_t* A = L"nvngx.dll";
        const DWORD L = (DWORD)wcslen(A);
        if (!filename || !size) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
        if (size <= L) {
            if (size > 1) memcpy(filename, A, (size - 1) * sizeof(wchar_t));
            filename[size - 1] = L'\0';
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return size;
        }
        wcscpy_s(filename, size, A);
        return L + 1;
    }
    if (g_origGetModuleFileNameW) return g_origGetModuleFileNameW(module, filename, size);
    SetLastError(ERROR_INVALID_FUNCTION);
    return 0;
}
static void** FindImportSlot(HMODULE module, const char* funcName) {
    auto* base = (uint8_t*)module;
    auto* dos  = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return nullptr;
    auto* nt   = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    auto& dir  = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return nullptr;
    auto* desc = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress);
    auto* end  = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress + dir.Size);
    for (; desc < end && desc->Name; ++desc) {
        const char* lib = (const char*)(base + desc->Name);
        if (_stricmp(lib, "KERNEL32.dll") != 0 &&
            _stricmp(lib, "api-ms-win-core-libraryloader-l1-2-0.dll") != 0 &&
            _stricmp(lib, "api-ms-win-core-libraryloader-l1-1-0.dll") != 0) continue;
        if (!desc->OriginalFirstThunk || !desc->FirstThunk) continue;
        auto* nt64 = (IMAGE_THUNK_DATA64*)(base + desc->OriginalFirstThunk);
        auto* at64 = (IMAGE_THUNK_DATA64*)(base + desc->FirstThunk);
        for (; nt64->u1.AddressOfData; ++nt64, ++at64) {
            if (IMAGE_SNAP_BY_ORDINAL64(nt64->u1.Ordinal)) continue;
            auto* imp = (IMAGE_IMPORT_BY_NAME*)(base + nt64->u1.AddressOfData);
            if (strcmp(imp->Name, funcName) == 0) return (void**)&at64->u1.Function;
        }
    }
    return nullptr;
}
static bool InstallCallerShim(HMODULE snippet) {
    auto slot = FindImportSlot(snippet, "GetModuleFileNameW");
    if (!slot) { ELog("shim: import slot not found"); return false; }
    if (*slot == (void*)&HookedGetModuleFileNameW) return true;
    HMODULE me = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&HookedGetModuleFileNameW, &me);
    DWORD old = 0, dummy = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    g_callerModule = me;
    void* orig = InterlockedExchangePointer(slot, (void*)&HookedGetModuleFileNameW);
    memcpy(&g_origGetModuleFileNameW, &orig, sizeof(orig));
    // VirtualProtect requires a non-null lpflOldProtect or it fails with ERROR_INVALID_PARAMETER.
    VirtualProtect(slot, sizeof(void*), old, &dummy);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
    return g_origGetModuleFileNameW != nullptr;
}
// --------------------------------------------------------------- shared HLSL
// Single source of truth for YUV<->RGB, PQ/HLG transfer functions, and HDR
// proxy / highlight-protection reconstruction across all conversion shaders.
static const char* kHlslCommon = R"HLSL(
cbuffer Params : register(b0) { uint W; uint H; uint SW; uint SH; float Gain; uint Mode; uint Color; float HdrProtect; };

float3 SafePow0(float3 x, float e) {
    return (x <= 0.0) ? float3(0.0, 0.0, 0.0) : pow(max(x, 1e-7), e);
}

float3 PqToLinear(float3 pq) {
    const float m1 = 0.1593017578125, m2 = 78.84375;
    const float c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    float3 p = SafePow0(saturate(pq), 1.0 / m2);
    return SafePow0(max(p - c1, 0.0) / max(c2 - c3 * p, 1e-6), 1.0 / m1) * (10000.0 / 203.0);
}

float3 LinearToPq(float3 lin) {
    const float m1 = 0.1593017578125, m2 = 78.84375;
    const float c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    float3 Ym1 = SafePow0(clamp(lin * (203.0 / 10000.0), 0.0, 1.0), m1);
    return saturate(SafePow0((c1 + c2 * Ym1) / (1.0 + c3 * Ym1), m2));
}

float3 HlgToLinear(float3 hlg) {
    const float a = 0.17883277, b = 0.28466892, c = 0.55991073;
    float3 s = saturate(hlg);
    return ((s <= 0.5) ? ((s * s) / 3.0) : ((exp((s - c) / a) + b) / 12.0)) * (1000.0 / 203.0);
}

float3 LinearToHlg(float3 lin) {
    const float a = 0.17883277, b = 0.28466892, c = 0.55991073;
    float3 E = clamp(lin * (203.0 / 1000.0), 0.0, 1.0);
    return saturate((E <= (1.0 / 12.0)) ? sqrt(3.0 * E) : (a * log(max(12.0 * E - b, 1e-6)) + c));
}

float3 HdrLinearToProxy(float3 lin) {
    const float kKnee = 0.50, kSpan = 0.32; // shoulder rolls to 0.82 linear (0.914 enc)
    const float m = max(lin.r, max(lin.g, lin.b));
    float3 tm = lin;
    if (m > kKnee) {
        const float t = m - kKnee;
        tm = lin * ((kKnee + kSpan * (t / (t + kSpan))) / m);
    }
    return SafePow0(saturate(tm), 1.0 / 2.2);
}

float3 HdrToProxy(float3 enc, uint tf) {
    return HdrLinearToProxy((tf == 1u) ? PqToLinear(enc) : HlgToLinear(enc));
}

float3 ApplyHdrRatio(float3 linOrig, float3 nProxy, float3 pProxy, uint tf) {
    const float kEps = 0.015;
    float3 ratio = clamp((SafePow0(nProxy, 2.2) + kEps) / (SafePow0(pProxy, 2.2) + kEps), 0.35, 3.0);
    if (Gain != 1.0f) ratio = clamp(SafePow0(ratio, Gain), 0.25, 4.0);
    const float mOrig = max(linOrig.r, max(linOrig.g, linOrig.b));
    const float hiW   = smoothstep(0.65, 2.2, mOrig);
    const float hp    = saturate(HdrProtect);
    const float3 rDown = lerp(min(ratio, 1.0), float3(1.0, 1.0, 1.0), hiW * hp);
    const float3 rUp   = lerp(max(ratio, 1.0), min(max(ratio, 1.0), 1.25), hiW * min(hp * 0.72, 1.0));
    const float3 linOut = max(linOrig * (rDown * rUp), 0.0);
    return (tf == 1u) ? LinearToPq(linOut) : LinearToHlg(linOut);
}

float Lum(float3 c) {
    const uint mat = Color & 3u;
    if (mat == 1u) return dot(c, float3(0.2990, 0.5870, 0.1140));
    if (mat == 2u) return dot(c, float3(0.2627, 0.6780, 0.0593));
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 YuvFloatToRgb(float yRaw, float2 uvRaw, uint mat, bool full, bool is10) {
    float y, cb, cr;
    if (is10) {
        const float y10 = yRaw * (65535.0 / 64.0);
        const float u10 = uvRaw.x * (65535.0 / 64.0);
        const float v10 = uvRaw.y * (65535.0 / 64.0);
        if (full) { y = y10 / 1023.0; cb = (u10 - 512.0) / 1023.0; cr = (v10 - 512.0) / 1023.0; }
        else      { y = (y10 - 64.0) / 876.0; cb = (u10 - 512.0) / 896.0; cr = (v10 - 512.0) / 896.0; }
    } else {
        const float y8 = yRaw * 255.0, u8 = uvRaw.x * 255.0, v8 = uvRaw.y * 255.0;
        if (full) { y = y8 / 255.0; cb = (u8 - 128.0) / 255.0; cr = (v8 - 128.0) / 255.0; }
        else      { y = (y8 - 16.0) / 219.0; cb = (u8 - 128.0) / 224.0; cr = (v8 - 128.0) / 224.0; }
    }
    if (mat == 1u) return saturate(float3(y + 1.4020 * cr, y - 0.344136 * cb - 0.714136 * cr, y + 1.7720 * cb));
    if (mat == 2u) return saturate(float3(y + 1.4746 * cr, y - 0.164553 * cb - 0.571353 * cr, y + 1.8814 * cb));
    return saturate(float3(y + 1.5748 * cr, y - 0.187324 * cb - 0.468124 * cr, y + 1.8556 * cb));
}

float RgbFloatToYOut(float3 rgb, uint mat, bool full, bool is10) {
    float kr = 0.2126, kg = 0.7152, kb = 0.0722;
    if (mat == 1u)      { kr = 0.2990; kg = 0.5870; kb = 0.1140; }
    else if (mat == 2u) { kr = 0.2627; kg = 0.6780; kb = 0.0593; }
    const float y = saturate(kr * rgb.r + kg * rgb.g + kb * rgb.b);
    if (is10) return clamp(round(full ? (y * 1023.0) : (y * 876.0 + 64.0)), 0.0, 1023.0) * (64.0 / 65535.0);
    return clamp(round(full ? (y * 255.0) : (y * 219.0 + 16.0)), 0.0, 255.0) / 255.0;
}

float2 RgbFloatToUvOut(float3 rgb, uint mat, bool full, bool is10) {
    float kr = 0.2126, kg = 0.7152, kb = 0.0722;
    if (mat == 1u)      { kr = 0.2990; kg = 0.5870; kb = 0.1140; }
    else if (mat == 2u) { kr = 0.2627; kg = 0.6780; kb = 0.0593; }
    const float y  = kr * rgb.r + kg * rgb.g + kb * rgb.b;
    const float cb = clamp((rgb.b - y) / (2.0 * (1.0 - kb)), -0.5, 0.5);
    const float cr = clamp((rgb.r - y) / (2.0 * (1.0 - kr)), -0.5, 0.5);
    if (is10) {
        const float u10 = round(full ? (cb * 1023.0 + 512.0) : (cb * 896.0 + 512.0));
        const float v10 = round(full ? (cr * 1023.0 + 512.0) : (cr * 896.0 + 512.0));
        return float2(clamp(u10, 0.0, 1023.0), clamp(v10, 0.0, 1023.0)) * (64.0 / 65535.0);
    }
    const float u8 = round(full ? (cb * 255.0 + 128.0) : (cb * 224.0 + 128.0));
    const float v8 = round(full ? (cr * 255.0 + 128.0) : (cr * 224.0 + 128.0));
    return float2(clamp(u8, 0.0, 255.0), clamp(v8, 0.0, 255.0)) / 255.0;
}

float4 YuvToRgba8(int Y, int U, int V) {
    const uint mat = Color & 3u;
    const bool full = (Color & 4u) != 0u;
    const int C = full ? Y : (Y - 16), D = U - 128, E = V - 128;
    int yM = full ? 256 : 298, rv = 459, gu = -55, gv = -136, bu = 541;
    if (full) {
        if (mat == 1u)      { rv = 359; gu = -88; gv = -183; bu = 454; }
        else if (mat == 2u) { rv = 377; gu = -42; gv = -146; bu = 482; }
        else                { rv = 403; gu = -48; gv = -120; bu = 475; }
    } else {
        if (mat == 1u)      { rv = 409; gu = -100; gv = -208; bu = 516; }
        else if (mat == 2u) { rv = 430; gu = -48;  gv = -167; bu = 548; }
    }
    return float4(clamp((yM*C + rv*E + 128) >> 8, 0, 255),
                  clamp((yM*C + gu*D + gv*E + 128) >> 8, 0, 255),
                  clamp((yM*C + bu*D + 128) >> 8, 0, 255), 255.0) / 255.0;
}

int RgbToY8(int R, int G, int B) {
    const uint mat = Color & 3u;
    if ((Color & 4u) != 0u) {
        if (mat == 1u) return clamp((77*R + 150*G + 29*B + 128) >> 8, 0, 255);
        if (mat == 2u) return clamp((67*R + 174*G + 15*B + 128) >> 8, 0, 255);
        return clamp((54*R + 183*G + 19*B + 128) >> 8, 0, 255);
    }
    if (mat == 1u) return clamp(((66*R + 129*G + 25*B + 128) >> 8) + 16, 0, 255);
    if (mat == 2u) return clamp(((58*R + 149*G + 13*B + 128) >> 8) + 16, 0, 255);
    return clamp(((47*R + 157*G + 16*B + 128) >> 8) + 16, 0, 255);
}

int2 RgbToUV8(int R, int G, int B) {
    const uint mat = Color & 3u;
    int u, v;
    if ((Color & 4u) != 0u) {
        if (mat == 1u)      { u = ((-43*R - 85*G + 128*B + 128) >> 8) + 128; v = ((128*R - 107*G - 21*B + 128) >> 8) + 128; }
        else if (mat == 2u) { u = ((-36*R - 92*G + 128*B + 128) >> 8) + 128; v = ((128*R - 118*G - 10*B + 128) >> 8) + 128; }
        else                { u = ((-29*R - 99*G + 128*B + 128) >> 8) + 128; v = ((128*R - 116*G - 12*B + 128) >> 8) + 128; }
    } else {
        if (mat == 1u)      { u = ((-38*R - 74*G + 112*B + 128) >> 8) + 128; v = ((112*R - 94*G  - 18*B + 128) >> 8) + 128; }
        else if (mat == 2u) { u = ((-31*R - 81*G + 112*B + 128) >> 8) + 128; v = ((112*R - 103*G - 9*B  + 128) >> 8) + 128; }
        else                { u = ((-26*R - 87*G + 112*B + 128) >> 8) + 128; v = ((112*R - 102*G - 10*B + 128) >> 8) + 128; }
    }
    return int2(clamp(u, 0, 255), clamp(v, 0, 255));
}
)HLSL";
static const char* kSrcToRgba = R"HLSL(
Texture2D<float>    sY    : register(t0);
Texture2D<float2>   sUV   : register(t1);
RWTexture2D<float4> uRGBA : register(u0);

// 2x2 block per thread: cuts dispatch threads and sUV fetches by 4x at 4K native 100%.
[numthreads(8,8,1)]
void nv12_to_rgba(uint3 tid : SV_DispatchThreadID) {
    const int bx = (int)tid.x * 2, by = (int)tid.y * 2;
    if (bx >= (int)W || by >= (int)H) return;
    const float2 uvRaw = sUV.Load(int3(tid.xy, 0));
    const uint mat = Color & 3u, tf = (Color >> 3) & 3u;
    const bool full = (Color & 4u) != 0u, is10 = (Color & 32u) != 0u;
    if (!is10 && tf == 0u) {
        const int U = (int)(uvRaw.x * 255.0 + 0.5), V = (int)(uvRaw.y * 255.0 + 0.5);
        [unroll] for (int dy = 0; dy < 2; ++dy) {
            const int y = by + dy; if (y >= (int)H) break;
            [unroll] for (int dx = 0; dx < 2; ++dx) {
                const int x = bx + dx; if (x >= (int)W) break;
                uRGBA[int2(x, y)] = YuvToRgba8((int)(sY.Load(int3(x, y, 0)) * 255.0 + 0.5), U, V);
            }
        }
        return;
    }
    [unroll] for (int dy = 0; dy < 2; ++dy) {
        const int y = by + dy; if (y >= (int)H) break;
        [unroll] for (int dx = 0; dx < 2; ++dx) {
            const int x = bx + dx; if (x >= (int)W) break;
            float3 rgb = YuvFloatToRgb(sY.Load(int3(x, y, 0)), uvRaw, mat, full, is10);
            if (tf != 0u) rgb = HdrToProxy(rgb, tf);
            uRGBA[int2(x, y)] = float4(rgb, 1.0);
        }
    }
}

float TapW(int i, float a, float b) { return max(0.0, min((float)i + 1.0, b) - max((float)i, a)); }

// One thread per 2x2 block of scaled pixels: chroma box is hoisted once per 2x2.
[numthreads(8,8,1)]
void nv12_to_rgba_scale_blk(uint3 tid : SV_DispatchThreadID) {
    const int bx = (int)tid.x * 2, by = (int)tid.y * 2;
    if (bx >= (int)SW || by >= (int)SH) return;
    const float sx = (float)W / (float)SW, sy = (float)H / (float)SH;
    const int cw2 = (int)((W + 1u) / 2u), ch2 = (int)((H + 1u) / 2u);
    const float cxa = (float)tid.x * sx, cxb = cxa + sx;
    const float cya = (float)tid.y * sy, cyb = cya + sy;
    float sumU = 0.0, sumV = 0.0, sumC = 0.0;
    for (int j = (int)floor(cya); j < (int)ceil(cyb); ++j) {
        const float wy = TapW(j, cya, cyb);
        if (wy <= 0.0) continue;
        const int cy = min(max(j, 0), ch2 - 1);
        for (int i = (int)floor(cxa); i < (int)ceil(cxb); ++i) {
            const float wx = TapW(i, cxa, cxb);
            if (wx <= 0.0) continue;
            const float2 uv = sUV.Load(int3(min(max(i, 0), cw2 - 1), cy, 0));
            const float w = wx * wy;
            sumU += w * uv.x; sumV += w * uv.y; sumC += w;
        }
    }
    const float avgU = sumU / max(sumC, 1e-6), avgV = sumV / max(sumC, 1e-6);
    const int U = (int)(avgU * 255.0 + 0.5), V = (int)(avgV * 255.0 + 0.5);
    const uint tf = (Color >> 3) & 3u;
    const bool is10 = (Color & 32u) != 0u;
    [unroll] for (int dy = 0; dy < 2; ++dy) {
        const int y = by + dy;
        if (y >= (int)SH) break;
        [unroll] for (int dx = 0; dx < 2; ++dx) {
            const int x = bx + dx;
            if (x >= (int)SW) break;
            const float xa = (float)x * sx, xb = xa + sx;
            const float ya = (float)y * sy, yb = ya + sy;
            float sumY = 0.0, sumW = 0.0;
            for (int j = (int)floor(ya); j < (int)ceil(yb); ++j) {
                const float wy = TapW(j, ya, yb);
                if (wy <= 0.0) continue;
                const int cy = min(max(j, 0), (int)H - 1);
                for (int i = (int)floor(xa); i < (int)ceil(xb); ++i) {
                    const float wx = TapW(i, xa, xb);
                    if (wx <= 0.0) continue;
                    const float w = wx * wy;
                    sumY += w * sY.Load(int3(min(max(i, 0), (int)W - 1), cy, 0));
                    sumW += w;
                }
            }
            const float avgY = sumY / max(sumW, 1e-6);
            if (!is10 && tf == 0u) {
                uRGBA[int2(x, y)] = YuvToRgba8((int)(avgY * 255.0 + 0.5), U, V);
            } else {
                float3 rgb = YuvFloatToRgb(avgY, float2(avgU, avgV), Color & 3u, (Color & 4u) != 0u, is10);
                if (tf != 0u) rgb = HdrToProxy(rgb, tf);
                uRGBA[int2(x, y)] = float4(rgb, 1.0);
            }
        }
    }
}
)HLSL";
// Fused 2x2-block output shaders: native 1:1, scaled classic, and scaled edit-ratio
// (with fp16 editPack + separable exp2 spatial weights + single-pass Y+UV).
static const char* kSrcFromRgba = R"HLSL(
Texture2D<float4>   sRGB  : register(t0);
Texture2D<float4>   sOrig : register(t1);
Texture2D<float>    sY    : register(t2);
Texture2D<float2>   sUV   : register(t3);
Texture2D<float4>   sPack : register(t4);
RWTexture2D<float>  uY    : register(u0);
RWTexture2D<float2> uUV   : register(u1);
RWTexture2D<float4> uPack : register(u2);

static const float kFloor = 1.0 / 255.0;
// -1 / (2 * 0.5^2) * log2(e) = -2.0 * 1.44269504089
static const float kInv2Log2E = -2.88539008178;

float4 ExtrapAt(int2 p) {
    float4 c = sRGB.Load(int3(p, 0));
    if (Gain != 1.0f) c.rgb = saturate(c.rgb + (Gain - 1.0f) * (c.rgb - sOrig.Load(int3(p, 0)).rgb));
    return c;
}

float4 FetchBilinear(Texture2D<float4> tex, float2 p) {
    const float fx = floor(p.x), fy = floor(p.y);
    const float tx = p.x - fx, ty = p.y - fy;
    const int mx = (int)SW - 1, my = (int)SH - 1;
    const int x0 = clamp((int)fx, 0, mx), y0 = clamp((int)fy, 0, my);
    const int x1 = min(x0 + 1, mx), y1 = min(y0 + 1, my);
    return lerp(lerp(tex.Load(int3(x0, y0, 0)), tex.Load(int3(x1, y0, 0)), tx),
                lerp(tex.Load(int3(x0, y1, 0)), tex.Load(int3(x1, y1, 0)), tx), ty);
}

[numthreads(8,8,1)]
void rgba_to_nv12(uint3 tid : SV_DispatchThreadID) {
    const int bx = (int)tid.x * 2, by = (int)tid.y * 2;
    if (bx >= (int)W || by >= (int)H) return;
    const uint mat = Color & 3u, tf = (Color >> 3) & 3u;
    const bool full = (Color & 4u) != 0u, is10 = (Color & 32u) != 0u;
    if (!is10 && tf == 0u) {
        int sr = 0, sg = 0, sb = 0, n = 0;
        [unroll] for (int dy = 0; dy < 2; ++dy) {
            const int y = by + dy; if (y >= (int)H) break;
            [unroll] for (int dx = 0; dx < 2; ++dx) {
                const int x = bx + dx; if (x >= (int)W) break;
                const float4 c = ExtrapAt(int2(x, y));
                const int R = (int)(saturate(c.r) * 255.0 + 0.5);
                const int G = (int)(saturate(c.g) * 255.0 + 0.5);
                const int B = (int)(saturate(c.b) * 255.0 + 0.5);
                uY[int2(x, y)] = (float)RgbToY8(R, G, B) / 255.0;
                sr += R; sg += G; sb += B; ++n;
            }
        }
        const int2 uv = RgbToUV8(sr / max(n, 1), sg / max(n, 1), sb / max(n, 1));
        uUV[int2(tid.x, tid.y)] = float2((float)uv.x, (float)uv.y) / 255.0;
        return;
    }
    const float2 uvRaw = (tf != 0u) ? sUV.Load(int3(tid.xy, 0)) : float2(0.0, 0.0);
    float3 sumRgb = 0.0; int n = 0;
    [unroll] for (int dy = 0; dy < 2; ++dy) {
        const int y = by + dy; if (y >= (int)H) break;
        [unroll] for (int dx = 0; dx < 2; ++dx) {
            const int x = bx + dx; if (x >= (int)W) break;
            float3 rgb;
            if (tf != 0u) {
                const float3 encOrig = YuvFloatToRgb(sY.Load(int3(x, y, 0)), uvRaw, mat, full, is10);
                const float3 linOrig = (tf == 1u) ? PqToLinear(encOrig) : HlgToLinear(encOrig);
                rgb = ApplyHdrRatio(linOrig, saturate(sRGB.Load(int3(x, y, 0)).rgb),
                                    saturate(sOrig.Load(int3(x, y, 0)).rgb), tf);
            } else {
                rgb = saturate(ExtrapAt(int2(x, y)).rgb);
            }
            uY[int2(x, y)] = RgbFloatToYOut(rgb, mat, full, is10);
            sumRgb += rgb; ++n;
        }
    }
    uUV[int2(tid.x, tid.y)] = RgbFloatToUvOut(sumRgb / max((float)n, 1.0), mat, full, is10);
}

[numthreads(8,8,1)]
void rgba_to_nv12_scale(uint3 tid : SV_DispatchThreadID) {
    const int bx = (int)tid.x * 2, by = (int)tid.y * 2;
    if (bx >= (int)W || by >= (int)H) return;
    const uint mat = Color & 3u;
    const bool full = (Color & 4u) != 0u, is10 = (Color & 32u) != 0u;
    const float2 r = float2(SW, SH) / float2(W, H);
    float3 sumRgb = 0.0; int sr = 0, sg = 0, sb = 0, n = 0;
    [unroll] for (int dy = 0; dy < 2; ++dy) {
        const int y = by + dy; if (y >= (int)H) break;
        [unroll] for (int dx = 0; dx < 2; ++dx) {
            const int x = bx + dx; if (x >= (int)W) break;
            const float2 uv = (float2(x, y) + 0.5) * r - 0.5;
            float3 c = FetchBilinear(sRGB, uv).rgb;
            if (Gain != 1.0f) c = saturate(c + (Gain - 1.0f) * (c - FetchBilinear(sOrig, uv).rgb));
            c = saturate(c);
            if (is10) {
                uY[int2(x, y)] = RgbFloatToYOut(c, mat, full, true);
                sumRgb += c;
            } else {
                const int R = (int)(c.r * 255.0 + 0.5), G = (int)(c.g * 255.0 + 0.5), B = (int)(c.b * 255.0 + 0.5);
                uY[int2(x, y)] = (float)RgbToY8(R, G, B) / 255.0;
                sr += R; sg += G; sb += B;
            }
            ++n;
        }
    }
    if (is10) {
        uUV[int2(tid.x, tid.y)] = RgbFloatToUvOut(sumRgb / max((float)n, 1.0), mat, full, true);
    } else {
        const int2 uvOut = RgbToUV8(sr / max(n, 1), sg / max(n, 1), sb / max(n, 1));
        uUV[int2(tid.x, tid.y)] = float2((float)uvOut.x, (float)uvOut.y) / 255.0;
    }
}

[numthreads(8,8,1)]
void edit_pack(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= SW || tid.y >= SH) return;
    const float3 n = max(sRGB.Load(int3(tid.xy, 0)).rgb, kFloor);
    const float3 x = max(sOrig.Load(int3(tid.xy, 0)).rgb, kFloor);
    uPack[tid.xy] = float4(log2(n) - log2(x), log2(max(Lum(x), kFloor)));
}

float3 EditBilinear(float2 pos) {
    const int2 last = int2(SW, SH) - 1;
    const float2 c = clamp(pos, 0.0, (float2)last);
    const int2 b0 = (int2)floor(c), b1 = min(b0 + 1, last);
    const float2 f = c - (float2)b0;
    return lerp(lerp(sPack.Load(int3(b0, 0)).xyz, sPack.Load(int3(b1.x, b0.y, 0)).xyz, f.x),
                lerp(sPack.Load(int3(b0.x, b1.y, 0)).xyz, sPack.Load(int3(b1, 0)).xyz, f.x), f.y);
}

// 4x4 joint bilateral with separable spatial exp2 weights (8 exp2 vs 16 exp) + fp16 pack.
float3 EditJoint(float2 pos, float guideFull) {
    const int2 last = int2(SW, SH) - 1;
    const int2 base = (int2)floor(pos);
    float wx[4], wy[4];
    [unroll] for (int i = 0; i < 4; ++i) {
        const float dx = (float)(base.x + i - 1) - pos.x;
        const float dy = (float)(base.y + i - 1) - pos.y;
        wx[i] = exp2(dx * dx * kInv2Log2E);
        wy[i] = exp2(dy * dy * kInv2Log2E);
    }
    float3 joint = 0.0, spatial = 0.0;
    float jointW = 0.0, spatialW = 0.0;
    [unroll] for (int j = 0; j < 4; ++j) {
        const int ty = clamp(base.y + j - 1, 0, last.y);
        const float wY = wy[j];
        [unroll] for (int i = 0; i < 4; ++i) {
            const float ws = wY * wx[i];
            const float4 s = sPack.Load(int3(clamp(base.x + i - 1, 0, last.x), ty, 0));
            const float dr = guideFull - s.w;
            const float wj = ws * exp2(dr * dr * kInv2Log2E);
            joint += wj * s.xyz; jointW += wj;
            spatial += ws * s.xyz; spatialW += ws;
        }
    }
    return jointW > 1e-6 ? (joint / jointW) : (spatial / spatialW);
}

// Fused 2x2-block edit-ratio composite: computes Y and averages post-composite RGB for UV
// in ONE dispatch (eliminating the separate 2M-thread rgba_to_uv_edit bilateral pass).
[numthreads(8,8,1)]
void rgba_to_nv12_edit(uint3 tid : SV_DispatchThreadID) {
    const int bx = (int)tid.x * 2, by = (int)tid.y * 2;
    if (bx >= (int)W || by >= (int)H) return;
    const uint mat = Color & 3u, tf = (Color >> 3) & 3u;
    const bool full = (Color & 4u) != 0u, is10 = (Color & 32u) != 0u;
    const float2 scale = float2(SW, SH) / float2(W, H);
    const float2 uvRaw = sUV.Load(int3(tid.xy, 0));
    float3 sumRgb = 0.0; int sr = 0, sg = 0, sb = 0, n = 0;
    [unroll] for (int dy = 0; dy < 2; ++dy) {
        const int y = by + dy; if (y >= (int)H) break;
        [unroll] for (int dx = 0; dx < 2; ++dx) {
            const int x = bx + dx; if (x >= (int)W) break;
            const float3 orig = YuvFloatToRgb(sY.Load(int3(x, y, 0)), uvRaw, mat, full, is10);
            const float2 pos  = (float2(x, y) + 0.5) * scale - 0.5;
            float3 c;
            if (tf != 0u) {
                const float3 linOrig = (tf == 1u) ? PqToLinear(orig) : HlgToLinear(orig);
                const float3 pFull   = HdrLinearToProxy(linOrig);
                const float3 e = (Mode >= 2u) ? EditJoint(pos, log2(max(Lum(pFull), kFloor)))
                                              : EditBilinear(pos);
                c = ApplyHdrRatio(linOrig, saturate(pFull * exp2(e)), pFull, tf);
            } else {
                const float3 e = (Mode >= 2u) ? EditJoint(pos, log2(max(Lum(orig), kFloor)))
                                              : EditBilinear(pos);
                c = saturate(orig * exp2(e));
                if (Gain != 1.0f) c = saturate(c + (Gain - 1.0f) * (c - orig));
            }
            if (is10) {
                uY[int2(x, y)] = RgbFloatToYOut(c, mat, full, true);
                sumRgb += c;
            } else {
                const int R = (int)(saturate(c.r) * 255.0 + 0.5);
                const int G = (int)(saturate(c.g) * 255.0 + 0.5);
                const int B = (int)(saturate(c.b) * 255.0 + 0.5);
                uY[int2(x, y)] = (float)RgbToY8(R, G, B) / 255.0;
                sr += R; sg += G; sb += B;
            }
            ++n;
        }
    }
    if (is10) {
        uUV[int2(tid.x, tid.y)] = RgbFloatToUvOut(sumRgb / max((float)n, 1.0), mat, full, true);
    } else {
        const int2 uvOut = RgbToUV8(sr / max(n, 1), sg / max(n, 1), sb / max(n, 1));
        uUV[int2(tid.x, tid.y)] = float2((float)uvOut.x, (float)uvOut.y) / 255.0;
    }
}
)HLSL";
// Zero-copy RGBA shared-texture pre/post shaders (appended to kHlslCommon + kSrcFromRgba:
// reuses sRGB:t0, sOrig:t1, sPack:t4, uPack:u2 and all HDR/Edit helpers with zero duplication).
static const char* kSrcZc = R"HLSL(
float ZcTapW(int i, float a, float b) { return max(0.0, min((float)i + 1.0, b) - max((float)i, a)); }

[numthreads(8,8,1)]
void zc_in(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= SW || tid.y >= SH) return;
    const uint tf = (Color >> 3) & 3u;
    float3 rgb;
    if (SW == W && SH == H) {
        rgb = sRGB.Load(int3(tid.xy, 0)).rgb;
    } else {
        const float sx = (float)W / (float)SW, sy = (float)H / (float)SH;
        const float xa = (float)tid.x * sx, xb = xa + sx, ya = (float)tid.y * sy, yb = ya + sy;
        float3 sum = 0.0; float sumW = 0.0;
        for (int j = (int)floor(ya); j < (int)ceil(yb); ++j) {
            const float wy = ZcTapW(j, ya, yb); if (wy <= 0.0) continue;
            const int cy = clamp(j, 0, (int)H - 1);
            for (int i = (int)floor(xa); i < (int)ceil(xb); ++i) {
                const float wx = ZcTapW(i, xa, xb); if (wx <= 0.0) continue;
                const float w = wx * wy;
                sum += w * sRGB.Load(int3(clamp(i, 0, (int)W - 1), cy, 0)).rgb; sumW += w;
            }
        }
        rgb = sum / max(sumW, 1e-6);
    }
    if (tf != 0u) rgb = HdrToProxy(rgb, tf);
    uPack[tid.xy] = float4(saturate(rgb), 1.0);
}

[numthreads(8,8,1)]
void zc_out(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const uint tf = (Color >> 3) & 3u;
    float3 rgb;
    if (SW == W && SH == H) {
        if (tf != 0u) {
            const float3 encOrig = sPack.Load(int3(tid.xy, 0)).rgb;
            const float3 linOrig = (tf == 1u) ? PqToLinear(encOrig) : HlgToLinear(encOrig);
            rgb = ApplyHdrRatio(linOrig, saturate(sRGB.Load(int3(tid.xy, 0)).rgb),
                                saturate(sOrig.Load(int3(tid.xy, 0)).rgb), tf);
        } else {
            rgb = saturate(ExtrapAt(int2(tid.xy)).rgb);
        }
    } else {
        const float2 uv = (float2(tid.xy) + 0.5) * (float2(SW, SH) / float2(W, H)) - 0.5;
        rgb = FetchBilinear(sRGB, uv).rgb;
        if (Gain != 1.0f) rgb = saturate(rgb + (Gain - 1.0f) * (rgb - FetchBilinear(sOrig, uv).rgb));
        rgb = saturate(rgb);
    }
    uPack[tid.xy] = float4(rgb, 1.0);
}

[numthreads(8,8,1)]
void zc_out_edit(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const uint tf = (Color >> 3) & 3u;
    const float3 orig = sRGB.Load(int3(tid.xy, 0)).rgb;
    const float2 pos  = (float2(tid.xy) + 0.5) * (float2(SW, SH) / float2(W, H)) - 0.5;
    float3 c;
    if (tf != 0u) {
        const float3 linOrig = (tf == 1u) ? PqToLinear(orig) : HlgToLinear(orig);
        const float3 pFull   = HdrLinearToProxy(linOrig);
        const float3 e = (Mode >= 2u) ? EditJoint(pos, log2(max(Lum(pFull), kFloor))) : EditBilinear(pos);
        c = ApplyHdrRatio(linOrig, saturate(pFull * exp2(e)), pFull, tf);
    } else {
        const float3 e = (Mode >= 2u) ? EditJoint(pos, log2(max(Lum(orig), kFloor))) : EditBilinear(pos);
        c = saturate(orig * exp2(e));
        if (Gain != 1.0f) c = saturate(c + (Gain - 1.0f) * (c - orig));
    }
    uPack[tid.xy] = float4(c, 1.0);
}
)HLSL";
// ------------------------------------------------ optical flow shaders (A & B)
static const char* kSrcFlow = R"HLSL(
cbuffer Params : register(b0) {
    uint W; uint H; uint SrcW; uint SrcH;
    float ScaleX; float ScaleY; uint Mode; uint Pad0;
};
Texture2D<float>    sLumaA   : register(t0);
Texture2D<float>    sLumaB   : register(t1);
Texture2D<float2>   sCoarse  : register(t2);
RWTexture2D<float>  uLumaOut : register(u0);
RWTexture2D<float2> uFlowOut : register(u1);

[numthreads(8,8,1)]
void flow_down_y(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const int x0 = min((int)(tid.x * ((float)SrcW / (float)W)), (int)SrcW - 1);
    const int y0 = min((int)(tid.y * ((float)SrcH / (float)H)), (int)SrcH - 1);
    const int x1 = min(x0 + 1, (int)SrcW - 1), y1 = min(y0 + 1, (int)SrcH - 1);
    uLumaOut[tid.xy] = 0.25f * (sLumaA.Load(int3(x0,y0,0)) + sLumaA.Load(int3(x1,y0,0)) +
                                sLumaA.Load(int3(x0,y1,0)) + sLumaA.Load(int3(x1,y1,0)));
}

[numthreads(8,8,1)]
void flow_down_2x(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const int x0 = min((int)tid.x * 2, (int)SrcW - 1), y0 = min((int)tid.y * 2, (int)SrcH - 1);
    const int x1 = min(x0 + 1, (int)SrcW - 1), y1 = min(y0 + 1, (int)SrcH - 1);
    uLumaOut[tid.xy] = 0.25f * (sLumaA.Load(int3(x0,y0,0)) + sLumaA.Load(int3(x1,y0,0)) +
                                sLumaA.Load(int3(x0,y1,0)) + sLumaA.Load(int3(x1,y1,0)));
}

float LoadClamped(Texture2D<float> tex, int2 p, int2 last) { return tex.Load(int3(clamp(p, int2(0,0), last), 0)); }

float PatchSad(int2 p, int2 mv, int rad, int2 last) {
    float sad = 0.0f;
    for (int oy = -rad; oy <= rad; ++oy)
        for (int ox = -rad; ox <= rad; ++ox)
            sad += abs(LoadClamped(sLumaA, p + int2(ox, oy), last) -
                       LoadClamped(sLumaB, p + int2(ox, oy) + mv, last));
    return sad;
}

float SubpixelOffset(float sL, float sC, float sR) {
    float denom = sL + sR - 2.0f * sC;
    return (denom <= 1e-4f) ? 0.0f : clamp(0.5f * (sL - sR) / denom, -0.5f, 0.5f);
}

[numthreads(8,8,1)]
void flow_coarse(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const int2 p = (int2)tid.xy, last = int2((int)W - 1, (int)H - 1);
    int2 bestMv = 0; float bestCost = PatchSad(p, 0, 2, last);
    for (int dy = -3; dy <= 3; ++dy)
        for (int dx = -3; dx <= 3; ++dx) {
            if (!dx && !dy) continue;
            float cost = PatchSad(p, int2(dx, dy), 2, last) + 0.008f * (float)(dx*dx + dy*dy);
            if (cost < bestCost) { bestCost = cost; bestMv = int2(dx, dy); }
        }
    float sC = PatchSad(p, bestMv, 2, last);
    uFlowOut[tid.xy] = float2((float)bestMv.x + SubpixelOffset(PatchSad(p, bestMv + int2(-1,0), 2, last), sC, PatchSad(p, bestMv + int2(1,0), 2, last)),
                              (float)bestMv.y + SubpixelOffset(PatchSad(p, bestMv + int2(0,-1), 2, last), sC, PatchSad(p, bestMv + int2(0,1), 2, last)));
}

[numthreads(8,8,1)]
void flow_refine(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const int2 p = (int2)tid.xy, last = int2((int)W - 1, (int)H - 1), clast = int2((int)SrcW - 1, (int)SrcH - 1);
    const int2 cp = clamp(p >> 1, int2(0,0), clast);
    const int rad = (Mode >= 2u) ? 2 : 1;
    const float reg = (rad >= 2) ? 0.004f : 0.0018f;
    int2 cands[6] = {
        (int2)round(sCoarse.Load(int3(cp, 0)) * 2.0f),
        (int2)round(sCoarse.Load(int3(clamp(cp + int2(-1,0), 0, clast), 0)) * 2.0f),
        (int2)round(sCoarse.Load(int3(clamp(cp + int2( 1,0), 0, clast), 0)) * 2.0f),
        (int2)round(sCoarse.Load(int3(clamp(cp + int2(0,-1), 0, clast), 0)) * 2.0f),
        (int2)round(sCoarse.Load(int3(clamp(cp + int2(0, 1), 0, clast), 0)) * 2.0f),
        int2(0, 0)
    };
    int2 initMv = 0; float initBest = 1e30f;
    [unroll] for (int i = 0; i < 6; ++i) {
        int2 mv = clamp(cands[i], int2(-32,-32), int2(32,32));
        float cost = PatchSad(p, mv, rad, last) + reg * dot((float2)mv, (float2)mv);
        if (cost < initBest) { initBest = cost; initMv = mv; }
    }
    int2 bestMv = initMv; float bestCost = initBest;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dy) continue;
            int2 mv = initMv + int2(dx, dy);
            float cost = PatchSad(p, mv, rad, last) + reg * dot((float2)mv, (float2)mv);
            if (cost < bestCost) { bestCost = cost; bestMv = mv; }
        }
    float sC = PatchSad(p, bestMv, rad, last);
    uFlowOut[tid.xy] = float2((float)bestMv.x + SubpixelOffset(PatchSad(p, bestMv + int2(-1,0), rad, last), sC, PatchSad(p, bestMv + int2(1,0), rad, last)),
                              (float)bestMv.y + SubpixelOffset(PatchSad(p, bestMv + int2(0,-1), rad, last), sC, PatchSad(p, bestMv + int2(0,1), rad, last)));
}

void Swap2(inout float a, inout float b) { float lo = min(a, b); b = max(a, b); a = lo; }
float Median9(float v[9]) {
    Swap2(v[1],v[2]); Swap2(v[4],v[5]); Swap2(v[7],v[8]);
    Swap2(v[0],v[1]); Swap2(v[3],v[4]); Swap2(v[6],v[7]);
    Swap2(v[1],v[2]); Swap2(v[4],v[5]); Swap2(v[7],v[8]);
    Swap2(v[0],v[3]); Swap2(v[5],v[8]); Swap2(v[4],v[7]);
    Swap2(v[3],v[6]); Swap2(v[1],v[4]); Swap2(v[2],v[5]);
    Swap2(v[4],v[7]); Swap2(v[4],v[2]); Swap2(v[6],v[4]); Swap2(v[4],v[2]);
    return v[4];
}

[numthreads(8,8,1)]
void flow_upsample(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const int2 flast = int2((int)SrcW - 1, (int)SrcH - 1);
    const int2 fc = clamp(int2((int)((tid.x + 0.5f) * (float)SrcW / (float)W),
                               (int)((tid.y + 0.5f) * (float)SrcH / (float)H)), int2(0,0), flast);
    float vx[9], vy[9]; int k = 0;
    [unroll] for (int dy = -1; dy <= 1; ++dy)
        [unroll] for (int dx = -1; dx <= 1; ++dx) {
            float2 f = sCoarse.Load(int3(clamp(fc + int2(dx, dy), int2(0,0), flast), 0));
            vx[k] = f.x; vy[k] = f.y; ++k;
        }
    uFlowOut[tid.xy] = clamp(float2(Median9(vx) * ScaleX, Median9(vy) * ScaleY), float2(-64,-64), float2(64,64));
}
)HLSL";
static const char* kSrcNvofToMv = R"HLSL(
cbuffer Params : register(b0) {
    uint W; uint H; uint SrcW; uint SrcH;
    float ScaleX; float ScaleY; float GridStepX; float GridStepY;
};
Texture2D<int2>     sNvof    : register(t0);
RWTexture2D<float2> uFlowOut : register(u1);

[numthreads(8,8,1)]
void flow_nvof_to_mv(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= W || tid.y >= H) return;
    const float2 p = float2(((float)tid.x + 0.5f) * GridStepX - 0.5f,
                            ((float)tid.y + 0.5f) * GridStepY - 0.5f);
    const int2 last = int2((int)SrcW - 1, (int)SrcH - 1);
    const float2 c = clamp(p, 0.0f, (float2)last);
    const int2 b0 = (int2)floor(c), b1 = min(b0 + 1, last);
    const float2 f = c - (float2)b0;
    float2 v = lerp(lerp((float2)sNvof.Load(int3(b0, 0)), (float2)sNvof.Load(int3(b1.x, b0.y, 0)), f.x),
                    lerp((float2)sNvof.Load(int3(b0.x, b1.y, 0)), (float2)sNvof.Load(int3(b1, 0)), f.x), f.y);
    uFlowOut[tid.xy] = clamp(float2(v.x * ScaleX, v.y * ScaleY), float2(-128,-128), float2(128,128));
}
)HLSL";
// --------------------------------------------------------------- state
enum {
    kDescSrvY = 0, kDescSrvUV = 1,
    kDescUavA = 2, kDescSrvA  = 3, kDescUavB = 4, kDescSrvB = 5,
    kDescUavOutY = 6, kDescUavOutUV = 7,
    kDescUavZeroMV = 8, kDescUavZeroDepth = 9, kDescSrvOrig = 10,
    kDescSrvPyrBase = 11,  // 11..18
    kDescUavPyrBase = 19,  // 19..26
    kDescSrvFlowBase = 27, // 27..30
    kDescUavFlowBase = 31, // 31..34
    kDescSrvNvofOut  = 35,
    kDescSrvEditPack = 36, kDescUavEditPack = 37,
    kDescUavOutY1    = 38, kDescUavOutUV1   = 39,
    kDescSrvZcIn     = 40, kDescUavZcOut    = 41,
    kDescCount       = 42
};
enum { kFlowLevels = 4, kThumbW = 64, kThumbH = 36, kCmdSlots = 4 };
struct State {
    ID3D12Device*              dev            = nullptr;
    ID3D12CommandQueue*        queue          = nullptr;
    ID3D12Fence*               fence          = nullptr;
    HANDLE                     fenceEvent     = nullptr;
    uint64_t                   fenceValue     = 0;
    ID3D12CommandQueue*        copyQueue      = nullptr;
    ID3D12Fence*               copyFence      = nullptr;
    uint64_t                   copyFenceValue = 0;
    ID3D12QueryHeap*           tsHeap         = nullptr;
    ID3D12Resource*            tsBuf          = nullptr;
    uint64_t*                  tsMap          = nullptr;
    uint64_t                   tsFreq         = 0;
    volatile double            lastGpuMs      = 0.0;
    // Direct command ring (kCmdSlots=4 for zero-copy, first kPipeSlots=2 for YUV staging)
    ID3D12CommandAllocator*    alloc[kCmdSlots]          = {};
    ID3D12GraphicsCommandList* cmd[kCmdSlots]            = {};
    ID3D12CommandAllocator*    copyAlloc[kPipeSlots]     = {};
    ID3D12GraphicsCommandList* copyCmd[kPipeSlots]       = {};
    ID3D12Resource*            upY[kPipeSlots]           = {};
    ID3D12Resource*            upUV[kPipeSlots]          = {};
    ID3D12Resource*            rbY[kPipeSlots]           = {};
    ID3D12Resource*            rbUV[kPipeSlots]          = {};
    uint8_t*                   upYMap[kPipeSlots]        = {};
    uint8_t*                   upUVMap[kPipeSlots]       = {};
    uint8_t*                   rbYMap[kPipeSlots]        = {};
    uint8_t*                   rbUVMap[kPipeSlots]       = {};
    HANDLE                     slotEvent[kCmdSlots]      = {};
    uint64_t                   slotFence[kCmdSlots]      = {};
    uint64_t                   slotCopyFence[kPipeSlots] = {};
    bool                       slotBusy[kPipeSlots]      = {};
    int                        zcSlot                    = 0;
    double                     slotT0[kPipeSlots]        = {};
    double                     slotUpMs[kPipeSlots]      = {};
    double                     slotRecMs[kPipeSlots]     = {};
    double                     slotSubMs[kPipeSlots]     = {};
    int                        nextSlot = 0;
    SRWLOCK                    slotLock = SRWLOCK_INIT;
    CONDITION_VARIABLE         slotCv   = CONDITION_VARIABLE_INIT;
    ID3D12RootSignature*  rootSig         = nullptr;
    ID3D12PipelineState*  psoToRgba       = nullptr;
    ID3D12PipelineState*  psoToRgbaScale  = nullptr;
    ID3D12PipelineState*  psoNv12         = nullptr;
    ID3D12PipelineState*  psoNv12Scale    = nullptr;
    ID3D12PipelineState*  psoEditPack     = nullptr;
    ID3D12PipelineState*  psoNv12Edit     = nullptr;
    // Flow PSOs (compiled lazily on first flowMode != Off)
    ID3D12PipelineState*  psoFlowDownY    = nullptr;
    ID3D12PipelineState*  psoFlowDown2x   = nullptr;
    ID3D12PipelineState*  psoFlowCoarse   = nullptr;
    ID3D12PipelineState*  psoFlowRefine   = nullptr;
    ID3D12PipelineState*  psoFlowUpsample = nullptr;
    ID3D12PipelineState*  psoNvofToMv     = nullptr;
    bool                  flowPsosBuilt   = false;
    ID3D12PipelineState*  psoZcIn         = nullptr;
    ID3D12PipelineState*  psoZcOut        = nullptr;
    ID3D12PipelineState*  psoZcOutEdit    = nullptr;
    bool                  zcPsosBuilt     = false;
    ID3D12Fence*          zcFence         = nullptr;
    ID3D12Resource*       zcInTex         = nullptr;
    ID3D12Resource*       zcOutTex        = nullptr;
    HANDLE                zcInHandle      = nullptr;
    HANDLE                zcOutHandle     = nullptr;
    int                   zcW = 0, zcH = 0, zcInFmt = 0, zcOutFmt = 0;
    ID3D12DescriptorHeap* heap = nullptr;
    UINT                  descStride = 0;
    // GPU-only frame textures (accessed strictly sequentially on the single Direct queue)
    ID3D12Resource* yTex = nullptr, * uvTex = nullptr;
    ID3D12Resource* texA = nullptr, * texB = nullptr, * texOrig = nullptr;
    ID3D12Resource* editPack = nullptr;
    ID3D12Resource* outYTex[kPipeSlots] = {}, * outUVTex[kPipeSlots] = {};
    ID3D12Resource* zeroMV = nullptr, * zeroDepth = nullptr;
    // Lazy optical-flow resources
    ID3D12Resource* pyrTex[2][kFlowLevels] = {};
    ID3D12Resource* flowLvl[kFlowLevels]   = {};
    int             pyrW[kFlowLevels] = {}, pyrH[kFlowLevels] = {};
    bool            pyrBuilt = false;
    int             pyrParity = 0;
    bool            flowHasPrev = false;
    NvofSession     nvof;
    bool            nvofTried = false;
    int             nvofParity = 0;
    bool            nvofFallbackLogged = false;
    bool            nvofHasPrev = false;
    int             lastFlowMode = kFlowOff;
    uint8_t         prevThumb[kThumbW * kThumbH] = {};
    bool            thumbValid = false;
    float           thumbSadEma = 0.0f;
    float           lastSceneSad = 0.0f;
    bool            lastSceneCut = false;
    UINT yPitch = 0, uvPitch = 0;
    int  cw = 0, ch = 0;
    HMODULE d3dcompiler = nullptr;
    FnD3DCompile fnD3DCompile = nullptr;
    HMODULE snippet = nullptr;
    FnInitExt fnInitExt = nullptr;
    FnCreateFeature fnCreate = nullptr;
    FnEvaluateFeature fnEval = nullptr;
    FnReleaseFeature fnRelease = nullptr;
    NVSDK_NGX_Handle*    features[kMaxLayers] = {};
    int                  nFeatures = 0;
    NVSDK_NGX_Parameter* params = nullptr;
    int  w = 0, h = 0, sw = 0, sh = 0, scalePct = 100;
    bool is10Bit = false;
    int  modelPreset = 0;
    bool modelFellBack = false;
    Options opt;
    GuidanceProbe guidance;
    bool guidanceDirty = false;
    bool ready = false;
};
static State   g;
static bool    g_ngxInited = false;
static wchar_t g_dirW[MAX_PATH] = {0};
static D3D12_CPU_DESCRIPTOR_HANDLE DescCpu(int i) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = g.heap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += (SIZE_T)i * g.descStride;
    return h;
}
static D3D12_GPU_DESCRIPTOR_HANDLE DescGpu(int i) {
    D3D12_GPU_DESCRIPTOR_HANDLE h = g.heap->GetGPUDescriptorHandleForHeapStart();
    h.ptr += (UINT64)i * g.descStride;
    return h;
}
static void MakeSrv(ID3D12Resource* r, DXGI_FORMAT fmt, int slot) {
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Format = fmt; d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Texture2D.MipLevels = 1;
    g.dev->CreateShaderResourceView(r, &d, DescCpu(slot));
}
static void MakeUav(ID3D12Resource* r, DXGI_FORMAT fmt, int slot) {
    D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
    d.Format = fmt; d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    g.dev->CreateUnorderedAccessView(r, nullptr, &d, DescCpu(slot));
}
static void CopyToTex(ID3D12GraphicsCommandList* c, ID3D12Resource* tex,
                      ID3D12Resource* buf, UINT w, UINT h, UINT pitch, DXGI_FORMAT fmt) {
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = tex; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = buf; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint = { fmt, w, h, 1, pitch };
    c->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
}
static void CopyFromTex(ID3D12GraphicsCommandList* c, ID3D12Resource* buf,
                        ID3D12Resource* tex, UINT w, UINT h, UINT pitch, DXGI_FORMAT fmt) {
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = buf; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint = { fmt, w, h, 1, pitch };
    src.pResource = tex; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    c->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
}
static bool CompilePso(const char* src, const char* entry, ID3D12PipelineState** out, const char* name) {
    if (!g.fnD3DCompile) return false;
    ID3DBlob* code = nullptr, * err = nullptr;
    HRESULT h = g.fnD3DCompile(src, strlen(src), name, nullptr, nullptr, entry,
                               "cs_5_0", (1u << 15), 0, &code, &err);
    if (FAILED(h)) {
        ELog("compile %s failed: %s", name, err ? (const char*)err->GetBufferPointer() : "?");
        if (err) err->Release();
        return false;
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = g.rootSig;
    pd.CS = { code->GetBufferPointer(), code->GetBufferSize() };
    h = g.dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(out));
    code->Release();
    if (FAILED(h)) { ELog("CreateComputePipelineState(%s) 0x%08X", name, (unsigned)h); return false; }
    return true;
}
static bool EnsureRootSigAndCompiler() {
    if (!g.rootSig) {
        D3D12_DESCRIPTOR_RANGE ranges[8] = {};
        const D3D12_DESCRIPTOR_RANGE_TYPE rTypes[8] = {
            D3D12_DESCRIPTOR_RANGE_TYPE_SRV, D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
            D3D12_DESCRIPTOR_RANGE_TYPE_UAV, D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
            D3D12_DESCRIPTOR_RANGE_TYPE_SRV, D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
            D3D12_DESCRIPTOR_RANGE_TYPE_SRV, D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
        };
        const UINT rRegs[8] = { 0, 1, 0, 1, 2, 3, 4, 2 };
        D3D12_ROOT_PARAMETER rp[9] = {};
        rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        rp[0].Constants = { 0, 0, 8 };
        rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        for (int i = 0; i < 8; ++i) {
            ranges[i].RangeType = rTypes[i]; ranges[i].NumDescriptors = 1; ranges[i].BaseShaderRegister = rRegs[i];
            rp[1 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            rp[1 + i].DescriptorTable = { 1, &ranges[i] };
            rp[1 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        D3D12_ROOT_SIGNATURE_DESC rs{ 9, rp, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE };
        ID3DBlob* sig = nullptr, * err = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            ELog("SerializeRootSignature failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
            if (err) err->Release();
            return false;
        }
        HRESULT hr = g.dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&g.rootSig));
        sig->Release();
        if (FAILED(hr)) { ELog("CreateRootSignature 0x%08X", (unsigned)hr); return false; }
    }
    if (!g.d3dcompiler) {
        g.d3dcompiler = LoadLibraryW(L"d3dcompiler_47.dll");
        if (!g.d3dcompiler) { ELog("d3dcompiler_47.dll missing"); return false; }
    }
    if (!g.fnD3DCompile) {
        g.fnD3DCompile = (FnD3DCompile)GetProcAddress(g.d3dcompiler, "D3DCompile");
        if (!g.fnD3DCompile) { ELog("D3DCompile not found"); return false; }
    }
    return true;
}
static bool CreateRootSigAndCorePipelines() {
    if (!EnsureRootSigAndCompiler()) return false;
    const std::string srcIn  = std::string(kHlslCommon) + kSrcToRgba;
    const std::string srcOut = std::string(kHlslCommon) + kSrcFromRgba;
    struct { const char* src; const char* entry; ID3D12PipelineState** out; const char* name; } jobs[] = {
        { srcIn.c_str(),  "nv12_to_rgba",           &g.psoToRgba,      "nv12_to_rgba" },
        { srcIn.c_str(),  "nv12_to_rgba_scale_blk", &g.psoToRgbaScale, "nv12_to_rgba_scale_blk" },
        { srcOut.c_str(), "rgba_to_nv12",           &g.psoNv12,        "rgba_to_nv12" },
        { srcOut.c_str(), "rgba_to_nv12_scale",     &g.psoNv12Scale,   "rgba_to_nv12_scale" },
        { srcOut.c_str(), "edit_pack",              &g.psoEditPack,    "edit_pack" },
        { srcOut.c_str(), "rgba_to_nv12_edit",      &g.psoNv12Edit,    "rgba_to_nv12_edit" },
    };
    for (auto& j : jobs) if (!*j.out && !CompilePso(j.src, j.entry, j.out, j.name)) return false;
    return true;
}
static bool EnsureFlowPsos() {
    if (g.flowPsosBuilt) return true;
    struct { const char* src; const char* entry; ID3D12PipelineState** out; const char* name; } jobs[] = {
        { kSrcFlow,     "flow_down_y",     &g.psoFlowDownY,    "flow_down_y" },
        { kSrcFlow,     "flow_down_2x",    &g.psoFlowDown2x,   "flow_down_2x" },
        { kSrcFlow,     "flow_coarse",     &g.psoFlowCoarse,   "flow_coarse" },
        { kSrcFlow,     "flow_refine",     &g.psoFlowRefine,   "flow_refine" },
        { kSrcFlow,     "flow_upsample",   &g.psoFlowUpsample, "flow_upsample" },
        { kSrcNvofToMv, "flow_nvof_to_mv", &g.psoNvofToMv,     "flow_nvof_to_mv" },
    };
    for (auto& j : jobs) if (!CompilePso(j.src, j.entry, j.out, j.name)) return false;
    g.flowPsosBuilt = true;
    return true;
}
static bool EnsureZcPsos() {
    if (g.zcPsosBuilt) return true;
    const std::string src = std::string(kHlslCommon) + kSrcFromRgba + kSrcZc;
    struct { const char* entry; ID3D12PipelineState** out; } jobs[] = {
        { "zc_in", &g.psoZcIn }, { "zc_out", &g.psoZcOut }, { "zc_out_edit", &g.psoZcOutEdit },
    };
    for (auto& j : jobs) if (!CompilePso(src.c_str(), j.entry, j.out, j.entry)) return false;
    g.zcPsosBuilt = true;
    return true;
}
static bool EnsureFlowPyramid() {
    if (g.pyrBuilt) return true;
    if (!EnsureFlowPsos()) return false;
    for (int l = 0; l < kFlowLevels; ++l) {
        g.pyrW[l] = (l == 0) ? ((g.sw / 2 > 16) ? g.sw / 2 : 16)
                             : (((g.pyrW[l - 1] + 1) / 2 > 8) ? (g.pyrW[l - 1] + 1) / 2 : 8);
        g.pyrH[l] = (l == 0) ? ((g.sh / 2 > 16) ? g.sh / 2 : 16)
                             : (((g.pyrH[l - 1] + 1) / 2 > 8) ? (g.pyrH[l - 1] + 1) / 2 : 8);
        g.pyrTex[0][l] = CreateTex(g.dev, DXGI_FORMAT_R8_UNORM,     (UINT)g.pyrW[l], (UINT)g.pyrH[l], true);
        g.pyrTex[1][l] = CreateTex(g.dev, DXGI_FORMAT_R8_UNORM,     (UINT)g.pyrW[l], (UINT)g.pyrH[l], true);
        g.flowLvl[l]   = CreateTex(g.dev, DXGI_FORMAT_R16G16_FLOAT, (UINT)g.pyrW[l], (UINT)g.pyrH[l], true);
        if (!g.pyrTex[0][l] || !g.pyrTex[1][l] || !g.flowLvl[l]) return false;
        MakeSrv(g.pyrTex[0][l], DXGI_FORMAT_R8_UNORM,     kDescSrvPyrBase + l);
        MakeUav(g.pyrTex[0][l], DXGI_FORMAT_R8_UNORM,     kDescUavPyrBase + l);
        MakeSrv(g.pyrTex[1][l], DXGI_FORMAT_R8_UNORM,     kDescSrvPyrBase + kFlowLevels + l);
        MakeUav(g.pyrTex[1][l], DXGI_FORMAT_R8_UNORM,     kDescUavPyrBase + kFlowLevels + l);
        MakeSrv(g.flowLvl[l],   DXGI_FORMAT_R16G16_FLOAT, kDescSrvFlowBase + l);
        MakeUav(g.flowLvl[l],   DXGI_FORMAT_R16G16_FLOAT, kDescUavFlowBase + l);
    }
    g.pyrBuilt = true;
    return true;
}
static bool EnsureNvofReady() {
    if (g.nvof.Ready()) return true;
    if (g.nvofTried || !g.ready || g.is10Bit || !g.dev || !g.heap) return false;
    g.nvofTried = true;
    if (!EnsureFlowPsos()) return false;
    if (g.nvof.Init(g.dev, g.queue, g.w, g.h)) {
        MakeSrv(g.nvof.OutTex(), DXGI_FORMAT_R16G16_SINT, kDescSrvNvofOut);
        ELog("nvof: %s", g.nvof.Status());
        return true;
    }
    ELog("nvof: unavailable (%s)", g.nvof.Status());
    return false;
}
static bool CreateFrameResources(int w, int h, int sw, int sh, bool is10Bit) {
    const int cw = (w + 1) / 2, ch = (h + 1) / 2;
    g.w = w; g.h = h; g.cw = cw; g.ch = ch; g.sw = sw; g.sh = sh; g.is10Bit = is10Bit;
    const DXGI_FORMAT fmtY    = is10Bit ? DXGI_FORMAT_R16_UNORM         : DXGI_FORMAT_R8_UNORM;
    const DXGI_FORMAT fmtUV   = is10Bit ? DXGI_FORMAT_R16G16_UNORM      : DXGI_FORMAT_R8G8_UNORM;
    const DXGI_FORMAT fmtWork = is10Bit ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    g.yPitch  = Align256((UINT)w  * (is10Bit ? 2u : 1u));
    g.uvPitch = Align256((UINT)cw * (is10Bit ? 4u : 2u));
    g.yTex      = CreateTex(g.dev, fmtY,    w, h, true);
    g.uvTex     = CreateTex(g.dev, fmtUV,   cw, ch, true);
    g.texA      = CreateTex(g.dev, fmtWork, sw, sh, true);
    g.texB      = CreateTex(g.dev, fmtWork, sw, sh, true);
    g.texOrig   = CreateTex(g.dev, fmtWork, sw, sh, true);
    // FP16 editPack cuts VRAM and 4x4 joint-bilateral fetch bandwidth in half.
    if (sw < w) g.editPack = CreateTex(g.dev, DXGI_FORMAT_R16G16B16A16_FLOAT, sw, sh, true);
    for (int s = 0; s < kPipeSlots; ++s) {
        g.outYTex[s]  = CreateTex(g.dev, fmtY,  w,  h,  true);
        g.outUVTex[s] = CreateTex(g.dev, fmtUV, cw, ch, true);
    }
    g.zeroMV    = CreateTex(g.dev, DXGI_FORMAT_R16G16_FLOAT, sw, sh, true);
    g.zeroDepth = CreateTex(g.dev, DXGI_FORMAT_R32_FLOAT,    sw, sh, true);
    g.pyrBuilt = false; g.pyrParity = 0; g.flowHasPrev = false;
    g.nvofTried = false; g.nvofParity = 0; g.nvofHasPrev = false; g.nvofFallbackLogged = false;
    g.thumbValid = false; g.thumbSadEma = 0.0f; g.lastSceneSad = 0.0f; g.lastSceneCut = false;
    g.lastFlowMode = g.opt.flowMode;
    g.nextSlot = 0; g.zcSlot = 0;
    for (int s = 0; s < kCmdSlots; ++s) g.slotFence[s] = 0;
    bool stageOk = true;
    D3D12_RANGE noRead{ 0, 0 };
    for (int s = 0; s < kPipeSlots; ++s) {
        g.slotBusy[s] = false; g.slotFence[s] = 0; g.slotCopyFence[s] = 0;
        g.upY[s]  = CreateBuf(g.dev, (UINT64)g.yPitch  * h,  D3D12_HEAP_TYPE_UPLOAD,   D3D12_RESOURCE_STATE_GENERIC_READ);
        g.upUV[s] = CreateBuf(g.dev, (UINT64)g.uvPitch * ch, D3D12_HEAP_TYPE_UPLOAD,   D3D12_RESOURCE_STATE_GENERIC_READ);
        g.rbY[s]  = CreateBuf(g.dev, (UINT64)g.yPitch  * h,  D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        g.rbUV[s] = CreateBuf(g.dev, (UINT64)g.uvPitch * ch, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        if (!g.outYTex[s] || !g.outUVTex[s] || !g.upY[s] || !g.upUV[s] || !g.rbY[s] || !g.rbUV[s] ||
            FAILED(g.upY[s]->Map(0, &noRead, (void**)&g.upYMap[s])) ||
            FAILED(g.upUV[s]->Map(0, &noRead, (void**)&g.upUVMap[s])) ||
            FAILED(g.rbY[s]->Map(0, nullptr, (void**)&g.rbYMap[s])) ||
            FAILED(g.rbUV[s]->Map(0, nullptr, (void**)&g.rbUVMap[s]))) {
            stageOk = false;
        }
    }
    if (!stageOk || !g.yTex || !g.uvTex || !g.texA || !g.texB || !g.texOrig ||
        (sw < w && !g.editPack) || !g.zeroMV || !g.zeroDepth) {
        ELog("frame resource allocation failed at %dx%d (net %dx%d, 10bit=%d)", w, h, sw, sh, is10Bit ? 1 : 0);
        return false;
    }
    D3D12_DESCRIPTOR_HEAP_DESC hd{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kDescCount,
                                   D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    if (FAILED(g.dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g.heap)))) { ELog("descriptor heap failed"); return false; }
    g.descStride = g.dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    MakeSrv(g.yTex,     fmtY,    kDescSrvY);
    MakeSrv(g.uvTex,    fmtUV,   kDescSrvUV);
    MakeUav(g.texA,     fmtWork, kDescUavA);
    MakeSrv(g.texA,     fmtWork, kDescSrvA);
    MakeUav(g.texB,     fmtWork, kDescUavB);
    MakeSrv(g.texB,     fmtWork, kDescSrvB);
    MakeSrv(g.texOrig,  fmtWork, kDescSrvOrig);
    if (g.editPack) {
        MakeSrv(g.editPack, DXGI_FORMAT_R16G16B16A16_FLOAT, kDescSrvEditPack);
        MakeUav(g.editPack, DXGI_FORMAT_R16G16B16A16_FLOAT, kDescUavEditPack);
    }
    MakeUav(g.outYTex[0],  fmtY,                    kDescUavOutY);
    MakeUav(g.outUVTex[0], fmtUV,                   kDescUavOutUV);
    MakeUav(g.outYTex[1],  fmtY,                    kDescUavOutY1);
    MakeUav(g.outUVTex[1], fmtUV,                   kDescUavOutUV1);
    MakeUav(g.zeroMV,      DXGI_FORMAT_R16G16_FLOAT,kDescUavZeroMV);
    MakeUav(g.zeroDepth,   DXGI_FORMAT_R32_FLOAT,   kDescUavZeroDepth);
    // Clear zeroMV / zeroDepth once and leave permanently in SRV state.
    g.alloc[0]->Reset();
    g.cmd[0]->Reset(g.alloc[0], nullptr);
    const BarrierSpec zPre[] = {
        { g.zeroMV,    D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
        { g.zeroDepth, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
    };
    BarrierBatch(g.cmd[0], zPre, _countof(zPre));
    const float mv4[4] = { g.guidance.mvX, g.guidance.mvY, 0.0f, 0.0f };
    const float dp4[4] = { g.guidance.depthValue, 0.0f, 0.0f, 0.0f };
    g.cmd[0]->ClearUnorderedAccessViewFloat(DescGpu(kDescUavZeroMV), DescCpu(kDescUavZeroMV), g.zeroMV, mv4, 0, nullptr);
    g.cmd[0]->ClearUnorderedAccessViewFloat(DescGpu(kDescUavZeroDepth), DescCpu(kDescUavZeroDepth), g.zeroDepth, dp4, 0, nullptr);
    g.guidanceDirty = false;
    const BarrierSpec zPost[] = {
        { g.zeroMV,    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
        { g.zeroDepth, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
    };
    BarrierBatch(g.cmd[0], zPost, _countof(zPost));
    g.cmd[0]->Close();
    ID3D12CommandList* lists[] = { g.cmd[0] };
    g.queue->ExecuteCommandLists(1, lists);
    g.queue->Signal(g.fence, ++g.fenceValue);
    return WaitForFence(g.fence, g.fenceEvent, g.fenceValue);
}
// ------------------------------------------------------------ NGX bring-up
static const char* kProjectId = "7c134ab9-9677-4af5-a2b2-bca943350861";
static const unsigned long long kAppId = 0x0876232CULL;
static bool CreateDeviceQueueAndCmd() {
    IDXGIFactory6* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) { ELog("CreateDXGIFactory1 failed"); return false; }
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC d{}; adapter->GetDesc(&d);
        if (d.VendorId == 0x10DE) break;
        adapter->Release(); adapter = nullptr;
    }
    if (!adapter) { factory->Release(); ELog("no NVIDIA adapter"); return false; }
    HRESULT hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.dev));
    adapter->Release(); factory->Release();
    if (FAILED(hr)) { ELog("D3D12CreateDevice 0x%08X", (unsigned)hr); return false; }
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT; qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
    if (FAILED(g.dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue)))) {
        qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
        if (FAILED(g.dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue)))) return false;
    }
    if (FAILED(g.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence)))) return false;
    g.fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g.fenceEvent) return false;
    for (int s = 0; s < kCmdSlots; ++s) {
        g.slotEvent[s] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!g.slotEvent[s] ||
            FAILED(g.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.alloc[s]))) ||
            FAILED(g.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc[s], nullptr, IID_PPV_ARGS(&g.cmd[s])))) {
            ELog("command allocator/list[%d] failed", s); return false;
        }
        g.cmd[s]->Close();
    }
    // Optional async COPY DMA queue to overlap VRAM->RAM readback with next-frame DLSSNR inference.
    D3D12_COMMAND_QUEUE_DESC cqd{}; cqd.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    if (SUCCEEDED(g.dev->CreateCommandQueue(&cqd, IID_PPV_ARGS(&g.copyQueue))) &&
        SUCCEEDED(g.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.copyFence)))) {
        bool cOk = true;
        for (int s = 0; s < kPipeSlots; ++s) {
            if (FAILED(g.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&g.copyAlloc[s]))) ||
                FAILED(g.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, g.copyAlloc[s], nullptr, IID_PPV_ARGS(&g.copyCmd[s])))) {
                cOk = false; break;
            }
            g.copyCmd[s]->Close();
        }
        if (!cOk) {
            for (int s = 0; s < kPipeSlots; ++s) {
                if (g.copyCmd[s])   { g.copyCmd[s]->Release();   g.copyCmd[s]   = nullptr; }
                if (g.copyAlloc[s]) { g.copyAlloc[s]->Release(); g.copyAlloc[s] = nullptr; }
            }
            if (g.copyFence) { g.copyFence->Release(); g.copyFence = nullptr; }
            if (g.copyQueue) { g.copyQueue->Release(); g.copyQueue = nullptr; }
        }
    }
    // 5 hardware GPU timestamps per slot: [start, afterUpDma, beforeNgx, afterNgx, end]
    static constexpr UINT kTsPerSlot = 5;
    D3D12_QUERY_HEAP_DESC thd{ D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kCmdSlots * kTsPerSlot, 0 };
    if (SUCCEEDED(g.queue->GetTimestampFrequency(&g.tsFreq)) && g.tsFreq > 0 &&
        SUCCEEDED(g.dev->CreateQueryHeap(&thd, IID_PPV_ARGS(&g.tsHeap)))) {
        g.tsBuf = CreateBuf(g.dev, kCmdSlots * kTsPerSlot * sizeof(uint64_t), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        if (!g.tsBuf || FAILED(g.tsBuf->Map(0, nullptr, (void**)&g.tsMap))) {
            if (g.tsBuf)  { g.tsBuf->Release();  g.tsBuf  = nullptr; }
            if (g.tsHeap) { g.tsHeap->Release(); g.tsHeap = nullptr; }
            g.tsMap = nullptr;
        }
    }
    return true;
}
static HMODULE EnsureSnippetLoaded() {
    if (g.snippet) return g.snippet;
    if (!g_dirW[0]) return nullptr;
    wchar_t dll[MAX_PATH];
    swprintf_s(dll, L"%s\\nvngx_dlssnr.dll", g_dirW);
    g.snippet = LoadLibraryExW(dll, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g.snippet) ELog("LoadLibraryExW(%ls) failed err=%u", dll, GetLastError());
    return g.snippet;
}
static bool TryInitNgx() {
    if (g_ngxInited) return true;
    if (!EnsureSnippetLoaded()) return false;
    g.fnInitExt = (FnInitExt)GetProcAddress(g.snippet, "NVSDK_NGX_D3D12_Init_Ext");
    g.fnCreate  = (FnCreateFeature)GetProcAddress(g.snippet, "NVSDK_NGX_D3D12_CreateFeature");
    g.fnEval    = (FnEvaluateFeature)GetProcAddress(g.snippet, "NVSDK_NGX_D3D12_EvaluateFeature");
    g.fnRelease = (FnReleaseFeature)GetProcAddress(g.snippet, "NVSDK_NGX_D3D12_ReleaseFeature");
    if (!g.fnInitExt || !g.fnCreate || !g.fnEval) { ELog("snippet exports missing"); return false; }
    const wchar_t* paths[1] = { g_dirW };
    NVSDK_NGX_FeatureCommonInfo fi{}; fi.PathListInfo = { paths, 1 };
    NVSDK_NGX_Result r = NVSDK_NGX_D3D12_Init_with_ProjectID(
        kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "dlssnr-filter",
        g_dirW, g.dev, &fi, NVSDK_NGX_Version_API);
    if (r != NVSDK_NGX_Result_Success) { ELog("Init_with_ProjectID 0x%08X", (unsigned)r); return false; }
    if (!InstallCallerShim(g.snippet)) { ELog("caller shim failed"); return false; }
    r = g.fnInitExt(kAppId, g_dirW, g.dev, NVSDK_NGX_Version_API, nullptr);
    if (r != NVSDK_NGX_Result_Success) { ELog("Init_Ext 0x%08X", (unsigned)r); return false; }
    g_ngxInited = true;
    ELog("NGX core + DLSSNR snippet initialised");
    return true;
}
static bool EnsureNgxParams(int w, int h) {
    if (!g.params && (NVSDK_NGX_D3D12_GetCapabilityParameters(&g.params) != NVSDK_NGX_Result_Success || !g.params)) {
        ELog("GetCapabilityParameters failed"); return false;
    }
    const uint32_t uw = (uint32_t)w, uh = (uint32_t)h;
    g.params->Set(NVSDK_NGX_Parameter_Width,  uw);
    g.params->Set(NVSDK_NGX_Parameter_Height, uh);
    g.params->Set("DLSSNR.Width",        uw); g.params->Set("DLSSNR.Height",       uh);
    g.params->Set("DLSSNR.InputWidth",   uw); g.params->Set("DLSSNR.InputHeight",  uh);
    g.params->Set("DLSSNR.OutputWidth",  uw); g.params->Set("DLSSNR.OutputHeight", uh);
    g.params->Set("DLSSNR.Upscaling",    0u);
    g.params->Set("DLSSNR.Scale",        1.0f);
    g.params->Set("DLSSNR.ScalingRatio", 1.0f);
    g.params->Set("DLSSNR.Hint.Render.Preset", g.modelPreset);
    g.params->Set(NVSDK_NGX_Parameter_CreationNodeMask,   1u);
    g.params->Set(NVSDK_NGX_Parameter_VisibilityNodeMask, 1u);
    g.params->Set(NVSDK_NGX_Parameter_PerfQualityValue, (int)NVSDK_NGX_PerfQuality_Value_Balanced);
    if (g.zeroMV)    g.params->Set("DLSSNR.MVec",  g.zeroMV);
    if (g.zeroDepth) g.params->Set("DLSSNR.Depth", g.zeroDepth);
    const char* prefixes[4] = { "DLSSNR.ColorSubrect", "DLSSNR.OutputSubrect", "DLSSNR.MVecSubrect", "DLSSNR.DepthSubrect" };
    for (const char* p : prefixes) {
        char k[48];
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%sBaseX",  p); g.params->Set(k, 0u);
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%sBaseY",  p); g.params->Set(k, 0u);
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%sWidth",  p); g.params->Set(k, uw);
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%sHeight", p); g.params->Set(k, uh);
    }
    g.params->Set("DLSSNR.MVecScaleX",    g.guidance.mvScaleX);
    g.params->Set("DLSSNR.MVecScaleY",    g.guidance.mvScaleY);
    g.params->Set("DLSSNR.DepthInverted", g.guidance.depthInverted);
    g.params->Set("DLSSNR.Enabled",       1);
    return true;
}
static void SetLayerParams(const LayerOptions& L) {
    g.params->Set("DLSSNR.Style",                  L.style);
    g.params->Set("DLSSNR.Intensity",              L.intensity);
    g.params->Set("DLSSNR.LocalToneStrength",      L.localTone);
    g.params->Set("DLSSNR.LocalStructureStrength", L.localStruct);
    g.params->Set("DLSSNR.SkinStructureStrength",  L.skinStruct);
    g.params->Set("DLSSNR.UseAutoMask",            L.autoMask);
    g.params->Set("DLSSNR.UICorrection",           L.uiCorrection);
}
static bool CreateFeatureForLayer(int w, int h, const LayerOptions& L, NVSDK_NGX_Handle** out) {
    *out = nullptr;
    if (!EnsureNgxParams(w, h)) return false;
    SetLayerParams(L);
    ID3D12CommandAllocator* a = nullptr;
    ID3D12GraphicsCommandList* c = nullptr;
    const HRESULT hrA = g.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a));
    const HRESULT hrL = SUCCEEDED(hrA)
        ? g.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a, nullptr, IID_PPV_ARGS(&c)) : E_FAIL;
    if (FAILED(hrA) || FAILED(hrL)) {
        ELog("command list for CreateFeature failed (allocator 0x%08X, list 0x%08X)", (unsigned)hrA, (unsigned)hrL);
        if (c) c->Release();
        if (a) a->Release();
        return false;
    }
    NVSDK_NGX_Handle* handle = nullptr;
    NVSDK_NGX_Result r = g.fnCreate(c, (NVSDK_NGX_Feature)18, g.params, &handle);
    if ((r != NVSDK_NGX_Result_Success || !handle) && g.modelPreset != 0) {
        ELog("CreateFeature preset %d failed (0x%08X) -> retrying default (0)", g.modelPreset, (unsigned)r);
        g.modelPreset = 0; g.modelFellBack = true;
        g.params->Set("DLSSNR.Hint.Render.Preset", 0);
        handle = nullptr;
        r = g.fnCreate(c, (NVSDK_NGX_Feature)18, g.params, &handle);
    }
    c->Close();
    ID3D12CommandList* lists[] = { c };
    g.queue->ExecuteCommandLists(1, lists);
    g.queue->Signal(g.fence, ++g.fenceValue);
    WaitForFence(g.fence, g.fenceEvent, g.fenceValue);
    a->Release(); c->Release();
    if (r != NVSDK_NGX_Result_Success || !handle) { ELog("CreateFeature 0x%08X", (unsigned)r); return false; }
    *out = handle;
    return true;
}
static bool EnsureFeatures(int n, const Options& opt) {
    if (n < 1) n = 1;
    if (n > kMaxLayers) return false;
    for (int i = 0; i < n; ++i) {
        if (g.features[i]) continue;
        NVSDK_NGX_Handle* h = nullptr;
        if (!CreateFeatureForLayer(g.sw, g.sh, opt.layers[i], &h)) { ELog("layer %d: CreateFeature failed", i); return false; }
        g.features[i] = h;
        if (g.nFeatures < i + 1) g.nFeatures = i + 1;
        ELog("layer %d: own NGX feature created", i);
    }
    return true;
}
// --------------------------------------------------- DLL weight/version scan
static DllWeight g_weights[kDllWeightMax];
static int       g_weightCount = 0;
static INIT_ONCE g_weightsOnce = INIT_ONCE_STATIC_INIT;
static int KnownPresetForWeight(const char* name) {
    const ModelInfo* t = ModelTable();
    for (int i = 0; t[i].zh; ++i)
        if (t[i].resource && t[i].resource[0] && strcmp(t[i].resource, name) == 0) return t[i].preset;
    return -1;
}
static void ScanWeightsRange(const unsigned char* data, size_t len) {
    static const char kPfx[] = "WEIGHTS_";
    const size_t pLen = sizeof(kPfx) - 1;
    if (len < pLen + 1) return;
    size_t off = 0;
    while (off + pLen < len && g_weightCount < kDllWeightMax) {
        const void* hit = memchr(data + off, 'W', len - off);
        if (!hit) break;
        off = (size_t)((const unsigned char*)hit - data);
        if (off + pLen < len && memcmp(data + off, kPfx, pLen) == 0) {
            size_t e = off + pLen;
            while (e < len && e - off < kDllWeightNameMax - 1) {
                const unsigned char ch = data[e];
                if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_')) break;
                ++e;
            }
            if (e > off + pLen && e < len && data[e] == '\0') {
                char nm[kDllWeightNameMax];
                memcpy(nm, data + off, e - off); nm[e - off] = '\0';
                bool dup = false;
                for (int k = 0; k < g_weightCount; ++k) if (strcmp(g_weights[k].name, nm) == 0) dup = true;
                if (!dup) {
                    strncpy_s(g_weights[g_weightCount].name, sizeof(g_weights[0].name), nm, _TRUNCATE);
                    g_weights[g_weightCount].preset = KnownPresetForWeight(nm);
                    ++g_weightCount;
                }
                off = e + 1;
                continue;
            }
        }
        ++off;
    }
}
static BOOL CALLBACK ScanWeightsInit(PINIT_ONCE, PVOID, PVOID*) {
    g_weightCount = 0;
    HMODULE mod = EnsureSnippetLoaded();
    if (!mod) return FALSE;
    const unsigned char* base = (const unsigned char*)mod;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return TRUE;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return TRUE;
    const size_t imgSize = nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    bool scannedRdata = false;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (memcmp(sec[i].Name, ".rdata", 6) != 0) continue;
        const size_t rva = sec[i].VirtualAddress;
        const size_t sz  = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (rva < imgSize && sz > 0) {
            ScanWeightsRange(base + rva, (rva + sz <= imgSize) ? sz : (imgSize - rva));
            scannedRdata = true;
        }
    }
    if (!scannedRdata || g_weightCount == 0) ScanWeightsRange(base, imgSize);
    ELog("dll: %d WEIGHTS_* resource(s) in the loaded image", g_weightCount);
    for (int k = 0; k < g_weightCount; ++k) ELog("dll:   %s -> preset %d", g_weights[k].name, g_weights[k].preset);
    return TRUE;
}
static int ScanWeightsOnce() {
    if (!g_dirW[0]) return 0;
    InitOnceExecuteOnce(&g_weightsOnce, ScanWeightsInit, nullptr, nullptr);
    return g_weightCount;
}
static bool DllCarriesWeight(const char* name) {
    if (!name || !name[0]) return true;
    const int n = ScanWeightsOnce();
    for (int i = 0; i < n; ++i) if (strcmp(g_weights[i].name, name) == 0) return true;
    return false;
}
static wchar_t   g_dllVerCache[32] = L"";
static INIT_ONCE g_dllVerOnce = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK DllVersionInit(PINIT_ONCE, PVOID, PVOID*) {
    g_dllVerCache[0] = L'\0';
    if (!g_dirW[0]) return FALSE;
    wchar_t path[MAX_PATH]; swprintf_s(path, L"%s\\nvngx_dlssnr.dll", g_dirW);
    DWORD dummy = 0, bytes = GetFileVersionInfoSizeW(path, &dummy);
    if (!bytes) return TRUE;
    void* buf = malloc(bytes);
    if (!buf) return FALSE;
    VS_FIXEDFILEINFO* fi = nullptr; UINT len = 0;
    if (GetFileVersionInfoW(path, 0, bytes, buf) && VerQueryValueW(buf, L"\\", (void**)&fi, &len) &&
        fi && fi->dwSignature == 0xFEEF04BD) {
        _snwprintf_s(g_dllVerCache, _countof(g_dllVerCache), _TRUNCATE, L"%u.%u.%u.%u",
                     (unsigned)HIWORD(fi->dwFileVersionMS), (unsigned)LOWORD(fi->dwFileVersionMS),
                     (unsigned)HIWORD(fi->dwFileVersionLS), (unsigned)LOWORD(fi->dwFileVersionLS));
    }
    free(buf);
    return TRUE;
}
// --------------------------------------------------- scene cut & optical flow
static bool DetectSceneCut(const uint8_t* inY, int inYStride, int W, int H, bool callerReset, bool is10Bit) {
    uint8_t cur[kThumbW * kThumbH];
    int64_t sumCur = 0, sumPrev = 0, sumAbs = 0;
    for (int ty = 0; ty < kThumbH; ++ty) {
        const uint8_t* row = inY + (size_t)((ty * H + H / 2) / kThumbH) * inYStride;
        for (int tx = 0; tx < kThumbW; ++tx) {
            const int px = (tx * W + W / 2) / kThumbW;
            const uint8_t v = is10Bit ? row[px * 2 + 1] : row[px];
            const int idx = ty * kThumbW + tx;
            cur[idx] = v; sumCur += v;
            if (g.thumbValid) {
                const uint8_t pv = g.prevThumb[idx];
                sumPrev += pv; sumAbs += (v > pv) ? (v - pv) : (pv - v);
            }
        }
    }
    const float n = (float)(kThumbW * kThumbH);
    bool cut = false;
    if (g.thumbValid && !callerReset) {
        const float sad = (float)sumAbs / n;
        const float meanDiff = (float)((sumCur > sumPrev) ? (sumCur - sumPrev) : (sumPrev - sumCur)) / n;
        g.lastSceneSad = sad;
        if (sad > 28.0f && (sad > 2.2f * g.thumbSadEma || sad > 48.0f || meanDiff > 24.0f)) {
            cut = true; g.thumbSadEma = 0.0f;
        } else {
            g.thumbSadEma = (g.thumbSadEma <= 0.0f) ? sad : (g.thumbSadEma * 0.8f + sad * 0.2f);
        }
    } else {
        g.lastSceneSad = 0.0f; g.thumbSadEma = 0.0f;
    }
    memcpy(g.prevThumb, cur, sizeof(cur));
    g.thumbValid = true; g.lastSceneCut = cut;
    return cut;
}
static void RecordClearMvZero(ID3D12GraphicsCommandList* cmd) {
    const BarrierSpec pre = { g.zeroMV, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
    BarrierBatch(cmd, &pre, 1);
    const float z4[4] = { 0, 0, 0, 0 };
    cmd->ClearUnorderedAccessViewFloat(DescGpu(kDescUavZeroMV), DescCpu(kDescUavZeroMV), g.zeroMV, z4, 0, nullptr);
    const BarrierSpec post = { g.zeroMV, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE };
    BarrierBatch(cmd, &post, 1);
}
static void RecordHlslOpticalFlow(ID3D12GraphicsCommandList* cmd, UINT W, UINT H,
                                  UINT SW, UINT SH, bool resetFlow) {
    const int cur = g.pyrParity, prv = 1 - cur;
    auto pushC = [&](UINT dw, UINT dh, UINT sw0, UINT sh0, float sx, float sy, UINT mode) {
        UINT c[8] = { dw, dh, sw0, sh0, 0, 0, mode, 0 };
        memcpy(&c[4], &sx, 4); memcpy(&c[5], &sy, 4);
        cmd->SetComputeRoot32BitConstants(0, 8, c, 0);
    };
    for (int l = 0; l < kFlowLevels; ++l) {
        const BarrierSpec toUav = { g.pyrTex[cur][l], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
        BarrierBatch(cmd, &toUav, 1);
        const UINT dw = (UINT)g.pyrW[l], dh = (UINT)g.pyrH[l];
        pushC(dw, dh, l ? (UINT)g.pyrW[l - 1] : W, l ? (UINT)g.pyrH[l - 1] : H, 1.0f, 1.0f, 0u);
        cmd->SetPipelineState(l == 0 ? g.psoFlowDownY : g.psoFlowDown2x);
        cmd->SetComputeRootDescriptorTable(1, DescGpu(l == 0 ? kDescSrvY : (kDescSrvPyrBase + cur * kFlowLevels + l - 1)));
        cmd->SetComputeRootDescriptorTable(2, DescGpu(kDescSrvY));
        cmd->SetComputeRootDescriptorTable(3, DescGpu(kDescUavPyrBase + cur * kFlowLevels + l));
        cmd->SetComputeRootDescriptorTable(4, DescGpu(kDescUavZeroMV));
        cmd->SetComputeRootDescriptorTable(5, DescGpu(kDescSrvY));
        cmd->SetComputeRootDescriptorTable(6, DescGpu(kDescSrvY));
        cmd->Dispatch((dw + 7) / 8, (dh + 7) / 8, 1);
        const BarrierSpec toSrv = { g.pyrTex[cur][l], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE };
        BarrierBatch(cmd, &toSrv, 1);
    }
    if (g.flowHasPrev && !resetFlow) {
        BarrierSpec prvB[kFlowLevels];
        for (int l = 0; l < kFlowLevels; ++l)
            prvB[l] = { g.pyrTex[prv][l], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE };
        BarrierBatch(cmd, prvB, kFlowLevels);
        for (int l = kFlowLevels - 1; l >= 0; --l) {
            const BarrierSpec fU = { g.flowLvl[l], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
            BarrierBatch(cmd, &fU, 1);
            const UINT dw = (UINT)g.pyrW[l], dh = (UINT)g.pyrH[l];
            pushC(dw, dh, l < kFlowLevels - 1 ? (UINT)g.pyrW[l + 1] : dw,
                          l < kFlowLevels - 1 ? (UINT)g.pyrH[l + 1] : dh, 1.0f, 1.0f, l >= 1 ? 2u : 1u);
            cmd->SetPipelineState(l == kFlowLevels - 1 ? g.psoFlowCoarse : g.psoFlowRefine);
            cmd->SetComputeRootDescriptorTable(1, DescGpu(kDescSrvPyrBase + cur * kFlowLevels + l));
            cmd->SetComputeRootDescriptorTable(2, DescGpu(kDescSrvPyrBase + prv * kFlowLevels + l));
            cmd->SetComputeRootDescriptorTable(3, DescGpu(kDescUavPyrBase + cur * kFlowLevels + l));
            cmd->SetComputeRootDescriptorTable(4, DescGpu(kDescUavFlowBase + l));
            cmd->SetComputeRootDescriptorTable(5, DescGpu(kDescSrvFlowBase + (l < kFlowLevels - 1 ? l + 1 : l)));
            cmd->SetComputeRootDescriptorTable(6, DescGpu(kDescSrvY));
            cmd->Dispatch((dw + 7) / 8, (dh + 7) / 8, 1);
            const BarrierSpec fS = { g.flowLvl[l], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE };
            BarrierBatch(cmd, &fS, 1);
        }
        const BarrierSpec mvU = { g.zeroMV, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
        BarrierBatch(cmd, &mvU, 1);
        pushC(SW, SH, (UINT)g.pyrW[0], (UINT)g.pyrH[0], (float)SW / (float)g.pyrW[0], (float)SH / (float)g.pyrH[0], 0u);
        cmd->SetPipelineState(g.psoFlowUpsample);
        cmd->SetComputeRootDescriptorTable(1, DescGpu(kDescSrvY));
        cmd->SetComputeRootDescriptorTable(2, DescGpu(kDescSrvY));
        cmd->SetComputeRootDescriptorTable(3, DescGpu(kDescUavOutY));
        cmd->SetComputeRootDescriptorTable(4, DescGpu(kDescUavZeroMV));
        cmd->SetComputeRootDescriptorTable(5, DescGpu(kDescSrvFlowBase));
        cmd->SetComputeRootDescriptorTable(6, DescGpu(kDescSrvY));
        cmd->Dispatch((SW + 7) / 8, (SH + 7) / 8, 1);
        BarrierSpec endB[kFlowLevels * 3 + 1]; UINT n = 0;
        endB[n++] = { g.zeroMV, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE };
        for (int l = 0; l < kFlowLevels; ++l) {
            endB[n++] = { g.pyrTex[cur][l], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON };
            endB[n++] = { g.pyrTex[prv][l], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON };
            endB[n++] = { g.flowLvl[l],     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON };
        }
        BarrierBatch(cmd, endB, n);
    } else {
        RecordClearMvZero(cmd);
        BarrierSpec endB[kFlowLevels];
        for (int l = 0; l < kFlowLevels; ++l)
            endB[l] = { g.pyrTex[cur][l], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON };
        BarrierBatch(cmd, endB, kFlowLevels);
    }
    g.pyrParity ^= 1; g.flowHasPrev = true;
}
}  // namespace
// ------------------------------------------------------------- public API
bool Init(int width, int height, const wchar_t* moduleDir, const char* logPath,
          int scalePercent, int modelPreset, bool is10Bit) {
    if (!g_logCsInit) { InitializeCriticalSection(&g_logCs); g_logCsInit = true; }
    if (logPath && logPath[0]) strncpy_s(g_logPath, sizeof(g_logPath), logPath, _TRUNCATE);
    if (moduleDir && moduleDir[0]) wcsncpy_s(g_dirW, moduleDir, _TRUNCATE);
    if (!g_dirW[0] || width <= 0 || height <= 0) return false;
    int scale = (scalePercent > 100) ? 100 : (scalePercent < 25 ? 25 : scalePercent);
    int sw = (int)(((long long)width * scale) / 100) & ~1;
    int sh = (int)(((long long)height * scale) / 100) & ~1;
    if (scale == 100 || sw < 256 || sh < 256 || sw > width || sh > height) {
        if (scale != 100) ELog("scale %d%% -> %dx%d not usable, staying native", scale, sw, sh);
        scale = 100; sw = width; sh = height;
    }
    if (!g.dev && !CreateDeviceQueueAndCmd()) return false;
    if (!g.rootSig && !CreateRootSigAndCorePipelines()) return false;
    g.modelPreset = ModelClamp(modelPreset);
    g.modelFellBack = false;
    if (g.modelPreset != 0) {
        const char* need = ModelResource(g.modelPreset);
        if (need && need[0] && !DllCarriesWeight(need)) {
            ELog("model: preset %d needs %s (absent) -> default (0)", g.modelPreset, need);
            g.modelPreset = 0; g.modelFellBack = true;
        }
    }
    if (!D3D12WaitIdle()) { ELog("d3d12 direct: idle wait failed before init"); return false; }
    Shutdown();
    if (!TryInitNgx()) return false;
    AcquireSRWLockShared(&g_optLock);
    const Options optSnap = g.opt;
    ReleaseSRWLockShared(&g_optLock);
    bool ok = CreateFrameResources(width, height, sw, sh, is10Bit) && EnsureFeatures(optSnap.layerCount, optSnap);
    if (!ok && scale != 100) {
        ELog("init at %d%% (%dx%d, 10bit=%d) failed -> retrying native %dx%d", scale, sw, sh, is10Bit ? 1 : 0, width, height);
        Shutdown();
        scale = 100; sw = width; sh = height;
        ok = CreateFrameResources(width, height, sw, sh, is10Bit) && EnsureFeatures(optSnap.layerCount, optSnap);
    }
    if (!ok) return false;
    g.scalePct = scale; g.ready = true;
    wchar_t ver[32] = L""; DllVersion(ver, _countof(ver));
    const char* res = ModelResource(g.modelPreset);
    ELog("engine ready at %dx%d (net %dx%d, scale %d%%, %s, preset %d%s%s, dll %ls)",
         width, height, sw, sh, scale, is10Bit ? "P010" : "NV12",
         g.modelPreset, res[0] ? "->" : "", res[0] ? res : "(default)", ver[0] ? ver : L"?");
    return true;
}
void DrainPipeline() {
    if (!g.dev || !g.queue || !g.fence) return;
    AcquireSRWLockExclusive(&g.slotLock);
    for (int s = 0; s < kPipeSlots; ++s)
        while (g.slotBusy[s]) SleepConditionVariableSRW(&g.slotCv, &g.slotLock, INFINITE, 0);
    ReleaseSRWLockExclusive(&g.slotLock);
    g.queue->Signal(g.fence, ++g.fenceValue);
    WaitForFence(g.fence, g.fenceEvent, g.fenceValue);
    if (g.copyQueue && g.copyFence) {
        g.copyQueue->Signal(g.copyFence, ++g.copyFenceValue);
        WaitForFence(g.copyFence, g.fenceEvent, g.copyFenceValue);
    }
}
void Shutdown() {
    if (!g.dev) return;
    DrainPipeline();
    for (int i = 0; i < kMaxLayers; ++i) {
        if (!g.features[i]) continue;
        if (g.fnRelease) g.fnRelease(g.features[i]);
        else NVSDK_NGX_D3D12_ReleaseFeature(g.features[i]);
        g.features[i] = nullptr;
    }
    g.nFeatures = 0;
    if (g.params) { NVSDK_NGX_D3D12_DestroyParameters(g.params); g.params = nullptr; }
    g.ready = false;
    g.nvof.Shutdown();
    g.nvofTried = false; g.nvofHasPrev = false;
    for (int b = 0; b < 2; ++b)
        for (int l = 0; l < kFlowLevels; ++l)
            if (g.pyrTex[b][l]) { g.pyrTex[b][l]->Release(); g.pyrTex[b][l] = nullptr; }
    for (int l = 0; l < kFlowLevels; ++l)
        if (g.flowLvl[l]) { g.flowLvl[l]->Release(); g.flowLvl[l] = nullptr; }
    g.pyrBuilt = false; g.flowHasPrev = false; g.thumbValid = false;
    for (int s = 0; s < kPipeSlots; ++s) {
        if (g.upY[s]  && g.upYMap[s])  { g.upY[s]->Unmap(0, nullptr);  g.upYMap[s]  = nullptr; }
        if (g.upUV[s] && g.upUVMap[s]) { g.upUV[s]->Unmap(0, nullptr); g.upUVMap[s] = nullptr; }
        if (g.rbY[s]  && g.rbYMap[s])  { g.rbY[s]->Unmap(0, nullptr);  g.rbYMap[s]  = nullptr; }
        if (g.rbUV[s] && g.rbUVMap[s]) { g.rbUV[s]->Unmap(0, nullptr); g.rbUVMap[s] = nullptr; }
        ID3D12Resource** sr[] = { &g.upY[s], &g.upUV[s], &g.rbY[s], &g.rbUV[s], &g.outYTex[s], &g.outUVTex[s] };
        for (ID3D12Resource** r : sr) { if (*r) { (*r)->Release(); *r = nullptr; } }
        g.slotBusy[s] = false; g.slotFence[s] = 0; g.slotCopyFence[s] = 0;
    }
    if (g.zcInTex)  { g.zcInTex->Release();  g.zcInTex  = nullptr; }
    if (g.zcOutTex) { g.zcOutTex->Release(); g.zcOutTex = nullptr; }
    g.zcInHandle = g.zcOutHandle = nullptr; g.zcW = g.zcH = g.zcInFmt = g.zcOutFmt = 0;
    ID3D12Resource** res[] = { &g.yTex, &g.uvTex, &g.texA, &g.texB, &g.texOrig, &g.editPack, &g.zeroMV, &g.zeroDepth };
    for (ID3D12Resource** r : res) { if (*r) { (*r)->Release(); *r = nullptr; } }
    if (g.heap) { g.heap->Release(); g.heap = nullptr; }
}
bool Ready()            { return g.ready; }
bool Is10Bit()          { return g.is10Bit; }
int  Width()            { return g.w; }
int  Height()           { return g.h; }
int  ProcWidth()        { return g.sw; }
int  ProcHeight()       { return g.sh; }
int  ProcScalePercent() { return g.scalePct; }
int  ActiveLayers()     { return g.nFeatures; }
int  ModelPreset()      { return g.modelPreset; }
bool ModelFellBack()    { return g.modelFellBack; }
void SetModuleDir(const wchar_t* dir) { if (dir && dir[0]) wcsncpy_s(g_dirW, dir, _TRUNCATE); }
int DllWeights(DllWeight* out, int cap) {
    const int n = ScanWeightsOnce();
    if (!out || cap <= 0) return n;
    const int c = (n < cap) ? n : cap;
    for (int i = 0; i < c; ++i) out[i] = g_weights[i];
    return n;
}
void DllVersion(wchar_t* out, int cch) {
    if (!out || cch <= 0) return;
    out[0] = L'\0';
    if (!g_dirW[0]) return;
    InitOnceExecuteOnce(&g_dllVerOnce, DllVersionInit, nullptr, nullptr);
    wcsncpy_s(out, (size_t)cch, g_dllVerCache, _TRUNCATE);
}
void SetOptions(const Options& o) {
    AcquireSRWLockExclusive(&g_optLock);
    g.opt = o;
    g.opt.layerCount = LayerClampCount(o.layerCount);
    for (int i = 0; i < kMaxLayers; ++i) {
        LayerOptions& L = g.opt.layers[i];
        L.style        = LayerClampInt(L.style, 0, 3);
        L.autoMask     = L.autoMask ? 1 : 0;
        L.uiCorrection = L.uiCorrection ? 1 : 0;
    }
    g.opt.extrapPct     = LayerClampInt(g.opt.extrapPct, 100, 400);
    g.opt.procUps       = LayerClampInt(g.opt.procUps, 0, 2);
    g.opt.flowMode      = LayerClampInt(g.opt.flowMode, kFlowOff, kFlowNvof);
    if (g.opt.colorMatrix < kColorBt709 || g.opt.colorMatrix > kColorBt2020) g.opt.colorMatrix = kColorBt709;
    if (g.opt.transferFunc < kTransferSdr || g.opt.transferFunc > kTransferHlg) g.opt.transferFunc = kTransferSdr;
    if (g.opt.hdrPeakNits < 200.0f) g.opt.hdrPeakNits = 200.0f;
    if (g.opt.hdrPeakNits > 10000.0f) g.opt.hdrPeakNits = 10000.0f;
    g.opt.hdrProtectPct = LayerClampInt(g.opt.hdrProtectPct, 0, 100);
    if (g.opt.flowMode != g.lastFlowMode) {
        g.flowHasPrev = false; g.nvofHasPrev = false;
        if (g.opt.flowMode == kFlowOff) g.guidanceDirty = true;
        g.lastFlowMode = g.opt.flowMode;
    }
    ReleaseSRWLockExclusive(&g_optLock);
}
void SetGuidanceProbe(const GuidanceProbe& p) { g.guidance = p; g.guidanceDirty = true; }
bool        NvofAvailable() { return EnsureNvofReady(); }
const char* NvofStatus()    { EnsureNvofReady(); return g.nvof.Status(); }
float       LastSceneSad()  { return g.lastSceneSad; }
bool        LastSceneCut()  { return g.lastSceneCut; }
double      LastGpuMs()     { return g.lastGpuMs; }
int SubmitFrame(const uint8_t* inY,  int inYStride,
                const uint8_t* inUV, int inUVStride,
                bool reset, bool expect10Bit) {
    if (!g.ready || !inY || !inUV || g.is10Bit != expect10Bit) return -1;
    AcquireSRWLockShared(&g_optLock);
    const Options opt = g.opt;
    ReleaseSRWLockShared(&g_optLock);
    const UINT W = (UINT)g.w, H = (UINT)g.h, cw = (UINT)g.cw, ch = (UINT)g.ch;
    const UINT SW = (UINT)g.sw, SH = (UINT)g.sh;
    const bool scaled = (g.scalePct != 100), is10 = g.is10Bit;
    const bool isHdr  = (opt.transferFunc != kTransferSdr);
    const DXGI_FORMAT fmtY  = is10 ? DXGI_FORMAT_R16_UNORM    : DXGI_FORMAT_R8_UNORM;
    const DXGI_FORMAT fmtUV = is10 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
    const UINT yRowBytes  = W  * (is10 ? 2u : 1u);
    const UINT uvRowBytes = cw * (is10 ? 4u : 2u);
    if (!EnsureFeatures(opt.layerCount, opt)) return -1;
    // Acquire the next ring slot; wait only if CompleteFrame(s) hasn't retired it yet.
    const int s = g.nextSlot;
    AcquireSRWLockExclusive(&g.slotLock);
    while (g.slotBusy[s]) SleepConditionVariableSRW(&g.slotCv, &g.slotLock, INFINITE, 0);
    const uint64_t prevFence = g.slotFence[s], prevCopy = g.slotCopyFence[s];
    ReleaseSRWLockExclusive(&g.slotLock);
    if (prevFence > 0 && !WaitForFence(g.fence, g.slotEvent[s], prevFence)) return -1;
    if (g.copyQueue && prevCopy > 0 && !WaitForFence(g.copyFence, g.slotEvent[s], prevCopy)) return -1;
    const double t0 = EngNowMs();
    const bool autoCut = opt.autoSceneReset && DetectSceneCut(inY, inYStride, (int)W, (int)H, reset, is10);
    const bool effectiveReset = reset || autoCut;
    if (!g.upYMap[s] || !g.upUVMap[s]) return -1;
    const double tUp0 = EngNowMs();
    CopyRowsToUpload(inY,  inYStride,  g.upYMap[s],  g.yPitch,  yRowBytes,  H);
    CopyRowsToUpload(inUV, inUVStride, g.upUVMap[s], g.uvPitch, uvRowBytes, ch);
#if defined(_M_X64) || defined(_M_IX86)
    _mm_sfence();
#endif
    const double tUp1 = EngNowMs();
    int activeFlow = kFlowOff;
    if (opt.flowMode == kFlowNvof) {
        if (!is10 && EnsureNvofReady()) {
            activeFlow = kFlowNvof;
        } else {
            if (!g.nvofFallbackLogged) {
                g.nvofFallbackLogged = true;
                ELog("nvof: requested but %s -> HLSL flow", is10 ? "P010 session" : g.nvof.Status());
            }
            if (EnsureFlowPyramid()) activeFlow = kFlowHlsl;
        }
    } else if (opt.flowMode == kFlowHlsl) {
        if (EnsureFlowPyramid()) activeFlow = kFlowHlsl;
    }
    // NVOF owns a single pre-upload allocator: serialize against the other slot if in flight.
    bool nvofRan = false;
    if (activeFlow == kFlowNvof) {
        const int other = 1 - s;
        AcquireSRWLockExclusive(&g.slotLock);
        const uint64_t of = g.slotFence[other];
        ReleaseSRWLockExclusive(&g.slotLock);
        if (of > 0) WaitForFence(g.fence, g.fenceEvent, of);
        ID3D12CommandAllocator*    na = g.nvof.CmdAlloc();
        ID3D12GraphicsCommandList* nc = g.nvof.CmdList();
        const int cur = g.nvofParity, prv = 1 - cur;
        if (FAILED(na->Reset()) || FAILED(nc->Reset(na, nullptr))) return -1;
        const BarrierSpec preUp[] = {
            { g.yTex,            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
            { g.uvTex,           D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
            { g.nvof.InTex(cur), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
        };
        BarrierBatch(nc, preUp, _countof(preUp));
        CopyToTex(nc, g.yTex,  g.upY[s],  W,  H,  g.yPitch,  DXGI_FORMAT_R8_UNORM);
        CopyToTex(nc, g.uvTex, g.upUV[s], cw, ch, g.uvPitch, DXGI_FORMAT_R8G8_UNORM);
        const BarrierSpec yToSrc = { g.yTex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE };
        BarrierBatch(nc, &yToSrc, 1);
        nc->CopyResource(g.nvof.InTex(cur), g.yTex);
        const BarrierSpec postUp[] = {
            { g.yTex,            D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.uvTex,           D3D12_RESOURCE_STATE_COPY_DEST,   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.nvof.InTex(cur), D3D12_RESOURCE_STATE_COPY_DEST,   D3D12_RESOURCE_STATE_COMMON },
        };
        BarrierBatch(nc, postUp, _countof(postUp));
        nc->Close();
        ID3D12CommandList* preLists[] = { nc };
        g.queue->ExecuteCommandLists(1, preLists);
        const uint64_t inFenceVal = ++g.fenceValue;
        g.queue->Signal(g.fence, inFenceVal);
        if (g.nvofHasPrev && !effectiveReset) {
            const uint64_t outFenceVal = ++g.fenceValue;
            if (g.nvof.Execute(cur, prv, g.fence, inFenceVal, outFenceVal, false)) {
                g.queue->Wait(g.fence, outFenceVal);
                nvofRan = true;
            }
        }
        g.nvofParity ^= 1; g.nvofHasPrev = true;
    }
    ID3D12CommandAllocator*    al = g.alloc[s];
    ID3D12GraphicsCommandList* cl = g.cmd[s];
    if (FAILED(al->Reset()) || FAILED(cl->Reset(al, nullptr))) return -1;
    const UINT tsBase = (UINT)(s * 5);
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 0);
    ID3D12DescriptorHeap* heaps[] = { g.heap };
    cl->SetDescriptorHeaps(1, heaps);
    cl->SetComputeRootSignature(g.rootSig);
    const float gain = opt.extrapPct / 100.0f, hdrProtect = opt.hdrProtectPct / 100.0f;
    UINT dims[8] = { W, H, SW, SH, 0, (UINT)opt.procUps,
                     ((UINT)(opt.colorMatrix & 3)) | (opt.fullRange ? 4u : 0u) |
                     (((UINT)(opt.transferFunc & 3)) << 3) | (is10 ? 32u : 0u), 0 };
    memcpy(&dims[4], &gain, 4); memcpy(&dims[7], &hdrProtect, 4);
    cl->SetComputeRoot32BitConstants(0, 8, dims, 0);
    if (activeFlow != kFlowNvof) {
        const BarrierSpec upPre[] = {
            { g.yTex,  D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
            { g.uvTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
        };
        BarrierBatch(cl, upPre, _countof(upPre));
        CopyToTex(cl, g.yTex,  g.upY[s],  W,  H,  g.yPitch,  fmtY);
        CopyToTex(cl, g.uvTex, g.upUV[s], cw, ch, g.uvPitch, fmtUV);
        const BarrierSpec upPost[] = {
            { g.yTex,  D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.uvTex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.texA,  D3D12_RESOURCE_STATE_COMMON,    D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
        };
        BarrierBatch(cl, upPost, _countof(upPost));
    } else {
        const BarrierSpec aU = { g.texA, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
        BarrierBatch(cl, &aU, 1);
    }
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 1);
    cl->SetPipelineState(scaled ? g.psoToRgbaScale : g.psoToRgba);
    cl->SetComputeRootDescriptorTable(1, DescGpu(kDescSrvY));
    cl->SetComputeRootDescriptorTable(2, DescGpu(kDescSrvUV));
    cl->SetComputeRootDescriptorTable(3, DescGpu(kDescUavA));
    cl->SetComputeRootDescriptorTable(4, DescGpu(kDescUavA));
    cl->Dispatch(((SW + 1) / 2 + 7) / 8, ((SH + 1) / 2 + 7) / 8, 1);
    if (activeFlow == kFlowHlsl) {
        RecordHlslOpticalFlow(cl, W, H, SW, SH, effectiveReset);
        g.params->Set("DLSSNR.MVecScaleX", 1.0f); g.params->Set("DLSSNR.MVecScaleY", 1.0f);
        cl->SetComputeRoot32BitConstants(0, 8, dims, 0);
    } else if (activeFlow == kFlowNvof) {
        if (nvofRan) {
            const BarrierSpec nvPre[] = {
                { g.nvof.OutTex(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
                { g.zeroMV, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
            };
            BarrierBatch(cl, nvPre, _countof(nvPre));
            UINT nc[8] = { SW, SH, (UINT)g.nvof.OutWidth(), (UINT)g.nvof.OutHeight(), 0, 0, 0, 0 };
            const float scX = ((float)SW / (float)W) / 32.0f, scY = ((float)SH / (float)H) / 32.0f;
            const float invG = 1.0f / (float)g.nvof.GridSize();
            const float gsX = ((float)W / (float)SW) * invG, gsY = ((float)H / (float)SH) * invG;
            memcpy(&nc[4], &scX, 4); memcpy(&nc[5], &scY, 4); memcpy(&nc[6], &gsX, 4); memcpy(&nc[7], &gsY, 4);
            cl->SetComputeRoot32BitConstants(0, 8, nc, 0);
            cl->SetPipelineState(g.psoNvofToMv);
            cl->SetComputeRootDescriptorTable(1, DescGpu(kDescSrvNvofOut));
            cl->SetComputeRootDescriptorTable(2, DescGpu(kDescSrvY));
            cl->SetComputeRootDescriptorTable(3, DescGpu(kDescUavOutY));
            cl->SetComputeRootDescriptorTable(4, DescGpu(kDescUavZeroMV));
            cl->SetComputeRootDescriptorTable(5, DescGpu(kDescSrvY));
            cl->SetComputeRootDescriptorTable(6, DescGpu(kDescSrvY));
            cl->Dispatch((SW + 7) / 8, (SH + 7) / 8, 1);
            const BarrierSpec nvPost[] = {
                { g.nvof.OutTex(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                { g.zeroMV, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            };
            BarrierBatch(cl, nvPost, _countof(nvPost));
            g.params->Set("DLSSNR.MVecScaleX", 1.0f); g.params->Set("DLSSNR.MVecScaleY", 1.0f);
            cl->SetComputeRoot32BitConstants(0, 8, dims, 0);
        } else {
            RecordClearMvZero(cl);
        }
    }
    const bool editPath  = scaled && (opt.procUps != 0 || isHdr);
    const bool keepProxy = (opt.extrapPct != 100) || editPath || isHdr;
    const bool copyProxy = keepProxy && (opt.layerCount > 1);
    {
        static int lastScale = -1, lastUps = -1, lastEdit = -1;
        if (g.scalePct != lastScale || opt.procUps != lastUps || (int)editPath != lastEdit) {
            lastScale = g.scalePct; lastUps = opt.procUps; lastEdit = (int)editPath;
            ELog("path: scale %d%% (net %ux%u) procups %d -> %s", g.scalePct, SW, SH, opt.procUps,
                 !scaled ? "native 1:1" : (editPath ? (opt.procUps >= 2 ? "edit fp16 joint bilateral" : "edit fp16 bilinear") : "Classic"));
        }
    }
    if (copyProxy) {
        const BarrierSpec cp[] = {
            { g.texA,    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
            { g.texOrig, D3D12_RESOURCE_STATE_COMMON,           D3D12_RESOURCE_STATE_COPY_DEST },
        };
        BarrierBatch(cl, cp, _countof(cp));
        cl->CopyResource(g.texOrig, g.texA);
    }
    if (activeFlow == kFlowOff && g.guidanceDirty) {
        const BarrierSpec gPre[] = {
            { g.zeroMV,    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
            { g.zeroDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
        };
        BarrierBatch(cl, gPre, _countof(gPre));
        const float mv4[4] = { g.guidance.mvX, g.guidance.mvY, 0, 0 }, dp4[4] = { g.guidance.depthValue, 0, 0, 0 };
        cl->ClearUnorderedAccessViewFloat(DescGpu(kDescUavZeroMV), DescCpu(kDescUavZeroMV), g.zeroMV, mv4, 0, nullptr);
        cl->ClearUnorderedAccessViewFloat(DescGpu(kDescUavZeroDepth), DescCpu(kDescUavZeroDepth), g.zeroDepth, dp4, 0, nullptr);
        const BarrierSpec gPost[] = {
            { g.zeroMV,    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { g.zeroDepth, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
        };
        BarrierBatch(cl, gPost, _countof(gPost));
        g.params->Set("DLSSNR.MVecScaleX", g.guidance.mvScaleX);
        g.params->Set("DLSSNR.MVecScaleY", g.guidance.mvScaleY);
        g.params->Set("DLSSNR.DepthInverted", g.guidance.depthInverted);
        g.guidanceDirty = false;
    }
    g.params->Set("DLSSNR.Reset", effectiveReset ? 1 : 0);
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 2);
    ID3D12Resource* src = g.texA, * dst = g.texB;
    for (int k = 0; k < opt.layerCount; ++k) {
        const BarrierSpec stepB[] = {
            { src, (k == 0 && copyProxy) ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { dst, (k == 0) ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
            { (k == 0 && copyProxy) ? g.texOrig : nullptr,
                   D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
        };
        BarrierBatch(cl, stepB, _countof(stepB));
        g.params->Set("DLSSNR.Color",  src);
        g.params->Set("DLSSNR.Output", dst);
        SetLayerParams(opt.layers[k]);
        NVSDK_NGX_Result r = g.fnEval(cl, g.features[k], g.params, nullptr);
        if (r != NVSDK_NGX_Result_Success) {
            ELog("EvaluateFeature layer %d 0x%08X", k, (unsigned)r);
            cl->Close();
            if (activeFlow == kFlowNvof) {
                // Restore yTex/uvTex to COMMON and drain pre-pass allocator safely.
                al->Reset(); cl->Reset(al, nullptr);
                const BarrierSpec fixB[] = {
                    { g.yTex,  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                    { g.uvTex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
                };
                BarrierBatch(cl, fixB, _countof(fixB));
                cl->Close();
                ID3D12CommandList* fl[] = { cl };
                g.queue->ExecuteCommandLists(1, fl);
                g.queue->Signal(g.fence, ++g.fenceValue);
                WaitForFence(g.fence, g.fenceEvent, g.fenceValue);
            }
            return -1;
        }
        ID3D12Resource* t = src; src = dst; dst = t;
    }
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 3);
    const int lastSrv = (src == g.texA) ? kDescSrvA : kDescSrvB;
    const int proxySrv = copyProxy ? kDescSrvOrig : kDescSrvA;
    const int uavOutY  = (s == 0) ? kDescUavOutY  : kDescUavOutY1;
    const int uavOutUV = (s == 0) ? kDescUavOutUV : kDescUavOutUV1;
    const BarrierSpec outPre[] = {
        { src,           D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
        { g.outYTex[s],  D3D12_RESOURCE_STATE_COMMON,           D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
        { g.outUVTex[s], D3D12_RESOURCE_STATE_COMMON,           D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
    };
    BarrierBatch(cl, outPre, _countof(outPre));
    cl->SetComputeRootDescriptorTable(1, DescGpu(lastSrv));
    cl->SetComputeRootDescriptorTable(2, DescGpu(keepProxy ? proxySrv : lastSrv));
    cl->SetComputeRootDescriptorTable(3, DescGpu(uavOutY));
    cl->SetComputeRootDescriptorTable(4, DescGpu(uavOutUV));
    cl->SetComputeRootDescriptorTable(5, DescGpu(kDescSrvY));
    cl->SetComputeRootDescriptorTable(6, DescGpu(kDescSrvUV));
    const UINT gx2 = ((W + 1) / 2 + 7) / 8, gy2 = ((H + 1) / 2 + 7) / 8;
    if (editPath) {
        const BarrierSpec pkPre = { g.editPack, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
        BarrierBatch(cl, &pkPre, 1);
        cl->SetPipelineState(g.psoEditPack);
        cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavEditPack));
        cl->Dispatch((SW + 7) / 8, (SH + 7) / 8, 1);
        const BarrierSpec pkPost = { g.editPack, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE };
        BarrierBatch(cl, &pkPost, 1);
        cl->SetComputeRootDescriptorTable(7, DescGpu(kDescSrvEditPack));
        cl->SetPipelineState(g.psoNv12Edit);
        cl->Dispatch(gx2, gy2, 1);
    } else {
        cl->SetPipelineState(scaled ? g.psoNv12Scale : g.psoNv12);
        cl->Dispatch(gx2, gy2, 1);
    }
    const bool useAsyncCopy = (g.copyQueue && g.copyFence && g.copyAlloc[s] && g.copyCmd[s]);
    if (!useAsyncCopy) {
        const BarrierSpec rbPre[] = {
            { g.outYTex[s],  D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
            { g.outUVTex[s], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE },
        };
        BarrierBatch(cl, rbPre, _countof(rbPre));
        CopyFromTex(cl, g.rbY[s],  g.outYTex[s],  W,  H,  g.yPitch,  fmtY);
        CopyFromTex(cl, g.rbUV[s], g.outUVTex[s], cw, ch, g.uvPitch, fmtUV);
    }
    const D3D12_RESOURCE_STATES outBefore = useAsyncCopy ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COPY_SOURCE;
    const BarrierSpec resetB[] = {
        { editPath  ? g.editPack : nullptr, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { g.yTex,        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { g.uvTex,       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { copyProxy ? g.texOrig  : nullptr, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { src,           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { dst,           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { g.outYTex[s],  outBefore, D3D12_RESOURCE_STATE_COMMON },
        { g.outUVTex[s], outBefore, D3D12_RESOURCE_STATE_COMMON },
    };
    BarrierBatch(cl, resetB, _countof(resetB));
    if (g.tsHeap && g.tsBuf) {
        cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 4);
        cl->ResolveQueryData(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase, 5,
                             g.tsBuf, (UINT64)tsBase * sizeof(uint64_t));
    }
    cl->Close();
    const double tSub = EngNowMs();
    ID3D12CommandList* lists[] = { cl };
    g.queue->ExecuteCommandLists(1, lists);
    const uint64_t fv = ++g.fenceValue;
    g.queue->Signal(g.fence, fv);
    uint64_t cfv = 0;
    if (useAsyncCopy) {
        ID3D12CommandAllocator*    ca = g.copyAlloc[s];
        ID3D12GraphicsCommandList* cc = g.copyCmd[s];
        if (SUCCEEDED(ca->Reset()) && SUCCEEDED(cc->Reset(ca, nullptr))) {
            CopyFromTex(cc, g.rbY[s],  g.outYTex[s],  W,  H,  g.yPitch,  fmtY);
            CopyFromTex(cc, g.rbUV[s], g.outUVTex[s], cw, ch, g.uvPitch, fmtUV);
            cc->Close();
            g.copyQueue->Wait(g.fence, fv);
            ID3D12CommandList* clists[] = { cc };
            g.copyQueue->ExecuteCommandLists(1, clists);
            cfv = ++g.copyFenceValue;
            g.copyQueue->Signal(g.copyFence, cfv);
        }
    }
    g.slotT0[s]    = t0;
    g.slotUpMs[s]  = tUp1 - tUp0;
    g.slotRecMs[s] = tSub - tUp1;
    g.slotSubMs[s] = tSub;
    AcquireSRWLockExclusive(&g.slotLock);
    g.slotFence[s]     = fv;
    g.slotCopyFence[s] = cfv;
    g.slotBusy[s]      = true;
    ReleaseSRWLockExclusive(&g.slotLock);
    g.nextSlot = (s + 1) % kPipeSlots;
    return s;
}
bool CompleteFrame(int s, uint8_t* outY, int outYStride, uint8_t* outUV, int outUVStride) {
    if (s < 0 || s >= kPipeSlots) return false;
    AcquireSRWLockShared(&g.slotLock);
    const uint64_t fv = g.slotFence[s], cfv = g.slotCopyFence[s];
    ReleaseSRWLockShared(&g.slotLock);
    const double tW0 = EngNowMs();
    const bool ok = (g.copyQueue && cfv > 0)
        ? WaitForFence(g.copyFence, g.slotEvent[s], cfv)
        : WaitForFence(g.fence,     g.slotEvent[s], fv);
    const double tW1 = EngNowMs();
    double gpuHwMs = 0.0, tsUpDma = 0.0, tsPre = 0.0, tsNgx = 0.0, tsPost = 0.0;
    if (ok && g.tsMap && g.tsFreq > 0) {
        const uint64_t* t = g.tsMap + s * 5;
        const double kMs = 1000.0 / (double)g.tsFreq;
        if (t[4] > t[0]) {
            gpuHwMs = (double)(t[4] - t[0]) * kMs;
            tsUpDma = (t[1] > t[0]) ? (double)(t[1] - t[0]) * kMs : 0.0;
            tsPre   = (t[2] > t[1]) ? (double)(t[2] - t[1]) * kMs : 0.0;
            tsNgx   = (t[3] > t[2]) ? (double)(t[3] - t[2]) * kMs : 0.0;
            tsPost  = (t[4] > t[3]) ? (double)(t[4] - t[3]) * kMs : 0.0;
            if (gpuHwMs > 0.0 && gpuHwMs < 1000.0) g.lastGpuMs = gpuHwMs;
        }
    }
    if (ok && outY && outUV && g.rbYMap[s] && g.rbUVMap[s]) {
        const UINT yRowBytes  = (UINT)g.w  * (g.is10Bit ? 2u : 1u);
        const UINT uvRowBytes = (UINT)g.cw * (g.is10Bit ? 4u : 2u);
        CopyRowsFromReadback(g.rbYMap[s],  g.yPitch,  outY,  outYStride,  yRowBytes,  (UINT)g.h);
        CopyRowsFromReadback(g.rbUVMap[s], g.uvPitch, outUV, outUVStride, uvRowBytes, (UINT)g.ch);
    }
    const double tRb1 = EngNowMs();
    const double upMs  = g.slotUpMs[s];
    const double recMs = g.slotRecMs[s];
    const double gpuMs = tW1 - tW0;
    const double rbMs  = tRb1 - tW1;
    const double totMs = tRb1 - g.slotT0[s];
    AcquireSRWLockExclusive(&g.slotLock);
    g.slotBusy[s] = false;
    ReleaseSRWLockExclusive(&g.slotLock);
    WakeAllConditionVariable(&g.slotCv);
    if (ok && outY && outUV) {
        static int s_cnt = 0;
        static double s_tot = 0, s_up = 0, s_rec = 0, s_gpu = 0, s_hw = 0, s_rb = 0;
        static double s_dma = 0, s_pre = 0, s_ngx = 0, s_post = 0;
        static int s_lastW = 0, s_lastH = 0; static bool s_last10 = false;
        if (s_lastW != g.w || s_lastH != g.h || s_last10 != g.is10Bit) {
            s_cnt = 0; s_tot = s_up = s_rec = s_gpu = s_hw = s_rb = s_dma = s_pre = s_ngx = s_post = 0;
            s_lastW = g.w; s_lastH = g.h; s_last10 = g.is10Bit;
        }
        s_tot += totMs; s_up += upMs; s_rec += recMs; s_gpu += gpuMs; s_hw += gpuHwMs; s_rb += rbMs;
        s_dma += tsUpDma; s_pre += tsPre; s_ngx += tsNgx; s_post += tsPost;
        if (++s_cnt >= 60) {
            const double inv = 1.0 / s_cnt;
            ELog("timing (%df avg %dx%d %s): total=%.2f up_cpu=%.2f rec=%.2f gpu_hw=%.2f (dma=%.2f pre=%.2f ngx=%.2f post=%.2f) gpu_wait=%.2f rb_cpu=%.2f ms",
                 s_cnt, g.w, g.h, g.is10Bit ? "P010" : "NV12",
                 s_tot * inv, s_up * inv, s_rec * inv, s_hw * inv,
                 s_dma * inv, s_pre * inv, s_ngx * inv, s_post * inv, s_gpu * inv, s_rb * inv);
            s_cnt = 0; s_tot = s_up = s_rec = s_gpu = s_hw = s_rb = s_dma = s_pre = s_ngx = s_post = 0;
        }
    }
    return ok;
}
bool ProcessNv12(const uint8_t* inY,  int inYStride,
                 const uint8_t* inUV, int inUVStride,
                 uint8_t* outY,       int outYStride,
                 uint8_t* outUV,      int outUVStride,
                 bool reset) {
    const int s = SubmitFrame(inY, inYStride, inUV, inUVStride, reset, false);
    return (s >= 0) && CompleteFrame(s, outY, outYStride, outUV, outUVStride);
}
bool ProcessP010(const uint8_t* inY,  int inYStride,
                 const uint8_t* inUV, int inUVStride,
                 uint8_t* outY,       int outYStride,
                 uint8_t* outUV,      int outUVStride,
                 bool reset) {
    const int s = SubmitFrame(inY, inYStride, inUV, inUVStride, reset, true);
    return (s >= 0) && CompleteFrame(s, outY, outYStride, outUV, outUVStride);
}
bool OpenSharedFence(HANDLE hSharedFence, const wchar_t* moduleDir, const char* logPath) {
    if (!g_logCsInit) { InitializeCriticalSection(&g_logCs); g_logCsInit = true; }
    if (logPath && logPath[0]) strncpy_s(g_logPath, sizeof(g_logPath), logPath, _TRUNCATE);
    if (moduleDir && moduleDir[0]) wcsncpy_s(g_dirW, moduleDir, _TRUNCATE);
    if (!hSharedFence) return false;
    if (!g.dev && !CreateDeviceQueueAndCmd()) return false;
    CloseSharedResources();
    HRESULT hr = g.dev->OpenSharedHandle(hSharedFence, IID_PPV_ARGS(&g.zcFence));
    if (FAILED(hr) || !g.zcFence) { ELog("zc: OpenSharedHandle(fence) 0x%08X", (unsigned)hr); return false; }
    ELog("zc: shared fence opened");
    return true;
}
void CloseSharedTextures() {
    if (g.dev) DrainPipeline();
    if (g.zcInTex)  { g.zcInTex->Release();  g.zcInTex  = nullptr; }
    if (g.zcOutTex) { g.zcOutTex->Release(); g.zcOutTex = nullptr; }
    g.zcInHandle = g.zcOutHandle = nullptr; g.zcW = g.zcH = g.zcInFmt = g.zcOutFmt = 0;
}
void CloseSharedResources() {
    CloseSharedTextures();
    if (g.zcFence) { g.zcFence->Release(); g.zcFence = nullptr; }
}
bool ProcessSharedRgba(HANDLE hInTex, HANDLE hOutTex, int inDxgiFmt, int outDxgiFmt,
                       int width, int height, uint64_t waitFenceVal, uint64_t signalFenceVal,
                       bool reset) {
    if (!g.ready || !g.zcFence || !hInTex || !hOutTex || width != g.w || height != g.h) return false;
    const double tEntry = EngNowMs();
    AcquireSRWLockShared(&g_optLock);
    const Options opt = g.opt;
    ReleaseSRWLockShared(&g_optLock);
    if (!EnsureFeatures(opt.layerCount, opt) || !EnsureZcPsos()) return false;
    const DXGI_FORMAT inFmt   = (DXGI_FORMAT)inDxgiFmt;
    const DXGI_FORMAT outFmt  = (DXGI_FORMAT)outDxgiFmt;
    const DXGI_FORMAT fmtWork = g.is10Bit ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    if (hInTex != g.zcInHandle || hOutTex != g.zcOutHandle ||
        width != g.zcW || height != g.zcH || inDxgiFmt != g.zcInFmt || outDxgiFmt != g.zcOutFmt) {
        CloseSharedTextures();
        HRESULT hr1 = g.dev->OpenSharedHandle(hInTex,  IID_PPV_ARGS(&g.zcInTex));
        HRESULT hr2 = g.dev->OpenSharedHandle(hOutTex, IID_PPV_ARGS(&g.zcOutTex));
        if (FAILED(hr1) || FAILED(hr2) || !g.zcInTex || !g.zcOutTex) {
            ELog("zc: OpenSharedHandle(tex) failed in=0x%08X out=0x%08X", (unsigned)hr1, (unsigned)hr2);
            CloseSharedTextures();
            return false;
        }
        MakeSrv(g.zcInTex,  inFmt,  kDescSrvZcIn);
        MakeUav(g.zcOutTex, outFmt, kDescUavZcOut);
        g.zcInHandle = hInTex; g.zcOutHandle = hOutTex;
        g.zcW = width; g.zcH = height; g.zcInFmt = inDxgiFmt; g.zcOutFmt = outDxgiFmt;
        ELog("zc: bound shared textures %dx%d inFmt=%d outFmt=%d", width, height, inDxgiFmt, outDxgiFmt);
    }
    static int zCnt = 0, zW = 0, zH = 0;
    static double zHw = 0, zPre = 0, zNgx = 0, zPost = 0, zWait = 0, zT0 = 0;
    static double zCpuPre = 0, zCpuRec = 0, zCpuSub = 0, zCpuEval = 0;
    static int zCpuPreN = 0, zCpuRecN = 0, zCpuSubN = 0, zCpuEvalN = 0;
    const int s = g.zcSlot;
    const double tW0 = EngNowMs();
    if (g.slotFence[s] > 0 && !WaitForFence(g.fence, g.slotEvent[s], g.slotFence[s])) return false;
    const double tAfterWait = EngNowMs();
    const double waitCpu = tAfterWait - tW0;
    zCpuPre += tW0 - tEntry; zCpuPreN++;
    // Harvest completed GPU hardware timestamps from this slot (kCmdSlots frames old -> done).
    if (g.slotFence[s] > 0 && g.tsMap && g.tsFreq > 0) {
        const uint64_t* t = g.tsMap + s * 5;
        const double kMs = 1000.0 / (double)g.tsFreq;
        if (t[4] > t[0]) {
            const double hw = (double)(t[4] - t[0]) * kMs;
            if (hw > 0.0 && hw < 1000.0) {
                g.lastGpuMs = hw;
                if (zW != g.w || zH != g.h) {
                    zCnt = 0; zHw = zPre = zNgx = zPost = zWait = 0; zT0 = tW0; zW = g.w; zH = g.h;
                    zCpuPre = zCpuRec = zCpuSub = zCpuEval = 0;
                    zCpuPreN = zCpuRecN = zCpuSubN = zCpuEvalN = 0;
                }
                zHw += hw; zWait += waitCpu; zPre += (t[2] > t[0]) ? (double)(t[2] - t[0]) * kMs : 0.0;
                zNgx += (t[3] > t[2]) ? (double)(t[3] - t[2]) * kMs : 0.0;
                zPost += (t[4] > t[3]) ? (double)(t[4] - t[3]) * kMs : 0.0;
                if (++zCnt >= 60) {
                    const double inv = 1.0 / zCnt, per = (tW0 > zT0) ? ((tW0 - zT0) * inv) : 0.0;
                    const double preCpuAvg = zCpuPreN ? zCpuPre / zCpuPreN : 0.0;
                    const double recCpuAvg = zCpuRecN ? zCpuRec / zCpuRecN : 0.0;
                    const double subCpuAvg = zCpuSubN ? zCpuSub / zCpuSubN : 0.0;
                    const double evalCpuAvg = zCpuEvalN ? zCpuEval / zCpuEvalN : 0.0;
                    ELog("zc timing (%df avg %dx%d scale=%d%%): period=%.2f (%.1f fps) gpu_hw=%.2f (pre=%.2f ngx=%.2f post=%.2f) wait_cpu=%.2f pre_cpu=%.2f rec_cpu=%.2f eval_cpu=%.2f sub_cpu=%.2f ms",
                         zCnt, g.w, g.h, g.scalePct, per, per > 0.0 ? 1000.0 / per : 0.0,
                         zHw * inv, zPre * inv, zNgx * inv, zPost * inv, zWait * inv,
                         preCpuAvg, recCpuAvg, evalCpuAvg, subCpuAvg);
                    zCnt = 0; zHw = zPre = zNgx = zPost = zWait = 0; zT0 = tW0;
                    zCpuPre = zCpuRec = zCpuSub = zCpuEval = 0;
                    zCpuPreN = zCpuRecN = zCpuSubN = zCpuEvalN = 0;
                }
            }
        }
    }
    const UINT W = (UINT)g.w, H = (UINT)g.h, SW = (UINT)g.sw, SH = (UINT)g.sh;
    const bool scaled    = (g.scalePct != 100);
    const bool isHdr     = (opt.transferFunc != kTransferSdr);
    const bool editPath  = scaled && (opt.procUps != 0 || isHdr);
    const bool keepProxy = (opt.extrapPct != 100) || editPath || isHdr;
    const bool copyProxy = keepProxy && (opt.layerCount > 1);
    const bool fastIn    = !scaled && !isHdr && (inFmt == fmtWork);
    const bool fastOut   = !scaled && !isHdr && (opt.extrapPct == 100) && (outFmt == fmtWork);
    ID3D12CommandAllocator*    al = g.alloc[s];
    ID3D12GraphicsCommandList* cl = g.cmd[s];
    if (FAILED(al->Reset()) || FAILED(cl->Reset(al, nullptr))) return false;
    const UINT tsBase = (UINT)(s * 5);
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 0);
    ID3D12DescriptorHeap* heaps[] = { g.heap };
    cl->SetDescriptorHeaps(1, heaps);
    cl->SetComputeRootSignature(g.rootSig);
    const float gain = opt.extrapPct / 100.0f, hdrProtect = opt.hdrProtectPct / 100.0f;
    UINT dims[8] = { W, H, SW, SH, 0, (UINT)opt.procUps,
                     ((UINT)(opt.colorMatrix & 3)) | (opt.fullRange ? 4u : 0u) |
                     (((UINT)(opt.transferFunc & 3)) << 3) | (g.is10Bit ? 32u : 0u), 0 };
    memcpy(&dims[4], &gain, 4); memcpy(&dims[7], &hdrProtect, 4);
    cl->SetComputeRoot32BitConstants(0, 8, dims, 0);
    const D3D12_RESOURCE_STATES inState = fastIn ? D3D12_RESOURCE_STATE_COPY_SOURCE
                                                 : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const BarrierSpec inPre[] = {
        { g.zcInTex, D3D12_RESOURCE_STATE_COMMON, inState },
        { g.texA,    D3D12_RESOURCE_STATE_COMMON, fastIn ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
    };
    BarrierBatch(cl, inPre, _countof(inPre));
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 1);
    if (fastIn) {
        cl->CopyResource(g.texA, g.zcInTex);
    } else {
        cl->SetPipelineState(g.psoZcIn);
        cl->SetComputeRootDescriptorTable(1, DescGpu(kDescSrvZcIn));
        cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavA));
        cl->Dispatch((SW + 7) / 8, (SH + 7) / 8, 1);
    }
    D3D12_RESOURCE_STATES texAState = fastIn ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (copyProxy) {
        const BarrierSpec cp[] = {
            { g.texA,    texAState,                   D3D12_RESOURCE_STATE_COPY_SOURCE },
            { g.texOrig, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST },
        };
        BarrierBatch(cl, cp, _countof(cp));
        cl->CopyResource(g.texOrig, g.texA);
        texAState = D3D12_RESOURCE_STATE_COPY_SOURCE;
    }
    g.params->Set("DLSSNR.Reset", reset ? 1 : 0);
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 2);
    double evalCpuMs = 0.0;
    ID3D12Resource* src = g.texA, * dst = g.texB;
    for (int k = 0; k < opt.layerCount; ++k) {
        const BarrierSpec stepB[] = {
            { src, (k == 0) ? texAState : D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
            { dst, (k == 0) ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS },
            { (k == 0 && copyProxy) ? g.texOrig : nullptr, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE },
        };
        BarrierBatch(cl, stepB, _countof(stepB));
        g.params->Set("DLSSNR.Color",  src);
        g.params->Set("DLSSNR.Output", dst);
        SetLayerParams(opt.layers[k]);
        const double tEval0 = EngNowMs();
        const NVSDK_NGX_Result evalR = g.fnEval(cl, g.features[k], g.params, nullptr);
        evalCpuMs += EngNowMs() - tEval0;
        if (evalR != NVSDK_NGX_Result_Success) { cl->Close(); return false; }
        ID3D12Resource* t = src; src = dst; dst = t;
    }
    if (g.tsHeap) cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 3);
    const D3D12_RESOURCE_STATES srcEnd = fastOut ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES outEnd = fastOut ? D3D12_RESOURCE_STATE_COPY_DEST   : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const BarrierSpec outPre[] = {
        { src,        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, srcEnd },
        { g.zcOutTex, D3D12_RESOURCE_STATE_COMMON,           outEnd },
    };
    BarrierBatch(cl, outPre, _countof(outPre));
    if (fastOut) {
        cl->CopyResource(g.zcOutTex, src);
    } else {
        const int lastSrv = (src == g.texA) ? kDescSrvA : kDescSrvB;
        const int proxySrv = copyProxy ? kDescSrvOrig : kDescSrvA;
        if (editPath) {
            const BarrierSpec pkPre = { g.editPack, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS };
            BarrierBatch(cl, &pkPre, 1);
            cl->SetPipelineState(g.psoEditPack);
            cl->SetComputeRootDescriptorTable(1, DescGpu(lastSrv));
            cl->SetComputeRootDescriptorTable(2, DescGpu(proxySrv));
            cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavEditPack));
            cl->Dispatch((SW + 7) / 8, (SH + 7) / 8, 1);
            const BarrierSpec pkPost = { g.editPack, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE };
            BarrierBatch(cl, &pkPost, 1);
            cl->SetPipelineState(g.psoZcOutEdit);
            cl->SetComputeRootDescriptorTable(1, DescGpu(kDescSrvZcIn));
            cl->SetComputeRootDescriptorTable(7, DescGpu(kDescSrvEditPack));
            cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavZcOut));
        } else {
            cl->SetPipelineState(g.psoZcOut);
            cl->SetComputeRootDescriptorTable(1, DescGpu(lastSrv));
            cl->SetComputeRootDescriptorTable(2, DescGpu(keepProxy ? proxySrv : lastSrv));
            cl->SetComputeRootDescriptorTable(7, DescGpu(isHdr ? kDescSrvZcIn : lastSrv));
            cl->SetComputeRootDescriptorTable(8, DescGpu(kDescUavZcOut));
        }
        cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
    }
    const BarrierSpec resetB[] = {
        { editPath  ? g.editPack : nullptr, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { copyProxy ? g.texOrig  : nullptr, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { src,        srcEnd,  D3D12_RESOURCE_STATE_COMMON },
        { dst,        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON },
        { g.zcInTex,  inState, D3D12_RESOURCE_STATE_COMMON },
        { g.zcOutTex, outEnd,  D3D12_RESOURCE_STATE_COMMON },
    };
    BarrierBatch(cl, resetB, _countof(resetB));
    if (g.tsHeap && g.tsBuf) {
        cl->EndQuery(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 4);
        cl->ResolveQueryData(g.tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsBase, 5,
                             g.tsBuf, (UINT64)tsBase * sizeof(uint64_t));
    }
    cl->Close();
    const double tRecEnd = EngNowMs();
    g.queue->Wait(g.zcFence, waitFenceVal);
    ID3D12CommandList* lists[] = { cl };
    g.queue->ExecuteCommandLists(1, lists);
    const uint64_t fv = ++g.fenceValue;
    g.queue->Signal(g.fence, fv);
    g.queue->Signal(g.zcFence, signalFenceVal);
    g.slotFence[s] = fv;
    g.zcSlot = (s + 1) % kCmdSlots;
    const double tSubEnd = EngNowMs();
    zCpuRec += tRecEnd - tAfterWait; zCpuRecN++;
    zCpuSub += tSubEnd - tRecEnd;    zCpuSubN++;
    zCpuEval += evalCpuMs;           zCpuEvalN++;
    return true;
}
#include "../renderer_d3d12/dlssnr_engine_d3d12.inl"
}  // namespace dlssnr
