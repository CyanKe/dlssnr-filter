// ===========================================================================
// probe_hdr.cpp -- Empirical HDR & High-Bit-Depth Capability Probe for
//                  nvngx_dlssnr.dll (D3D12)
//
// Answers four concrete engineering questions before building any HDR/10-bit
// DirectShow pipeline:
//   1. Static DLL scan: what DLSSNR.* / HDR / ColorSpace parameter keys exist
//      inside the loaded nvngx_dlssnr.dll binary?
//   2. Format acceptance: which DXGI_FORMAT textures (RGBA8, R10G10B10A2_UNORM,
//      R16G16B16A16_FLOAT, R16G16B16A16_UNORM, R11G11B10_FLOAT) succeed in
//      CreateFeature + EvaluateFeature without error, NaN, or silent no-op?
//   3. Dynamic range (> 1.0): on FP16 / R11G11B10F, does DLSSNR preserve linear
//      HDR values (2.5, 8.0), clamp them to 1.0, or corrupt them? Does setting
//      IsHDR flags or any discovered HDR parameter change this?
//   4. Precision & PQ signal: do R10G10B10A2_UNORM / FP16 preserve >8-bit
//      smooth gradations (not quantized to N/255), and how does the network
//      behave on ST.2084 PQ-encoded [0..1] HDR10 frames?
//
// Build & run: tools\run_probe_hdr.bat
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <set>
#include <string>
#include <vector>

#include "nvsdk_ngx.h"
#include "nvsdk_ngx_helpers.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "version.lib")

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

static const char* kProjectId = "7c134ab9-9677-4af5-a2b2-bca943350861";
static const unsigned long long kAppId = 0x0876232CULL;

// ---- Caller-compatibility IAT shim (identical to src/dlssnr_engine.cpp) ---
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
    auto* dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return nullptr;
    auto* nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return nullptr;
    auto* desc = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress);
    auto* end = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress + dir.Size);
    for (; desc < end && desc->Name; ++desc) {
        const char* lib = (const char*)(base + desc->Name);
        if (_stricmp(lib, "KERNEL32.dll") != 0 &&
            _stricmp(lib, "api-ms-win-core-libraryloader-l1-2-0.dll") != 0 &&
            _stricmp(lib, "api-ms-win-core-libraryloader-l1-1-0.dll") != 0) continue;
        if (!desc->OriginalFirstThunk || !desc->FirstThunk) continue;
        auto* nameThunk = (IMAGE_THUNK_DATA64*)(base + desc->OriginalFirstThunk);
        auto* addrThunk = (IMAGE_THUNK_DATA64*)(base + desc->FirstThunk);
        for (; nameThunk->u1.AddressOfData; ++nameThunk, ++addrThunk) {
            if (IMAGE_SNAP_BY_ORDINAL64(nameThunk->u1.Ordinal)) continue;
            auto* imp = (IMAGE_IMPORT_BY_NAME*)(base + nameThunk->u1.AddressOfData);
            if (strcmp(imp->Name, funcName) == 0) return (void**)&addrThunk->u1.Function;
        }
    }
    return nullptr;
}

static bool InstallCallerShim(HMODULE snippet) {
    auto slot = FindImportSlot(snippet, "GetModuleFileNameW");
    if (!slot) return false;
    if (*slot == (void*)&HookedGetModuleFileNameW) return true;
    HMODULE me = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&HookedGetModuleFileNameW, &me);
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    g_callerModule = me;
    void* orig = InterlockedExchangePointer(slot, (void*)&HookedGetModuleFileNameW);
    memcpy(&g_origGetModuleFileNameW, &orig, sizeof(orig));
    VirtualProtect(slot, sizeof(void*), old, nullptr);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
    return g_origGetModuleFileNameW != nullptr;
}

// ---- SEH wrappers (plain C, no C++ unwind objects) ------------------------
static bool SafeCreateFeature(FnCreateFeature fn, ID3D12GraphicsCommandList* cmd,
                              NVSDK_NGX_Parameter* params, NVSDK_NGX_Handle** out,
                              NVSDK_NGX_Result* res, DWORD* excCode) {
    *res = NVSDK_NGX_Result_Fail;
    *excCode = 0;
    __try {
        *res = fn(cmd, (NVSDK_NGX_Feature)18, params, out);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *excCode = GetExceptionCode();
        return false;
    }
}

static bool SafeEvalFeature(FnEvaluateFeature fn, ID3D12GraphicsCommandList* cmd,
                            const NVSDK_NGX_Handle* h, const NVSDK_NGX_Parameter* params,
                            NVSDK_NGX_Result* res, DWORD* excCode) {
    *res = NVSDK_NGX_Result_Fail;
    *excCode = 0;
    __try {
        *res = fn(cmd, h, params, nullptr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *excCode = GetExceptionCode();
        return false;
    }
}

// ---- Numeric / Pixel format packing helpers -------------------------------
static uint16_t FloatToHalf(float f) {
    uint32_t x = 0;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int exp = (int)((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = x & 0x007FFFFFu;
    if (((x >> 23) & 0xFFu) == 0xFFu) {
        return (uint16_t)(sign | 0x7C00u | (mant ? 0x0200u : 0u));
    }
    if (exp <= 0) {
        if (exp < -10) return (uint16_t)sign;
        mant = (mant | 0x00800000u) >> (1 - exp);
        return (uint16_t)(sign | ((mant + 0x00001000u) >> 13));
    }
    if (exp >= 31) return (uint16_t)(sign | 0x7C00u);
    return (uint16_t)(sign | ((uint32_t)exp << 10) | ((mant + 0x00001000u) >> 13));
}

static float HalfToFloat(uint16_t h) {
    uint32_t sign = ((uint32_t)(h & 0x8000u)) << 16;
    uint32_t exp  = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x03FFu;
    uint32_t out  = 0;
    if (exp == 0) {
        if (mant == 0) {
            out = sign;
        } else {
            exp = 1;
            while ((mant & 0x0400u) == 0) { mant <<= 1; --exp; }
            mant &= 0x03FFu;
            out = sign | ((exp + 127 - 15) << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        out = sign | 0x7F800000u | (mant << 13);
    } else {
        out = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    float f = 0.0f;
    memcpy(&f, &out, 4);
    return f;
}

static uint32_t PackR11G11B10F(float r, float g, float b) {
    uint16_t hr = FloatToHalf(r < 0.0f ? 0.0f : r);
    uint16_t hg = FloatToHalf(g < 0.0f ? 0.0f : g);
    uint16_t hb = FloatToHalf(b < 0.0f ? 0.0f : b);
    uint32_t br = ((uint32_t)(hr >> 4)) & 0x7FFu;
    uint32_t bg = ((uint32_t)(hg >> 4)) & 0x7FFu;
    uint32_t bb = ((uint32_t)(hb >> 5)) & 0x3FFu;
    return br | (bg << 11) | (bb << 22);
}

static void UnpackR11G11B10F(uint32_t p, float& r, float& g, float& b) {
    uint16_t hr = (uint16_t)((p & 0x7FFu) << 4);
    uint16_t hg = (uint16_t)(((p >> 11) & 0x7FFu) << 4);
    uint16_t hb = (uint16_t)(((p >> 22) & 0x3FFu) << 5);
    r = HalfToFloat(hr);
    g = HalfToFloat(hg);
    b = HalfToFloat(hb);
}

// ST.2084 PQ OETF: linear nits (0..10000) -> PQ signal [0..1]
static float NitsToPQ(float nits) {
    const double Y = std::max(0.0, std::min(10000.0, (double)nits)) / 10000.0;
    const double m1 = 0.1593017578125;
    const double m2 = 78.84375;
    const double c1 = 0.8359375;
    const double c2 = 18.8515625;
    const double c3 = 18.6875;
    const double Ym1 = pow(Y, m1);
    return (float)pow((c1 + c2 * Ym1) / (1.0 + c3 * Ym1), m2);
}

static UINT Align256(UINT v) { return (v + 255u) & ~255u; }

static std::wstring Widen(const char* s) {
    if (!s || !s[0]) return L"";
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s, -1, &w[0], n);
    w.resize((size_t)n - 1);
    return w;
}

// ---- Part 1: Static DLL Parameter Scan ------------------------------------
static bool IsIdentChar(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
}

static bool ContainsCI(const std::string& hay, const char* needle) {
    const size_t nlen = strlen(needle);
    if (nlen == 0 || hay.size() < nlen) return false;
    for (size_t i = 0; i + nlen <= hay.size(); ++i) {
        size_t j = 0;
        for (; j < nlen; ++j) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
        }
        if (j == nlen) return true;
    }
    return false;
}

struct DllScanResult {
    std::set<std::string> dlssnrParams;
    std::set<std::string> hdrKeywords;
};

static DllScanResult ScanDllStrings(const wchar_t* dllPath) {
    DllScanResult res;
    FILE* f = nullptr;
    if (_wfopen_s(&f, dllPath, L"rb") != 0 || !f) return res;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 256 * 1024 * 1024) { fclose(f); return res; }
    std::vector<uint8_t> data((size_t)sz);
    fread(data.data(), 1, (size_t)sz, f);
    fclose(f);

    const char* hdrWords[] = {
        "HDR", "PQ", "2084", "HLG", "ColorSpace", "ToneMap", "Linear",
        "Transfer", "Gamut", "BT2020", "Rec2020", "sRGB", "Float16",
        "R16G16B16A16", "R10G10B10A2", "R11G11B10", "PeakNits", "MaxCLL", "IsHDR"
    };

    size_t i = 0;
    while (i < data.size()) {
        if (IsIdentChar(data[i])) {
            size_t j = i;
            while (j < data.size() && IsIdentChar(data[j]) && (j - i) < 96) ++j;
            if (j - i >= 5) {
                std::string s((const char*)&data[i], j - i);
                if (s.rfind("DLSSNR.", 0) == 0) {
                    res.dlssnrParams.insert(s);
                } else if (s.rfind("DLSS.", 0) == 0 || s.rfind("NGX.", 0) == 0) {
                    for (const char* kw : hdrWords) {
                        if (ContainsCI(s, kw)) { res.hdrKeywords.insert(s); break; }
                    }
                } else {
                    for (const char* kw : hdrWords) {
                        if (ContainsCI(s, kw) && (s.find('.') != std::string::npos || s.find('_') != std::string::npos)) {
                            if (res.hdrKeywords.size() < 80) res.hdrKeywords.insert(s);
                            break;
                        }
                    }
                }
            }
            i = j;
        } else {
            ++i;
        }
    }
    return res;
}

// ---- D3D12 + NGX Context --------------------------------------------------
struct GpuCtx {
    ID3D12Device*              dev   = nullptr;
    ID3D12CommandQueue*        queue = nullptr;
    ID3D12CommandAllocator*    alloc = nullptr;
    ID3D12GraphicsCommandList* cmd   = nullptr;
    ID3D12Fence*               fence = nullptr;
    HANDLE                     ev    = nullptr;
    uint64_t                   fval  = 0;

    HMODULE                    snippet   = nullptr;
    FnInitExt                  fnInitExt = nullptr;
    FnCreateFeature            fnCreate  = nullptr;
    FnEvaluateFeature          fnEval    = nullptr;
    FnReleaseFeature           fnRelease = nullptr;
    NVSDK_NGX_Parameter*       params    = nullptr;

    bool WaitFence(uint64_t v) {
        if (fence->GetCompletedValue() >= v) return true;
        if (FAILED(fence->SetEventOnCompletion(v, ev))) return false;
        return WaitForSingleObject(ev, 15000) == WAIT_OBJECT_0;
    }

    ID3D12Resource* CreateTex(DXGI_FORMAT fmt, UINT w, UINT h, bool uav) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = fmt; d.SampleDesc.Count = 1;
        d.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        ID3D12Resource* t = nullptr;
        if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&t)))) return nullptr;
        return t;
    }

    ID3D12Resource* CreateBuf(UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES st) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = DXGI_FORMAT_UNKNOWN; d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ID3D12Resource* t = nullptr;
        if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
                st, nullptr, IID_PPV_ARGS(&t)))) return nullptr;
        return t;
    }

    void Barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        if (!r || before == after) return;
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource   = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = before;
        b.Transition.StateAfter  = after;
        cmd->ResourceBarrier(1, &b);
    }

    void CopyBufToTex(ID3D12Resource* tex, ID3D12Resource* buf, UINT w, UINT h, UINT pitch, DXGI_FORMAT fmt) {
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = tex; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = buf; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint = { fmt, w, h, 1, pitch };
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    void CopyTexToBuf(ID3D12Resource* buf, ID3D12Resource* tex, UINT w, UINT h, UINT pitch, DXGI_FORMAT fmt) {
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = buf; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Footprint = { fmt, w, h, 1, pitch };
        src.pResource = tex; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    bool Init(const wchar_t* appDir) {
        IDXGIFactory6* fac = nullptr;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fac)))) return false;
        IDXGIAdapter1* adp = nullptr;
        for (UINT i = 0; fac->EnumAdapters1(i, &adp) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC d{};
            adp->GetDesc(&d);
            if (d.VendorId == 0x10DE) {
                printf("GPU     : %ls\n", d.Description);
                break;
            }
            adp->Release(); adp = nullptr;
        }
        fac->Release();
        if (!adp) { printf("FAIL: no NVIDIA adapter\n"); return false; }
        HRESULT hr = D3D12CreateDevice(adp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev));
        adp->Release();
        if (FAILED(hr)) { printf("FAIL: D3D12CreateDevice 0x%08X\n", (unsigned)hr); return false; }

        D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) return false;
        if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ev) return false;
        if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))) ||
            FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&cmd))))
            return false;
        cmd->Close();

        wchar_t dll[MAX_PATH];
        swprintf_s(dll, L"%s\\nvngx_dlssnr.dll", appDir);
        snippet = LoadLibraryExW(dll, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!snippet) { printf("FAIL: LoadLibraryExW(%ls) err=%lu\n", dll, GetLastError()); return false; }

        fnInitExt = (FnInitExt)GetProcAddress(snippet, "NVSDK_NGX_D3D12_Init_Ext");
        fnCreate  = (FnCreateFeature)GetProcAddress(snippet, "NVSDK_NGX_D3D12_CreateFeature");
        fnEval    = (FnEvaluateFeature)GetProcAddress(snippet, "NVSDK_NGX_D3D12_EvaluateFeature");
        fnRelease = (FnReleaseFeature)GetProcAddress(snippet, "NVSDK_NGX_D3D12_ReleaseFeature");
        if (!fnInitExt || !fnCreate || !fnEval) { printf("FAIL: snippet exports missing\n"); return false; }

        const wchar_t* paths[1] = { appDir };
        NVSDK_NGX_FeatureCommonInfo fi{};
        fi.PathListInfo.Path   = paths;
        fi.PathListInfo.Length = 1;
        NVSDK_NGX_Result r = NVSDK_NGX_D3D12_Init_with_ProjectID(
            kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "dlssnr-hdr-probe",
            appDir, dev, &fi, NVSDK_NGX_Version_API);
        if (r != NVSDK_NGX_Result_Success) {
            printf("FAIL: Init_with_ProjectID 0x%08X\n", (unsigned)r); return false;
        }
        if (!InstallCallerShim(snippet)) {
            printf("FAIL: InstallCallerShim\n"); return false;
        }
        r = fnInitExt(kAppId, appDir, dev, NVSDK_NGX_Version_API, nullptr);
        if (r != NVSDK_NGX_Result_Success) {
            printf("FAIL: Init_Ext 0x%08X\n", (unsigned)r); return false;
        }
        if (NVSDK_NGX_D3D12_GetCapabilityParameters(&params) != NVSDK_NGX_Result_Success || !params) {
            printf("FAIL: GetCapabilityParameters\n"); return false;
        }
        return true;
    }
};

struct FormatSpec {
    const char* name;
    DXGI_FORMAT fmt;
    UINT        bpp;
};

static void PackPixel(DXGI_FORMAT fmt, uint8_t* dst, float r, float g, float b) {
    auto cl01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    switch (fmt) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        dst[0] = (uint8_t)(cl01(r) * 255.0f + 0.5f);
        dst[1] = (uint8_t)(cl01(g) * 255.0f + 0.5f);
        dst[2] = (uint8_t)(cl01(b) * 255.0f + 0.5f);
        dst[3] = 255;
        break;
    case DXGI_FORMAT_R10G10B10A2_UNORM: {
        uint32_t R = (uint32_t)(cl01(r) * 1023.0f + 0.5f);
        uint32_t G = (uint32_t)(cl01(g) * 1023.0f + 0.5f);
        uint32_t B = (uint32_t)(cl01(b) * 1023.0f + 0.5f);
        uint32_t v = (R & 0x3FFu) | ((G & 0x3FFu) << 10) | ((B & 0x3FFu) << 20) | (3u << 30);
        memcpy(dst, &v, 4);
        break;
    }
    case DXGI_FORMAT_R16G16B16A16_FLOAT: {
        uint16_t v[4] = { FloatToHalf(r), FloatToHalf(g), FloatToHalf(b), FloatToHalf(1.0f) };
        memcpy(dst, v, 8);
        break;
    }
    case DXGI_FORMAT_R16G16B16A16_UNORM: {
        uint16_t v[4] = {
            (uint16_t)(cl01(r) * 65535.0f + 0.5f),
            (uint16_t)(cl01(g) * 65535.0f + 0.5f),
            (uint16_t)(cl01(b) * 65535.0f + 0.5f),
            65535u
        };
        memcpy(dst, v, 8);
        break;
    }
    case DXGI_FORMAT_R11G11B10_FLOAT: {
        uint32_t v = PackR11G11B10F(r, g, b);
        memcpy(dst, &v, 4);
        break;
    }
    default: break;
    }
}

static void UnpackPixel(DXGI_FORMAT fmt, const uint8_t* src, float& r, float& g, float& b) {
    switch (fmt) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        r = src[0] / 255.0f; g = src[1] / 255.0f; b = src[2] / 255.0f;
        break;
    case DXGI_FORMAT_R10G10B10A2_UNORM: {
        uint32_t v = 0; memcpy(&v, src, 4);
        r = (v & 0x3FFu) / 1023.0f;
        g = ((v >> 10) & 0x3FFu) / 1023.0f;
        b = ((v >> 20) & 0x3FFu) / 1023.0f;
        break;
    }
    case DXGI_FORMAT_R16G16B16A16_FLOAT: {
        uint16_t v[4]; memcpy(v, src, 8);
        r = HalfToFloat(v[0]); g = HalfToFloat(v[1]); b = HalfToFloat(v[2]);
        break;
    }
    case DXGI_FORMAT_R16G16B16A16_UNORM: {
        uint16_t v[4]; memcpy(v, src, 8);
        r = v[0] / 65535.0f; g = v[1] / 65535.0f; b = v[2] / 65535.0f;
        break;
    }
    case DXGI_FORMAT_R11G11B10_FLOAT: {
        uint32_t v = 0; memcpy(&v, src, 4);
        UnpackR11G11B10F(v, r, g, b);
        break;
    }
    default: r = g = b = 0.0f; break;
    }
}

struct RunResult {
    bool   ok        = false;
    NVSDK_NGX_Result createRes = NVSDK_NGX_Result_Fail;
    NVSDK_NGX_Result evalRes   = NVSDK_NGX_Result_Fail;
    DWORD  excCode   = 0;
    std::vector<float> outRgb; // W * H * 3
    int    nanCount  = 0;
    int    infCount  = 0;
    double meanAbsDiff = 0.0;
    float  outMin    = 0.0f;
    float  outMax    = 0.0f;
    double outMean   = 0.0;
};

static RunResult RunFormatTest(GpuCtx& g, const FormatSpec& fs, UINT W, UINT H,
                               const std::vector<float>& inRgb, int isHdrFlag,
                               int nFrames = 3) {
    RunResult rr;
    const UINT pitch   = Align256(W * fs.bpp);
    const UINT mvPitch = Align256(W * 4);
    const UINT dpPitch = Align256(W * 4);

    ID3D12Resource* inTex  = g.CreateTex(fs.fmt, W, H, false);
    ID3D12Resource* outTex = g.CreateTex(fs.fmt, W, H, true);
    ID3D12Resource* mvTex  = g.CreateTex(DXGI_FORMAT_R16G16_FLOAT, W, H, false);
    ID3D12Resource* dpTex  = g.CreateTex(DXGI_FORMAT_R32_FLOAT,    W, H, false);
    ID3D12Resource* upBuf  = g.CreateBuf((UINT64)pitch * H,   D3D12_HEAP_TYPE_UPLOAD,   D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource* mvBuf  = g.CreateBuf((UINT64)mvPitch * H, D3D12_HEAP_TYPE_UPLOAD,   D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource* dpBuf  = g.CreateBuf((UINT64)dpPitch * H, D3D12_HEAP_TYPE_UPLOAD,   D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource* rbBuf  = g.CreateBuf((UINT64)pitch * H,   D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);

    auto cleanup = [&](NVSDK_NGX_Handle* feat) {
        if (feat && g.fnRelease) g.fnRelease(feat);
        if (inTex)  inTex->Release();
        if (outTex) outTex->Release();
        if (mvTex)  mvTex->Release();
        if (dpTex)  dpTex->Release();
        if (upBuf)  upBuf->Release();
        if (mvBuf)  mvBuf->Release();
        if (dpBuf)  dpBuf->Release();
        if (rbBuf)  rbBuf->Release();
    };
    if (!inTex || !outTex || !mvTex || !dpTex || !upBuf || !mvBuf || !dpBuf || !rbBuf) {
        cleanup(nullptr);
        return rr;
    }

    // Fill upload buffers
    {
        void* p = nullptr;
        D3D12_RANGE nr{ 0, 0 };
        upBuf->Map(0, &nr, &p);
        uint8_t* base = (uint8_t*)p;
        for (UINT y = 0; y < H; ++y) {
            uint8_t* row = base + (size_t)y * pitch;
            for (UINT x = 0; x < W; ++x) {
                const size_t idx = ((size_t)y * W + x) * 3;
                PackPixel(fs.fmt, row + (size_t)x * fs.bpp, inRgb[idx], inRgb[idx + 1], inRgb[idx + 2]);
            }
        }
        upBuf->Unmap(0, nullptr);

        mvBuf->Map(0, &nr, &p); memset(p, 0, (size_t)mvPitch * H); mvBuf->Unmap(0, nullptr);
        dpBuf->Map(0, &nr, &p); memset(p, 0, (size_t)dpPitch * H); dpBuf->Unmap(0, nullptr);
    }

    // Configure NGX params
    g.params->Set(NVSDK_NGX_Parameter_Width,  W);
    g.params->Set(NVSDK_NGX_Parameter_Height, H);
    g.params->Set("DLSSNR.Width",        W);
    g.params->Set("DLSSNR.Height",       H);
    g.params->Set("DLSSNR.InputWidth",   W);
    g.params->Set("DLSSNR.InputHeight",  H);
    g.params->Set("DLSSNR.OutputWidth",  W);
    g.params->Set("DLSSNR.OutputHeight", H);
    g.params->Set("DLSSNR.Upscaling",    0u);
    g.params->Set("DLSSNR.Scale",        1.0f);
    g.params->Set("DLSSNR.ScalingRatio", 1.0f);
    g.params->Set("DLSSNR.Hint.Render.Preset", 0);
    g.params->Set(NVSDK_NGX_Parameter_CreationNodeMask,   1u);
    g.params->Set(NVSDK_NGX_Parameter_VisibilityNodeMask, 1u);
    g.params->Set(NVSDK_NGX_Parameter_PerfQualityValue, (int)NVSDK_NGX_PerfQuality_Value_Balanced);
    g.params->Set("DLSS.Feature.Create.Flags", isHdrFlag ? 1 : 0);
    g.params->Set("DLSSNR.Feature.Create.Flags", isHdrFlag ? 1 : 0);
    g.params->Set("DLSSNR.IsHDR", isHdrFlag ? 1 : 0);
    g.params->Set("DLSSNR.HDR",   isHdrFlag ? 1 : 0);
    g.params->Set("DLSSNR.Style",                  1);
    g.params->Set("DLSSNR.Intensity",              1.0f);
    g.params->Set("DLSSNR.LocalToneStrength",      1.0f);
    g.params->Set("DLSSNR.LocalStructureStrength", 1.0f);
    g.params->Set("DLSSNR.SkinStructureStrength",  0.0f);
    g.params->Set("DLSSNR.UseAutoMask",            0);
    g.params->Set("DLSSNR.UICorrection",           0);
    g.params->Set("DLSSNR.Color",  inTex);
    g.params->Set("DLSSNR.Output", outTex);
    g.params->Set("DLSSNR.MVec",   mvTex);
    g.params->Set("DLSSNR.Depth",  dpTex);
    g.params->Set("DLSSNR.ColorSubrectBaseX",  0u);
    g.params->Set("DLSSNR.ColorSubrectBaseY",  0u);
    g.params->Set("DLSSNR.ColorSubrectWidth",  W);
    g.params->Set("DLSSNR.ColorSubrectHeight", H);
    g.params->Set("DLSSNR.OutputSubrectBaseX",  0u);
    g.params->Set("DLSSNR.OutputSubrectBaseY",  0u);
    g.params->Set("DLSSNR.OutputSubrectWidth",  W);
    g.params->Set("DLSSNR.OutputSubrectHeight", H);
    g.params->Set("DLSSNR.MVecSubrectBaseX",   0u);
    g.params->Set("DLSSNR.MVecSubrectBaseY",   0u);
    g.params->Set("DLSSNR.MVecSubrectWidth",   W);
    g.params->Set("DLSSNR.MVecSubrectHeight",  H);
    g.params->Set("DLSSNR.DepthSubrectBaseX",  0u);
    g.params->Set("DLSSNR.DepthSubrectBaseY",  0u);
    g.params->Set("DLSSNR.DepthSubrectWidth",  W);
    g.params->Set("DLSSNR.DepthSubrectHeight", H);
    g.params->Set("DLSSNR.MVecScaleX",   1.0f);
    g.params->Set("DLSSNR.MVecScaleY",   1.0f);
    g.params->Set("DLSSNR.DepthInverted", 1);
    g.params->Set("DLSSNR.Enabled",       1);

    // 1. Upload textures + CreateFeature
    NVSDK_NGX_Handle* feat = nullptr;
    g.alloc->Reset();
    g.cmd->Reset(g.alloc, nullptr);
    g.Barrier(inTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    g.Barrier(mvTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    g.Barrier(dpTex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    g.CopyBufToTex(inTex, upBuf, W, H, pitch,   fs.fmt);
    g.CopyBufToTex(mvTex, mvBuf, W, H, mvPitch, DXGI_FORMAT_R16G16_FLOAT);
    g.CopyBufToTex(dpTex, dpBuf, W, H, dpPitch, DXGI_FORMAT_R32_FLOAT);
    g.Barrier(inTex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    g.Barrier(mvTex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    g.Barrier(dpTex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    DWORD exc = 0;
    NVSDK_NGX_Result cr = NVSDK_NGX_Result_Fail;
    bool noCrash = SafeCreateFeature(g.fnCreate, g.cmd, g.params, &feat, &cr, &exc);
    rr.createRes = cr;
    rr.excCode   = exc;
    g.cmd->Close();
    ID3D12CommandList* cl[] = { g.cmd };
    g.queue->ExecuteCommandLists(1, cl);
    g.queue->Signal(g.fence, ++g.fval);
    g.WaitFence(g.fval);

    if (!noCrash || cr != NVSDK_NGX_Result_Success || !feat) {
        cleanup(feat);
        return rr;
    }

    // 2. Evaluate for nFrames, then read back
    for (int f = 0; f < nFrames; ++f) {
        g.alloc->Reset();
        g.cmd->Reset(g.alloc, nullptr);
        g.Barrier(outTex, (f == 0) ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        g.params->Set("DLSSNR.Reset", (f == 0) ? 1 : 0);
        NVSDK_NGX_Result er = NVSDK_NGX_Result_Fail;
        noCrash = SafeEvalFeature(g.fnEval, g.cmd, feat, g.params, &er, &exc);
        rr.evalRes = er;
        rr.excCode = exc;
        if (!noCrash || er != NVSDK_NGX_Result_Success) {
            g.cmd->Close();
            g.queue->ExecuteCommandLists(1, cl);
            g.queue->Signal(g.fence, ++g.fval);
            g.WaitFence(g.fval);
            cleanup(feat);
            return rr;
        }
        if (f == nFrames - 1) {
            g.Barrier(outTex, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g.CopyTexToBuf(rbBuf, outTex, W, H, pitch, fs.fmt);
        }
        g.cmd->Close();
        g.queue->ExecuteCommandLists(1, cl);
        g.queue->Signal(g.fence, ++g.fval);
        if (!g.WaitFence(g.fval)) {
            cleanup(feat);
            return rr;
        }
    }

    // 3. Readback and compute stats
    rr.outRgb.resize((size_t)W * H * 3);
    void* rp = nullptr;
    D3D12_RANGE rd{ 0, (SIZE_T)pitch * H };
    D3D12_RANGE nw{ 0, 0 };
    if (SUCCEEDED(rbBuf->Map(0, &rd, &rp)) && rp) {
        const uint8_t* base = (const uint8_t*)rp;
        double sumDiff = 0.0, sumOut = 0.0;
        float mn = 1e30f, mx = -1e30f;
        size_t validCh = 0;
        for (UINT y = 0; y < H; ++y) {
            const uint8_t* row = base + (size_t)y * pitch;
            for (UINT x = 0; x < W; ++x) {
                float r, gg, b;
                UnpackPixel(fs.fmt, row + (size_t)x * fs.bpp, r, gg, b);
                const size_t idx = ((size_t)y * W + x) * 3;
                rr.outRgb[idx + 0] = r;
                rr.outRgb[idx + 1] = gg;
                rr.outRgb[idx + 2] = b;
                float vals[3] = { r, gg, b };
                for (int c = 0; c < 3; ++c) {
                    if (isnan(vals[c])) { ++rr.nanCount; continue; }
                    if (isinf(vals[c])) { ++rr.infCount; continue; }
                    if (vals[c] < mn) mn = vals[c];
                    if (vals[c] > mx) mx = vals[c];
                    sumOut += vals[c];
                    sumDiff += fabs((double)vals[c] - (double)inRgb[idx + c]);
                    ++validCh;
                }
            }
        }
        rbBuf->Unmap(0, &nw);
        if (validCh > 0) {
            rr.outMin      = mn;
            rr.outMax      = mx;
            rr.outMean     = sumOut / (double)validCh;
            rr.meanAbsDiff = sumDiff / (double)validCh;
        }
        rr.ok = true;
    }

    cleanup(feat);
    return rr;
}

static void PrintBandStats(const char* label, const std::vector<float>& inRgb,
                           const std::vector<float>& outRgb, UINT W, UINT y0, UINT y1) {
    double sumIn = 0.0, sumOut = 0.0, sumDiff = 0.0;
    float mn = 1e30f, mx = -1e30f;
    int nans = 0, gt1 = 0;
    size_t cnt = 0;
    for (UINT y = y0; y < y1; ++y) {
        for (UINT x = 8; x < W - 8; ++x) {
            const size_t idx = ((size_t)y * W + x) * 3;
            for (int c = 0; c < 3; ++c) {
                float iv = inRgb[idx + c], ov = outRgb[idx + c];
                if (isnan(ov) || isinf(ov)) { ++nans; continue; }
                sumIn += iv; sumOut += ov; sumDiff += fabs((double)ov - (double)iv);
                if (ov < mn) mn = ov;
                if (ov > mx) mx = ov;
                if (ov > 1.005f) ++gt1;
                ++cnt;
            }
        }
    }
    if (cnt == 0) return;
    printf("    %-18s  inMean=%6.3f  outMean=%6.3f  out=[%6.3f .. %6.3f]  mean|d|=%6.4f  >1.0=%5.1f%%  NaN=%d\n",
           label, sumIn / cnt, sumOut / cnt, mn, mx, sumDiff / cnt,
           100.0 * (double)gt1 / (double)cnt, nans);
}

} // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);

    std::wstring appDir = (argc > 1) ? Widen(argv[1]) : L"app";
    wchar_t dllPath[MAX_PATH];
    swprintf_s(dllPath, L"%s\\nvngx_dlssnr.dll", appDir.c_str());

    printf("========================================================================\n");
    printf("DLSSNR HDR & High-Bit-Depth Capability Probe\n");
    printf("DLL     : %ls\n", dllPath);

    // ---- Part 1: Static DLL parameter scan ----
    printf("\n=== [1] Static Parameter Scan (nvngx_dlssnr.dll) ===\n");
    DllScanResult scan = ScanDllStrings(dllPath);
    printf("DLSSNR.* keys found (%zu):\n", scan.dlssnrParams.size());
    for (const auto& k : scan.dlssnrParams) {
        printf("  %s\n", k.c_str());
    }
    if (!scan.hdrKeywords.empty()) {
        printf("Other HDR/Color/Format tokens (%zu):\n", scan.hdrKeywords.size());
        for (const auto& k : scan.hdrKeywords) {
            printf("  %s\n", k.c_str());
        }
    } else {
        printf("Other HDR/Color/Format tokens: (none)\n");
    }

    // ---- Bring up D3D12 + NGX ----
    printf("\n=== [2] DXGI_FORMAT Texture Acceptance Matrix (640x360) ===\n");
    GpuCtx gpu;
    if (!gpu.Init(appDir.c_str())) return 2;

    const UINT W = 640, H = 360;
    // Standard textured SDR [0.1..0.9] test image with subtle noise
    std::vector<float> sdrImg((size_t)W * H * 3);
    {
        uint32_t rng = 0x12345678u;
        for (UINT y = 0; y < H; ++y) {
            for (UINT x = 0; x < W; ++x) {
                float fx = (float)x / (float)W, fy = (float)y / (float)H;
                float base = 0.45f + 0.20f * sinf(fx * 18.0f) * cosf(fy * 14.0f);
                if (((x / 32) ^ (y / 32)) & 1) base += 0.12f;
                rng = rng * 1664525u + 1013904223u;
                float n = ((float)((rng >> 16) & 0xFFu) / 255.0f - 0.5f) * 0.08f;
                const size_t idx = ((size_t)y * W + x) * 3;
                sdrImg[idx + 0] = std::max(0.05f, std::min(0.95f, base + n + 0.04f));
                sdrImg[idx + 1] = std::max(0.05f, std::min(0.95f, base + n));
                sdrImg[idx + 2] = std::max(0.05f, std::min(0.95f, base + n - 0.04f));
            }
        }
    }

    const FormatSpec fmts[] = {
        { "R8G8B8A8_UNORM",     DXGI_FORMAT_R8G8B8A8_UNORM,     4 },
        { "R10G10B10A2_UNORM",  DXGI_FORMAT_R10G10B10A2_UNORM,  4 },
        { "R16G16B16A16_FLOAT", DXGI_FORMAT_R16G16B16A16_FLOAT, 8 },
        { "R16G16B16A16_UNORM", DXGI_FORMAT_R16G16B16A16_UNORM, 8 },
        { "R11G11B10_FLOAT",    DXGI_FORMAT_R11G11B10_FLOAT,    4 },
    };

    bool fp16Ok = false, r10Ok = false, r11Ok = false;
    printf("%-22s  %-10s  %-10s  %8s  %17s  %s\n",
           "DXGI_FORMAT", "Create", "Eval", "mean|d|", "out [min..max]", "status");
    printf("--------------------------------------------------------------------------------\n");
    for (const auto& fs : fmts) {
        RunResult r = RunFormatTest(gpu, fs, W, H, sdrImg, 0, 3);
        const char* verdict = "FAIL";
        if (r.excCode) {
            verdict = "EXCEPTION";
        } else if (r.ok) {
            if (r.nanCount > 0 || r.infCount > 0) verdict = "NaN/INF";
            else if (r.meanAbsDiff < 1e-4)        verdict = "NO-OP (unchanged)";
            else                                  verdict = "OK (active)";
        }
        printf("%-22s  0x%08X  0x%08X  %8.5f  [%6.3f .. %6.3f]  %s",
               fs.name, (unsigned)r.createRes, (unsigned)r.evalRes,
               r.meanAbsDiff, r.outMin, r.outMax, verdict);
        if (r.excCode) printf(" (0x%08lX)", r.excCode);
        printf("\n");
        if (r.ok && r.nanCount == 0 && r.infCount == 0 && r.meanAbsDiff >= 1e-4) {
            if (fs.fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) fp16Ok = true;
            if (fs.fmt == DXGI_FORMAT_R10G10B10A2_UNORM)  r10Ok  = true;
            if (fs.fmt == DXGI_FORMAT_R11G11B10_FLOAT)    r11Ok  = true;
        }
    }

    // ---- Part 3A: Linear HDR (> 1.0) test on FP16 / R11G11B10F ----
    printf("\n=== [3A] Linear HDR (>1.0) Preservation Test (4 horizontal bands) ===\n");
    std::vector<float> hdrBands((size_t)W * H * 3);
    {
        const float bandBase[4] = { 0.35f, 0.85f, 2.50f, 8.00f };
        uint32_t rng = 0xCAFEBABEu;
        for (UINT y = 0; y < H; ++y) {
            const int b = (int)(y * 4 / H);
            const float bv = bandBase[b];
            for (UINT x = 0; x < W; ++x) {
                float pat = 0.08f * bv * sinf((float)x * 0.08f) * cosf((float)y * 0.08f);
                rng = rng * 1664525u + 1013904223u;
                float n = ((float)((rng >> 16) & 0xFFu) / 255.0f - 0.5f) * 0.06f * bv;
                float v = std::max(0.01f, bv + pat + n);
                const size_t idx = ((size_t)y * W + x) * 3;
                hdrBands[idx + 0] = v;
                hdrBands[idx + 1] = v * 0.96f;
                hdrBands[idx + 2] = v * 0.92f;
            }
        }
    }
    if (fp16Ok) {
        for (int hdrFlag = 0; hdrFlag <= 1; ++hdrFlag) {
            printf("  R16G16B16A16_FLOAT (IsHDR flag = %d):\n", hdrFlag);
            RunResult r = RunFormatTest(gpu, fmts[2], W, H, hdrBands, hdrFlag, 3);
            if (!r.ok) { printf("    FAILED (create=0x%08X eval=0x%08X)\n", (unsigned)r.createRes, (unsigned)r.evalRes); continue; }
            PrintBandStats("Band0 SDR  ~0.35", hdrBands, r.outRgb, W, 0,         H / 4);
            PrintBandStats("Band1 SDR  ~0.85", hdrBands, r.outRgb, W, H / 4,     H / 2);
            PrintBandStats("Band2 HDR  ~2.50", hdrBands, r.outRgb, W, H / 2,     3 * H / 4);
            PrintBandStats("Band3 HDR  ~8.00", hdrBands, r.outRgb, W, 3 * H / 4, H);
        }
    } else {
        printf("  Skipped: R16G16B16A16_FLOAT not accepted.\n");
    }
    if (r11Ok) {
        printf("  R11G11B10_FLOAT (IsHDR flag = 1):\n");
        RunResult r = RunFormatTest(gpu, fmts[4], W, H, hdrBands, 1, 3);
        if (r.ok) {
            PrintBandStats("Band0 SDR  ~0.35", hdrBands, r.outRgb, W, 0,         H / 4);
            PrintBandStats("Band2 HDR  ~2.50", hdrBands, r.outRgb, W, H / 2,     3 * H / 4);
            PrintBandStats("Band3 HDR  ~8.00", hdrBands, r.outRgb, W, 3 * H / 4, H);
        }
    }

    // ---- Part 3B: ST.2084 PQ [0..1] HDR10 Signal Test ----
    printf("\n=== [3B] ST.2084 PQ-Encoded [0..1] Signal Test ===\n");
    std::vector<float> pqImg((size_t)W * H * 3);
    {
        const float nitsBand[4] = { 0.5f, 18.0f, 100.0f, 1000.0f };
        uint32_t rng = 0x55AA33CCu;
        for (UINT y = 0; y < H; ++y) {
            const int b = (int)(y * 4 / H);
            const float pqBase = NitsToPQ(nitsBand[b]);
            for (UINT x = 0; x < W; ++x) {
                float pat = 0.025f * sinf((float)x * 0.09f) * cosf((float)y * 0.09f);
                rng = rng * 1664525u + 1013904223u;
                float n = ((float)((rng >> 16) & 0xFFu) / 255.0f - 0.5f) * 0.03f;
                float v = std::max(0.01f, std::min(0.98f, pqBase + pat + n));
                const size_t idx = ((size_t)y * W + x) * 3;
                pqImg[idx + 0] = v; pqImg[idx + 1] = v; pqImg[idx + 2] = v;
            }
        }
    }
    if (r10Ok) {
        printf("  R10G10B10A2_UNORM (PQ signal):\n");
        RunResult r = RunFormatTest(gpu, fmts[1], W, H, pqImg, 0, 3);
        if (r.ok) {
            PrintBandStats("0.5 nit  (PQ~.15)", pqImg, r.outRgb, W, 0,         H / 4);
            PrintBandStats("18 nit   (PQ~.35)", pqImg, r.outRgb, W, H / 4,     H / 2);
            PrintBandStats("100 nit  (PQ~.51)", pqImg, r.outRgb, W, H / 2,     3 * H / 4);
            PrintBandStats("1000 nit (PQ~.75)", pqImg, r.outRgb, W, 3 * H / 4, H);
        }
    }
    if (fp16Ok) {
        printf("  R16G16B16A16_FLOAT (PQ signal):\n");
        RunResult r = RunFormatTest(gpu, fmts[2], W, H, pqImg, 0, 3);
        if (r.ok) {
            PrintBandStats("0.5 nit  (PQ~.15)", pqImg, r.outRgb, W, 0,         H / 4);
            PrintBandStats("18 nit   (PQ~.35)", pqImg, r.outRgb, W, H / 4,     H / 2);
            PrintBandStats("100 nit  (PQ~.51)", pqImg, r.outRgb, W, H / 2,     3 * H / 4);
            PrintBandStats("1000 nit (PQ~.75)", pqImg, r.outRgb, W, 3 * H / 4, H);
        }
    }

    // ---- Part 3C: True >8-bit Precision / Quantization Test ----
    printf("\n=== [3C] >8-bit Precision Test (smooth 10-bit ramp 0.25..0.75) ===\n");
    std::vector<float> rampImg((size_t)W * H * 3);
    for (UINT y = 0; y < H; ++y) {
        for (UINT x = 0; x < W; ++x) {
            // 512 distinct 10-bit code steps across [64..576)
            float t = (float)x / (float)(W - 1);
            float v = 0.25f + 0.50f * t;
            const size_t idx = ((size_t)y * W + x) * 3;
            rampImg[idx + 0] = v; rampImg[idx + 1] = v; rampImg[idx + 2] = v;
        }
    }
    auto checkPrecision = [&](const FormatSpec& fs) {
        RunResult r = RunFormatTest(gpu, fs, W, H, rampImg, 0, 3);
        if (!r.ok) { printf("  %-22s FAILED\n", fs.name); return; }
        std::set<int> uniq10;
        double sumDist8 = 0.0;
        int offGrid8 = 0;
        const UINT yMid = H / 2;
        const UINT x0 = 64, x1 = W - 64;
        for (UINT x = x0; x < x1; ++x) {
            float ov = r.outRgb[((size_t)yMid * W + x) * 3 + 1]; // green channel
            if (isnan(ov) || isinf(ov)) continue;
            int q10 = (int)floorf(ov * 1023.0f + 0.5f);
            uniq10.insert(q10);
            float scaled8 = ov * 255.0f;
            float dist8 = fabsf(scaled8 - floorf(scaled8 + 0.5f)); // [0..0.5] in 8-bit LSB units
            sumDist8 += dist8;
            if (dist8 > 0.05f) ++offGrid8;
        }
        const int n = (int)(x1 - x0);
        printf("  %-22s  unique10bit=%3d / %d  meanDistTo8bit=%.3f LSB  off8bitGrid=%5.1f%%\n",
               fs.name, (int)uniq10.size(), n,
               n > 0 ? (sumDist8 / n) : 0.0,
               n > 0 ? (100.0 * offGrid8 / n) : 0.0);
    };
    checkPrecision(fmts[0]); // RGBA8 baseline (should be ~0.000 LSB / 0.0% off grid)
    if (r10Ok)  checkPrecision(fmts[1]);
    if (fp16Ok) checkPrecision(fmts[2]);

    printf("\nDone.\n");
    return 0;
}
