// DlssNrRenderer64.cpp -- standalone D3D12 DirectShow video renderer for Plan B.
// Input: NV12 or P010 IMediaSample from LAV. Path: upload -> nv12_to_rgba ->
// NGX DLSSNR -> backbuffer copy -> IDXGISwapChain3::Present on the SAME D3D12
// device/queue owned by dlssnr_dshow.dll's engine.
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <dshow.h>
#include <strmif.h>
#include <amvideo.h>
#include <dvdmedia.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <wchar.h>
#include <stdarg.h>
#include <vector>
#include "dlssnr_engine_d3d12.h"

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "advapi32.lib")

static const GUID CLSID_DlssNrD3D12Renderer =
{ 0x7db5f66c, 0xb083, 0x4b89, { 0xad, 0xed, 0xee, 0xb7, 0x57, 0x13, 0x64, 0x59 } };
static const GUID CLSID_DlssNrPageShared =
{ 0x7e4b1c2a, 0x5d3f, 0x4a18, { 0x9c, 0x6e, 0x2b, 0x8f, 0x0d, 0x51, 0xa7, 0x34 } };
static const GUID MEDIASUBTYPE_P010_G =
{ 0x30313050, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const wchar_t* kFilterName = L"DLSSNR D3D12 Video Renderer";
static const wchar_t* kLogName = L"dlssnr_dshow.log";
static const wchar_t* kChildClass = L"DLSSNRD3D12RendererChild";

static HMODULE g_hModule = nullptr;
static wchar_t g_dir[MAX_PATH] = L"";
static CRITICAL_SECTION g_logCs;
static bool g_logInit = false;
static LONG g_lockCount = 0;
static LONG g_filterCount = 0;
static double NowMs();

static void InitDir(HMODULE h) {
    wchar_t p[MAX_PATH] = {};
    if (!GetModuleFileNameW(h, p, MAX_PATH)) return;
    wchar_t* s = wcsrchr(p, L'\\');
    if (s) *s = 0;
    wcsncpy_s(g_dir, _countof(g_dir), p, _TRUNCATE);
}

static void Log(const char* fmt, ...) {
    if (!g_logInit) return;
    char line[768] = {};
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    EnterCriticalSection(&g_logCs);
    wchar_t p[MAX_PATH] = {};
    _snwprintf_s(p, _countof(p), _TRUNCATE, L"%s\\%s", g_dir, kLogName);
    FILE* f = nullptr;
    if (_wfopen_s(&f, p, L"a") == 0 && f) {
        SYSTEMTIME st{}; GetLocalTime(&st);
        fprintf(f, "[d3d12-renderer %02u:%02u:%02u.%03u] %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, line);
        fclose(f);
    }
    LeaveCriticalSection(&g_logCs);
}

// ---------------------------------------------------------------- dshow bridge
typedef int  (__stdcall* FnAttach)();
typedef void (__stdcall* FnDetach)();
typedef int  (__stdcall* FnGetObjects)(void**, void**);
typedef int  (__stdcall* FnGetState)(int*, int*, int*, int*, int*);
typedef int  (__stdcall* FnWaitIdle)();
typedef LONG (__stdcall* FnGetParamRevision)();
typedef void (__stdcall* FnGetColorState)(int*, float*, int*);
typedef int  (__stdcall* FnPreviewWanted)();
typedef void (__stdcall* FnPreviewSetPaused)(int);
typedef void (__stdcall* FnPreviewPush)(const void*, int, const void*, int, int, int, int, const void*, int, int64_t, int, int, int, int);
typedef int  (__stdcall* FnReadbackLastYuv)(void*, int, void*, int, int, int, int);
typedef void (__stdcall* FnSetDisplayCaps)(int, int, int, int, int);
typedef int  (__stdcall* FnRenderFrame)(const void*, int, const void*, int, int, int, int, int,
                                        void*, void*, unsigned, unsigned, double, DlssNrD3D12FrameStats*);
typedef void (__stdcall* FnConfigure)(int, int, int, int, int, int, float, double);

static HMODULE g_engineDll = nullptr;
static FnAttach g_fnAttach = nullptr;
static FnDetach g_fnDetach = nullptr;
static FnGetObjects g_fnGetObjects = nullptr;
static FnGetState g_fnGetState = nullptr;
static FnWaitIdle g_fnWaitIdle = nullptr;
static FnGetParamRevision g_fnGetParamRevision = nullptr;
static FnGetColorState g_fnGetColorState = nullptr;
static FnPreviewWanted g_fnPreviewWanted = nullptr;
static FnPreviewSetPaused g_fnPreviewSetPaused = nullptr;
static FnPreviewPush g_fnPreviewPush = nullptr;
static FnReadbackLastYuv g_fnReadbackLastYuv = nullptr;
static FnSetDisplayCaps g_fnSetDisplayCaps = nullptr;
static FnRenderFrame g_fnRenderFrame = nullptr;
static FnConfigure g_fnConfigure = nullptr;

static bool LoadBridge() {
    if (g_engineDll) return g_fnRenderFrame != nullptr;
    wchar_t p[MAX_PATH] = {};
    _snwprintf_s(p, _countof(p), _TRUNCATE, L"%s\\dlssnr_dshow.dll", g_dir);
    g_engineDll = LoadLibraryExW(p, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_engineDll) { Log("cannot load dlssnr_dshow.dll err=%lu", GetLastError()); return false; }
    g_fnAttach         = (FnAttach)GetProcAddress(g_engineDll, "DlssNrD3D12_Attach");
    g_fnDetach         = (FnDetach)GetProcAddress(g_engineDll, "DlssNrD3D12_Detach");
    g_fnGetObjects     = (FnGetObjects)GetProcAddress(g_engineDll, "DlssNrD3D12_GetObjects");
    g_fnGetState       = (FnGetState)GetProcAddress(g_engineDll, "DlssNrD3D12_GetState");
    g_fnWaitIdle       = (FnWaitIdle)GetProcAddress(g_engineDll, "DlssNrD3D12_WaitIdle");
    g_fnGetParamRevision = (FnGetParamRevision)GetProcAddress(g_engineDll, "DlssNrD3D12_GetParamRevision");
    g_fnGetColorState = (FnGetColorState)GetProcAddress(g_engineDll, "DlssNrD3D12_GetColorState");
    g_fnPreviewWanted = (FnPreviewWanted)GetProcAddress(g_engineDll, "DlssNrD3D12_PreviewWanted");
    g_fnPreviewSetPaused = (FnPreviewSetPaused)GetProcAddress(g_engineDll, "DlssNrD3D12_PreviewSetPaused");
    g_fnPreviewPush = (FnPreviewPush)GetProcAddress(g_engineDll, "DlssNrD3D12_PreviewPush");
    g_fnReadbackLastYuv = (FnReadbackLastYuv)GetProcAddress(g_engineDll, "DlssNrD3D12_ReadbackLastYuv");
    g_fnSetDisplayCaps = (FnSetDisplayCaps)GetProcAddress(g_engineDll, "DlssNrD3D12_SetDisplayCaps");
    g_fnRenderFrame    = (FnRenderFrame)GetProcAddress(g_engineDll, "DlssNrD3D12_RenderFrame");
    g_fnConfigure      = (FnConfigure)GetProcAddress(g_engineDll, "DlssNrZc_Configure");
    if (!g_fnAttach || !g_fnDetach || !g_fnGetObjects || !g_fnGetState ||
        !g_fnWaitIdle || !g_fnRenderFrame || !g_fnConfigure) {
        Log("dlssnr_dshow.dll is missing the D3D12 renderer bridge exports");
        return false;
    }
    return true;
}

// --------------------------------------------------------------- media helpers
static void FreeMediaType(AM_MEDIA_TYPE& mt) {
    if (mt.cbFormat && mt.pbFormat) CoTaskMemFree(mt.pbFormat);
    if (mt.pUnk) mt.pUnk->Release();
    ZeroMemory(&mt, sizeof(mt));
}
static HRESULT CopyMediaType(AM_MEDIA_TYPE& dst, const AM_MEDIA_TYPE* src) {
    if (!src) return E_POINTER;
    dst = *src;
    if (src->cbFormat && src->pbFormat) {
        dst.pbFormat = (BYTE*)CoTaskMemAlloc(src->cbFormat);
        if (!dst.pbFormat) { dst.cbFormat = 0; return E_OUTOFMEMORY; }
        memcpy(dst.pbFormat, src->pbFormat, src->cbFormat);
    } else { dst.pbFormat = nullptr; dst.cbFormat = 0; }
    if (dst.pUnk) dst.pUnk->AddRef();
    return S_OK;
}
static bool IsP010Type(const AM_MEDIA_TYPE* p) { return p && p->subtype == MEDIASUBTYPE_P010_G; }
static bool IsNv12Type(const AM_MEDIA_TYPE* p) { return p && p->subtype == MEDIASUBTYPE_NV12; }
static const BITMAPINFOHEADER* BitmapHeaderOf(const AM_MEDIA_TYPE* p) {
    if (!p || !p->pbFormat) return nullptr;
    if (p->formattype == FORMAT_VideoInfo && p->cbFormat >= sizeof(VIDEOINFOHEADER))
        return &((const VIDEOINFOHEADER*)p->pbFormat)->bmiHeader;
    if (p->formattype == FORMAT_VideoInfo2 && p->cbFormat >= sizeof(VIDEOINFOHEADER2))
        return &((const VIDEOINFOHEADER2*)p->pbFormat)->bmiHeader;
    return nullptr;
}

struct VideoGeometry {
    int w, h;          // visible source rectangle
    int bufW, bufH;    // allocated bitmap dimensions (row stride = bufW pixels)
    int stridePx;      // abs(biWidth): row stride in pixels
    int left, top;     // rcSource origin
    int arX, arY;      // display aspect ratio (DAR) from VIDEOINFOHEADER2, or w:h
};
static bool GetVideoGeometry(const AM_MEDIA_TYPE* p, VideoGeometry& g) {
    ZeroMemory(&g, sizeof(g));
    const BITMAPINFOHEADER* b = BitmapHeaderOf(p);
    if (!b) return false;
    const int bw = b->biWidth < 0 ? -b->biWidth : b->biWidth;
    const int bh = b->biHeight < 0 ? -b->biHeight : b->biHeight;
    if (bw <= 0 || bh <= 0 || bw > 16384 || bh > 16384) return false;
    g.bufW = g.stridePx = g.w = bw;
    g.bufH = g.h = bh;
    g.left = g.top = 0;
    g.arX = g.w; g.arY = g.h;
    if (p->formattype == FORMAT_VideoInfo2 && p->cbFormat >= sizeof(VIDEOINFOHEADER2)) {
        const auto* v2 = (const VIDEOINFOHEADER2*)p->pbFormat;
        const RECT rs = v2->rcSource;
        if (rs.right > rs.left && rs.bottom > rs.top) {
            if (rs.left < 0 || rs.top < 0 || rs.right > bw || rs.bottom > bh) return false;
            g.left = rs.left; g.top = rs.top;
            g.w = rs.right - rs.left; g.h = rs.bottom - rs.top;
            g.arX = g.w; g.arY = g.h;
        }
        if (v2->dwPictAspectRatioX > 0 && v2->dwPictAspectRatioY > 0 &&
            v2->dwPictAspectRatioX <= 65536 && v2->dwPictAspectRatioY <= 65536) {
            g.arX = (int)v2->dwPictAspectRatioX;
            g.arY = (int)v2->dwPictAspectRatioY;
        }
    }
    return g.w > 0 && g.h > 0 && g.w <= 16384 && g.h <= 16384;
}
static bool IsSupportedType(const AM_MEDIA_TYPE* p) {
    if (!p || p->majortype != MEDIATYPE_Video || !p->pbFormat) return false;
    if (!(p->subtype == MEDIASUBTYPE_NV12 || p->subtype == MEDIASUBTYPE_P010_G)) return false;
    if (!((p->formattype == FORMAT_VideoInfo && p->cbFormat >= sizeof(VIDEOINFOHEADER)) ||
          (p->formattype == FORMAT_VideoInfo2 && p->cbFormat >= sizeof(VIDEOINFOHEADER2)))) return false;
    VideoGeometry g;
    return GetVideoGeometry(p, g);
}
static double FrameMsOf(const AM_MEDIA_TYPE* p) {
    REFERENCE_TIME avg = 0;
    if (p && p->pbFormat && p->formattype == FORMAT_VideoInfo2 && p->cbFormat >= sizeof(VIDEOINFOHEADER2))
        avg = ((const VIDEOINFOHEADER2*)p->pbFormat)->AvgTimePerFrame;
    else if (p && p->pbFormat && p->formattype == FORMAT_VideoInfo && p->cbFormat >= sizeof(VIDEOINFOHEADER))
        avg = ((const VIDEOINFOHEADER*)p->pbFormat)->AvgTimePerFrame;
    return (avg > 0) ? (double)avg / 10000.0 : (1000.0 / 60.0);
}
static void MakeVideoType(AM_MEDIA_TYPE& mt, int w, int h, bool p010, bool v2) {
    ZeroMemory(&mt, sizeof(mt));
    mt.majortype = MEDIATYPE_Video;
    mt.subtype = p010 ? MEDIASUBTYPE_P010_G : MEDIASUBTYPE_NV12;
    mt.bFixedSizeSamples = TRUE;
    const int stride = (((w * (p010 ? 2 : 1)) + 3) & ~3);
    const size_t need = (size_t)stride * (size_t)(h + (h + 1) / 2);
    mt.lSampleSize = (ULONG)need;
    mt.formattype = v2 ? FORMAT_VideoInfo2 : FORMAT_VideoInfo;
    mt.cbFormat = v2 ? sizeof(VIDEOINFOHEADER2) : sizeof(VIDEOINFOHEADER);
    mt.pbFormat = (BYTE*)CoTaskMemAlloc(mt.cbFormat);
    if (!mt.pbFormat) { mt.cbFormat = 0; return; }
    ZeroMemory(mt.pbFormat, mt.cbFormat);
    BITMAPINFOHEADER* b = (v2 ? &((VIDEOINFOHEADER2*)mt.pbFormat)->bmiHeader
                              : &((VIDEOINFOHEADER*)mt.pbFormat)->bmiHeader);
    b->biSize = sizeof(BITMAPINFOHEADER); b->biWidth = w; b->biHeight = h;
    b->biPlanes = 1; b->biBitCount = p010 ? 24 : 12;
    b->biCompression = p010 ? MAKEFOURCC('P','0','1','0') : MAKEFOURCC('N','V','1','2');
    b->biSizeImage = (DWORD)need;
    if (v2) {
        VIDEOINFOHEADER2* v = (VIDEOINFOHEADER2*)mt.pbFormat;
        v->rcSource = RECT{ 0, 0, w, h }; v->rcTarget = RECT{ 0, 0, w, h };
        v->AvgTimePerFrame = 166667; v->dwPictAspectRatioX = w; v->dwPictAspectRatioY = h;
    } else ((VIDEOINFOHEADER*)mt.pbFormat)->AvgTimePerFrame = 166667;
}
static void ExtractColorInfo(const AM_MEDIA_TYPE* pmt, int w, int h,
                             int* matrix, bool* full, int* tf) {
    int mat = (w > 0 && h > 0 && w < 1280 && h < 720) ? 1 : 0; // 709 / 601 / 2020
    bool f = false; int t = 0;
    if (pmt && pmt->pbFormat && pmt->formattype == FORMAT_VideoInfo2 && pmt->cbFormat >= sizeof(VIDEOINFOHEADER2)) {
        const DWORD flags = ((const VIDEOINFOHEADER2*)pmt->pbFormat)->dwControlFlags;
        if ((flags & 0x81u) == 0x81u) {
            const DWORD nr = (flags >> 12) & 7u, tm = (flags >> 15) & 7u, pr = (flags >> 22) & 0x1Fu, tfn = (flags >> 27) & 0x1Fu;
            if (nr == 1u) f = true; else if (nr == 2u) f = false;
            if (tm == 1u || tm == 3u) mat = 0; else if (tm == 2u) mat = 1; else if (tm >= 4u || pr == 9u) mat = 2;
            if (tfn == 15u) t = 1; else if (tfn == 16u) t = 2;
        }
    }
    if (matrix) *matrix = mat; if (full) *full = f; if (tf) *tf = t;
}

// --------------------------------------------------------- media type enumerators
class CEnumMediaTypes : public IEnumMediaTypes {
public:
    CEnumMediaTypes() : m_ref(1), m_count(0), m_pos(0) { ZeroMemory(m_types, sizeof(m_types)); }
    ~CEnumMediaTypes() { for (int i = 0; i < m_count; ++i) FreeMediaType(m_types[i]); }
    void Add(int w, int h, bool p010, bool v2) {
        if (m_count >= 8) return;
        MakeVideoType(m_types[m_count], w, h, p010, v2);
        if (m_types[m_count].pbFormat) ++m_count;
    }
    void Add(const AM_MEDIA_TYPE* mt) {
        if (m_count >= 8 || !IsSupportedType(mt)) return;
        if (SUCCEEDED(CopyMediaType(m_types[m_count], mt))) ++m_count;
    }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumMediaTypes) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    STDMETHODIMP Next(ULONG c, AM_MEDIA_TYPE** pp, ULONG* fetched) override {
        if (!pp) return E_POINTER;
        ULONG n = 0;
        while (n < c && m_pos < (ULONG)m_count) {
            auto* p = (AM_MEDIA_TYPE*)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
            if (!p) break;
            if (FAILED(CopyMediaType(*p, &m_types[m_pos]))) { CoTaskMemFree(p); break; }
            pp[n++] = p; ++m_pos;
        }
        if (fetched) *fetched = n;
        return n == c ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG c) override {
        const ULONG rem = (m_pos <= (ULONG)m_count) ? ((ULONG)m_count - m_pos) : 0;
        if (c > rem) { m_pos = (ULONG)m_count; return S_FALSE; }
        m_pos += c; return S_OK;
    }
    STDMETHODIMP Reset() override { m_pos = 0; return S_OK; }
    STDMETHODIMP Clone(IEnumMediaTypes** pp) override {
        if (!pp) return E_POINTER;
        auto* n = new CEnumMediaTypes();
        for (int i = 0; i < m_count; ++i) CopyMediaType(n->m_types[i], &m_types[i]);
        n->m_count = m_count; n->m_pos = m_pos; *pp = n; return S_OK;
    }
private:
    LONG m_ref; int m_count; ULONG m_pos; AM_MEDIA_TYPE m_types[8];
};

class CDlssNrRendererFilter;
class CEnumPins : public IEnumPins {
public:
    explicit CEnumPins(IPin* pin) : m_ref(1), m_pos(0), m_pin(pin) { if (m_pin) m_pin->AddRef(); }
    ~CEnumPins() { if (m_pin) m_pin->Release(); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumPins) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    STDMETHODIMP Next(ULONG c, IPin** pp, ULONG* fetched) override {
        if (!pp) return E_POINTER;
        ULONG n = 0;
        if (n < c && m_pos == 0 && m_pin) { pp[0] = m_pin; m_pin->AddRef(); n = 1; m_pos = 1; }
        if (fetched) *fetched = n;
        return n == c ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG c) override {
        if (!m_pos && c) { m_pos = 1; if (c == 1) return S_OK; return S_FALSE; }
        return c == 0 ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override { m_pos = 0; return S_OK; }
    STDMETHODIMP Clone(IEnumPins** pp) override {
        if (!pp) return E_POINTER;
        auto* n = new CEnumPins(m_pin); n->m_pos = m_pos; *pp = n; return S_OK;
    }
private:
    LONG m_ref; ULONG m_pos; IPin* m_pin;
};

// --------------------------------------------------------------- input pin
class IInputOwnerCallbacks {
public:
    virtual HRESULT OnReceive(IMediaSample*) = 0;
    virtual void OnInputDisconnected() = 0;
    virtual void OnInputFlushBegin() = 0;
    virtual void OnInputFlushEnd() = 0;
    virtual void OnInputNewSegment(REFERENCE_TIME, REFERENCE_TIME, double) = 0;
    virtual IBaseFilter* GetBaseFilter() = 0;
    virtual void OnMediaTypeChanged(const AM_MEDIA_TYPE*) = 0;
    virtual ~IInputOwnerCallbacks() {}
};

class CInputPin : public IPin, public IMemInputPin {
public:
    explicit CInputPin(IInputOwnerCallbacks* f) : m_ref(1), m_filter(f), m_peer(nullptr), m_hasType(false) {
        ZeroMemory(&m_mt, sizeof(m_mt));
    }
    ~CInputPin() { DisconnectInternal(); }
    void Orphan() { m_filter = nullptr; }
    void DisconnectInternal() {
        if (m_peer) { m_peer->Release(); m_peer = nullptr; }
        if (m_hasType) FreeMediaType(m_mt);
        m_hasType = false;
    }
    HRESULT UpdateType(const AM_MEDIA_TYPE* mt);
    const AM_MEDIA_TYPE* Type() const { return m_hasType ? &m_mt : nullptr; }
    bool HasPeer() const { return m_peer != nullptr; }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPin) { *ppv = static_cast<IPin*>(this); AddRef(); return S_OK; }
        if (riid == IID_IMemInputPin) { *ppv = static_cast<IMemInputPin*>(this); AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }

    STDMETHODIMP Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) override;
    STDMETHODIMP ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt) override;
    STDMETHODIMP Disconnect() override { DisconnectInternal(); if (m_filter) m_filter->OnInputDisconnected(); return S_OK; }
    STDMETHODIMP ConnectedTo(IPin** pp) override {
        if (!pp) return E_POINTER;
        if (!m_peer) { *pp = nullptr; return VFW_E_NOT_CONNECTED; }
        *pp = m_peer; m_peer->AddRef(); return S_OK;
    }
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* pmt) override {
        if (!pmt) return E_POINTER;
        if (!m_hasType) { ZeroMemory(pmt, sizeof(*pmt)); return VFW_E_NOT_CONNECTED; }
        return CopyMediaType(*pmt, &m_mt);
    }
    STDMETHODIMP QueryPinInfo(PIN_INFO* p) override {
        if (!p) return E_POINTER;
        p->pFilter = m_filter ? m_filter->GetBaseFilter() : nullptr;
        if (p->pFilter) p->pFilter->AddRef();
        p->dir = PINDIR_INPUT;
        wcsncpy_s(p->achName, _countof(p->achName), L"Input", _TRUNCATE);
        return S_OK;
    }
    STDMETHODIMP QueryDirection(PIN_DIRECTION* p) override { if (!p) return E_POINTER; *p = PINDIR_INPUT; return S_OK; }
    STDMETHODIMP QueryId(LPWSTR* p) override {
        if (!p) return E_POINTER;
        const wchar_t s[] = L"Input";
        *p = (LPWSTR)CoTaskMemAlloc(sizeof(s));
        if (!*p) return E_OUTOFMEMORY;
        memcpy(*p, s, sizeof(s)); return S_OK;
    }
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* p) override { return IsSupportedType(p) ? S_OK : S_FALSE; }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes** pp) override {
        if (!pp) return E_POINTER;
        auto* e = new CEnumMediaTypes();
        if (m_hasType) e->Add(&m_mt);
        e->Add(3840, 2160, true, true);  e->Add(3840, 2160, false, true);
        e->Add(1920, 1080, true, true);   e->Add(1920, 1080, false, true);
        e->Add(1280, 720, true, true);    e->Add(1280, 720, false, true);
        *pp = e; return S_OK;
    }
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG* n) override { if (n) *n = 0; return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() override { return S_OK; }
    STDMETHODIMP BeginFlush() override { if (m_filter) m_filter->OnInputFlushBegin(); return S_OK; }
    STDMETHODIMP EndFlush() override { if (m_filter) m_filter->OnInputFlushEnd(); return S_OK; }
    STDMETHODIMP NewSegment(REFERENCE_TIME s, REFERENCE_TIME e, double r) override {
        if (m_filter) m_filter->OnInputNewSegment(s, e, r); return S_OK;
    }
    STDMETHODIMP GetAllocator(IMemAllocator** pp) override {
        if (!pp) return E_POINTER; *pp = nullptr; return VFW_E_NOT_CONNECTED;
    }
    STDMETHODIMP NotifyAllocator(IMemAllocator*, BOOL) override { return S_OK; }
    STDMETHODIMP GetAllocatorRequirements(ALLOCATOR_PROPERTIES*) override { return E_NOTIMPL; }
    STDMETHODIMP Receive(IMediaSample* p) override { return m_filter ? m_filter->OnReceive(p) : E_UNEXPECTED; }
    STDMETHODIMP ReceiveMultiple(IMediaSample** ps, long n, long* done) override {
        if (!ps || !done) return E_POINTER;
        HRESULT hr = S_OK; long i = 0;
        for (; i < n; ++i) { hr = Receive(ps[i]); if (FAILED(hr)) break; }
        *done = i; return hr;
    }
    STDMETHODIMP ReceiveCanBlock() override { return S_OK; }
private:
    LONG m_ref; IInputOwnerCallbacks* m_filter; IPin* m_peer; bool m_hasType; AM_MEDIA_TYPE m_mt;
};

// -------------------------------------------------------------- main filter
class CDlssNrRendererFilter : public IBaseFilter, public IVideoWindow, public IBasicVideo2,
                               public ISpecifyPropertyPages, public IInputOwnerCallbacks {
public:
    CDlssNrRendererFilter();
    ~CDlssNrRendererFilter();
    IBaseFilter* GetBaseFilter() override { return static_cast<IBaseFilter*>(this); }
    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    // IPersist / IMediaFilter / IBaseFilter
    STDMETHODIMP GetClassID(CLSID* p) override { if (!p) return E_POINTER; *p = CLSID_DlssNrD3D12Renderer; return S_OK; }
    STDMETHODIMP Stop() override;
    STDMETHODIMP Pause() override;
    STDMETHODIMP Run(REFERENCE_TIME start) override;
    STDMETHODIMP GetState(DWORD, FILTER_STATE* p) override;
    STDMETHODIMP SetSyncSource(IReferenceClock* c) override;
    STDMETHODIMP GetSyncSource(IReferenceClock** p) override;
    STDMETHODIMP EnumPins(IEnumPins** pp) override {
        if (!pp) return E_POINTER; *pp = new CEnumPins(m_pin); return *pp ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP FindPin(LPCWSTR id, IPin** pp) override {
        if (!id || !pp) return E_POINTER; *pp = nullptr;
        if (_wcsicmp(id, L"Input") == 0) { *pp = m_pin; m_pin->AddRef(); return S_OK; }
        return VFW_E_NOT_FOUND;
    }
    STDMETHODIMP QueryFilterInfo(FILTER_INFO* p) override {
        if (!p) return E_POINTER;
        wcsncpy_s(p->achName, _countof(p->achName), kFilterName, _TRUNCATE);
        p->pGraph = m_graph; if (p->pGraph) p->pGraph->AddRef(); return S_OK;
    }
    STDMETHODIMP JoinFilterGraph(IFilterGraph* g, LPCWSTR) override;
    STDMETHODIMP QueryVendorInfo(LPWSTR* p) override {
        if (!p) return E_POINTER;
        const wchar_t s[] = L"DLSSNR";
        *p = (LPWSTR)CoTaskMemAlloc(sizeof(s)); if (!*p) return E_OUTOFMEMORY;
        memcpy(*p, s, sizeof(s)); return S_OK;
    }
    // ISpecifyPropertyPages (reuse the existing V3 page class from dlssnr_dshow.dll)
    STDMETHODIMP GetPages(CAUUID* p) override {
        if (!p) return E_POINTER;
        p->pElems = (GUID*)CoTaskMemAlloc(sizeof(GUID)); if (!p->pElems) { p->cElems = 0; return E_OUTOFMEMORY; }
        p->cElems = 1; p->pElems[0] = CLSID_DlssNrPageShared; return S_OK;
    }

    // ---- IDispatch (both IVideoWindow and IBasicVideo; unused by the player) ----
    STDMETHODIMP GetTypeInfoCount(UINT* p) override { if (p) *p = 0; return S_OK; }
    STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo** p) override { if (p) *p = nullptr; return E_NOTIMPL; }
    STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    STDMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

    // ---- IVideoWindow ----
    STDMETHODIMP put_Caption(BSTR) override { return E_NOTIMPL; }
    STDMETHODIMP get_Caption(BSTR* p) override { if (p) *p = nullptr; return E_NOTIMPL; }
    STDMETHODIMP put_WindowStyle(long v) override;
    STDMETHODIMP get_WindowStyle(long* p) override { if (!p) return E_POINTER; *p = m_style; return S_OK; }
    STDMETHODIMP put_WindowStyleEx(long v) override;
    STDMETHODIMP get_WindowStyleEx(long* p) override { if (!p) return E_POINTER; *p = m_styleEx; return S_OK; }
    STDMETHODIMP put_AutoShow(long v) override { m_autoShow = v != 0; return S_OK; }
    STDMETHODIMP get_AutoShow(long* p) override { if (!p) return E_POINTER; *p = m_autoShow ? OATRUE : OAFALSE; return S_OK; }
    STDMETHODIMP put_WindowState(long v) override { m_windowState = v; if (m_hwnd) ShowWindow(m_hwnd, (int)v); return S_OK; }
    STDMETHODIMP get_WindowState(long* p) override { if (!p) return E_POINTER; *p = m_windowState; return S_OK; }
    STDMETHODIMP put_BackgroundPalette(long v) override { m_bgPalette = v != 0; return S_OK; }
    STDMETHODIMP get_BackgroundPalette(long* p) override { if (!p) return E_POINTER; *p = m_bgPalette ? OATRUE : OAFALSE; return S_OK; }
    STDMETHODIMP put_Visible(long v) override { m_visible = v != 0; if (m_hwnd) ShowWindow(m_hwnd, m_visible ? SW_SHOWNOACTIVATE : SW_HIDE); return S_OK; }
    STDMETHODIMP get_Visible(long* p) override { if (!p) return E_POINTER; *p = m_visible ? OATRUE : OAFALSE; return S_OK; }
    STDMETHODIMP put_Left(long v) override { long w = m_rect.right - m_rect.left; long h = m_rect.bottom - m_rect.top; m_rect.left = v; m_rect.right = v + w; m_rect.bottom = m_rect.top + h; m_userRect = true; ApplyRect(); return S_OK; }
    STDMETHODIMP get_Left(long* p) override { if (!p) return E_POINTER; *p = m_rect.left; return S_OK; }
    STDMETHODIMP put_Width(long v) override { m_rect.right = m_rect.left + (v > 0 ? v : 1); m_userRect = true; ApplyRect(); return S_OK; }
    STDMETHODIMP get_Width(long* p) override { if (!p) return E_POINTER; *p = m_rect.right - m_rect.left; return S_OK; }
    STDMETHODIMP put_Top(long v) override { long w = m_rect.right - m_rect.left; long h = m_rect.bottom - m_rect.top; m_rect.top = v; m_rect.right = m_rect.left + w; m_rect.bottom = v + h; m_userRect = true; ApplyRect(); return S_OK; }
    STDMETHODIMP get_Top(long* p) override { if (!p) return E_POINTER; *p = m_rect.top; return S_OK; }
    STDMETHODIMP put_Height(long v) override { m_rect.bottom = m_rect.top + (v > 0 ? v : 1); m_userRect = true; ApplyRect(); return S_OK; }
    STDMETHODIMP get_Height(long* p) override { if (!p) return E_POINTER; *p = m_rect.bottom - m_rect.top; return S_OK; }
    STDMETHODIMP put_Owner(OAHWND owner) override;
    STDMETHODIMP get_Owner(OAHWND* p) override { if (!p) return E_POINTER; *p = (OAHWND)m_owner; return S_OK; }
    STDMETHODIMP put_MessageDrain(OAHWND w) override { m_drain = (HWND)w; return S_OK; }
    STDMETHODIMP get_MessageDrain(OAHWND* p) override { if (!p) return E_POINTER; *p = (OAHWND)m_drain; return S_OK; }
    STDMETHODIMP get_BorderColor(long* p) override { if (!p) return E_POINTER; *p = 0; return S_OK; }
    STDMETHODIMP put_BorderColor(long) override { return S_OK; }
    STDMETHODIMP get_FullScreenMode(long* p) override { if (!p) return E_POINTER; *p = m_fullScreenMode ? OATRUE : OAFALSE; return S_OK; }
    STDMETHODIMP put_FullScreenMode(long v) override { Log("put_FullScreenMode(%ld): letting the player manage its fullscreen window", (long)v); return E_NOTIMPL; }
    STDMETHODIMP SetWindowForeground(long focus) override;
    STDMETHODIMP NotifyOwnerMessage(OAHWND hwnd, long msg, LONG_PTR wp, LONG_PTR lp) override;
    STDMETHODIMP SetWindowPosition(long l, long t, long w, long h) override {
        m_rect = RECT{ l, t, l + (w > 0 ? w : 1), t + (h > 0 ? h : 1) };
        m_userRect = true; ApplyRect(); return S_OK;
    }
    STDMETHODIMP GetWindowPosition(long* l, long* t, long* w, long* h) override;
    STDMETHODIMP GetMinIdealImageSize(long* w, long* h) override { return GetVideoSize(w, h); }
    STDMETHODIMP GetMaxIdealImageSize(long* w, long* h) override { return GetVideoSize(w, h); }
    STDMETHODIMP GetRestorePosition(long* l, long* t, long* w, long* h) override { return GetWindowPosition(l,t,w,h); }
    STDMETHODIMP HideCursor(long) override { return S_OK; }
    STDMETHODIMP IsCursorHidden(long* p) override { if (!p) return E_POINTER; *p = OAFALSE; return S_OK; }

    // ---- IBasicVideo ----
    STDMETHODIMP get_AvgTimePerFrame(REFTIME* p) override { if (!p) return E_POINTER; *p = m_frameMs / 1000.0; return S_OK; }
    STDMETHODIMP get_BitRate(long* p) override { if (!p) return E_POINTER; *p = 0; return S_OK; }
    STDMETHODIMP get_BitErrorRate(long* p) override { if (!p) return E_POINTER; *p = 0; return S_OK; }
    STDMETHODIMP get_VideoWidth(long* p) override { if (!p) return E_POINTER; *p = m_w; return S_OK; }
    STDMETHODIMP get_VideoHeight(long* p) override { if (!p) return E_POINTER; *p = m_h; return S_OK; }
    STDMETHODIMP put_SourceLeft(long v) override { m_src.left = v; return S_OK; }
    STDMETHODIMP get_SourceLeft(long* p) override { if (!p) return E_POINTER; *p = m_src.left; return S_OK; }
    STDMETHODIMP put_SourceWidth(long v) override { m_src.right = m_src.left + v; return S_OK; }
    STDMETHODIMP get_SourceWidth(long* p) override { if (!p) return E_POINTER; *p = m_src.right - m_src.left; return S_OK; }
    STDMETHODIMP put_SourceTop(long v) override { m_src.top = v; return S_OK; }
    STDMETHODIMP get_SourceTop(long* p) override { if (!p) return E_POINTER; *p = m_src.top; return S_OK; }
    STDMETHODIMP put_SourceHeight(long v) override { m_src.bottom = m_src.top + v; return S_OK; }
    STDMETHODIMP get_SourceHeight(long* p) override { if (!p) return E_POINTER; *p = m_src.bottom - m_src.top; return S_OK; }
    STDMETHODIMP put_DestinationLeft(long v) override { m_dst.left = v; return S_OK; }
    STDMETHODIMP get_DestinationLeft(long* p) override { if (!p) return E_POINTER; *p = m_dst.left; return S_OK; }
    STDMETHODIMP put_DestinationWidth(long v) override { m_dst.right = m_dst.left + v; return S_OK; }
    STDMETHODIMP get_DestinationWidth(long* p) override { if (!p) return E_POINTER; *p = m_dst.right - m_dst.left; return S_OK; }
    STDMETHODIMP put_DestinationTop(long v) override { m_dst.top = v; return S_OK; }
    STDMETHODIMP get_DestinationTop(long* p) override { if (!p) return E_POINTER; *p = m_dst.top; return S_OK; }
    STDMETHODIMP put_DestinationHeight(long v) override { m_dst.bottom = m_dst.top + v; return S_OK; }
    STDMETHODIMP get_DestinationHeight(long* p) override { if (!p) return E_POINTER; *p = m_dst.bottom - m_dst.top; return S_OK; }
    STDMETHODIMP SetSourcePosition(long l, long t, long w, long h) override { m_src = RECT{l,t,l+w,t+h}; return S_OK; }
    STDMETHODIMP GetSourcePosition(long* l, long* t, long* w, long* h) override {
        if (!l || !t || !w || !h) return E_POINTER;
        *l = m_src.left; *t = m_src.top; *w = m_src.right - m_src.left; *h = m_src.bottom - m_src.top; return S_OK;
    }
    STDMETHODIMP SetDefaultSourcePosition() override { m_src = RECT{0,0,m_w,m_h}; return S_OK; }
    STDMETHODIMP SetDestinationPosition(long l, long t, long w, long h) override { m_dst = RECT{l,t,l+w,t+h}; return S_OK; }
    STDMETHODIMP GetDestinationPosition(long* l, long* t, long* w, long* h) override {
        if (!l || !t || !w || !h) return E_POINTER;
        *l = m_dst.left; *t = m_dst.top; *w = m_dst.right - m_dst.left; *h = m_dst.bottom - m_dst.top; return S_OK;
    }
    STDMETHODIMP SetDefaultDestinationPosition() override { m_dst = RECT{0,0,m_w,m_h}; return S_OK; }
    STDMETHODIMP GetVideoSize(long* w, long* h) override {
        if (!w || !h) return E_POINTER; *w = m_w; *h = m_h; return S_OK;
    }
    STDMETHODIMP GetVideoPaletteEntries(long, long, long* p, long*) override { if (p) *p = 0; return E_NOTIMPL; }
    STDMETHODIMP GetCurrentImage(long* pBufferSize, long* pDIBImage) override;
    STDMETHODIMP IsUsingDefaultSource() override { return S_OK; }
    STDMETHODIMP IsUsingDefaultDestination() override { return S_OK; }
    // ---- IBasicVideo2 ----
    STDMETHODIMP GetPreferredAspectRatio(long* plAspectX, long* plAspectY) override {
        if (!plAspectX || !plAspectY) return E_POINTER;
        *plAspectX = (m_arX > 0) ? m_arX : m_w;
        *plAspectY = (m_arY > 0) ? m_arY : m_h;
        return S_OK;
    }

    // ---- callbacks from pin / stream ----
    HRESULT OnReceive(IMediaSample* pSample);
    void OnInputDisconnected();
    void OnInputFlushBegin();
    void OnInputFlushEnd();
    void OnInputNewSegment(REFERENCE_TIME s, REFERENCE_TIME e, double r);
    void OnMediaTypeChanged(const AM_MEDIA_TYPE* mt);
    HRESULT ConfigureEngineForMedia(const AM_MEDIA_TYPE* mt);
    bool WaitEngineReady();
    bool EnsureRenderer();
    bool CreateChildWindow();
    void ApplyRect();
    void DestroyChildWindow();
    void ReleaseSwapchain();
    void ReleaseReadback();
    void SetState(FILTER_STATE s);
    void Wake() { if (m_wakeEvent) SetEvent(m_wakeEvent); }
    void TryPauseRefresh();
    void UpdateSwapchainColorState();
    void PushComparePreview(REFERENCE_TIME pts, const BYTE* yPtr, size_t yStride,
                            const BYTE* uvPtr, size_t uvStride, bool force);
    bool WaitForPts(REFERENCE_TIME target);
    void WaitReceiveIdle();
    bool InReceiveEnter();
    void InReceiveLeave();
private:
    friend class CInputPin;
    friend LRESULT CALLBACK RendererWndProc(HWND, UINT, WPARAM, LPARAM);
    void OnChildDestroyed(HWND h) { if (h == m_hwnd) m_hwnd = nullptr; }
    LONG m_ref;
    CRITICAL_SECTION m_cs;
    CInputPin* m_pin;
    IFilterGraph* m_graph;
    IReferenceClock* m_clock;
    volatile LONG m_state;
    volatile LONG m_flushing;
    volatile LONG m_inReceive;
    volatile LONG m_needReset;
    HANDLE m_wakeEvent;
    HANDLE m_ptsEvent;
    REFERENCE_TIME m_tStart, m_segStart;
    double m_segRate;
    volatile LONG m_pausedPreroll;
    LONG m_engineGen;
    int m_w, m_h;
    int m_arX, m_arY;
    bool m_is10;
    int m_matrix; bool m_fullRange; int m_transfer; float m_peakNits;
    double m_frameMs;
    HWND m_owner; HWND m_hwnd; HWND m_drain;
    long m_style; long m_styleEx; long m_windowState;
    bool m_visible, m_autoShow, m_bgPalette, m_fullScreenMode;
    RECT m_rect, m_clipRect, m_src, m_dst;
    bool m_userRect;
    IDXGISwapChain3* m_swap;
    HANDLE m_frameWait;
    int m_swapW, m_swapH;
    bool m_swap10;
    bool m_bridgeLoaded;
    bool m_attached;
    bool m_rendererTried;
    bool m_rendererReady;
    bool m_disabledLogged;
    bool m_unsupportedLogged;
    bool m_gpuModeLogged;
    unsigned long long m_frames;
    unsigned long long m_drawn;
    double m_lastFrameMs;
    std::vector<BYTE> m_lastY, m_lastUV;
    size_t m_lastStride;
    int m_lastW, m_lastH;
    bool m_last10, m_haveLast, m_haveGpuFrame;
    REFERENCE_TIME m_lastPts;
    LONG m_seenParamRev;
    LONG m_previewParamRev;
    double m_lastPreviewMs;
    bool m_previewWasWanted;
    int m_swapColorTf;
    float m_swapColorPeak;
    ID3D12Resource* m_rbBuf;
    UINT64 m_rbBytes;
    ID3D12CommandAllocator* m_rbAlloc;
    ID3D12GraphicsCommandList* m_rbCmd;
    ID3D12Fence* m_rbFence;
    HANDLE m_rbEvent;
    UINT64 m_rbFenceVal;
    std::vector<long> m_previewDib;
    std::vector<BYTE> m_previewBgr;
    bool m_graphLogged;
};

static RECT FitAspectRect(RECT area, int vw, int vh) {
    int aw = area.right - area.left, ah = area.bottom - area.top;
    if (aw <= 0) aw = 1; if (ah <= 0) ah = 1;
    if (vw > 0 && vh > 0) {
        if ((long long)aw * vh > (long long)ah * vw) {
            int fw = (int)((long long)ah * vw / vh); if (fw < 1) fw = 1;
            area.left += (aw - fw) / 2; area.right = area.left + fw;
        } else {
            int fh = (int)((long long)aw * vh / vw); if (fh < 1) fh = 1;
            area.top += (ah - fh) / 2; area.bottom = area.top + fh;
        }
    }
    return area;
}

static LRESULT CALLBACK RendererWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* f = (CDlssNrRendererFilter*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (!f) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) { PAINTSTRUCT ps{}; BeginPaint(hwnd, &ps); EndPaint(hwnd, &ps); return 0; }
    if (msg == WM_APP + 0x51) { DestroyWindow(hwnd); return 0; }
    if (msg == WM_DESTROY) { f->OnChildDestroyed(hwnd); return 0; }
    // Forward input messages to the player/message drain.  Never take the
    // player's global mouse capture or let the child swallow right-click menus.
    if ((msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_CHAR || msg == WM_MOUSEMOVE ||
        msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK ||
        msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_RBUTTONDBLCLK ||
        msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP || msg == WM_MOUSEWHEEL ||
        msg == WM_MOUSEHWHEEL) {
        OAHWND drain = 0, owner = 0;
        f->get_MessageDrain(&drain); f->get_Owner(&owner);
        const HWND target = (HWND)(drain ? drain : owner);
        if (target && target != hwnd) PostMessageW(target, msg, wp, lp);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool EnsureWindowClass() {
    static LONG once = 0;
    if (InterlockedCompareExchange(&once, 1, 0) != 0) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = RendererWndProc;
    wc.hInstance = g_hModule;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = kChildClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    return true;
}

CDlssNrRendererFilter::CDlssNrRendererFilter()
    : m_ref(1), m_pin(nullptr), m_graph(nullptr), m_clock(nullptr), m_state(State_Stopped),
      m_flushing(1), m_inReceive(0), m_needReset(1), m_wakeEvent(nullptr), m_ptsEvent(nullptr),
      m_tStart(0), m_segStart(0), m_segRate(1.0), m_pausedPreroll(1), m_engineGen(0),
      m_w(0), m_h(0), m_arX(0), m_arY(0), m_is10(false), m_matrix(0), m_fullRange(false), m_transfer(0), m_peakNits(1000.0f),
      m_frameMs(1000.0 / 60.0), m_owner(nullptr), m_hwnd(nullptr), m_drain(nullptr),
      m_style(WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN), m_styleEx(0), m_windowState(SW_SHOWNORMAL),
      m_visible(true), m_autoShow(true), m_bgPalette(false), m_fullScreenMode(false),
      m_rect{0,0,0,0}, m_clipRect{0,0,0,0}, m_src{0,0,0,0}, m_dst{0,0,0,0}, m_userRect(false),
      m_swap(nullptr), m_frameWait(nullptr), m_swapW(0), m_swapH(0), m_swap10(false),
      m_bridgeLoaded(false), m_attached(false), m_rendererTried(false), m_rendererReady(false),
      m_disabledLogged(false), m_unsupportedLogged(false), m_gpuModeLogged(false),
      m_frames(0), m_drawn(0), m_lastFrameMs(0.0), m_lastStride(0), m_lastW(0), m_lastH(0),
      m_last10(false), m_haveLast(false), m_haveGpuFrame(false), m_lastPts(0),
      m_seenParamRev(0), m_previewParamRev(-1), m_lastPreviewMs(0.0), m_previewWasWanted(false),
      m_swapColorTf(-1), m_swapColorPeak(0.0f),
      m_rbBuf(nullptr), m_rbBytes(0), m_rbAlloc(nullptr), m_rbCmd(nullptr),
      m_rbFence(nullptr), m_rbEvent(nullptr), m_rbFenceVal(0), m_graphLogged(false) {
    InterlockedIncrement(&g_filterCount);
    InitializeCriticalSection(&m_cs);
    m_wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_ptsEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_pin = new CInputPin(this);
    m_bridgeLoaded = LoadBridge();
    if (m_bridgeLoaded) {
        if (g_fnAttach) g_fnAttach();
        m_attached = true;
        Log("filter created; bridge loaded");
    } else {
        Log("filter created WITHOUT bridge");
    }
    m_lastFrameMs = NowMs();
}

CDlssNrRendererFilter::~CDlssNrRendererFilter() {
    InterlockedExchange(&m_state, State_Stopped);
    InterlockedExchange(&m_flushing, 1);
    Wake();
    WaitReceiveIdle();
    if (g_fnWaitIdle) g_fnWaitIdle();
    ReleaseSwapchain();
    DestroyChildWindow();
    if (m_attached && g_fnDetach) { g_fnDetach(); m_attached = false; }
    if (m_pin) { m_pin->Orphan(); m_pin->DisconnectInternal(); m_pin->Release(); m_pin = nullptr; }
    if (m_clock) { m_clock->Release(); m_clock = nullptr; }
    if (m_graph) { m_graph->Release(); m_graph = nullptr; }
    if (m_wakeEvent) { CloseHandle(m_wakeEvent); m_wakeEvent = nullptr; }
    if (m_ptsEvent) { CloseHandle(m_ptsEvent); m_ptsEvent = nullptr; }
    if (m_bridgeLoaded) { /* engine dll and NGX intentionally never unloaded */ }
    DeleteCriticalSection(&m_cs);
    InterlockedDecrement(&g_filterCount);
    Log("filter destroyed");
}

static double NowMs() {
    static LARGE_INTEGER f{}; if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t{}; QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static const char* IidToA(const GUID& g, char* out, size_t cch);
STDMETHODIMP CDlssNrRendererFilter::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IBaseFilter) { *ppv = static_cast<IBaseFilter*>(this); AddRef(); return S_OK; }
    if (riid == IID_IMediaFilter) { *ppv = static_cast<IMediaFilter*>(static_cast<IBaseFilter*>(this)); AddRef(); return S_OK; }
    if (riid == IID_IPersist) { *ppv = static_cast<IPersist*>(static_cast<IBaseFilter*>(this)); AddRef(); return S_OK; }
    if (riid == IID_IVideoWindow) { *ppv = static_cast<IVideoWindow*>(this); AddRef(); return S_OK; }
    if (riid == IID_IBasicVideo)  { *ppv = static_cast<IBasicVideo*>(this); AddRef(); return S_OK; }
    if (riid == IID_IBasicVideo2) { *ppv = static_cast<IBasicVideo2*>(this); AddRef(); return S_OK; }
    if (riid == IID_ISpecifyPropertyPages) { *ppv = static_cast<ISpecifyPropertyPages*>(this); AddRef(); return S_OK; }
    if (riid == IID_IDispatch) { *ppv = static_cast<IDispatch*>(static_cast<IVideoWindow*>(this)); AddRef(); return S_OK; }
    static int s_qiLog = -1;
    if (s_qiLog < 0) {
        char v[8] = {};
        s_qiLog = (GetEnvironmentVariableA("DLSSNR_QI_LOG", v, _countof(v)) > 0 && atoi(v) != 0) ? 1 : 0;
    }
    if (s_qiLog) { char ib[64]; Log("QI miss iid=%s", IidToA(riid, ib, sizeof(ib))); }
    *ppv = nullptr; return E_NOINTERFACE;
}

void CDlssNrRendererFilter::SetState(FILTER_STATE s) { InterlockedExchange(&m_state, (LONG)s); }

static const char* IidToA(const GUID& g, char* out, size_t cch) {
    _snprintf_s(out, cch, _TRUNCATE, "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        (unsigned long)g.Data1, (unsigned)g.Data2, (unsigned)g.Data3,
        g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return out;
}
static void LogGraphFilters(IFilterGraph* graph) {
    if (!graph) return;
    IEnumFilters* en = nullptr;
    if (FAILED(graph->EnumFilters(&en)) || !en) return;
    IBaseFilter* f = nullptr;
    int idx = 0;
    while (en->Next(1, &f, nullptr) == S_OK && f) {
        FILTER_INFO fi{};
        if (SUCCEEDED(f->QueryFilterInfo(&fi))) {
            char gs[64]{}; CLSID clsid{}; IPersist* p = nullptr;
            if (SUCCEEDED(f->QueryInterface(IID_IPersist, (void**)&p)) && p) { p->GetClassID(&clsid); p->Release(); }
            IidToA(clsid, gs, sizeof(gs));
            Log("graph filter[%d]: %ls  clsid=%s", idx, fi.achName, gs);
            if (fi.pGraph) fi.pGraph->Release();
        }
        f->Release(); ++idx;
    }
    en->Release();
}

STDMETHODIMP CDlssNrRendererFilter::Run(REFERENCE_TIME start) {
    if (g_fnPreviewSetPaused) g_fnPreviewSetPaused(0);
    if (!m_graphLogged && m_graph) { m_graphLogged = true; LogGraphFilters(m_graph); }
    EnterCriticalSection(&m_cs);
    m_tStart = start;
    InterlockedExchange(&m_flushing, 0);
    InterlockedExchange(&m_needReset, 1);
    InterlockedExchange(&m_pausedPreroll, 0);
    SetState(State_Running);
    LeaveCriticalSection(&m_cs);
    Wake();
    return S_OK;
}

STDMETHODIMP CDlssNrRendererFilter::Pause() {
    if (g_fnPreviewSetPaused) g_fnPreviewSetPaused(1);
    EnterCriticalSection(&m_cs);
    InterlockedExchange(&m_flushing, 0);
    InterlockedExchange(&m_pausedPreroll, 1);
    SetState(State_Paused);
    LeaveCriticalSection(&m_cs);
    Wake();
    return S_OK;
}

void CDlssNrRendererFilter::WaitReceiveIdle() {
    for (int i = 0; i < 1000 && InterlockedCompareExchange(&m_inReceive, 0, 0) > 0; ++i) Sleep(1);
}
bool CDlssNrRendererFilter::InReceiveEnter() {
    EnterCriticalSection(&m_cs);
    if (m_state == State_Stopped || m_flushing) { LeaveCriticalSection(&m_cs); return false; }
    InterlockedIncrement(&m_inReceive);
    LeaveCriticalSection(&m_cs);
    return true;
}
void CDlssNrRendererFilter::InReceiveLeave() { InterlockedDecrement(&m_inReceive); }

STDMETHODIMP CDlssNrRendererFilter::Stop() {
    if (g_fnPreviewSetPaused) g_fnPreviewSetPaused(0);
    m_haveLast = false;
    m_haveGpuFrame = false;
    m_previewWasWanted = false;
    EnterCriticalSection(&m_cs);
    SetState(State_Stopped);
    InterlockedExchange(&m_flushing, 1);
    InterlockedExchange(&m_needReset, 1);
    InterlockedExchange(&m_pausedPreroll, 0);
    LeaveCriticalSection(&m_cs);
    Wake();
    WaitReceiveIdle();
    if (g_fnWaitIdle) g_fnWaitIdle();
    ReleaseSwapchain();
    Log("Stop");
    return S_OK;
}
STDMETHODIMP CDlssNrRendererFilter::GetState(DWORD, FILTER_STATE* p) {
    if (!p) return E_POINTER; *p = (FILTER_STATE)m_state; return S_OK;
}
STDMETHODIMP CDlssNrRendererFilter::SetSyncSource(IReferenceClock* c) {
    if (m_clock) m_clock->Release();
    m_clock = c; if (m_clock) m_clock->AddRef(); Wake(); return S_OK;
}
STDMETHODIMP CDlssNrRendererFilter::GetSyncSource(IReferenceClock** p) {
    if (!p) return E_POINTER; *p = m_clock; if (*p) (*p)->AddRef(); return S_OK;
}
STDMETHODIMP CDlssNrRendererFilter::JoinFilterGraph(IFilterGraph* g, LPCWSTR) {
    EnterCriticalSection(&m_cs);
    if (g) g->AddRef();
    if (m_graph) m_graph->Release();
    m_graph = g;
    LeaveCriticalSection(&m_cs);
    return S_OK;
}

void CDlssNrRendererFilter::OnInputFlushBegin() {
    m_haveLast = false;
    m_haveGpuFrame = false;
    EnterCriticalSection(&m_cs); InterlockedExchange(&m_flushing, 1); InterlockedExchange(&m_pausedPreroll, 0); LeaveCriticalSection(&m_cs);
    Wake(); WaitReceiveIdle();
    if (g_fnWaitIdle) g_fnWaitIdle();
    InterlockedExchange(&m_needReset, 1);
}
void CDlssNrRendererFilter::OnInputFlushEnd() {
    InterlockedExchange(&m_flushing, 0);
    InterlockedExchange(&m_needReset, 1);
    if (m_state == State_Paused) InterlockedExchange(&m_pausedPreroll, 1);
    Wake();
}
void CDlssNrRendererFilter::OnInputNewSegment(REFERENCE_TIME s, REFERENCE_TIME e, double r) {
    (void)e;
    EnterCriticalSection(&m_cs);
    m_segStart = s;
    m_segRate = (r > 0.0) ? r : 1.0;
    if (m_state == State_Paused) InterlockedExchange(&m_pausedPreroll, 1);
    LeaveCriticalSection(&m_cs);
    InterlockedExchange(&m_needReset, 1);
    InterlockedExchange(&m_flushing, 0);
    Wake();
    Log("NewSegment start=%lld rate=%.3f", (long long)s, m_segRate);
}
void CDlssNrRendererFilter::OnInputDisconnected() {
    Log("input disconnected");
    if (g_fnWaitIdle) g_fnWaitIdle();
    ReleaseSwapchain();
    InterlockedExchange(&m_needReset, 1);
}

static void QueryWindowPhysicalCaps(HWND child, HWND owner, RECT fallbackRect,
                                    int& monW, int& monH, int& winW, int& winH, bool& minimized) {
    monW = monH = winW = winH = 0;
    minimized = false;
    HWND refWnd = child ? child : owner;
    if (!refWnd || !IsWindow(refWnd)) return;
    HWND root = GetAncestor(refWnd, GA_ROOT);
    if (root && IsIconic(root)) { minimized = true; return; }

    double scaleX = 1.0, scaleY = 1.0;
    HMONITOR hmon = MonitorFromWindow(refWnd, MONITOR_DEFAULTTONEAREST);
    if (hmon) {
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hmon, &mi)) {
            const int logW = mi.rcMonitor.right - mi.rcMonitor.left;
            const int logH = mi.rcMonitor.bottom - mi.rcMonitor.top;
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
                dm.dmPelsWidth > 0 && dm.dmPelsHeight > 0) {
                monW = (int)dm.dmPelsWidth;
                monH = (int)dm.dmPelsHeight;
                if (logW > 0 && logH > 0) {
                    scaleX = (double)monW / (double)logW;
                    scaleY = (double)monH / (double)logH;
                }
            } else {
                monW = logW; monH = logH;
            }
        }
    }
    RECT cr{};
    if (child && GetClientRect(child, &cr)) {
        const int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
        if (cw <= 0 || ch <= 0) { minimized = true; return; }
        winW = (int)((double)cw * scaleX + 0.5);
        winH = (int)((double)ch * scaleY + 0.5);
    } else {
        const int cw = fallbackRect.right - fallbackRect.left;
        const int ch = fallbackRect.bottom - fallbackRect.top;
        if (cw > 0 && ch > 0) {
            winW = (int)((double)cw * scaleX + 0.5);
            winH = (int)((double)ch * scaleY + 0.5);
        }
    }
}

void CDlssNrRendererFilter::ApplyRect() {
    if (!m_hwnd) return;
    const int darW = (m_arX > 0 && m_arY > 0) ? m_arX : m_w;
    const int darH = (m_arX > 0 && m_arY > 0) ? m_arY : m_h;
    RECT fit = FitAspectRect(m_rect, darW, darH);
    int w = fit.right - fit.left, h = fit.bottom - fit.top;
    if (w <= 0) w = 1; if (h <= 0) h = 1;
    SetWindowPos(m_hwnd, nullptr, fit.left, fit.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE | (m_visible ? SWP_SHOWWINDOW : 0));
    if (g_fnSetDisplayCaps) {
        int mw = 0, mh = 0, ww = 0, wh = 0; bool minz = false;
        QueryWindowPhysicalCaps(m_hwnd, m_owner, fit, mw, mh, ww, wh, minz);
        g_fnSetDisplayCaps(mw, mh, ww, wh, minz ? 1 : 0);
    }
    if (m_state == State_Paused && m_swap) m_swap->Present(0, 0);
}

bool CDlssNrRendererFilter::CreateChildWindow() {
    if (m_hwnd) return true;
    if (!m_owner || !IsWindow(m_owner)) return false;
    if (!EnsureWindowClass()) { Log("RegisterClassExW failed err=%lu", GetLastError()); return false; }
    int w = m_rect.right - m_rect.left, h = m_rect.bottom - m_rect.top;
    if (w <= 0) w = m_w > 0 ? m_w : 640;
    if (h <= 0) h = m_h > 0 ? m_h : 360;
    const int l = m_rect.left, t = m_rect.top;
    m_rect = RECT{ l, t, l + w, t + h };
    const int darW = (m_arX > 0 && m_arY > 0) ? m_arX : m_w;
    const int darH = (m_arX > 0 && m_arY > 0) ? m_arY : m_h;
    RECT fit = FitAspectRect(m_rect, darW, darH);
    m_hwnd = CreateWindowExW(m_styleEx, kChildClass, L"", (DWORD)m_style,
                             fit.left, fit.top, fit.right - fit.left, fit.bottom - fit.top,
                             m_owner, nullptr, g_hModule, this);
    if (!m_hwnd) { Log("CreateWindowExW(child) failed err=%lu", GetLastError()); return false; }
    if (m_visible) ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    ApplyRect();
    return true;
}

STDMETHODIMP CDlssNrRendererFilter::put_Owner(OAHWND owner) {
    HWND h = (HWND)owner;
    if (h == m_owner) return S_OK;
    if (!h) {
        if (g_fnWaitIdle) g_fnWaitIdle();
        ReleaseSwapchain();
        DestroyChildWindow();
        m_owner = nullptr;
        return S_OK;
    }
    m_owner = h;
    if (m_hwnd) {
        DestroyChildWindow();
    }
    return CreateChildWindow() ? S_OK : E_FAIL;
}
void CDlssNrRendererFilter::DestroyChildWindow() {
    if (m_hwnd) {
        DWORD_PTR result = 0;
        SendMessageTimeoutW(m_hwnd, WM_APP + 0x51, 0, 0, SMTO_ABORTIFHUNG, 1000, &result);
        if (IsWindow(m_hwnd)) DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}
void CDlssNrRendererFilter::ReleaseReadback() {
    if (m_rbEvent) { CloseHandle(m_rbEvent); m_rbEvent = nullptr; }
    if (m_rbFence) { m_rbFence->Release(); m_rbFence = nullptr; }
    if (m_rbCmd)   { m_rbCmd->Release();   m_rbCmd = nullptr; }
    if (m_rbAlloc) { m_rbAlloc->Release(); m_rbAlloc = nullptr; }
    if (m_rbBuf)   { m_rbBuf->Release();   m_rbBuf = nullptr; }
    m_rbBytes = 0; m_rbFenceVal = 0;
}
void CDlssNrRendererFilter::ReleaseSwapchain() {
    ReleaseReadback();
    if (m_frameWait) { CloseHandle(m_frameWait); m_frameWait = nullptr; }
    if (m_swap) { m_swap->Release(); m_swap = nullptr; }
    m_swapW = m_swapH = 0; m_swap10 = false; m_rendererReady = false; m_swapColorTf = -1; m_swapColorPeak = 0.0f;
}
STDMETHODIMP CDlssNrRendererFilter::put_WindowStyle(long v) {
    m_style = v;
    if (m_hwnd) { SetWindowLongPtrW(m_hwnd, GWL_STYLE, v); SetWindowPos(m_hwnd, nullptr, 0,0,0,0, SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_FRAMECHANGED|SWP_NOACTIVATE); }
    return S_OK;
}
STDMETHODIMP CDlssNrRendererFilter::put_WindowStyleEx(long v) {
    m_styleEx = v;
    if (m_hwnd) { SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, v); SetWindowPos(m_hwnd, nullptr, 0,0,0,0, SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_FRAMECHANGED|SWP_NOACTIVATE); }
    return S_OK;
}
STDMETHODIMP CDlssNrRendererFilter::SetWindowForeground(long focus) {
    if (m_hwnd && focus) { SetForegroundWindow(GetAncestor(m_hwnd, GA_ROOT)); SetFocus(m_hwnd); }
    return S_OK;
}
STDMETHODIMP CDlssNrRendererFilter::NotifyOwnerMessage(OAHWND hwnd, long msg, LONG_PTR wp, LONG_PTR lp) {
    if (hwnd) SendMessageW((HWND)hwnd, (UINT)msg, (WPARAM)wp, (LPARAM)lp);
    return S_OK;
}
STDMETHODIMP CDlssNrRendererFilter::GetWindowPosition(long* l, long* t, long* w, long* h) {
    if (!l || !t || !w || !h) return E_POINTER;
    *l = m_rect.left; *t = m_rect.top; *w = m_rect.right - m_rect.left; *h = m_rect.bottom - m_rect.top; return S_OK;
}

HRESULT CInputPin::UpdateType(const AM_MEDIA_TYPE* mt) {
    if (!mt || !IsSupportedType(mt)) return E_INVALIDARG;
    if (m_hasType) FreeMediaType(m_mt);
    if (FAILED(CopyMediaType(m_mt, mt))) { m_hasType = false; return E_OUTOFMEMORY; }
    m_hasType = true;
    if (m_filter) m_filter->OnMediaTypeChanged(mt);
    return S_OK;
}
HRESULT CInputPin::ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt) {
    if (!pConnector || !pmt) return E_POINTER;
    if (!IsSupportedType(pmt)) return VFW_E_TYPE_NOT_ACCEPTED;
    if (m_peer && m_peer != pConnector) return VFW_E_ALREADY_CONNECTED;
    if (!m_peer) { m_peer = pConnector; m_peer->AddRef(); }
    return UpdateType(pmt);
}
HRESULT CInputPin::Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) {
    if (!pReceivePin) return E_POINTER;
    if (m_peer && m_peer != pReceivePin) return VFW_E_ALREADY_CONNECTED;
    if (pmt) {
        if (!IsSupportedType(pmt)) return VFW_E_TYPE_NOT_ACCEPTED;
        HRESULT hr = pReceivePin->ReceiveConnection(static_cast<IPin*>(this), pmt);
        if (FAILED(hr)) return hr;
        if (!m_peer) { m_peer = pReceivePin; m_peer->AddRef(); }
        return UpdateType(pmt);
    }
    // No proposed type: try the output pin's own list, then ours.
    IEnumMediaTypes* e = nullptr;
    if (SUCCEEDED(pReceivePin->EnumMediaTypes(&e)) && e) {
        AM_MEDIA_TYPE* t = nullptr;
        while (e->Next(1, &t, nullptr) == S_OK && t) {
            HRESULT hr = S_OK;
            if (IsSupportedType(t)) {
                hr = pReceivePin->ReceiveConnection(static_cast<IPin*>(this), t);
                if (SUCCEEDED(hr)) {
                    if (!m_peer) { m_peer = pReceivePin; m_peer->AddRef(); }
                    UpdateType(t);
                    FreeMediaType(*t); CoTaskMemFree(t); e->Release(); return S_OK;
                }
            }
            FreeMediaType(*t); CoTaskMemFree(t); t = nullptr;
        }
        e->Release();
    }
    const int dims[3][2] = { {3840,2160}, {1920,1080}, {1280,720} };
    for (int i = 0; i < 3; ++i) {
        for (int p = 0; p < 2; ++p) {
            AM_MEDIA_TYPE t{}; MakeVideoType(t, dims[i][0], dims[i][1], p == 0, true);
            if (!t.pbFormat) continue;
            HRESULT hr = pReceivePin->ReceiveConnection(static_cast<IPin*>(this), &t);
            if (SUCCEEDED(hr)) {
                if (!m_peer) { m_peer = pReceivePin; m_peer->AddRef(); }
                UpdateType(&t); FreeMediaType(t); return S_OK;
            }
            FreeMediaType(t);
        }
    }
    return VFW_E_NO_ACCEPTABLE_TYPES;
}

void CDlssNrRendererFilter::OnMediaTypeChanged(const AM_MEDIA_TYPE* mt) {
    if (!IsSupportedType(mt)) return;
    VideoGeometry vg{};
    if (!GetVideoGeometry(mt, vg)) return;
    const int nw = vg.w, nh = vg.h;
    const int narX = (vg.arX > 0 && vg.arY > 0) ? vg.arX : nw;
    const int narY = (vg.arX > 0 && vg.arY > 0) ? vg.arY : nh;
    const bool n10 = IsP010Type(mt);
    const double nfms = FrameMsOf(mt);
    int m = 0; bool full = false; int tf = 0; ExtractColorInfo(mt, nw, nh, &m, &full, &tf);
    const bool geomChanged = (nw != m_w || nh != m_h || n10 != m_is10);
    const bool arChanged = (narX != m_arX || narY != m_arY);
    const bool changed = (geomChanged || arChanged || m != m_matrix || full != m_fullRange || tf != m_transfer);
    m_w = nw; m_h = nh; m_arX = narX; m_arY = narY; m_is10 = n10; m_matrix = m; m_fullRange = full; m_transfer = tf; m_frameMs = nfms;
    m_src = RECT{0,0,m_w,m_h}; m_dst = RECT{0,0,m_w,m_h};
    if (!m_userRect) {
        int dispW = m_w, dispH = m_h;
        if (m_arX > 0 && m_arY > 0 && (long long)m_arX * m_h != (long long)m_arY * m_w) {
            if ((long long)m_arX * m_h > (long long)m_arY * m_w)
                dispW = (int)((long long)m_h * m_arX / m_arY);
            else
                dispH = (int)((long long)m_w * m_arY / m_arX);
        }
        m_rect = RECT{0, 0, dispW, dispH};
    }
    if (m_hwnd) ApplyRect();
    if (geomChanged) {
        InterlockedExchange(&m_needReset, 1);
        InterlockedIncrement(&m_engineGen);
        m_rendererReady = false;
    }
    if ((geomChanged || arChanged) && m_graph) {
        IMediaEventSink* sink = nullptr;
        if (SUCCEEDED(m_graph->QueryInterface(IID_IMediaEventSink, (void**)&sink)) && sink) {
            sink->Notify(EC_VIDEO_SIZE_CHANGED, MAKELPARAM(m_w, m_h), 0);
            sink->Release();
        }
    }
    Log("media type: %dx%d (buf %dx%d stride %d rc %d,%d ar %d:%d) %s %.3fms matrix=%d full=%d tf=%d%s", nw, nh,
        vg.bufW, vg.bufH, vg.stridePx, vg.left, vg.top, m_arX, m_arY, n10 ? "P010" : "NV12",
        nfms, m, full ? 1 : 0, tf, changed ? " (changed)" : "");
    if (geomChanged || m != m_matrix || full != m_fullRange || tf != m_transfer || changed)
        ConfigureEngineForMedia(mt);
}

HRESULT CDlssNrRendererFilter::ConfigureEngineForMedia(const AM_MEDIA_TYPE* mt) {
    if (!g_fnConfigure) return E_NOINTERFACE;
    g_fnConfigure(m_w, m_h, m_is10 ? 1 : 0, m_matrix, m_fullRange ? 1 : 0, m_transfer, m_peakNits, m_frameMs);
    return S_OK;
}

bool CDlssNrRendererFilter::WaitEngineReady() {
    if (!g_fnGetState) return false;
    for (int i = 0; i < 4000; ++i) {
        if (m_state == State_Stopped || m_flushing) return false;
        int cw = 0, ch = 0, c10 = 0, ready = 0, enabled = 0;
        g_fnGetState(&cw, &ch, &c10, &ready, &enabled);
        if (ready && cw == m_w && ch == m_h && c10 == (m_is10 ? 1 : 0)) return true;
        Sleep(5);
    }
    Log("engine readiness timeout for %dx%d %s", m_w, m_h, m_is10 ? "P010" : "NV12");
    return false;
}

void CDlssNrRendererFilter::TryPauseRefresh() {
    if (!g_fnGetParamRevision || !g_fnRenderFrame || !m_haveGpuFrame || !m_swap || m_state != State_Paused) return;
    const LONG rev = g_fnGetParamRevision();
    const bool wantPreview = (g_fnPreviewWanted && g_fnPreviewWanted() != 0);
    const bool paramChanged = (rev != m_seenParamRev);
    const bool previewOpened = wantPreview && !m_previewWasWanted;
    m_previewWasWanted = wantPreview;
    if (!paramChanged && !previewOpened) return;
    if (paramChanged) {
        DlssNrD3D12FrameStats st{};
        const int rc = g_fnRenderFrame(nullptr, 0, nullptr, 0,
                                       m_lastW, m_lastH, m_last10 ? 1 : 0, 1,
                                       (void*)m_swap, (void*)m_frameWait, 1u, 0u, m_frameMs, &st);
        if (rc == 1) {
            m_seenParamRev = rev;
            InterlockedExchange(&m_needReset, 0);
            ++m_drawn;
            Log("paused V3 refresh %dx%d %s (rev=%ld)", m_lastW, m_lastH, m_last10 ? "P010" : "NV12", rev);
        } else if (rc != 0) {
            m_seenParamRev = rev;
            return;
        } else {
            return;
        }
    }
    if (wantPreview) {
        PushComparePreview(m_lastPts, nullptr, 0, nullptr, 0, true);
    }
}

bool CDlssNrRendererFilter::WaitForPts(REFERENCE_TIME target) {
    for (;;) {
        const LONG st = m_state;
        if (st == State_Stopped || m_flushing) return false;
        if (st == State_Paused) {
            // A pause/seek must present one preroll frame immediately (below);
            // after that the receiving thread blocks here until Run/Flush.
            if (InterlockedCompareExchange(&m_pausedPreroll, 0, 0)) return true;
            if (WaitForSingleObject(m_wakeEvent, 33) == WAIT_TIMEOUT) TryPauseRefresh();
            continue;
        }
        if (!m_clock) return true;
        REFERENCE_TIME tBase, segStart; double rate;
        EnterCriticalSection(&m_cs);
        tBase = m_tStart; segStart = m_segStart; rate = m_segRate;
        LeaveCriticalSection(&m_cs);
        REFERENCE_TIME streamTime = target;
        if (rate > 0.0 && fabs(rate - 1.0) > 1e-9)
            streamTime = segStart + (REFERENCE_TIME)((double)(target - segStart) / rate);
        REFERENCE_TIME now = 0;
        if (FAILED(m_clock->GetTime(&now))) return true;
        if (now >= tBase + streamTime) return true;
        ResetEvent(m_ptsEvent);
        DWORD_PTR cookie = 0;
        HRESULT hr = m_clock->AdviseTime((REFERENCE_TIME)tBase, streamTime, (HEVENT)m_ptsEvent, &cookie);
        if (FAILED(hr) || cookie == 0) { WaitForSingleObject(m_wakeEvent, 1); continue; }
        HANDLE waits[2] = { m_ptsEvent, m_wakeEvent };
        const DWORD wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        m_clock->Unadvise(cookie);
        if (wr == WAIT_FAILED) return false;
    }
}

void CDlssNrRendererFilter::UpdateSwapchainColorState() {
    if (!m_swap || !g_fnGetColorState) return;
    int tf = 0, hp = 0; float peak = 1000.0f;
    g_fnGetColorState(&tf, &peak, &hp);
    if (tf == m_swapColorTf && peak == m_swapColorPeak) return;
    DXGI_COLOR_SPACE_TYPE cs = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    if (tf == 1) cs = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    else if (tf == 2) cs = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020;
    UINT sup = 0;
    HRESULT hr = m_swap->CheckColorSpaceSupport(cs, &sup);
    if (FAILED(hr) || !(sup & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) {
        Log("swapchain color space unsupported tf=%d cs=%d hr=0x%08X sup=%u", tf, (int)cs, (unsigned)hr, (unsigned)sup);
        m_swapColorTf = tf; m_swapColorPeak = peak;
        return;
    }
    hr = m_swap->SetColorSpace1(cs);
    if (FAILED(hr)) { Log("SetColorSpace1 tf=%d failed 0x%08X", tf, (unsigned)hr); m_swapColorTf = tf; m_swapColorPeak = peak; return; }
    if (tf != 0) {
        DXGI_HDR_METADATA_HDR10 md{};
        md.RedPrimary[0] = 35400; md.RedPrimary[1] = 14600;
        md.GreenPrimary[0] = 8500; md.GreenPrimary[1] = 39850;
        md.BluePrimary[0] = 6550; md.BluePrimary[1] = 2300;
        md.WhitePoint[0] = 15635; md.WhitePoint[1] = 16450;
        md.MaxMasteringLuminance = (UINT)(peak * 10000.0f + 0.5f);
        md.MinMasteringLuminance = 0;
        md.MaxContentLightLevel = (UINT16)(peak > 65535.0f ? 65535.0f : peak);
        md.MaxFrameAverageLightLevel = 0;
        IDXGISwapChain4* sc4 = nullptr;
        hr = m_swap->QueryInterface(IID_PPV_ARGS(&sc4));
        if (SUCCEEDED(hr) && sc4) {
            hr = sc4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(md), &md);
            sc4->Release();
        }
        Log("swapchain HDR space tf=%d cs=%d peak=%.0f SetHDRMetaData hr=0x%08X", tf, (int)cs, peak, (unsigned)hr);
    }
    m_swapColorTf = tf; m_swapColorPeak = peak;
}

bool CDlssNrRendererFilter::EnsureRenderer() {
    if (m_rendererReady && m_swap) { UpdateSwapchainColorState(); return true; }
    if (!EnsureWindowClass()) return false;
    if (!m_hwnd) {
        if (!CreateChildWindow()) { Log("no owner window; cannot create swapchain"); return false; }
    }
    if (!m_bridgeLoaded) return false;
    if (!WaitEngineReady()) return false;
    if (m_swap && (m_swapW != m_w || m_swapH != m_h || m_swap10 != m_is10)) {
        if (g_fnWaitIdle) g_fnWaitIdle();
        ReleaseSwapchain();
    }
    if (m_swap) { m_rendererReady = true; return true; }
    if (!m_hwnd) return false;

    void* d = nullptr; void* q = nullptr;
    if (!g_fnGetObjects(&d, &q) || !d || !q) { Log("GetObjects failed"); return false; }
    ID3D12Device* dev = (ID3D12Device*)d;
    ID3D12CommandQueue* queue = (ID3D12CommandQueue*)q;
    IDXGIFactory2* fac = nullptr;
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&fac));
    if (FAILED(hr) || !fac) {
        Log("CreateDXGIFactory2 failed 0x%08X", (unsigned)hr);
        if (dev) dev->Release(); if (queue) queue->Release();
        return false;
    }
    BOOL tear = FALSE;
    IDXGIFactory5* f5 = nullptr;
    if (SUCCEEDED(fac->QueryInterface(IID_PPV_ARGS(&f5))) && f5) {
        f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof(tear));
        f5->Release();
    }
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = (UINT)m_w; sd.Height = (UINT)m_h;
    sd.Format = m_is10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.Stereo = FALSE; sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 4;
    sd.Scaling = DXGI_SCALING_STRETCH; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    if (tear) sd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    IDXGISwapChain1* sc1 = nullptr;
    hr = fac->CreateSwapChainForHwnd((IUnknown*)queue, m_hwnd, &sd, nullptr, nullptr, &sc1);
    fac->Release();
    if (FAILED(hr) || !sc1) {
        Log("CreateSwapChainForHwnd failed 0x%08X child=%p %dx%d fmt=%d", (unsigned)hr, (void*)m_hwnd, m_w, m_h, (int)sd.Format);
        if (sc1) sc1->Release(); if (dev) dev->Release(); if (queue) queue->Release();
        return false;
    }
    hr = sc1->QueryInterface(IID_PPV_ARGS(&m_swap));
    sc1->Release();
    if (FAILED(hr) || !m_swap) { Log("QueryInterface IDXGISwapChain3 failed 0x%08X", (unsigned)hr); return false; }
    hr = m_swap->SetMaximumFrameLatency(3);
    if (FAILED(hr)) Log("SetMaximumFrameLatency failed 0x%08X", (unsigned)hr);
    m_frameWait = m_swap->GetFrameLatencyWaitableObject();
    if (!m_frameWait) Log("GetFrameLatencyWaitableObject returned null");
    const DXGI_COLOR_SPACE_TYPE cs = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    UINT sup = 0;
    hr = m_swap->CheckColorSpaceSupport(cs, &sup);
    if (SUCCEEDED(hr) && (sup & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) m_swap->SetColorSpace1(cs);
    m_swapW = m_w; m_swapH = m_h; m_swap10 = m_is10;
    m_rendererReady = true;
    UpdateSwapchainColorState();
    m_gpuModeLogged = true;
    Log("swapchain ready: %dx%d fmt=%d child=%p waitable=%p tear=%d HDR=%d", m_w, m_h, (int)sd.Format,
        (void*)m_hwnd, (void*)m_frameWait, tear ? 1 : 0, m_is10 ? 1 : 0);
    if (dev) dev->Release(); if (queue) queue->Release();
    return true;
}

void CDlssNrRendererFilter::PushComparePreview(REFERENCE_TIME pts, const BYTE* yPtr, size_t yStride,
                                               const BYTE* uvPtr, size_t uvStride, bool force) {
    if (!g_fnPreviewWanted || !g_fnPreviewPush || !g_fnPreviewWanted()) {
        m_previewWasWanted = false;
        return;
    }
    m_previewWasWanted = true;
    const LONG rev = g_fnGetParamRevision ? g_fnGetParamRevision() : 0;
    const double now = NowMs();
    if (!force && rev == m_previewParamRev && m_lastPreviewMs > 0.0 && (now - m_lastPreviewMs) < 125.0)
        return;

    const BYTE* useY = yPtr;
    const BYTE* useUV = uvPtr;
    size_t useYStride = yStride;
    size_t useUVStride = uvStride;
    if (!useY || !useUV) {
        if (!m_haveLast && m_haveGpuFrame && g_fnReadbackLastYuv && m_lastW > 0 && m_lastH > 0) {
            const int bpp = m_last10 ? 2 : 1;
            const size_t packed = (size_t)m_lastW * (size_t)bpp;
            const size_t ch = (size_t)((m_lastH + 1) / 2);
            try {
                m_lastY.resize(packed * (size_t)m_lastH);
                m_lastUV.resize(packed * ch);
                if (g_fnReadbackLastYuv(m_lastY.data(), (int)packed, m_lastUV.data(), (int)packed,
                                        m_lastW, m_lastH, m_last10 ? 1 : 0)) {
                    m_lastStride = packed;
                    m_haveLast = true;
                }
            } catch (...) { m_haveLast = false; }
        }
        if (!m_haveLast) return;
        useY = m_lastY.data(); useYStride = m_lastStride;
        useUV = m_lastUV.data(); useUVStride = m_lastStride;
    }

    long need = 0;
    if (FAILED(GetCurrentImage(&need, nullptr)) || need <= (long)sizeof(BITMAPINFOHEADER)) return;
    m_previewDib.resize((size_t)need / sizeof(long) + 2);
    long sz = need;
    if (FAILED(GetCurrentImage(&sz, (long*)m_previewDib.data()))) return;
    const BITMAPINFOHEADER* bi = (const BITMAPINFOHEADER*)m_previewDib.data();
    if (bi->biWidth != m_lastW || bi->biHeight != m_lastH) return;
    const BYTE* px = (const BYTE*)m_previewDib.data() + sizeof(BITMAPINFOHEADER);
    m_previewBgr.resize((size_t)m_lastW * (size_t)m_lastH * 3u);
    for (int y = 0; y < m_lastH; ++y) {
        const BYTE* s = px + (size_t)(m_lastH - 1 - y) * (size_t)m_lastW * 4u;
        BYTE* d = m_previewBgr.data() + (size_t)y * (size_t)m_lastW * 3u;
        for (int x = 0; x < m_lastW; ++x) { d[x*3] = s[x*4]; d[x*3+1] = s[x*4+1]; d[x*3+2] = s[x*4+2]; }
    }
    g_fnPreviewPush(useY, (int)useYStride, useUV, (int)useUVStride,
                    m_lastW, m_lastH, m_last10 ? 1 : 0, m_previewBgr.data(), m_lastW * 3,
                    (int64_t)pts, (int)rev, m_matrix, m_fullRange ? 1 : 0, m_transfer);
    m_lastPreviewMs = now;
    m_previewParamRev = rev;
}

STDMETHODIMP CDlssNrRendererFilter::GetCurrentImage(long* pBufferSize, long* pDIBImage) {
    if (!pBufferSize) return E_POINTER;
    if (!m_swap || m_swapW <= 0 || m_swapH <= 0) return VFW_E_WRONG_STATE;
    const size_t imageBytes = (size_t)m_swapW * (size_t)m_swapH * 4u;
    const long need = (long)(sizeof(BITMAPINFOHEADER) + imageBytes);
    if (!pDIBImage) { *pBufferSize = need; return S_OK; }
    if (*pBufferSize < need) { *pBufferSize = need; return E_OUTOFMEMORY; }
    *pBufferSize = need;
    if (g_fnWaitIdle) g_fnWaitIdle();
    ID3D12Device* dev = nullptr; ID3D12CommandQueue* queue = nullptr;
    if (!g_fnGetObjects((void**)&dev, (void**)&queue) || !dev || !queue) return E_FAIL;
    HRESULT hr = E_FAIL;
    ID3D12Resource* bb = nullptr; void* map = nullptr;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    if (FAILED(m_swap->GetDesc1(&sd)) || sd.BufferCount < 1) goto done;
    {
        UINT last = (m_swap->GetCurrentBackBufferIndex() + sd.BufferCount - 1) % sd.BufferCount;
        if (FAILED(m_swap->GetBuffer(last, IID_PPV_ARGS(&bb))) || !bb) goto done;
        D3D12_RESOURCE_DESC td = bb->GetDesc();
        if (td.Width != (UINT64)m_swapW || td.Height != (UINT)m_swapH) goto done;
        UINT64 total = 0, rowSize = 0; UINT rows = 0;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        dev->GetCopyableFootprints(&td, 0, 1, 0, &fp, &rows, &rowSize, &total);
        if (!m_rbBuf || m_rbBytes < total) {
            if (m_rbBuf) { m_rbBuf->Release(); m_rbBuf = nullptr; m_rbBytes = 0; }
            D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC bd{}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
            bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_rbBuf))) || !m_rbBuf) goto done;
            m_rbBytes = total;
        }
        if (!m_rbAlloc && FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_rbAlloc)))) goto done;
        if (!m_rbCmd) {
            if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_rbAlloc, nullptr, IID_PPV_ARGS(&m_rbCmd)))) goto done;
            m_rbCmd->Close();
        }
        if (!m_rbFence && FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_rbFence)))) goto done;
        if (!m_rbEvent) m_rbEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!m_rbEvent) goto done;
        if (FAILED(m_rbAlloc->Reset()) || FAILED(m_rbCmd->Reset(m_rbAlloc, nullptr))) goto done;
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = bb; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT; b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        m_rbCmd->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION dl{}, sl{};
        dl.pResource = m_rbBuf; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dl.PlacedFootprint = fp;
        sl.pResource = bb; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        m_rbCmd->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        m_rbCmd->ResourceBarrier(1, &b);
        m_rbCmd->Close();
        ID3D12CommandList* lists[] = { m_rbCmd };
        queue->ExecuteCommandLists(1, lists);
        const UINT64 fv = ++m_rbFenceVal;
        if (FAILED(queue->Signal(m_rbFence, fv)) || FAILED(m_rbFence->SetEventOnCompletion(fv, m_rbEvent)) ||
            WaitForSingleObject(m_rbEvent, 5000) != WAIT_OBJECT_0) goto done;
        D3D12_RANGE readAll{ 0, (SIZE_T)total };
        if (FAILED(m_rbBuf->Map(0, &readAll, &map)) || !map) goto done;
        BYTE* dib = (BYTE*)pDIBImage;
        BITMAPINFOHEADER* bi = (BITMAPINFOHEADER*)dib;
        ZeroMemory(bi, sizeof(*bi));
        bi->biSize = sizeof(BITMAPINFOHEADER); bi->biWidth = m_swapW; bi->biHeight = m_swapH;
        bi->biPlanes = 1; bi->biBitCount = 32; bi->biCompression = BI_RGB;
        bi->biSizeImage = (DWORD)imageBytes;
        const BYTE* src = (const BYTE*)map;
        const size_t rowPitch = fp.Footprint.RowPitch;
        for (int y = 0; y < m_swapH; ++y) {
            BYTE* dst = dib + sizeof(BITMAPINFOHEADER) + (size_t)(m_swapH - 1 - y) * (size_t)m_swapW * 4u;
            if (td.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
                const UINT32* s = (const UINT32*)(src + (size_t)y * rowPitch);
                for (int x = 0; x < m_swapW; ++x) {
                    const UINT32 v = s[x];
                    dst[x*4+0] = (BYTE)(((v >> 20) & 1023) * 255 / 1023);
                    dst[x*4+1] = (BYTE)(((v >> 10) & 1023) * 255 / 1023);
                    dst[x*4+2] = (BYTE)((v & 1023) * 255 / 1023);
                    dst[x*4+3] = 255;
                }
            } else if (td.Format == DXGI_FORMAT_R8G8B8A8_UNORM) {
                const BYTE* s = src + (size_t)y * rowPitch;
                for (int x = 0; x < m_swapW; ++x) {
                    dst[x*4+0] = s[x*4+2]; dst[x*4+1] = s[x*4+1];
                    dst[x*4+2] = s[x*4+0]; dst[x*4+3] = 255;
                }
            } else { hr = E_NOTIMPL; goto done; }
        }
        hr = S_OK;
    }
done:
    if (map && m_rbBuf) m_rbBuf->Unmap(0, nullptr);
    if (bb) bb->Release();
    if (queue) queue->Release(); if (dev) dev->Release();
    return hr;
}

HRESULT CDlssNrRendererFilter::OnReceive(IMediaSample* pSample) {
    if (!pSample) return E_POINTER;
    if (!InReceiveEnter()) return S_FALSE;
    struct Leave { CDlssNrRendererFilter* f; ~Leave() { f->InReceiveLeave(); } } leave{ this };

    // Dynamic media-type change carried by a sample (e.g. resolution switch).
    AM_MEDIA_TYPE* sampleMt = nullptr;
    if (pSample->GetMediaType(&sampleMt) == S_OK && sampleMt) {
        if (IsSupportedType(sampleMt) && m_pin) {
            m_pin->UpdateType(sampleMt);
        }
        FreeMediaType(*sampleMt); CoTaskMemFree(sampleMt);
    }
    const AM_MEDIA_TYPE* mt = m_pin ? m_pin->Type() : nullptr;
    if (!mt) return VFW_E_NOT_CONNECTED;
    VideoGeometry vg{};
    if (!GetVideoGeometry(mt, vg)) return VFW_E_INVALIDMEDIATYPE;
    int w = vg.w, h = vg.h;
    if (w != m_w || h != m_h) { OnMediaTypeChanged(mt); }
    if (w <= 0 || h <= 0) return E_UNEXPECTED;
    const bool is10 = IsP010Type(mt);
    const int bpp = is10 ? 2 : 1;
    const size_t strideBytes = (size_t)vg.stridePx * (size_t)bpp;
    const size_t uvPlane = strideBytes * (size_t)vg.bufH;
    const size_t need = uvPlane + strideBytes * (size_t)((vg.bufH + 1) / 2);
    const size_t yOff = (size_t)vg.top * strideBytes + (size_t)vg.left * (size_t)bpp;
    const size_t uvOff = uvPlane + (size_t)(vg.top / 2) * strideBytes + (size_t)(vg.left / 2) * 2u * (size_t)bpp;

    BYTE* data = nullptr;
    if (FAILED(pSample->GetPointer(&data)) || !data || pSample->GetSize() < (long)need) {
        Log("short/invalid sample w=%d h=%d buf=%dx%d stride=%zu len=%ld need=%zu", w, h,
            vg.bufW, vg.bufH, strideBytes, pSample->GetActualDataLength(), need);
        return E_UNEXPECTED;
    }
    const BYTE* yPtr = data + yOff;
    const BYTE* uvPtr = data + uvOff;
    REFERENCE_TIME tStart = 0, tStop = 0;
    const bool hasPts = SUCCEEDED(pSample->GetTime(&tStart, &tStop));
    const bool disc = pSample->IsDiscontinuity() == S_OK;
    if (disc) InterlockedExchange(&m_needReset, 1);

    if (!EnsureRenderer()) return E_FAIL;
    if (g_fnSetDisplayCaps) {
        int mw = 0, mh = 0, ww = 0, wh = 0; bool minz = false;
        QueryWindowPhysicalCaps(m_hwnd, m_owner, m_rect, mw, mh, ww, wh, minz);
        g_fnSetDisplayCaps(mw, mh, ww, wh, minz ? 1 : 0);
    }
    if (!WaitForPts(hasPts ? tStart : 0)) return S_FALSE;

    const bool reset = m_needReset != 0;
    DlssNrD3D12FrameStats st{};
    int rc = g_fnRenderFrame(yPtr, (int)strideBytes, uvPtr, (int)strideBytes, w, h, is10 ? 1 : 0,
                             reset ? 1 : 0, (void*)m_swap, (void*)m_frameWait, 1u, 0u,
                             m_frameMs, &st);
    if (rc == 0) {
        // Engine may be in the middle of a V3-triggered re-init (model/scale).
        for (int i = 0; i < 400 && rc == 0; ++i) {
            if (m_state == State_Stopped || m_flushing) return S_FALSE;
            Sleep(5);
            if (WaitEngineReady()) {
                if (!EnsureRenderer()) return E_FAIL;
                rc = g_fnRenderFrame(yPtr, (int)strideBytes, uvPtr, (int)strideBytes, w, h, is10 ? 1 : 0,
                                     m_needReset ? 1 : 0, (void*)m_swap, (void*)m_frameWait, 1u, 0u,
                                     m_frameMs, &st);
            }
        }
    }
    if (rc == 1) {
        InterlockedExchange(&m_needReset, 0);
        if (m_state == State_Paused) InterlockedExchange(&m_pausedPreroll, 0);
        m_unsupportedLogged = false;
        ++m_frames; ++m_drawn; m_lastFrameMs = NowMs();
        if (m_frames == 1 || (m_frames % 60) == 0)
            Log("rendered frame %llu %dx%d %s period=%.2f gpu=%.2f late=%d", m_frames, w, h,
                is10 ? "P010" : "NV12", st.periodMs, st.gpuHwMs, st.lateDrop);
        m_lastW = w; m_lastH = h; m_last10 = is10; m_lastPts = tStart; m_haveGpuFrame = true;
        if (m_state == State_Paused) {
            try {
                const size_t packed = (size_t)w * (size_t)bpp;
                const size_t uvPacked = (size_t)((w + 1) / 2) * 2u * (size_t)bpp;
                m_lastY.resize(packed * (size_t)h);
                for (int yy = 0; yy < h; ++yy)
                    memcpy(m_lastY.data() + (size_t)yy * packed, yPtr + (size_t)yy * strideBytes, packed);
                m_lastUV.resize(uvPacked * (size_t)((h + 1) / 2));
                for (int yy = 0; yy < (h + 1) / 2; ++yy)
                    memcpy(m_lastUV.data() + (size_t)yy * uvPacked, uvPtr + (size_t)yy * strideBytes, uvPacked);
                m_lastStride = packed; m_haveLast = true;
            } catch (...) { m_haveLast = false; }
        } else {
            m_haveLast = false;
        }
        if (g_fnGetParamRevision) m_seenParamRev = g_fnGetParamRevision();
        PushComparePreview(tStart, yPtr, strideBytes, uvPtr, strideBytes, m_state == State_Paused);
        return S_OK;
    }
    if (rc == -3) {
        // The V3 settings currently ask for a path this Phase 1 direct renderer
        // does not implement (e.g. 90% processing, flow, HDR).  Keep the last
        // good frame and pace/drop incoming frames instead of failing the sink
        // and freezing PotPlayer.  The engine log records the option tuple.
        if (!m_unsupportedLogged) {
            m_unsupportedLogged = true;
            Log("V3 setting is outside the direct renderer's supported path; holding last frame until settings return to supported values");
        }
        InterlockedExchange(&m_needReset, 1);
        return S_OK;
    }
    if (!m_unsupportedLogged) {
        m_unsupportedLogged = true;
        Log("direct renderer failed rc=%d; stopping this stream", rc);
    }
    return E_FAIL;
}

// -------------------------------------------------------------- COM plumbing
class CClassFactory : public IClassFactory {
public:
    CClassFactory() : m_ref(1) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto* f = new CDlssNrRendererFilter();
        if (!f) return E_OUTOFMEMORY;
        const HRESULT hr = f->QueryInterface(riid, ppv);
        f->Release();
        if (FAILED(hr)) Log("CreateInstance QI failed 0x%08X", (unsigned)hr);
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        if (lock) InterlockedIncrement(&g_lockCount); else InterlockedDecrement(&g_lockCount);
        return S_OK;
    }
private:
    LONG m_ref;
};

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (clsid != CLSID_DlssNrD3D12Renderer) return CLASS_E_CLASSNOTAVAILABLE;
    CClassFactory* f = new CClassFactory();
    if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(riid, ppv);
    f->Release(); return hr;
}
STDAPI DllCanUnloadNow() { return S_FALSE; }

static HRESULT RegisterRendererClsid(bool reg, bool* usedUser = nullptr) {
    wchar_t id[64] = {}, key[256] = {}, path[MAX_PATH] = {};
    StringFromGUID2(CLSID_DlssNrD3D12Renderer, id, _countof(id));
    if (!reg) {
        _snwprintf_s(key, _countof(key), _TRUNCATE, L"SOFTWARE\\Classes\\CLSID\\%s", id);
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, key);
        _snwprintf_s(key, _countof(key), _TRUNCATE, L"Software\\Classes\\CLSID\\%s", id);
        RegDeleteTreeW(HKEY_CURRENT_USER, key);
        return S_OK;
    }
    HKEY root = HKEY_LOCAL_MACHINE;
    _snwprintf_s(key, _countof(key), _TRUNCATE, L"SOFTWARE\\Classes\\CLSID\\%s", id);
    HKEY hk = nullptr;
    if (RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) {
        root = HKEY_CURRENT_USER;
        _snwprintf_s(key, _countof(key), _TRUNCATE, L"Software\\Classes\\CLSID\\%s", id);
        if (RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) return E_FAIL;
        if (usedUser) *usedUser = true;
    }
    RegSetValueExW(hk, nullptr, 0, REG_SZ, (const BYTE*)kFilterName, (DWORD)((wcslen(kFilterName) + 1) * sizeof(wchar_t)));
    RegCloseKey(hk); hk = nullptr;
    _snwprintf_s(key, _countof(key), _TRUNCATE,
                 root == HKEY_LOCAL_MACHINE ? L"SOFTWARE\\Classes\\CLSID\\%s\\InprocServer32" : L"Software\\Classes\\CLSID\\%s\\InprocServer32", id);
    if (RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) return E_FAIL;
    GetModuleFileNameW(g_hModule, path, MAX_PATH);
    RegSetValueExW(hk, nullptr, 0, REG_SZ, (const BYTE*)path, (DWORD)((wcslen(path) + 1) * sizeof(wchar_t)));
    const wchar_t tm[] = L"Both";
    RegSetValueExW(hk, L"ThreadingModel", 0, REG_SZ, (const BYTE*)tm, sizeof(tm));
    RegCloseKey(hk);
    Log("CLSID registered in %s", root == HKEY_LOCAL_MACHINE ? "HKLM" : "HKCU (per-user)");
    return S_OK;
}

static HRESULT RegisterRendererFilter(bool reg, bool perUser) {
    IFilterMapper2* map = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER, IID_IFilterMapper2, (void**)&map);
    if (FAILED(hr) || !map) return FAILED(hr) ? hr : E_FAIL;
    const wchar_t* catKey = L"Software\\Classes\\CLSID\\{083863F1-70DE-11d0-BD40-00A0C911CE86}\\Instance";
    const wchar_t* catEntry = L"Software\\Classes\\CLSID\\{083863F1-70DE-11d0-BD40-00A0C911CE86}\\Instance\\{7db5f66c-b083-4b89-aded-eeb757136459}";
    if (!reg) {
        hr = map->UnregisterFilter(&CLSID_LegacyAmFilterCategory, nullptr, CLSID_DlssNrD3D12Renderer);
        RegDeleteTreeW(HKEY_CURRENT_USER, catEntry);
        map->Release(); return SUCCEEDED(hr) ? hr : S_OK;
    }
    REGPINTYPES types[2] = {
        { &MEDIATYPE_Video, &MEDIASUBTYPE_P010_G },
        { &MEDIATYPE_Video, &MEDIASUBTYPE_NV12 },
    };
    REGFILTERPINS2 pin{};
    pin.cInstances = 1; pin.nMediaTypes = 2; pin.lpMediaType = types;
    REGFILTER2 rf{};
    rf.dwVersion = 2; rf.dwMerit = MERIT_DO_NOT_USE; rf.cPins2 = 1; rf.rgPins2 = &pin;
    HKEY userClasses = nullptr;
    bool overridden = false;
    if (perUser) {
        // Redirect this process's HKCR view to HKCU\Software\Classes so the
        // real IFilterMapper2 can serialize and write the exact FilterData
        // without touching machine-wide registry keys or needing elevation.
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_READ | KEY_WRITE, &userClasses) == ERROR_SUCCESS) {
            overridden = RegOverridePredefKey(HKEY_CLASSES_ROOT, userClasses) == ERROR_SUCCESS;
            Log("RegOverridePredefKey(HKCR -> HKCU classes)=%d", overridden ? 1 : 0);
        }
    }
    hr = map->RegisterFilter(CLSID_DlssNrD3D12Renderer, kFilterName, nullptr,
                             &CLSID_LegacyAmFilterCategory, nullptr, &rf);
    if (overridden) RegOverridePredefKey(HKEY_CLASSES_ROOT, nullptr);
    if (userClasses) RegCloseKey(userClasses);
    if (FAILED(hr)) Log("IFilterMapper2::RegisterFilter failed 0x%08X (perUser=%d)", (unsigned)hr, perUser ? 1 : 0);
    map->Release(); return hr;
}

STDAPI DllRegisterServer() {
    if (!g_logInit) { InitializeCriticalSection(&g_logCs); g_logInit = true; }
    if (!g_dir[0]) InitDir(g_hModule);
    bool perUser = false;
    HRESULT hr = RegisterRendererClsid(true, &perUser);
    if (FAILED(hr)) { Log("RegisterRendererClsid failed 0x%08X", (unsigned)hr); return hr; }
    hr = RegisterRendererFilter(true, perUser);
    if (FAILED(hr)) { Log("RegisterRendererFilter failed 0x%08X", (unsigned)hr); return hr; }
    // The V3 property page is already registered with dlssnr_dshow.dll on this
    // machine (HKLM). The elevated install refreshes dshow's COM classes too.
    if (!perUser && LoadBridge()) {
        typedef HRESULT(__stdcall* FnReg)();
        auto r = (FnReg)GetProcAddress(g_engineDll, "DllRegisterServer");
        if (r) r();
    }
    Log("registered DLSSNR D3D12 Video Renderer %ls (perUser=%d)", g_dir, perUser ? 1 : 0);
    return S_OK;
}
STDAPI DllUnregisterServer() {
    RegisterRendererFilter(false, false);
    RegisterRendererClsid(false);
    Log("unregistered DLSSNR D3D12 Video Renderer");
    return S_OK;
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = h;
        DisableThreadLibraryCalls(h);
        InitializeCriticalSection(&g_logCs);
        g_logInit = true;
        InitDir(h);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_logInit) { g_logInit = false; DeleteCriticalSection(&g_logCs); }
        // Deliberately do NOT FreeLibrary(g_engineDll) or nvngx_dlssnr.dll.
    }
    return TRUE;
}
