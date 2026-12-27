// dlssnr_dshow.cpp -- DirectShow transform filter wrapping the DLSSNR GPU engine.
// Self-contained IPin / IMemInputPin / IBaseFilter with 2-slot async GPU delivery.
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <dshow.h>
#include <strmif.h>
#include <amvideo.h>
#include <dvdmedia.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <string>
#include <vector>
#include "dlssnr_engine.h"
#include "../renderer_d3d12/dlssnr_engine_d3d12_internal.h"
#include "dlssnr_models.h"
#include "dlssnr_logic.h"
#if defined(_M_X64) || defined(_M_IX86)
#include <intrin.h>
#include "dlssnr_convert.h"
#endif
static const GUID CLSID_DlssNrFilter =
{ 0x3a44ceb0, 0xb660, 0x4131, { 0xa9, 0x65, 0x0e, 0xe8, 0xba, 0x54, 0x7c, 0x26 } };
static const GUID CLSID_DlssNrPage =
{ 0x7e4b1c2a, 0x5d3f, 0x4a18, { 0x9c, 0x6e, 0x2b, 0x8f, 0x0d, 0x51, 0xa7, 0x34 } };
static const wchar_t* kFilterName = L"DLSS Neural Render (DLSSNR)";
static const wchar_t* kIniName    = L"dlssnr_dshow.ini";
static const wchar_t* kLogName    = L"dlssnr_dshow.log";
static const GUID MEDIASUBTYPE_I420_G =
{ 0x30323449, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID MEDIASUBTYPE_P010_G =
{ 0x30313050, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
// LAVFilters / MPC-VR / madVR IMediaSideData HDR metadata contract.
static const GUID IID_IMediaSideData_G =
{ 0xf940ae7f, 0x48eb, 0x4377, { 0x80, 0x6c, 0x8f, 0xc4, 0x8c, 0xab, 0x22, 0x92 } };
static const GUID IID_MediaSideDataHDR_G =
{ 0x53820dbc, 0xa7b8, 0x49c4, { 0xb1, 0x7b, 0xe5, 0x11, 0x59, 0x1a, 0x79, 0x0c } };
static const GUID IID_MediaSideDataHDRContentLightLevel_G =
{ 0x183ed511, 0x8910, 0x4262, { 0x88, 0xf6, 0x49, 0x46, 0xbc, 0x79, 0x9c, 0x84 } };
static const GUID IID_MediaSideDataHDR10Plus_G =
{ 0x1930d8ff, 0x4739, 0x4e42, { 0x91, 0x99, 0x3b, 0x2e, 0xde, 0xaa, 0x3b, 0xf2 } };
static const GUID IID_MediaSideDataDOVIRPU_G =
{ 0x07e72d33, 0xb94e, 0x43f7, { 0x85, 0x36, 0x1b, 0x93, 0xa2, 0xe9, 0xc0, 0xc2 } };
static const GUID IID_MediaSideDataDOVIMetadata_G =
{ 0xd56847a0, 0xf5a0, 0x49e0, { 0xb4, 0xe4, 0x0a, 0x99, 0xb6, 0x9e, 0x81, 0xe3 } };
struct IMediaSideDataLocal : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetSideData(GUID guidType, const BYTE* pData, size_t size) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSideData(GUID guidType, const BYTE** pData, size_t* pSize) = 0;
};
struct MediaSideDataHDRLocal {
    double display_primaries_x[3], display_primaries_y[3];
    double white_point_x, white_point_y;
    double max_display_mastering_luminance, min_display_mastering_luminance;
};
struct MediaSideDataHDRCLLLocal { unsigned int MaxCLL, MaxFALL; };
// Inline-buffered IMediaSample2 + IMediaSideData wrapper (zero malloc/free for HDR10/CLL).
class CSideDataSample : public IMediaSample2, public IMediaSideDataLocal {
public:
    explicit CSideDataSample(IMediaSample* inner) : m_ref(1), m_inner(inner), m_inner2(nullptr), m_count(0) {
        if (m_inner) { m_inner->AddRef(); m_inner->QueryInterface(IID_IMediaSample2, (void**)&m_inner2); }
    }
    ~CSideDataSample() {
        for (int i = 0; i < m_count; ++i) if (m_entries[i].heap) free(m_entries[i].heap);
        if (m_inner2) m_inner2->Release();
        if (m_inner)  m_inner->Release();
    }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IMediaSample) { *ppv = static_cast<IMediaSample*>(this); AddRef(); return S_OK; }
        if (riid == IID_IMediaSample2 && m_inner2)            { *ppv = static_cast<IMediaSample2*>(this); AddRef(); return S_OK; }
        if (riid == IID_IMediaSideData_G)                     { *ppv = static_cast<IMediaSideDataLocal*>(this); AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override  { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&m_ref); if (r == 0) delete this; return r; }
    STDMETHODIMP GetPointer(BYTE** pp) override { return m_inner->GetPointer(pp); }
    STDMETHODIMP_(long) GetSize() override { return m_inner->GetSize(); }
    STDMETHODIMP GetTime(REFERENCE_TIME* s, REFERENCE_TIME* e) override { return m_inner->GetTime(s, e); }
    STDMETHODIMP SetTime(REFERENCE_TIME* s, REFERENCE_TIME* e) override { return m_inner->SetTime(s, e); }
    STDMETHODIMP IsSyncPoint() override { return m_inner->IsSyncPoint(); }
    STDMETHODIMP SetSyncPoint(BOOL b) override { return m_inner->SetSyncPoint(b); }
    STDMETHODIMP IsPreroll() override { return m_inner->IsPreroll(); }
    STDMETHODIMP SetPreroll(BOOL b) override { return m_inner->SetPreroll(b); }
    STDMETHODIMP_(long) GetActualDataLength() override { return m_inner->GetActualDataLength(); }
    STDMETHODIMP SetActualDataLength(long len) override { return m_inner->SetActualDataLength(len); }
    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE** pp) override { return m_inner->GetMediaType(pp); }
    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE* p) override { return m_inner->SetMediaType(p); }
    STDMETHODIMP IsDiscontinuity() override { return m_inner->IsDiscontinuity(); }
    STDMETHODIMP SetDiscontinuity(BOOL b) override { return m_inner->SetDiscontinuity(b); }
    STDMETHODIMP GetMediaTime(LONGLONG* s, LONGLONG* e) override { return m_inner->GetMediaTime(s, e); }
    STDMETHODIMP SetMediaTime(LONGLONG* s, LONGLONG* e) override { return m_inner->SetMediaTime(s, e); }
    STDMETHODIMP GetProperties(DWORD cb, BYTE* pb) override { return m_inner2 ? m_inner2->GetProperties(cb, pb) : E_NOTIMPL; }
    STDMETHODIMP SetProperties(DWORD cb, const BYTE* pb) override { return m_inner2 ? m_inner2->SetProperties(cb, pb) : E_NOTIMPL; }
    STDMETHODIMP SetSideData(GUID guidType, const BYTE* pData, size_t size) override {
        if (!pData && size > 0) return E_POINTER;
        int idx = -1;
        for (int i = 0; i < m_count; ++i) if (IsEqualGUID(m_entries[i].guid, guidType)) { idx = i; break; }
        if (idx < 0) { if (m_count >= 8) return E_OUTOFMEMORY; idx = m_count++; m_entries[idx] = Entry{}; m_entries[idx].guid = guidType; }
        Entry& e = m_entries[idx];
        if (e.heap) { free(e.heap); e.heap = nullptr; }
        e.size = 0;
        if (size == 0) return S_OK;
        BYTE* dst = e.inlineBuf;
        if (size > sizeof(e.inlineBuf)) { e.heap = (BYTE*)malloc(size); if (!e.heap) return E_OUTOFMEMORY; dst = e.heap; }
        memcpy(dst, pData, size);
        e.size = size;
        return S_OK;
    }
    STDMETHODIMP GetSideData(GUID guidType, const BYTE** pData, size_t* pSize) override {
        if (!pData || !pSize) return E_POINTER;
        for (int i = 0; i < m_count; ++i) {
            if (IsEqualGUID(m_entries[i].guid, guidType)) {
                *pData = m_entries[i].heap ? m_entries[i].heap : m_entries[i].inlineBuf;
                *pSize = m_entries[i].size;
                return S_OK;
            }
        }
        *pData = nullptr; *pSize = 0; return E_FAIL;
    }
private:
    struct Entry { GUID guid{}; BYTE* heap = nullptr; size_t size = 0; BYTE inlineBuf[128]{}; };
    LONG m_ref; IMediaSample* m_inner; IMediaSample2* m_inner2;
    Entry m_entries[8]; int m_count;
};
// ---------------------------------------------------------------------------
// module dir + bounded logging
// ---------------------------------------------------------------------------
static HMODULE          g_hModule = nullptr;
static wchar_t          g_dir[MAX_PATH] = L"";
static CRITICAL_SECTION g_logLock;
static bool             g_logLockInit = false;
static void LogRaw(const char* fmt, ...) {
    if (!g_logLockInit) return;
    EnterCriticalSection(&g_logLock);
    wchar_t path[MAX_PATH];
    _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s", g_dir, kLogName);
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) {
        if ((((LONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow) > 4 * 1024 * 1024) {
            wchar_t old[MAX_PATH]; _snwprintf_s(old, _countof(old), _TRUNCATE, L"%s.old", path);
            DeleteFileW(old); MoveFileW(path, old);
        }
    }
    FILE* f = nullptr;
    _wfopen_s(&f, path, L"a");
    if (f) {
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(f, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
        fprintf(f, "\n"); fclose(f);
    }
    LeaveCriticalSection(&g_logLock);
}
// ---------------------------------------------------------------------------
// shared-memory control channel (offsets locked to tools/read_telemetry.py)
// ---------------------------------------------------------------------------
static const wchar_t*     kSharedName  = L"Local\\DLSSNR_DShow_Shared_v4";
static const unsigned int kSharedMagic = 0x4E534C44;
#pragma pack(push, 1)
struct SharedState {
    unsigned int magic, version, structSize, pad0;
    volatile long  heartbeat, framesSeen, framesProcessed, framesPassthrough;
    volatile int   engineReady, engineGaveUp, engineW, engineH, videoW, videoH, inputBpp, enabled;
    volatile float lastProcessMs;
    volatile long  pid;
    volatile int   lastReason, reqApplied;
    wchar_t        status[128];
    volatile long  reqSeq;
    volatile int   reqEnabled, reqStyle;
    volatile float reqIntensity, reqLocalTone, reqLocalStruct, reqMix;
    volatile long  framesDropped;
    volatile int   dropEnabled;
    volatile float dropPct, dropLagMs;
    volatile int   layersActive, layersRequested;
    volatile int   modelRequested, modelApplied;
};
#pragma pack(pop)
static_assert(sizeof(SharedState) == 396,                    "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, status)          ==  80, "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, framesDropped)   == 364, "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, dropEnabled)     == 368, "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, dropPct)         == 372, "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, dropLagMs)       == 376, "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, layersActive)    == 380, "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, layersRequested) == 384, "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, modelRequested)  == 388, "update tools\\read_telemetry.py");
static_assert(offsetof(SharedState, modelApplied)    == 392, "update tools\\read_telemetry.py");
enum {
    kReasonNone = 0, kReasonNotReady, kReasonDisabled, kReasonBpp,
    kReasonSizeMismatch, kReasonProcessFail, kReasonGiveUp,
};
static HANDLE       g_map    = nullptr;
static SharedState* g_shared = nullptr;
static void OpenShared() {
    if (g_shared) return;
    const DWORD size = (DWORD)sizeof(SharedState);
    g_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, kSharedName);
    if (!g_map) { LogRaw("shared: CreateFileMapping failed err=%lu", GetLastError()); return; }
    void* p = MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, size);
    if (!p) { CloseHandle(g_map); g_map = nullptr; return; }
    g_shared = (SharedState*)p;
    if (g_shared->magic != kSharedMagic) {
        ZeroMemory((void*)g_shared, sizeof(SharedState));
        g_shared->magic = kSharedMagic; g_shared->version = 4; g_shared->structSize = (unsigned int)sizeof(SharedState);
        g_shared->reqEnabled = 1; g_shared->reqIntensity = g_shared->reqLocalTone = g_shared->reqLocalStruct = 1.0f;
    }
    g_shared->pid = (long)GetCurrentProcessId();
}
static void CloseShared() {
    if (g_shared) { UnmapViewOfFile((void*)g_shared); g_shared = nullptr; }
    if (g_map)    { CloseHandle(g_map); g_map = nullptr; }
}
static void SetStatus(int reason, const char* s) {
    if (!g_shared) return;
    g_shared->lastReason = reason;
    MultiByteToWideChar(CP_UTF8, 0, s ? s : "", -1, g_shared->status, 128);
    g_shared->status[127] = 0;
}
static void LogProbeOnce(const wchar_t* who, const GUID& iid, bool supported) {
    static GUID seen[64]; static int seenN = 0;
    static SRWLOCK lk = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lk);
    for (int i = 0; i < seenN; ++i)
        if (memcmp(&seen[i], &iid, sizeof(GUID)) == 0) { ReleaseSRWLockExclusive(&lk); return; }
    if (seenN < 64) seen[seenN++] = iid;
    ReleaseSRWLockExclusive(&lk);
    LogRaw("PROBE %ls QI {%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X} -> %s", who,
           (unsigned long)iid.Data1, iid.Data2, iid.Data3,
           iid.Data4[0], iid.Data4[1], iid.Data4[2], iid.Data4[3],
           iid.Data4[4], iid.Data4[5], iid.Data4[6], iid.Data4[7],
           supported ? "OK" : "E_NOINTERFACE");
}
// ---------------------------------------------------------------------------
// Refresh / graph hooks & Studio Compare paired preview ring buffer
// ---------------------------------------------------------------------------
typedef void (*DlssNrRefreshFn)(void*, bool committed);
struct DlssNrRefreshSink { DlssNrRefreshFn fn; void* ctx; };
static DlssNrRefreshSink g_refreshSinks[8] = {};
static CRITICAL_SECTION  g_refreshLock;
enum { kGraphActTogglePause = 1, kGraphActStepOne = 2, kGraphActReinfer = 3 };
typedef void (*DlssNrGraphActFn)(void*, int action);
struct DlssNrGraphSink { DlssNrGraphActFn fn; void* ctx; };
static DlssNrGraphSink g_graphSinks[8] = {};
static void DlssNrAddGraphSink(DlssNrGraphActFn fn, void* ctx) {
    EnterCriticalSection(&g_refreshLock);
    for (auto& s : g_graphSinks) if (!s.fn) { s = { fn, ctx }; break; }
    LeaveCriticalSection(&g_refreshLock);
}
static void DlssNrRemoveGraphSink(DlssNrGraphActFn fn, void* ctx) {
    EnterCriticalSection(&g_refreshLock);
    for (auto& s : g_graphSinks) if (s.fn == fn && s.ctx == ctx) { s = {}; break; }
    LeaveCriticalSection(&g_refreshLock);
}
static void DlssNrDispatchGraphAction(int action) {
    DlssNrGraphSink local[8]; int n = 0;
    EnterCriticalSection(&g_refreshLock);
    for (const auto& s : g_graphSinks) if (s.fn && n < 8) local[n++] = s;
    LeaveCriticalSection(&g_refreshLock);
    for (int i = 0; i < n; ++i) local[i].fn(local[i].ctx, action);
}
static void DlssNrAddRefreshSink(DlssNrRefreshFn fn, void* ctx) {
    EnterCriticalSection(&g_refreshLock);
    for (auto& s : g_refreshSinks) if (!s.fn) { s = { fn, ctx }; break; }
    LeaveCriticalSection(&g_refreshLock);
}
static void DlssNrRemoveRefreshSink(DlssNrRefreshFn fn, void* ctx) {
    EnterCriticalSection(&g_refreshLock);
    for (auto& s : g_refreshSinks) if (s.fn == fn && s.ctx == ctx) { s = {}; break; }
    LeaveCriticalSection(&g_refreshLock);
}
static void DlssNrRefreshSinks(bool committed) {
    DlssNrRefreshSink local[8]; int n = 0;
    EnterCriticalSection(&g_refreshLock);
    for (const auto& s : g_refreshSinks) if (s.fn && n < 8) local[n++] = s;
    LeaveCriticalSection(&g_refreshLock);
    for (int i = 0; i < n; ++i) local[i].fn(local[i].ctx, committed);
}
static const int kPrevRingMax = 32;
struct DlssNrPreviewSlot {
    BYTE* origNv12 = nullptr, * procNv12 = nullptr; size_t nv12Cap = 0;
    BYTE* origBgr  = nullptr, * procBgr  = nullptr; size_t bgrCap  = 0;
    bool hasNv12 = false, valid = false, hasPts = false, processed = false, reInferred = false;
    bool fullRange = false, isP010 = false;
    int  w = 0, h = 0, colorMatrix = 0, transferFunc = 0;
    uint64_t frameId = 0; int64_t pts100ns = 0; LONG paramRev = 0;
};
static CRITICAL_SECTION  g_prevCs;
static bool              g_prevOn = false, g_prevFrozen = false, g_prevPlayerPaused = false;
static int               g_prevW = 0, g_prevH = 0, g_prevRingLimit = 16, g_prevHead = 0, g_prevCount = 0, g_prevViewOffset = -1;
static LONG              g_prevSeq = 0, g_prevViewSeq = -1;
static uint64_t          g_prevFrameSeq = 0;
static DlssNrPreviewSlot g_prevRing[kPrevRingMax];
static BYTE*             g_prevViewOrig = nullptr, * g_prevViewProc = nullptr;
static size_t            g_prevViewCap = 0;
static int               g_prevViewW = 0, g_prevViewH = 0, g_prevViewSlot = -1;
static void PreviewYuvToBgr24(const BYTE* src, int w, int h, int strideY, int strideUV,
                              BYTE* dst, bool isP010, int colorMatrix, bool fullRange, int transferFunc);
static int DlssNrPreviewRingCapFor(int w, int h) {
    const long long px = (long long)w * h;
    if (px >= 3840LL * 2000LL) return 8;
    if (px >= 2560LL * 1400LL) return 14;
    if (px >= 1920LL * 1000LL) return 24;
    return kPrevRingMax;
}
static int DlssNrPreviewSelectedSlotLocked() {
    if (g_prevCount <= 0) return -1;
    const int oldest = (g_prevHead - g_prevCount + g_prevRingLimit) % g_prevRingLimit;
    const int idx = (g_prevViewOffset < 0 || g_prevViewOffset >= g_prevCount) ? (g_prevCount - 1) : g_prevViewOffset;
    return (oldest + idx) % g_prevRingLimit;
}
static void DlssNrPreviewTouch()         { InterlockedIncrement(&g_prevSeq); }
static bool DlssNrPreviewWant()          { return g_prevOn; }
static void DlssNrPreviewSetWant(bool on){ EnterCriticalSection(&g_prevCs); g_prevOn = on; if (!on) { g_prevFrozen = false; g_prevViewOffset = -1; } LeaveCriticalSection(&g_prevCs); DlssNrPreviewTouch(); }
static LONG DlssNrPreviewSeq()           { return g_prevSeq; }
static int  DlssNrPreviewW()             { return g_prevW; }
static int  DlssNrPreviewH()             { return g_prevH; }
static bool DlssNrPreviewFrozen()        { return g_prevFrozen; }
static bool DlssNrPreviewPlayerPaused()  { return g_prevPlayerPaused; }
static void DlssNrPreviewLock()          { EnterCriticalSection(&g_prevCs); }
static void DlssNrPreviewUnlock()        { LeaveCriticalSection(&g_prevCs); }
static void DlssNrPreviewSetFrozen(bool freeze) {
    EnterCriticalSection(&g_prevCs);
    g_prevFrozen = freeze;
    if (freeze) { if (g_prevCount > 0 && (g_prevViewOffset < 0 || g_prevViewOffset >= g_prevCount)) g_prevViewOffset = g_prevCount - 1; }
    else g_prevViewOffset = -1;
    LeaveCriticalSection(&g_prevCs);
    DlssNrPreviewTouch();
}
static void DlssNrPreviewSelectIndex(int idx) {
    EnterCriticalSection(&g_prevCs);
    if (g_prevCount > 0) {
        g_prevFrozen = true;
        g_prevViewOffset = idx < 0 ? 0 : (idx >= g_prevCount ? g_prevCount - 1 : idx);
    }
    LeaveCriticalSection(&g_prevCs);
    DlssNrPreviewTouch();
}
static bool DlssNrPreviewStepRing(int delta) {
    bool needLiveStep = false;
    EnterCriticalSection(&g_prevCs);
    if (g_prevCount > 0) {
        const int cur = (g_prevViewOffset < 0 || g_prevViewOffset >= g_prevCount) ? (g_prevCount - 1) : g_prevViewOffset;
        const int next = cur + delta;
        if (next >= g_prevCount) { g_prevViewOffset = g_prevCount - 1; needLiveStep = true; }
        else { g_prevFrozen = true; g_prevViewOffset = next < 0 ? 0 : next; }
    } else if (delta > 0) needLiveStep = true;
    LeaveCriticalSection(&g_prevCs);
    DlssNrPreviewTouch();
    return needLiveStep;
}
static bool DlssNrPreviewEnsureViewLocked(const BYTE** outOrig, const BYTE** outProc, int* outW, int* outH,
                                          uint64_t* outFrameId, int64_t* outPts, bool* outHasPts,
                                          bool* outProcessed, bool* outReInferred, LONG* outParamRev,
                                          int* outRingIdx, int* outRingCount,
                                          int* outColorMatrix = nullptr, bool* outFullRange = nullptr, int* outTransferFunc = nullptr) {
    if (outOrig) *outOrig = nullptr; if (outProc) *outProc = nullptr;
    if (outW) *outW = 0; if (outH) *outH = 0;
    if (outRingIdx) *outRingIdx = 0; if (outRingCount) *outRingCount = g_prevCount;
    if (outColorMatrix) *outColorMatrix = 0; if (outFullRange) *outFullRange = false; if (outTransferFunc) *outTransferFunc = 0;
    const int slotIdx = DlssNrPreviewSelectedSlotLocked();
    if (slotIdx < 0) return false;
    const DlssNrPreviewSlot& sl = g_prevRing[slotIdx];
    if (!sl.valid || sl.w <= 0 || sl.h <= 0) return false;
    if (outRingIdx) *outRingIdx = (g_prevViewOffset < 0 || g_prevViewOffset >= g_prevCount) ? (g_prevCount - 1) : g_prevViewOffset;
    if (outFrameId) *outFrameId = sl.frameId; if (outPts) *outPts = sl.pts100ns; if (outHasPts) *outHasPts = sl.hasPts;
    if (outProcessed) *outProcessed = sl.processed; if (outReInferred) *outReInferred = sl.reInferred;
    if (outParamRev) *outParamRev = sl.paramRev; if (outW) *outW = sl.w; if (outH) *outH = sl.h;
    if (outColorMatrix) *outColorMatrix = sl.colorMatrix; if (outFullRange) *outFullRange = sl.fullRange;
    if (outTransferFunc) *outTransferFunc = sl.transferFunc;
    if (!sl.hasNv12) { if (outOrig) *outOrig = sl.origBgr; if (outProc) *outProc = sl.procBgr; return sl.origBgr && sl.procBgr; }
    const size_t bgrNeed = (size_t)sl.w * 3 * (size_t)sl.h;
    if (g_prevViewCap < bgrNeed) {
        BYTE* no = (BYTE*)realloc(g_prevViewOrig, bgrNeed), * np = (BYTE*)realloc(g_prevViewProc, bgrNeed);
        if (no) g_prevViewOrig = no; if (np) g_prevViewProc = np;
        if (!no || !np) return false;
        g_prevViewCap = bgrNeed; g_prevViewSeq = -1;
    }
    if (g_prevViewSlot != slotIdx || g_prevViewSeq != g_prevSeq || g_prevViewW != sl.w || g_prevViewH != sl.h) {
        // DWORD-aligned stride (guaranteed >= uvRowBytes for ALL odd/even widths).
        const int rowStride = dlssnr::StrideOf(sl.w, sl.isP010 ? 2 : 1);
        PreviewYuvToBgr24(sl.origNv12, sl.w, sl.h, rowStride, rowStride, g_prevViewOrig, sl.isP010, sl.colorMatrix, sl.fullRange, sl.transferFunc);
        PreviewYuvToBgr24(sl.procNv12, sl.w, sl.h, rowStride, rowStride, g_prevViewProc, sl.isP010, sl.colorMatrix, sl.fullRange, sl.transferFunc);
        g_prevViewSlot = slotIdx; g_prevViewSeq = g_prevSeq; g_prevViewW = sl.w; g_prevViewH = sl.h;
    }
    if (outOrig) *outOrig = g_prevViewOrig; if (outProc) *outProc = g_prevViewProc;
    return true;
}
static void InitModuleDir(HMODULE h) {
    g_hModule = h;
    GetModuleFileNameW(h, g_dir, _countof(g_dir));
    if (wchar_t* slash = wcsrchr(g_dir, L'\\')) *slash = 0;
    dlssnr::SetModuleDir(g_dir);
    if (!g_logLockInit) {
        InitializeCriticalSection(&g_logLock); g_logLockInit = true;
        InitializeCriticalSection(&g_refreshLock);
        InitializeCriticalSection(&g_prevCs);
    }
    OpenShared();
}
// ---------------------------------------------------------------------------
// configuration (dlssnr_dshow.ini)
// ---------------------------------------------------------------------------
struct Config {
    bool enabled = true;
    dlssnr::LayerCfg layers[dlssnr::kMaxLayers];
    int  layerCount = 1;
    bool dropFrames = true;
    int  maxLagMs = 0;
    bool procEnabled = false;
    int  extrapPct = 100, procUps = 2, procScale = 50, model = 0, flow = 0, hdrProtect = 90;
    int  resCapMode = 0;
    bool resCapMultiply = true;
};
static Config ReadConfig() {
    Config c;
    for (int i = 0; i < dlssnr::kMaxLayers; ++i) c.layers[i] = dlssnr::LayerDefault();
    wchar_t ini[MAX_PATH]; _snwprintf_s(ini, _countof(ini), _TRUNCATE, L"%s\\%s", g_dir, kIniName);
    if (GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES) return c;
    auto rInt = [&](const wchar_t* k, int d) { return (int)GetPrivateProfileIntW(L"DLSSNR", k, d, ini); };
    c.enabled    = rInt(L"enabled", 1) != 0;
    c.layerCount = dlssnr::LayerClampCount(rInt(L"layers", 1));
    for (int i = 0; i < dlssnr::kMaxLayers; ++i) {
        dlssnr::LayerCfg l = dlssnr::LayerDefault();
        wchar_t k[64];
        auto rL = [&](const wchar_t* base, int d) { dlssnr::LayerKeyName(i + 1, base, k, _countof(k)); return rInt(k, d); };
        l.style        = rL(L"style",         l.style);
        l.pctIntensity = rL(L"intensity",     l.pctIntensity);
        l.pctTone      = rL(L"localtone",     l.pctTone);
        l.pctStruct    = rL(L"localstruct",   l.pctStruct);
        l.pctSkin      = rL(L"skinstructure", l.pctSkin);
        l.autoMask     = rL(L"automask",      l.autoMask);
        c.layers[i]    = dlssnr::LayerClamp(l);
    }
    c.dropFrames  = rInt(L"dropframes", 1) != 0;
    c.maxLagMs    = dlssnr::LayerClampInt(rInt(L"maxlagms",   0),   0, 500);
    c.procEnabled = rInt(L"procenable", 0) != 0;
    c.procUps     = dlssnr::LayerClampInt(rInt(L"procups",    2),   0, 2);
    c.extrapPct   = dlssnr::LayerClampInt(rInt(L"extrap",   100), 100, 400);
    c.procScale   = dlssnr::LayerClampInt(rInt(L"procscale", 50),  25, 100);
    c.model       = dlssnr::ModelClamp(rInt(L"model", 0));
    c.flow        = dlssnr::LayerClampInt(rInt(L"flow",       0),   0, 2);
    c.hdrProtect  = dlssnr::LayerClampInt(rInt(L"hdrprotect",90),   0, 100);
    c.resCapMode  = dlssnr::ClampResCapMode(rInt(L"rescap",   0));
    c.resCapMultiply = rInt(L"rescapmul", 1) != 0;
    return c;
}
static double NowMsLocal() {
    static LARGE_INTEGER freq{}; if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER c{}; QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
}
static float Clamp01(float v) { return (!(v == v)) ? 1.0f : (v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v)); }
static REFERENCE_TIME FrameIntervalOf(const AM_MEDIA_TYPE* pmt) {
    REFERENCE_TIME iv = 0;
    if (pmt && pmt->pbFormat) {
        if (pmt->formattype == FORMAT_VideoInfo  && pmt->cbFormat >= sizeof(VIDEOINFOHEADER))
            iv = ((const VIDEOINFOHEADER*)pmt->pbFormat)->AvgTimePerFrame;
        else if (pmt->formattype == FORMAT_VideoInfo2 && pmt->cbFormat >= sizeof(VIDEOINFOHEADER2))
            iv = ((const VIDEOINFOHEADER2*)pmt->pbFormat)->AvgTimePerFrame;
    }
    return (iv < 10000) ? dlssnr::DropPolicy::kFallbackIv : iv;
}
// ---------------------------------------------------------------------------
// Process-wide engine singleton (NGX core is once-per-process)
// ---------------------------------------------------------------------------
class Engine {
public:
    static Engine& Instance() { static Engine* inst = CreatePinned(); return *inst; }
    Engine() {
        for (int i = 0; i < dlssnr::kMaxLayers; ++i) m_layers[i] = dlssnr::LayerDefault();
        InitializeCriticalSection(&m_lock);
        InitializeCriticalSection(&m_optLock);
        InitializeCriticalSection(&m_reqLock);
        m_evtWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m_thread  = CreateThread(nullptr, 0, &Engine::ThreadProc, this, 0, nullptr);
    }
    void NewSession() {
        InterlockedExchange(&m_sessionReset, 1);
        if (TryEnterCriticalSection(&m_lock)) { ApplySessionReset(); LeaveCriticalSection(&m_lock); }
    }
    void ApplySessionReset() { m_latch.Reset(); m_failed = false; }
    void RequestInit(int w, int h, int want10Bit = -1) {
        EnterCriticalSection(&m_reqLock);
        m_wantW = (LONG)w; m_wantH = (LONG)h;
        m_wantScale = m_directSubrectMode ? 100 : (LONG)ProcScalePct();
        m_wantModel = (LONG)m_optModel;
        if (want10Bit >= 0) m_want10Bit = (LONG)(want10Bit ? 1 : 0);
        LeaveCriticalSection(&m_reqLock);
        if (m_evtWake) SetEvent(m_evtWake);
    }
    void SetDirectSubrectMode(bool on) { m_directSubrectMode = on; }
    bool DirectSubrectMode() const     { return m_directSubrectMode; }
    bool   Ready() const           { return m_ready; }
    bool   PassthroughReady() const{ return m_passthroughReady && dlssnr::D3D12PassthroughReady(); }
    bool   Is10Bit() const         { return m_is10Bit; }
    bool   Failed() const          { return m_failed; }
    int    Width() const           { return m_w; }
    int    Height() const          { return m_h; }
    bool   GaveUp() const          { return m_latch.gaveUp; }
    float  LastProcessMs() const   { return (float)m_lastProcessMs; }
    void   RecordProcessMs(double dt) { if (dt > 0.0 && dt < 1000.0) m_lastProcessMs = (m_lastProcessMs <= 0.0) ? dt : (m_lastProcessMs * 0.9 + dt * 0.1); }
    double FrameIntervalMs() const { return m_frameIntervalMs; }
    void   SetFrameIntervalMs(double ms) { m_frameIntervalMs = (ms > 0.0 && ms < 1000.0) ? ms : 0.0; }
    LONG   ParameterRevision() const { return m_paramRev; }
    bool OptEnabled() const     { return m_optEnabled; }
    bool OptDropFrames() const  { return m_optDropFrames; }
    int  OptMaxLagMs() const    { return m_optMaxLagMs; }
    void SetDropFrames(bool on) { m_optDropFrames = on; }
    bool OptProcEnabled() const { return m_optProcEnabled; }
    int  OptExtrap() const      { return m_extrapPct; }
    int  OptProcScale() const   { return m_optProcScale; }
    int  ProcScalePct() const   { return m_optProcEnabled ? m_optProcScale : 100; }
    int  Scale() const          { return m_scale; }
    int  AppliedScale() const   {
        if (m_directSubrectMode && m_w > 0) {
            int sw = 0, sh = 0;
            if (dlssnr::D3D12ActiveSubrect(&sw, &sh) && sw > 0)
                return dlssnr::LayerClampInt((int)((double)sw * 100.0 / (double)m_w + 0.5), 1, 100);
        }
        return m_appliedScale;
    }
    int  AppliedW() const       {
        if (m_directSubrectMode) {
            int sw = 0, sh = 0;
            if (dlssnr::D3D12ActiveSubrect(&sw, &sh) && sw > 0) return sw;
        }
        return dlssnr::ProcWidth();
    }
    int  AppliedH() const       {
        if (m_directSubrectMode) {
            int sw = 0, sh = 0;
            if (dlssnr::D3D12ActiveSubrect(&sw, &sh) && sh > 0) return sh;
        }
        return dlssnr::ProcHeight();
    }
    int  OptResCapMode() const     { return m_resCapMode; }
    bool OptResCapMultiply() const { return m_resCapMultiply; }
    int  OptFlow() const        { return m_flowMode; }
    int  OptProcUps() const     { return m_procUps; }
    int  OptHdrProtect() const  { return m_hdrProtect; }
    int  OptModel() const       { return m_optModel; }
    int  AppliedModel() const   { return m_appliedModel; }
    bool ModelFellBack() const  { return m_modelFellBack; }
    int  ColorMatrix() const    { return m_colorMatrix; }
    bool ColorFullRange() const { return m_colorFullRange; }
    bool ColorExplicit() const  { return m_colorExplicit; }
    int  TransferFunc() const   { return m_transferFunc; }
    float HdrPeakNits() const   { return m_hdrPeakNits; }
    static const wchar_t* ColorMatrixNameW(int m) { return m == dlssnr::kColorBt601 ? L"BT.601" : (m == dlssnr::kColorBt2020 ? L"BT.2020" : L"BT.709"); }
    static const char*    ColorMatrixNameA(int m) { return m == dlssnr::kColorBt601 ? "BT.601"  : (m == dlssnr::kColorBt2020 ? "BT.2020"  : "BT.709"); }
    static const wchar_t* TransferNameW(int tf)   { return tf == dlssnr::kTransferPq ? L"PQ HDR10" : (tf == dlssnr::kTransferHlg ? L"HLG HDR" : L"SDR"); }
    static const char*    TransferNameA(int tf)   { return tf == dlssnr::kTransferPq ? "PQ HDR10"  : (tf == dlssnr::kTransferHlg ? "HLG HDR"  : "SDR"); }
    void SetProcScale(bool enabled, int pct) {
        pct = dlssnr::LayerClampInt(pct, 25, 100);
        EnterCriticalSection(&m_optLock);
        const int before = m_optProcEnabled ? m_optProcScale : 100;
        m_optProcEnabled = enabled; m_optProcScale = pct;
        const bool changed = ((m_optProcEnabled ? m_optProcScale : 100) != before);
        LeaveCriticalSection(&m_optLock);
        PushOptions();
        if (changed && !m_directSubrectMode) RequestInit((int)m_w, (int)m_h);
    }
    void SetResCapMode(int mode) { SetIntOpt(m_resCapMode, dlssnr::ClampResCapMode(mode)); }
    void SetResCapMultiply(bool on) {
        EnterCriticalSection(&m_optLock);
        const bool ch = (m_resCapMultiply != on);
        m_resCapMultiply = on;
        LeaveCriticalSection(&m_optLock);
        if (ch) PushOptions();
    }
    void SetColorSpace(int matrix, bool fullRange, int tf, float peakNits, bool isExplicit) {
        matrix = (matrix < 0 || matrix > 2) ? 0 : matrix;
        tf     = (tf < 0 || tf > 2) ? 0 : tf;
        peakNits = peakNits < 200.0f ? 200.0f : (peakNits > 10000.0f ? 10000.0f : peakNits);
        EnterCriticalSection(&m_optLock);
        const bool changed = (m_colorMatrix != matrix || m_colorFullRange != fullRange ||
                              m_transferFunc != tf || m_hdrPeakNits != peakNits || m_colorExplicit != isExplicit);
        m_colorMatrix = matrix; m_colorFullRange = fullRange; m_transferFunc = tf;
        m_hdrPeakNits = peakNits; m_colorExplicit = isExplicit;
        LeaveCriticalSection(&m_optLock);
        if (changed) PushOptions();
    }
    void UpdateHdrFromSideData(float peakNits) {
        peakNits = (peakNits < 200.0f) ? 1000.0f : (peakNits > 10000.0f ? 10000.0f : peakNits);
        EnterCriticalSection(&m_optLock);
        const bool changed = (m_transferFunc == dlssnr::kTransferSdr) || (fabsf(m_hdrPeakNits - peakNits) > 1.0f) || !m_colorExplicit;
        if (m_transferFunc == dlssnr::kTransferSdr) m_transferFunc = dlssnr::kTransferPq;
        m_hdrPeakNits = peakNits; m_colorExplicit = true;
        LeaveCriticalSection(&m_optLock);
        if (changed) { LogRaw("hdr: side-data -> %s %.0f nits", TransferNameA(m_transferFunc), peakNits); PushOptions(); }
    }
    void SetFlow(int mode)       { SetIntOpt(m_flowMode,   dlssnr::LayerClampInt(mode, 0, 2)); }
    void SetProcUps(int mode)    { SetIntOpt(m_procUps,    dlssnr::LayerClampInt(mode, 0, 2)); }
    void SetExtrap(int pct)      { SetIntOpt(m_extrapPct,  dlssnr::LayerClampInt(pct, 100, 400)); }
    void SetHdrProtect(int pct)  { SetIntOpt(m_hdrProtect, dlssnr::LayerClampInt(pct, 0, 100)); }
    void SetEnabled(bool en) {
        EnterCriticalSection(&m_optLock);
        const bool turnedOn = en && !m_optEnabled;
        m_optEnabled = en;
        LeaveCriticalSection(&m_optLock);
        PushOptions();
        if (turnedOn && m_evtWake) SetEvent(m_evtWake);
    }
    void SetModel(int preset) {
        preset = dlssnr::ModelClamp(preset);
        EnterCriticalSection(&m_optLock);
        const bool changed = (preset != m_optModel);
        m_optModel = preset;
        LeaveCriticalSection(&m_optLock);
        if (changed) RequestInit((int)m_w, (int)m_h);
    }
    void SeedOptionsOnce(const Config& c) {
        EnterCriticalSection(&m_optLock);
        const bool first = !m_seeded;
        if (first) {
            m_seeded = true;
            m_layerCount = dlssnr::LayerClampCount(c.layerCount);
            for (int i = 0; i < dlssnr::kMaxLayers; ++i) m_layers[i] = dlssnr::LayerClamp(c.layers[i]);
            m_selLayer = 0; m_optEnabled = c.enabled; m_optDropFrames = c.dropFrames; m_optMaxLagMs = c.maxLagMs;
            m_optProcEnabled = c.procEnabled; m_optProcScale = dlssnr::LayerClampInt(c.procScale, 25, 100);
            m_extrapPct = dlssnr::LayerClampInt(c.extrapPct, 100, 400);
            m_procUps   = dlssnr::LayerClampInt(c.procUps, 0, 2);
            m_flowMode  = dlssnr::LayerClampInt(c.flow, 0, 2);
            m_hdrProtect = dlssnr::LayerClampInt(c.hdrProtect, 0, 100);
            m_optModel  = dlssnr::ModelClamp(c.model);
            m_resCapMode = dlssnr::ClampResCapMode(c.resCapMode);
            m_resCapMultiply = c.resCapMultiply;
        }
        LeaveCriticalSection(&m_optLock);
        if (first) PushOptions();
    }
    int OptLayerCount() { EnterCriticalSection(&m_optLock); int n = m_layerCount; LeaveCriticalSection(&m_optLock); return n; }
    int OptSelLayer()   { EnterCriticalSection(&m_optLock); int s = m_selLayer;   LeaveCriticalSection(&m_optLock); return s; }
    dlssnr::LayerCfg OptLayer(int i) {
        i = dlssnr::LayerClampInt(i, 0, dlssnr::kMaxLayers - 1);
        EnterCriticalSection(&m_optLock); auto l = m_layers[i]; LeaveCriticalSection(&m_optLock); return l;
    }
    dlssnr::LayerCfg OptSel() { EnterCriticalSection(&m_optLock); auto l = m_layers[m_selLayer]; LeaveCriticalSection(&m_optLock); return l; }
    void SetSelLayer(int i) {
        EnterCriticalSection(&m_optLock);
        m_selLayer = dlssnr::LayerClampInt(i, 0, dlssnr::LayerClampCount(m_layerCount) - 1);
        LeaveCriticalSection(&m_optLock);
    }
    void SetLayerCount(int n) {
        n = dlssnr::LayerClampCount(n);
        EnterCriticalSection(&m_optLock);
        const bool ch = (n != m_layerCount);
        if (ch) {
            if (n > m_layerCount) for (int i = m_layerCount; i < n; ++i) m_layers[i] = m_layers[m_layerCount - 1];
            m_layerCount = n;
            if (m_selLayer > n - 1) m_selLayer = n - 1;
        }
        LeaveCriticalSection(&m_optLock);
        if (ch) PushOptions();
    }
    void SetSel(const dlssnr::LayerCfg& l) {
        EnterCriticalSection(&m_optLock); m_layers[m_selLayer] = dlssnr::LayerClamp(l); LeaveCriticalSection(&m_optLock); PushOptions();
    }
    int   OptStyle()     { return OptSel().style; }
    float OptIntensity() { return OptSel().pctIntensity / 100.0f; }
    float OptTone()      { return OptSel().pctTone / 100.0f; }
    float OptStruct()    { return OptSel().pctStruct / 100.0f; }
    float OptSkin()      { return OptSel().pctSkin / 100.0f; }
    bool  OptAutoMask()  { return OptSel().autoMask != 0; }
    void SetOptions(bool enabled, int style, float intensity, float tone, float strct, float skin, bool autoMask) {
        EnterCriticalSection(&m_optLock);
        dlssnr::LayerCfg l = m_layers[m_selLayer];
        l.style = style; l.pctIntensity = (int)(intensity * 100.0f + 0.5f);
        l.pctTone = (int)(tone * 100.0f + 0.5f); l.pctStruct = (int)(strct * 100.0f + 0.5f);
        l.pctSkin = (int)(skin * 100.0f + 0.5f); l.autoMask = autoMask ? 1 : 0;
        m_layers[m_selLayer] = dlssnr::LayerClamp(l);
        const bool turnedOn = enabled && !m_optEnabled;
        m_optEnabled = enabled;
        LeaveCriticalSection(&m_optLock);
        PushOptions();
        if (turnedOn && m_evtWake) SetEvent(m_evtWake);
    }
    // Synchronous path (used while paused / preview rebuild).
    bool ProcessYuv(const BYTE* inY, int inYStride, const BYTE* inUV, int inUVStride,
                    BYTE* outY, int outYStride, BYTE* outUV, int outUVStride,
                    int w, int h, bool reset, bool isP010) {
        if (!m_ready || m_w != w || m_h != h || m_is10Bit != isP010) return false;
        if (!TryEnterCriticalSection(&m_lock)) return false;
        const double t0 = NowMsLocal();
        bool ok = false;
        if (m_ready && m_w == w && m_h == h && m_is10Bit == isP010) {
            ok = isP010 ? dlssnr::ProcessP010(inY, inYStride, inUV, inUVStride, outY, outYStride, outUV, outUVStride, reset)
                        : dlssnr::ProcessNv12(inY, inYStride, inUV, inUVStride, outY, outYStride, outUV, outUVStride, reset);
        }
        LeaveCriticalSection(&m_lock);
        if (ok) RecordProcessMs(NowMsLocal() - t0);
        return ok;
    }
    // Async non-blocking submit: returns slot [0..kPipeSlots-1] or -1 (init in progress / mismatch).
    int SubmitYuv(const BYTE* inY, int inYStride, const BYTE* inUV, int inUVStride,
                  int w, int h, bool reset, bool isP010) {
        if (!m_ready || m_w != w || m_h != h || m_is10Bit != isP010) return -1;
        if (!TryEnterCriticalSection(&m_lock)) return -1;
        int slot = -1;
        if (m_ready && m_w == w && m_h == h && m_is10Bit == isP010)
            slot = dlssnr::SubmitFrame(inY, inYStride, inUV, inUVStride, reset, isP010);
        LeaveCriticalSection(&m_lock);
        return slot;
    }
    // Zero-copy D3D11<->D3D12 shared-RGBA submit (non-blocking).
    // Returns 1 if GPU work queued, 0 if initializing/disabled/mismatch, -1 on error.
    int ProcessShared(HANDLE hInTex, HANDLE hOutTex, int inFmt, int outFmt,
                      int w, int h, uint64_t waitVal, uint64_t sigVal, bool reset) {
        if (!m_optEnabled || !m_ready || m_w != w || m_h != h) return 0;
        if (!TryEnterCriticalSection(&m_lock)) return 0;
        int rc = 0;
        if (m_optEnabled && m_ready && m_w == w && m_h == h)
            rc = dlssnr::ProcessSharedRgba(hInTex, hOutTex, inFmt, outFmt, w, h, waitVal, sigVal, reset) ? 1 : -1;
        LeaveCriticalSection(&m_lock);
        if (rc == 1) {
            const double hw = dlssnr::LastGpuMs();
            if (hw > 0.0) RecordProcessMs(hw);
        }
        return rc;
    }
    void LockEngine()   { EnterCriticalSection(&m_lock); }
    void UnlockEngine() { LeaveCriticalSection(&m_lock); }
private:
    void SetIntOpt(int& field, int v) {
        EnterCriticalSection(&m_optLock);
        const bool ch = (field != v);
        field = v;
        LeaveCriticalSection(&m_optLock);
        if (ch) PushOptions();
    }
    dlssnr::Options OptsLocked() const {
        dlssnr::Options o;
        o.layerCount = dlssnr::LayerClampCount(m_layerCount);
        for (int i = 0; i < o.layerCount; ++i) {
            const auto& l = m_layers[i];
            o.layers[i] = { l.style, l.pctIntensity / 100.0f, l.pctTone / 100.0f,
                            l.pctStruct / 100.0f, l.pctSkin / 100.0f, l.autoMask ? 1 : 0, 0 };
        }
        o.extrapPct = m_extrapPct; o.procUps = m_procUps; o.flowMode = m_flowMode;
        o.colorMatrix = m_colorMatrix; o.fullRange = m_colorFullRange;
        o.transferFunc = m_transferFunc; o.hdrPeakNits = m_hdrPeakNits; o.hdrProtectPct = m_hdrProtect;
        o.enabled = m_optEnabled != 0;
        o.procEnabled = m_optProcEnabled; o.procScalePct = m_optProcScale;
        o.resCapMode = m_resCapMode; o.resCapMultiply = m_resCapMultiply;
        return o;
    }
    // dlssnr::SetOptions has its own SRWLock, so PushOptions NEVER needs m_lock and never stalls UI!
    void PushOptions() {
        InterlockedIncrement(&m_paramRev);
        EnterCriticalSection(&m_optLock);
        const dlssnr::Options snap = OptsLocked();
        LeaveCriticalSection(&m_optLock);
        dlssnr::SetOptions(snap);
    }
    static DWORD WINAPI ThreadProc(LPVOID self) { ((Engine*)self)->Run(); return 0; }
    static Engine* CreatePinned() {
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           (LPCWSTR)&Engine::CreatePinned, &self);
        return new Engine();
    }
    static DWORD WINAPI NgxWarmupProc(LPVOID self) {
        Engine* e = (Engine*)self;
        const bool ok = dlssnr::D3D12WarmupNgxCoreUnlocked();
        InterlockedExchange(&e->m_ngxWarmupState, ok ? 2 : -1);
        if (e->m_evtWake) SetEvent(e->m_evtWake);
        return 0;
    }
    void EnsureNgxWarmupStarted() {
        if (dlssnr::D3D12NgxCoreReady()) { InterlockedExchange(&m_ngxWarmupState, 2); return; }
        if (InterlockedCompareExchange(&m_ngxWarmupState, 1, 0) == 0) {
            HANDLE th = CreateThread(nullptr, 0, &Engine::NgxWarmupProc, this, 0, nullptr);
            if (th) CloseHandle(th);
            else InterlockedExchange(&m_ngxWarmupState, -1);
        }
    }
    void Run() {
        for (;;) {
            if (m_quit) return;
            EnterCriticalSection(&m_lock);
            if (InterlockedExchange(&m_sessionReset, 0)) ApplySessionReset();
            EnterCriticalSection(&m_reqLock);
            const int w = (int)m_wantW, h = (int)m_wantH, scale = (int)m_wantScale,
                      model = (int)m_wantModel, want10 = (int)m_want10Bit;
            LeaveCriticalSection(&m_reqLock);
            const bool directMode = m_directSubrectMode && scale == 100;
            const bool enabled = m_optEnabled != 0;
            const bool needPassthrough = directMode && (w > 0 && h > 0) &&
                !((m_ready || m_passthroughReady) && m_w == w && m_h == h && (m_is10Bit ? 1 : 0) == want10);
            const bool needNgx = (w > 0 && h > 0) && (!directMode || enabled) &&
                !(m_ready && m_w == w && m_h == h && m_scale == scale &&
                  m_model == model && (m_is10Bit ? 1 : 0) == want10);
            LeaveCriticalSection(&m_lock);

            if (needPassthrough) {
                char log[MAX_PATH]; _snprintf_s(log, sizeof(log), _TRUNCATE, "%ls\\%ls", g_dir, kLogName);
                EnterCriticalSection(&m_optLock);
                const dlssnr::Options snap = OptsLocked();
                LeaveCriticalSection(&m_optLock);
                dlssnr::SetOptions(snap);
                EnterCriticalSection(&m_lock);
                m_ready = false;
                m_passthroughReady = false;
                const bool lightOk = dlssnr::D3D12PreparePassthrough(w, h, g_dir, log, want10 != 0);
                if (lightOk) {
                    m_w = w; m_h = h; m_is10Bit = (want10 != 0);
                    m_passthroughReady = true;
                }
                LeaveCriticalSection(&m_lock);
                if (g_shared) {
                    g_shared->engineReady = 0;
                    if (lightOk) { g_shared->engineW = w; g_shared->engineH = h; }
                }
                if (lightOk && enabled && !dlssnr::D3D12NgxCoreReady()) EnsureNgxWarmupStarted();
                if (!lightOk) Sleep(250);
                continue;
            }
            if (needNgx) {
                if (directMode && !dlssnr::D3D12NgxCoreReady()) {
                    const LONG ws = InterlockedCompareExchange(&m_ngxWarmupState, 0, 0);
                    if (ws == -1) {
                        WaitForSingleObject(m_evtWake, 500);
                        continue;
                    }
                    EnsureNgxWarmupStarted();
                    // Keep the worker free so dynamic media-type switches (e.g. 4K dummy -> 1080p)
                    // rebuild instant passthrough in ~25ms instead of waiting 3s for TryInitNgx!
                    WaitForSingleObject(m_evtWake, 200);
                    continue;
                }
                const bool wasGaveUp = m_latch.gaveUp;
                if (!m_latch.BeginAttempt(w, h, scale, model, want10)) {
                    if (!wasGaveUp) LogRaw("engine: giving up on %dx%d (10bit=%d) after %d failed attempts", w, h, want10, m_latch.tries);
                    WaitForSingleObject(m_evtWake, 500);
                    continue;
                }
                DoInit(w, h, scale, model, want10 != 0);
                m_latch.RecordResult(m_ready);
                if (!m_ready) Sleep(250);
            } else {
                WaitForSingleObject(m_evtWake, 200);
            }
        }
    }
    void DoInit(int w, int h, int wantScale, int wantModel, bool want10Bit) {
        char log[MAX_PATH]; _snprintf_s(log, sizeof(log), _TRUNCATE, "%ls\\%ls", g_dir, kLogName);
        LogRaw("engine: init %dx%d (%s)...", w, h, want10Bit ? "10-bit P010" : "8-bit NV12");
        // Never overwrite live UI options from INI once SeedOptionsOnce() has run!
        EnterCriticalSection(&m_optLock);
        const dlssnr::Options snap = OptsLocked();
        LeaveCriticalSection(&m_optLock);
        dlssnr::SetOptions(snap);

        bool ok = false;
        if (m_directSubrectMode && wantScale == 100 && dlssnr::D3D12NgxCoreReady()) {
            EnterCriticalSection(&m_lock);
            m_ready = false;
            ok = dlssnr::D3D12FinishNgxInit(w, h, want10Bit, wantModel);
            if (ok) {
                m_w = dlssnr::Width(); m_h = dlssnr::Height(); m_is10Bit = dlssnr::Is10Bit();
                m_scale = wantScale; m_appliedScale = dlssnr::ProcScalePercent();
                m_model = wantModel; m_appliedModel = dlssnr::ModelPreset();
                m_modelFellBack = dlssnr::ModelFellBack();
                m_passthroughReady = true;
                m_ready = true; m_failed = false;
            }
            LeaveCriticalSection(&m_lock);
        } else {
            EnterCriticalSection(&m_lock);
            m_ready = false;
            m_passthroughReady = false;
            ok = dlssnr::Init(w, h, g_dir, log, wantScale, wantModel, want10Bit);
            if (ok) {
                m_w = dlssnr::Width(); m_h = dlssnr::Height(); m_is10Bit = dlssnr::Is10Bit();
                m_scale = wantScale; m_appliedScale = dlssnr::ProcScalePercent();
                m_model = wantModel; m_appliedModel = dlssnr::ModelPreset();
                m_modelFellBack = dlssnr::ModelFellBack();
                m_ready = true; m_failed = false;
            }
            LeaveCriticalSection(&m_lock);
        }
        if (g_shared) {
            g_shared->engineReady = ok ? 1 : 0;
            g_shared->engineGaveUp = m_latch.gaveUp ? 1 : 0;
            if (ok) {
                g_shared->engineW = m_w; g_shared->engineH = m_h;
                g_shared->layersRequested = OptLayerCount(); g_shared->layersActive = dlssnr::ActiveLayers();
                g_shared->modelRequested = m_optModel; g_shared->modelApplied = m_appliedModel;
            }
        }
        if (ok) LogRaw("engine: READY %dx%d, net %dx%d (%d%% asked / %d%% applied), preset %d/%d",
                       m_w, m_h, dlssnr::ProcWidth(), dlssnr::ProcHeight(), wantScale, m_appliedScale, wantModel, m_appliedModel);
        else    LogRaw("engine: init FAILED %dx%d at %d%% -> passthrough", w, h, wantScale);
    }
    volatile bool m_ready = false, m_passthroughReady = false, m_failed = false, m_quit = false;
    int  m_w = 0, m_h = 0, m_scale = 100, m_appliedScale = 100, m_model = -1, m_appliedModel = 0;
    bool m_is10Bit = false, m_modelFellBack = false, m_seeded = false;
    HANDLE m_thread = nullptr, m_evtWake = nullptr;
    volatile LONG m_wantW = 0, m_wantH = 0, m_wantScale = 100, m_wantModel = 0, m_want10Bit = 0, m_sessionReset = 0, m_paramRev = 0, m_ngxWarmupState = 0;
    CRITICAL_SECTION m_lock{}, m_reqLock{};
    mutable CRITICAL_SECTION m_optLock{};
    dlssnr::RebuildLatch m_latch;
    volatile bool m_optEnabled = true;
    dlssnr::LayerCfg m_layers[dlssnr::kMaxLayers];
    int   m_layerCount = 1, m_selLayer = 0, m_optMaxLagMs = 0, m_extrapPct = 100, m_procUps = 2;
    int   m_flowMode = 0, m_colorMatrix = dlssnr::kColorBt709, m_transferFunc = dlssnr::kTransferSdr;
    int   m_hdrProtect = 90, m_optProcScale = 50, m_optModel = 0, m_resCapMode = 0;
    bool  m_optDropFrames = true, m_optProcEnabled = false, m_resCapMultiply = true, m_directSubrectMode = false;
    bool  m_colorFullRange = false, m_colorExplicit = false;
    float m_hdrPeakNits = 1000.0f;
    volatile double m_lastProcessMs = 0.0, m_frameIntervalMs = 0.0;
};
#include "dlssnr_ui_v3.h"
#include "dlssnr_page.h"
// ---------------------------------------------------------------------------
// media-type helpers
// ---------------------------------------------------------------------------
static bool IsNv12Type(const AM_MEDIA_TYPE* p) { return p && p->subtype == MEDIASUBTYPE_NV12; }
static bool IsP010Type(const AM_MEDIA_TYPE* p) { return p && p->subtype == MEDIASUBTYPE_P010_G; }
static bool IsYuvType(const AM_MEDIA_TYPE* p) {
    return p && (p->subtype == MEDIASUBTYPE_NV12 || p->subtype == MEDIASUBTYPE_P010_G ||
                 p->subtype == MEDIASUBTYPE_YV12 || p->subtype == MEDIASUBTYPE_IYUV || p->subtype == MEDIASUBTYPE_I420_G);
}
static bool IsVideoInfoFormat(const AM_MEDIA_TYPE* p) {
    if (!p || !p->pbFormat) return false;
    return (p->formattype == FORMAT_VideoInfo  && p->cbFormat >= sizeof(VIDEOINFOHEADER)) ||
           (p->formattype == FORMAT_VideoInfo2 && p->cbFormat >= sizeof(VIDEOINFOHEADER2));
}
static BITMAPINFOHEADER* BitmapHeaderOf(AM_MEDIA_TYPE* p) {
    if (!p || !p->pbFormat) return nullptr;
    if (p->formattype == FORMAT_VideoInfo  && p->cbFormat >= sizeof(VIDEOINFOHEADER))  return &((VIDEOINFOHEADER*)p->pbFormat)->bmiHeader;
    if (p->formattype == FORMAT_VideoInfo2 && p->cbFormat >= sizeof(VIDEOINFOHEADER2)) return &((VIDEOINFOHEADER2*)p->pbFormat)->bmiHeader;
    return nullptr;
}
static const BITMAPINFOHEADER* BitmapHeaderOf(const AM_MEDIA_TYPE* p) { return BitmapHeaderOf(const_cast<AM_MEDIA_TYPE*>(p)); }
static bool IsSupportedType(const AM_MEDIA_TYPE* p) {
    if (!p || p->majortype != MEDIATYPE_Video || !IsVideoInfoFormat(p)) return false;
    if (!(p->subtype == MEDIASUBTYPE_RGB24 || p->subtype == MEDIASUBTYPE_RGB32 || IsYuvType(p))) return false;
    const BITMAPINFOHEADER* bmi = BitmapHeaderOf(p);
    return bmi && dlssnr::IsValidVideoGeometry(bmi->biWidth, bmi->biHeight);
}
static int BytesPerPixel(const AM_MEDIA_TYPE* p) {
    if (IsP010Type(p)) return 2;
    if (IsYuvType(p))  return 1;
    return (p->subtype == MEDIASUBTYPE_RGB32) ? 4 : 3;
}
static long SampleSizeOf(const AM_MEDIA_TYPE* p, int w, int h) {
    if (IsP010Type(p)) return (long)dlssnr::YuvPlaneBufferBytes(w, h, true);
    if (IsYuvType(p))  return (long)dlssnr::YuvPlaneBufferBytes(w, h, false);
    return (long)dlssnr::StrideOf(w, BytesPerPixel(p)) * (h < 0 ? -h : h);
}
static bool g_convSSSE3 = false;
static void ExtractColorInfo(const AM_MEDIA_TYPE* pmt, int w, int h,
                             int* outMatrix, bool* outFullRange, int* outTransfer, bool* outExplicit) {
    int mat = (w > 0 && h > 0 && w < 1280 && h < 720) ? dlssnr::kColorBt601 : dlssnr::kColorBt709;
    bool full = false, expl = false; int tf = dlssnr::kTransferSdr;
    if (pmt && pmt->pbFormat && pmt->formattype == FORMAT_VideoInfo2 && pmt->cbFormat >= sizeof(VIDEOINFOHEADER2)) {
        const DWORD flags = ((const VIDEOINFOHEADER2*)pmt->pbFormat)->dwControlFlags;
        if ((flags & 0x81u) == 0x81u) {
            const DWORD nr = (flags >> 12) & 7u, tm = (flags >> 15) & 7u, pr = (flags >> 22) & 0x1Fu, tfn = (flags >> 27) & 0x1Fu;
            if (nr == 1u) { full = true; expl = true; } else if (nr == 2u) { full = false; expl = true; }
            if (tm == 1u || tm == 3u) { mat = dlssnr::kColorBt709; expl = true; }
            else if (tm == 2u)        { mat = dlssnr::kColorBt601; expl = true; }
            else if (tm >= 4u || pr == 9u) { mat = dlssnr::kColorBt2020; expl = true; }
            if (tfn == 15u) { tf = dlssnr::kTransferPq; expl = true; }
            else if (tfn == 16u) { tf = dlssnr::kTransferHlg; expl = true; }
        }
    }
    if (outMatrix) *outMatrix = mat; if (outFullRange) *outFullRange = full;
    if (outTransfer) *outTransfer = tf; if (outExplicit) *outExplicit = expl;
}
static void PreviewYuvToBgr24(const BYTE* src, int w, int h, int strideY, int strideUV,
                              BYTE* dst, bool isP010, int colorMatrix, bool fullRange, int transferFunc) {
    if (isP010) DlsNrP010ToBgr24(src, w, h, strideY, strideUV, dst, colorMatrix, fullRange, transferFunc);
    else if (transferFunc != dlssnr::kTransferSdr) DlsNrNv12ToBgr24Hdr(src, w, h, strideY, strideUV, dst, colorMatrix, fullRange, transferFunc);
    else DlsNrNv12ToBgr24Ex(src, w, h, strideY, strideUV, dst, g_convSSSE3, colorMatrix, fullRange);
}
static void DlssNrPreviewFrame(const BYTE* pOrig, const BYTE* pProc, int w, int h,
                               int bpp, bool isNv12, bool isP010, bool isYuv, int inStride, int outStride,
                               int64_t pts100ns, bool hasPts, bool processed, LONG paramRev,
                               int colorMatrix, bool fullRange, int transferFunc) {
    if (!g_prevOn || w <= 0 || h <= 0 || !pOrig || !pProc) return;
    if (isYuv && !isNv12 && !isP010) return;
    const int ch = (h + 1) / 2;
    const size_t rowStride  = (size_t)dlssnr::StrideOf(w, isP010 ? 2 : 1);
    const size_t yRowBytes  = (size_t)w * (isP010 ? 2u : 1u);
    const size_t uvRowBytes = (size_t)((w + 1) / 2) * (isP010 ? 4u : 2u);
    const size_t yuvNeed    = rowStride * (size_t)(h + ch);
    const size_t bgrNeed    = (size_t)w * 3 * (size_t)h;
    EnterCriticalSection(&g_prevCs);
    if (g_prevFrozen && g_prevCount > 0 && !g_prevPlayerPaused) { LeaveCriticalSection(&g_prevCs); return; }
    int newLimit = DlssNrPreviewRingCapFor(w, h);
    if (isP010 && newLimit > 6) newLimit = (newLimit + 1) / 2;
    if (g_prevW != w || g_prevH != h || g_prevRingLimit != newLimit) {
        g_prevW = w; g_prevH = h; g_prevRingLimit = newLimit;
        g_prevHead = g_prevCount = 0; g_prevViewOffset = g_prevViewSlot = -1;
        for (int i = 0; i < kPrevRingMax; ++i) g_prevRing[i].valid = false;
    }
    DlssNrPreviewSlot& sl = g_prevRing[g_prevHead];
    sl.valid = sl.hasNv12 = false; sl.isP010 = isP010;
    if (isNv12 || isP010) {
        if (sl.nv12Cap < yuvNeed) {
            BYTE* no = (BYTE*)realloc(sl.origNv12, yuvNeed), * np = (BYTE*)realloc(sl.procNv12, yuvNeed);
            if (no) sl.origNv12 = no; if (np) sl.procNv12 = np;
            if (!no || !np) { LeaveCriticalSection(&g_prevCs); return; }
            sl.nv12Cap = yuvNeed;
        }
        for (int y = 0; y < h; ++y) {
            memcpy(sl.origNv12 + (size_t)y * rowStride, pOrig + (size_t)y * inStride,  yRowBytes);
            memcpy(sl.procNv12 + (size_t)y * rowStride, pProc + (size_t)y * outStride, yRowBytes);
        }
        const BYTE* oUv = pOrig + (size_t)inStride * h, * pUv = pProc + (size_t)outStride * h;
        BYTE* dOUv = sl.origNv12 + rowStride * h, * dPUv = sl.procNv12 + rowStride * h;
        for (int y = 0; y < ch; ++y) {
            memcpy(dOUv + (size_t)y * rowStride, oUv + (size_t)y * inStride,  uvRowBytes);
            memcpy(dPUv + (size_t)y * rowStride, pUv + (size_t)y * outStride, uvRowBytes);
        }
        sl.hasNv12 = true;
    } else {
        if (sl.bgrCap < bgrNeed) {
            BYTE* no = (BYTE*)realloc(sl.origBgr, bgrNeed), * np = (BYTE*)realloc(sl.procBgr, bgrNeed);
            if (no) sl.origBgr = no; if (np) sl.procBgr = np;
            if (!no || !np) { LeaveCriticalSection(&g_prevCs); return; }
            sl.bgrCap = bgrNeed;
        }
        auto toBgr = [&](const BYTE* src, int st, BYTE* dst) {
            const int packed = w * 3;
            for (int y = 0; y < h; ++y) {
                if (bpp == 3) memcpy(dst + (size_t)y * packed, src + (size_t)y * st, packed);
                else {
                    const BYTE* s = src + (size_t)y * st; BYTE* d = dst + (size_t)y * packed;
                    for (int x = 0; x < w; ++x) { d[x*3] = s[x*4]; d[x*3+1] = s[x*4+1]; d[x*3+2] = s[x*4+2]; }
                }
            }
        };
        toBgr(pOrig, inStride, sl.origBgr); toBgr(pProc, outStride, sl.procBgr);
    }
    sl.w = w; sl.h = h; sl.frameId = ++g_prevFrameSeq; sl.pts100ns = pts100ns; sl.hasPts = hasPts;
    sl.processed = processed; sl.reInferred = false; sl.paramRev = paramRev;
    sl.colorMatrix = colorMatrix; sl.fullRange = fullRange; sl.transferFunc = transferFunc; sl.valid = true;
    g_prevHead = (g_prevHead + 1) % g_prevRingLimit;
    if (g_prevCount < g_prevRingLimit) ++g_prevCount;
    if (g_prevFrozen && g_prevPlayerPaused) g_prevViewOffset = g_prevCount - 1;
    LeaveCriticalSection(&g_prevCs);
    DlssNrPreviewTouch();
}
static void FreeMediaType(AM_MEDIA_TYPE& mt) {
    if (mt.cbFormat && mt.pbFormat) CoTaskMemFree(mt.pbFormat);
    if (mt.pUnk) mt.pUnk->Release();
    mt.cbFormat = 0; mt.pbFormat = nullptr; mt.pUnk = nullptr;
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
static void MakeVideoType(AM_MEDIA_TYPE& mt, const AM_MEDIA_TYPE* ref, int w, int h, int bpp, bool wantV2 = false) {
    ZeroMemory(&mt, sizeof(mt));
    if (!dlssnr::IsValidVideoGeometry(w, h)) return;
    const int ah = h < 0 ? -h : h;
    mt.majortype = MEDIATYPE_Video;
    mt.subtype = (bpp == 2) ? MEDIASUBTYPE_P010_G : (bpp == 0 ? MEDIASUBTYPE_NV12 : (bpp == 4 ? MEDIASUBTYPE_RGB32 : MEDIASUBTYPE_RGB24));
    mt.bFixedSizeSamples = TRUE;
    mt.lSampleSize = (bpp == 2) ? (ULONG)dlssnr::YuvPlaneBufferBytes(w, ah, true)
                   : (bpp == 0) ? (ULONG)dlssnr::YuvPlaneBufferBytes(w, ah, false)
                                : (ULONG)(dlssnr::StrideOf(w, bpp) * ah);
    const bool useV2 = wantV2 || (ref && ref->formattype == FORMAT_VideoInfo2 && IsVideoInfoFormat(ref));
    mt.formattype = useV2 ? FORMAT_VideoInfo2 : FORMAT_VideoInfo;
    mt.cbFormat   = useV2 ? sizeof(VIDEOINFOHEADER2) : sizeof(VIDEOINFOHEADER);
    mt.pbFormat   = (BYTE*)CoTaskMemAlloc(mt.cbFormat);
    if (!mt.pbFormat) { mt.cbFormat = 0; return; }
    ZeroMemory(mt.pbFormat, mt.cbFormat);
    if (ref && IsVideoInfoFormat(ref) && ref->formattype == mt.formattype && ref->cbFormat >= mt.cbFormat)
        memcpy(mt.pbFormat, ref->pbFormat, mt.cbFormat);
    BITMAPINFOHEADER* bmi = BitmapHeaderOf(&mt);
    bmi->biSize = sizeof(BITMAPINFOHEADER); bmi->biWidth = w;
    bmi->biHeight = (bpp >= 3 && ref && BitmapHeaderOf(ref) && BitmapHeaderOf(ref)->biHeight < 0) ? -ah : ah;
    bmi->biPlanes = 1;
    bmi->biBitCount    = (bpp == 2) ? 24 : (bpp == 0 ? 12 : (WORD)(bpp * 8));
    bmi->biCompression = (bpp == 2) ? MAKEFOURCC('P','0','1','0') : (bpp == 0 ? MAKEFOURCC('N','V','1','2') : BI_RGB);
    bmi->biSizeImage   = mt.lSampleSize;
}
static const char* SubtypeName(const AM_MEDIA_TYPE* p) {
    if (!p) return "none";
    if (p->subtype == MEDIASUBTYPE_RGB24)  return "RGB24";
    if (p->subtype == MEDIASUBTYPE_RGB32)  return "RGB32";
    if (p->subtype == MEDIASUBTYPE_NV12)   return "NV12";
    if (p->subtype == MEDIASUBTYPE_P010_G) return "P010";
    if (p->subtype == MEDIASUBTYPE_YV12)   return "YV12";
    if (p->subtype == MEDIASUBTYPE_IYUV)   return "IYUV";
    if (p->subtype == MEDIASUBTYPE_I420_G) return "I420";
    return "other";
}
static std::string DescribeType(const AM_MEDIA_TYPE* p) {
    if (!p) return "none";
    char buf[160];
    const BITMAPINFOHEADER* b = BitmapHeaderOf(p);
    const char* fmt = (p->formattype == FORMAT_VideoInfo) ? "VINFO" : (p->formattype == FORMAT_VideoInfo2 ? "VINFO2" : "OTHER");
    if (b) _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s %dx%d bpp=%d %s", SubtypeName(p), b->biWidth, b->biHeight, b->biBitCount, fmt);
    else   _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s (no bmi) %s", SubtypeName(p), fmt);
    return std::string(buf);
}
// ---------------------------------------------------------------------------
// IEnumMediaTypes (overflow-safe Skip, uninitialized-slot-safe Next)
// ---------------------------------------------------------------------------
struct MtSpec { int bpp; bool v2; };
static const MtSpec kPubTypes[] = { {2,true},{2,false},{0,true},{0,false},{3,false},{3,true},{4,false},{4,true} };
static const int kPubTypeCount = (int)(sizeof(kPubTypes) / sizeof(kPubTypes[0]));
class CEnumMediaTypes : public IEnumMediaTypes {
public:
    CEnumMediaTypes(const AM_MEDIA_TYPE* ref, int w, int h) : m_ref(1), m_pos(0), m_count(0) {
        for (auto& t : m_types) ZeroMemory(&t, sizeof(t));
        if (ref && IsSupportedType(ref) && w > 0 && h > 0 && SUCCEEDED(CopyMediaType(m_types[m_count], ref))) ++m_count;
        for (int i = 0; i < kPubTypeCount && m_count < kPubTypeCount + 1; ++i) {
            AM_MEDIA_TYPE cand{}; MakeVideoType(cand, ref, w, h, kPubTypes[i].bpp, kPubTypes[i].v2);
            if (!cand.pbFormat) continue;
            if (m_count > 0 && cand.subtype == m_types[0].subtype && cand.formattype == m_types[0].formattype) { FreeMediaType(cand); continue; }
            m_types[m_count++] = cand;
        }
    }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumMediaTypes) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef()  { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG r = InterlockedDecrement(&m_ref); if (r == 0) delete this; return r; }
    STDMETHODIMP Next(ULONG c, AM_MEDIA_TYPE** pp, ULONG* fetched) {
        if (!pp) return E_POINTER;
        ULONG n = 0;
        while (n < c && m_pos < (ULONG)m_count) {
            auto* p = (AM_MEDIA_TYPE*)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
            if (!p) break;
            if (FAILED(CopyMediaType(*p, &m_types[m_pos]))) { CoTaskMemFree(p); break; }
            pp[n++] = p; ++m_pos;
        }
        if (fetched) *fetched = n;
        return (n == c) ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG c) {
        // Overflow-safe: never wraps uint32 m_pos back to 0!
        const ULONG rem = (m_pos <= (ULONG)m_count) ? ((ULONG)m_count - m_pos) : 0;
        if (c > rem) { m_pos = (ULONG)m_count; return S_FALSE; }
        m_pos += c; return S_OK;
    }
    STDMETHODIMP Reset() { m_pos = 0; return S_OK; }
    STDMETHODIMP Clone(IEnumMediaTypes** pp) {
        if (!pp) return E_POINTER;
        auto* p = new CEnumMediaTypes();
        p->m_pos = m_pos; p->m_count = m_count;
        for (int i = 0; i < m_count; ++i) CopyMediaType(p->m_types[i], &m_types[i]);
        *pp = p; return S_OK;
    }
private:
    CEnumMediaTypes() : m_ref(1), m_pos(0), m_count(0) { for (auto& t : m_types) ZeroMemory(&t, sizeof(t)); }
    ~CEnumMediaTypes() { for (auto& t : m_types) FreeMediaType(t); }
    LONG m_ref; ULONG m_pos; int m_count; AM_MEDIA_TYPE m_types[kPubTypeCount + 1];
};
class CDlssNrFilter; class CInputPin; class COutputPin;
static LONG g_lockCount = 0;
// ---------------------------------------------------------------------------
// Pins
// ---------------------------------------------------------------------------
class CPinBase : public IPin {
public:
    CPinBase(CDlssNrFilter* f, LPCWSTR name, PIN_DIRECTION dir)
        : m_ref(1), m_pFilter(f), m_pConnected(nullptr), m_dir(dir), m_mtValid(false) {
        wcsncpy_s(m_name, _countof(m_name), name, _TRUNCATE); ZeroMemory(&m_mt, sizeof(m_mt));
    }
    virtual ~CPinBase() { DisconnectInternal(); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPin) { LogProbeOnce(m_name, riid, true); *ppv = static_cast<IPin*>(this); AddRef(); return S_OK; }
        LogProbeOnce(m_name, riid, false); *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef()  { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG r = InterlockedDecrement(&m_ref); if (r == 0) delete this; return r; }
    STDMETHODIMP Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) {
        if (!pReceivePin) return E_POINTER;
        if (m_pConnected) return VFW_E_ALREADY_CONNECTED;
        AM_MEDIA_TYPE mt{};
        if (pmt) {
            if (!IsSupportedType(pmt)) return VFW_E_TYPE_NOT_ACCEPTED;
            if (FAILED(CopyMediaType(mt, pmt))) return E_OUTOFMEMORY;
        } else {
            AM_MEDIA_TYPE peer{}; int w = 0, h = 0;
            if (pReceivePin->ConnectionMediaType(&peer) == S_OK) {
                if (const auto* b = BitmapHeaderOf(&peer)) { w = b->biWidth; h = b->biHeight < 0 ? -b->biHeight : b->biHeight; }
            }
            FreeMediaType(peer);
            if (!dlssnr::IsValidVideoGeometry(w, h)) return VFW_E_TYPE_NOT_ACCEPTED;
            MakeVideoType(mt, nullptr, w, h, 3);
            if (!mt.pbFormat) return E_OUTOFMEMORY;
        }
        HRESULT hr = pReceivePin->ReceiveConnection(static_cast<IPin*>(this), &mt);
        if (FAILED(hr)) { FreeMediaType(mt); return hr; }
        m_pConnected = pReceivePin; m_pConnected->AddRef();
        FreeMediaType(m_mt); CopyMediaType(m_mt, &mt); m_mtValid = true; FreeMediaType(mt);
        OnConnected(); return S_OK;
    }
    STDMETHODIMP ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt) {
        if (!pConnector || !pmt) return E_POINTER;
        if (!IsSupportedType(pmt)) return VFW_E_TYPE_NOT_ACCEPTED;
        if (m_pConnected && m_pConnected != pConnector) return VFW_E_ALREADY_CONNECTED;
        if (!m_pConnected) { m_pConnected = pConnector; m_pConnected->AddRef(); }
        FreeMediaType(m_mt);
        if (FAILED(CopyMediaType(m_mt, pmt))) { m_mtValid = false; return E_OUTOFMEMORY; }
        m_mtValid = true; OnConnected(); return S_OK;
    }
    bool UpdateMediaType(const AM_MEDIA_TYPE* pmt) {
        if (!pmt || !IsSupportedType(pmt)) return false;
        FreeMediaType(m_mt);
        if (FAILED(CopyMediaType(m_mt, pmt))) { m_mtValid = false; return false; }
        m_mtValid = true; return true;
    }
    void DisconnectInternal() { if (m_pConnected) { m_pConnected->Release(); m_pConnected = nullptr; } FreeMediaType(m_mt); m_mtValid = false; OnDisconnected(); }
    STDMETHODIMP Disconnect() { DisconnectInternal(); return S_OK; }
    STDMETHODIMP ConnectedTo(IPin** pp) { if (!pp) return E_POINTER; if (!m_pConnected) { *pp = nullptr; return VFW_E_NOT_CONNECTED; } *pp = m_pConnected; m_pConnected->AddRef(); return S_OK; }
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* pmt) { if (!pmt) return E_POINTER; if (!m_mtValid) { ZeroMemory(pmt, sizeof(*pmt)); return VFW_E_NOT_CONNECTED; } return CopyMediaType(*pmt, &m_mt); }
    STDMETHODIMP QueryPinInfo(PIN_INFO* pInfo) {
        if (!pInfo) return E_POINTER;
        pInfo->pFilter = (IBaseFilter*)m_pFilter; if (pInfo->pFilter) pInfo->pFilter->AddRef();
        pInfo->dir = m_dir; wcsncpy_s(pInfo->achName, _countof(pInfo->achName), m_name, _TRUNCATE); return S_OK;
    }
    STDMETHODIMP QueryDirection(PIN_DIRECTION* p) { if (!p) return E_POINTER; *p = m_dir; return S_OK; }
    STDMETHODIMP QueryId(LPWSTR* Id) {
        if (!Id) return E_POINTER;
        size_t n = (wcslen(m_name) + 1) * sizeof(wchar_t);
        *Id = (LPWSTR)CoTaskMemAlloc(n); if (!*Id) return E_OUTOFMEMORY;
        memcpy(*Id, m_name, n); return S_OK;
    }
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* pmt) { return IsSupportedType(pmt) ? S_OK : S_FALSE; }
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG* n) { if (n) *n = 0; return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() { return OnEndOfStream(); }
    STDMETHODIMP BeginFlush()  { return OnBeginFlush(); }
    STDMETHODIMP EndFlush()    { return OnEndFlush(); }
    STDMETHODIMP NewSegment(REFERENCE_TIME s, REFERENCE_TIME e, double r) { return OnNewSegment(s, e, r); }
    virtual void    OnConnected() {}
    virtual void    OnDisconnected() {}
    virtual HRESULT OnEndOfStream() { return S_OK; }
    virtual HRESULT OnBeginFlush()  { return S_OK; }
    virtual HRESULT OnEndFlush()    { return S_OK; }
    virtual HRESULT OnNewSegment(REFERENCE_TIME, REFERENCE_TIME, double) { return S_OK; }
    virtual const AM_MEDIA_TYPE* MediaType() const { return m_mtValid ? &m_mt : nullptr; }
    IPin* Connected() const { return m_pConnected; }
    void  Orphan()          { m_pFilter = nullptr; }
protected:
    LONG m_ref; CDlssNrFilter* m_pFilter; IPin* m_pConnected; PIN_DIRECTION m_dir;
    AM_MEDIA_TYPE m_mt; bool m_mtValid; wchar_t m_name[128];
};
// Forwarding IMemInputPin that delegates IUnknown to its owning CInputPin:
// satisfies COM identity/symmetry (IPin <-> IMemInputPin) and prevents UAF / member-delete!
class CInputMemInputPin : public IMemInputPin {
public:
    explicit CInputMemInputPin(CInputPin* owner) : m_owner(owner) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();
    STDMETHODIMP GetAllocator(IMemAllocator** pp) { if (!pp) return E_POINTER; *pp = nullptr; return VFW_E_NOT_CONNECTED; }
    STDMETHODIMP NotifyAllocator(IMemAllocator* a, BOOL);
    STDMETHODIMP GetAllocatorRequirements(ALLOCATOR_PROPERTIES*) { return E_NOTIMPL; }
    STDMETHODIMP Receive(IMediaSample* pSample);
    STDMETHODIMP ReceiveMultiple(IMediaSample** pSamples, long n, long* nProcessed);
    STDMETHODIMP ReceiveCanBlock() { return S_OK; }
private:
    CInputPin* m_owner;
};
class CInputPin : public CPinBase {
public:
    explicit CInputPin(CDlssNrFilter* f) : CPinBase(f, L"Input", PINDIR_INPUT), m_memIn(this) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IMemInputPin) { LogProbeOnce(m_name, riid, true); *ppv = &m_memIn; AddRef(); return S_OK; }
        return CPinBase::QueryInterface(riid, ppv);
    }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes** pp) override {
        if (!pp) return E_POINTER;
        int w = 0, h = 0; Geometry(&w, &h);
        *pp = new CEnumMediaTypes(MediaType(), w, h);
        return *pp ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT DoReceive(IMediaSample* pSample);
    void Geometry(int* w, int* h) const {
        const auto* b = MediaType() ? BitmapHeaderOf(MediaType()) : nullptr;
        if (b) { *w = b->biWidth; *h = b->biHeight < 0 ? -b->biHeight : b->biHeight; } else { *w = *h = 0; }
    }
    void SetAllocator(IMemAllocator* a) { if (m_pAlloc) m_pAlloc->Release(); m_pAlloc = a; if (m_pAlloc) m_pAlloc->AddRef(); }
    void    OnConnected() override;
    void    OnDisconnected() override;
    HRESULT OnEndOfStream() override;
    HRESULT OnBeginFlush() override;
    HRESULT OnEndFlush() override;
    HRESULT OnNewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override;
private:
    CInputMemInputPin m_memIn;
    IMemAllocator*    m_pAlloc = nullptr;
};
STDMETHODIMP CInputMemInputPin::QueryInterface(REFIID riid, void** ppv) { return m_owner->QueryInterface(riid, ppv); }
STDMETHODIMP_(ULONG) CInputMemInputPin::AddRef()  { return m_owner->AddRef(); }
STDMETHODIMP_(ULONG) CInputMemInputPin::Release() { return m_owner->Release(); }
STDMETHODIMP CInputMemInputPin::NotifyAllocator(IMemAllocator* a, BOOL) { m_owner->SetAllocator(a); return S_OK; }
STDMETHODIMP CInputMemInputPin::Receive(IMediaSample* p) { return m_owner->DoReceive(p); }
STDMETHODIMP CInputMemInputPin::ReceiveMultiple(IMediaSample** ps, long n, long* done) {
    if (!ps || !done) return E_POINTER;
    HRESULT hr = S_OK; long i = 0;
    for (; i < n; ++i) { hr = m_owner->DoReceive(ps[i]); if (FAILED(hr)) break; }
    *done = i; return hr;
}
class COutputPin : public CPinBase {
public:
    explicit COutputPin(CDlssNrFilter* f) : CPinBase(f, L"Output", PINDIR_OUTPUT) {}
    ~COutputPin() override { OnDisconnected(); }
    void OnDisconnected() override {
        if (m_pSink)  { m_pSink->Release();  m_pSink  = nullptr; }
        if (m_pAlloc) { m_pAlloc->Release(); m_pAlloc = nullptr; }
        m_allocBufs = 0; m_outStridePx = 0;
    }
    const AM_MEDIA_TYPE* MediaType() const override;
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* pmt) override {
        if (!pmt) return E_POINTER;
        const auto* mt = MediaType();
        if (!mt) { ZeroMemory(pmt, sizeof(*pmt)); return VFW_E_NOT_CONNECTED; }
        return CopyMediaType(*pmt, mt);
    }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes** pp) override {
        if (!pp) return E_POINTER;
        int w = 0, h = 0; Geometry(&w, &h);
        *pp = new CEnumMediaTypes(MediaType(), w, h);
        return *pp ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) override {
        const auto* mine = MediaType();
        if (!mine) return VFW_E_NOT_CONNECTED;
        if (pmt && !SameShape(pmt, mine)) return VFW_E_TYPE_NOT_ACCEPTED;
        m_outStridePx = 0;
        HRESULT hr = CPinBase::Connect(pReceivePin, pmt ? pmt : mine);
        if (hr == VFW_E_TYPE_NOT_ACCEPTED && !pmt && mine->formattype == FORMAT_VideoInfo2) {
            // Fallback for legacy renderers (VMR7/Overlay) that reject VIDEOINFOHEADER2.
            int w = 0, h = 0; Geometry(&w, &h);
            const int bppCode = IsP010Type(mine) ? 2 : (IsNv12Type(mine) ? 0 : BytesPerPixel(mine));
            AM_MEDIA_TYPE v1{}; MakeVideoType(v1, nullptr, w, h, bppCode, false);
            if (v1.pbFormat) { hr = CPinBase::Connect(pReceivePin, &v1); FreeMediaType(v1); }
        }
        if (SUCCEEDED(hr)) {
            hr = DecideAllocator(pReceivePin);
            if (FAILED(hr)) { pReceivePin->Disconnect(); DisconnectInternal(); }
        }
        LogRaw("output: Connect(%s) -> 0x%08X (allocBufs=%d)", DescribeType(mine).c_str(), (unsigned)hr, m_allocBufs);
        return hr;
    }
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* pmt) override {
        const auto* mine = MediaType();
        return (mine && SameShape(pmt, mine)) ? S_OK : S_FALSE;
    }
    STDMETHODIMP EndOfStream() override { return m_pConnected ? m_pConnected->EndOfStream() : S_OK; }
    STDMETHODIMP BeginFlush()  override { return m_pConnected ? m_pConnected->BeginFlush()  : S_OK; }
    STDMETHODIMP EndFlush()    override { return m_pConnected ? m_pConnected->EndFlush()    : S_OK; }
    STDMETHODIMP NewSegment(REFERENCE_TIME s, REFERENCE_TIME e, double r) override { return m_pConnected ? m_pConnected->NewSegment(s, e, r) : S_OK; }
    IMemAllocator* Allocator() { return m_pAlloc; }
    IMemInputPin*  Sink() const { return m_pSink; }
    int            AllocBuffers() const { return m_allocBufs; }
    int            OutStridePx() const  { return m_outStridePx; }
    void           SetOutStridePx(int px) { m_outStridePx = px; }
    void Geometry(int* w, int* h) const {
        const auto* b = MediaType() ? BitmapHeaderOf(MediaType()) : nullptr;
        if (b) { *w = b->biWidth; *h = b->biHeight < 0 ? -b->biHeight : b->biHeight; } else { *w = *h = 0; }
    }
private:
    static void SrcRectDims(const AM_MEDIA_TYPE* mt, int* rcW, int* rcH) {
        *rcW = *rcH = 0;
        if (!mt || !mt->pbFormat) return;
        const RECT* r = nullptr;
        if (mt->formattype == FORMAT_VideoInfo  && mt->cbFormat >= sizeof(VIDEOINFOHEADER))  r = &((const VIDEOINFOHEADER*)mt->pbFormat)->rcSource;
        if (mt->formattype == FORMAT_VideoInfo2 && mt->cbFormat >= sizeof(VIDEOINFOHEADER2)) r = &((const VIDEOINFOHEADER2*)mt->pbFormat)->rcSource;
        if (r && r->right > r->left && r->bottom > r->top) { *rcW = r->right - r->left; *rcH = r->bottom - r->top; }
    }
    static bool SameShape(const AM_MEDIA_TYPE* a, const AM_MEDIA_TYPE* b) {
        if (!IsSupportedType(a) || a->subtype != b->subtype) return false;
        const auto* ba = BitmapHeaderOf(a), * bb = BitmapHeaderOf(b);
        if (!ba || !bb) return false;
        int rcW = 0, rcH = 0; SrcRectDims(a, &rcW, &rcH);
        return dlssnr::MatchOutputShape(bb->biWidth, bb->biHeight, IsYuvType(b), ba->biWidth, ba->biHeight, rcW, rcH);
    }
    HRESULT TryConfigureAlloc(IMemInputPin* pIn, IMemAllocator* pAlloc, long need, const ALLOCATOR_PROPERTIES& downProp,
                              bool isDown, int* outBufs) {
        const int want[] = { downProp.cBuffers > 6 ? (int)downProp.cBuffers : 6, 4, 2, 1 };
        ALLOCATOR_PROPERTIES act{};
        HRESULT hr = E_FAIL;
        for (int cb : want) {
            ALLOCATOR_PROPERTIES req{ cb, downProp.cbBuffer > need ? downProp.cbBuffer : need,
                                      downProp.cbAlign > 1 ? downProp.cbAlign : 1, downProp.cbPrefix };
            hr = pAlloc->SetProperties(&req, &act);
            if (SUCCEEDED(hr) && act.cBuffers > 0 && act.cbBuffer >= need) break;
            if (!isDown) break;
        }
        if (FAILED(hr) || act.cBuffers <= 0) return FAILED(hr) ? hr : E_FAIL;
        hr = pIn->NotifyAllocator(pAlloc, FALSE);
        if (FAILED(hr)) return hr;
        hr = pAlloc->Commit();
        if (FAILED(hr)) return hr;
        *outBufs = (int)act.cBuffers;
        return S_OK;
    }
    HRESULT DecideAllocator(IPin* pDown) {
        IMemInputPin* pIn = nullptr;
        HRESULT hr = pDown->QueryInterface(IID_IMemInputPin, (void**)&pIn);
        if (FAILED(hr)) return hr;
        int w = 0, h = 0; Geometry(&w, &h);
        if (!dlssnr::IsValidVideoGeometry(w, h)) { pIn->Release(); return VFW_E_INVALIDMEDIATYPE; }
        const long need = SampleSizeOf(MediaType(), w, h);
        ALLOCATOR_PROPERTIES downProp{}; pIn->GetAllocatorRequirements(&downProp);
        IMemAllocator* pAlloc = nullptr; int bufs = 0;
        // Try downstream renderer allocator FIRST (required by EVR / VMR9 / VMR7 / Built-in D3D11).
        if (SUCCEEDED(pIn->GetAllocator(&pAlloc)) && pAlloc) {
            hr = TryConfigureAlloc(pIn, pAlloc, need, downProp, true, &bufs);
            if (FAILED(hr)) { pAlloc->Release(); pAlloc = nullptr; }
        }
        if (!pAlloc) {
            hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER, IID_IMemAllocator, (void**)&pAlloc);
            if (SUCCEEDED(hr) && pAlloc) {
                hr = TryConfigureAlloc(pIn, pAlloc, need, downProp, false, &bufs);
                if (FAILED(hr)) { pAlloc->Release(); pAlloc = nullptr; }
            }
        }
        if (SUCCEEDED(hr) && pAlloc) {
            if (m_pAlloc) m_pAlloc->Release(); m_pAlloc = pAlloc; m_allocBufs = bufs;
            if (m_pSink)  m_pSink->Release();  m_pSink  = pIn;    m_pSink->AddRef();
        }
        pIn->Release(); return hr;
    }
    IMemAllocator* m_pAlloc = nullptr;
    IMemInputPin*  m_pSink  = nullptr;
    int            m_allocBufs   = 0;
    int            m_outStridePx = 0;
};
// ---------------------------------------------------------------------------
// CDlssNrFilter (with 2-slot asynchronous GPU delivery pipeline)
// ---------------------------------------------------------------------------
class CDlssNrFilter : public IBaseFilter, public ISpecifyPropertyPages {
public:
    CDlssNrFilter() : m_engine(Engine::Instance()) {
        m_engine.NewSession();
        InitializeCriticalSection(&m_streamCs);
        DlssNrAddRefreshSink(&CDlssNrFilter::RefreshThunk, this);
        DlssNrAddGraphSink(&CDlssNrFilter::GraphActionThunk, this);
        m_in  = new CInputPin(this);
        m_out = new COutputPin(this);
        m_cfg = ReadConfig();
        m_engine.SeedOptionsOnce(m_cfg);
        if (g_shared) m_lastSeq = g_shared->reqSeq;
        m_compThread  = CreateThread(nullptr, 0, &CDlssNrFilter::CompleteThreadProc, this, 0, nullptr);
        m_delivThread = CreateThread(nullptr, 0, &CDlssNrFilter::DeliverThreadProc,  this, 0, nullptr);
        if (m_compThread)  SetThreadPriority(m_compThread,  THREAD_PRIORITY_ABOVE_NORMAL);
        if (m_delivThread) SetThreadPriority(m_delivThread, THREAD_PRIORITY_ABOVE_NORMAL);
        LogRaw("filter: created; enabled=%d layers=%d drop=%d procscale=%d%% (on=%d)",
               m_cfg.enabled ? 1 : 0, m_engine.OptLayerCount(), m_engine.OptDropFrames() ? 1 : 0,
               m_engine.OptProcScale(), m_engine.OptProcEnabled() ? 1 : 0);
    }
    virtual ~CDlssNrFilter() {
        m_shutdown = true;
        m_flushing = true;
        DlssNrRemoveRefreshSink(&CDlssNrFilter::RefreshThunk, this);
        DlssNrRemoveGraphSink(&CDlssNrFilter::GraphActionThunk, this);
        StopPipeThreads();
        DeleteCriticalSection(&m_streamCs);
        if (m_in)  { m_in->Orphan();  m_in->DisconnectInternal();  m_in->Release(); }
        if (m_out) { m_out->Orphan(); m_out->DisconnectInternal(); m_out->Release(); }
        if (m_pClock) m_pClock->Release();
        FreeMediaType(m_lastType);
        free(m_prevWork);
        if (m_trayHooked) { m_trayHooked = false; DlssNrTray::Instance().FilterRemoved(); }
    }
    CInputPin*  Input()  { return m_in; }
    COutputPin* Output() { return m_out; }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IBaseFilter) { *ppv = static_cast<IBaseFilter*>(this); AddRef(); return S_OK; }
        if (riid == IID_IMediaFilter)          { *ppv = static_cast<IMediaFilter*>(this); AddRef(); return S_OK; }
        if (riid == IID_IPersist)              { *ppv = static_cast<IPersist*>(this); AddRef(); return S_OK; }
        if (riid == IID_ISpecifyPropertyPages) { *ppv = static_cast<ISpecifyPropertyPages*>(this); AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef()  { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG r = InterlockedDecrement(&m_ref); if (r == 0) delete this; return r; }
    STDMETHODIMP GetClassID(CLSID* p) { if (!p) return E_POINTER; *p = CLSID_DlssNrFilter; return S_OK; }
    STDMETHODIMP GetPages(CAUUID* p) {
        if (!p) return E_POINTER;
        p->pElems = (GUID*)CoTaskMemAlloc(sizeof(GUID));
        if (!p->pElems) { p->cElems = 0; return E_OUTOFMEMORY; }
        p->cElems = 1; p->pElems[0] = CLSID_DlssNrPage; return S_OK;
    }
    STDMETHODIMP Stop() {
        m_state = State_Stopped; g_prevPlayerPaused = false;
        m_flushing = true; m_needReset = true;
        if (m_out) {
            if (m_out->Allocator()) m_out->Allocator()->Decommit(); // unblock any GetBuffer()
            m_out->BeginFlush();                                    // unblock DeliveryThread in pSink->Receive()
        }
        DrainAll(true);
        if (m_out) m_out->EndFlush();
        m_engine.SetFrameIntervalMs(0.0);
        m_drop.ForgetAnchor();
        LogRaw("filter: Stop");
        return S_OK;
    }
    STDMETHODIMP Pause() {
        // DirectShow contract: downstream renderer is paused BEFORE us and may
        // legitimately block DeliveryThread inside pSink->Receive(). NEVER wait
        // on DeliveryThread here (that deadlocks the player UI thread!).
        if (m_state == State_Stopped && m_out && m_out->Allocator()) m_out->Allocator()->Commit();
        m_state = State_Paused; g_prevPlayerPaused = true;
        m_flushing = false;
        m_drop.ForgetAnchor();
        int w = 0, h = 0; if (m_in) m_in->Geometry(&w, &h);
        const bool isP010 = m_in && IsP010Type(m_in->MediaType());
        if (w > 0 && h > 0 && !(m_engine.Ready() && m_engine.Width() == w && m_engine.Height() == h &&
                                m_engine.Scale() == m_engine.ProcScalePct() && m_engine.Is10Bit() == isP010)) {
            m_engine.RequestInit(w, h, isP010 ? 1 : 0);
        }
        return S_OK;
    }
    STDMETHODIMP Run(REFERENCE_TIME) {
        if (m_state == State_Stopped && m_out && m_out->Allocator()) m_out->Allocator()->Commit();
        m_state = State_Running; g_prevPlayerPaused = false;
        m_flushing = false; m_needReset = true;
        m_pipeLastHr = S_OK;
        m_drop.ForgetAnchor();
        return S_OK;
    }
    STDMETHODIMP GetState(DWORD, FILTER_STATE* p) { if (!p) return E_POINTER; *p = m_state; return S_OK; }
    STDMETHODIMP SetSyncSource(IReferenceClock* c) { if (m_pClock) m_pClock->Release(); m_pClock = c; if (m_pClock) m_pClock->AddRef(); return S_OK; }
    STDMETHODIMP GetSyncSource(IReferenceClock** p) { if (!p) return E_POINTER; *p = m_pClock; if (m_pClock) m_pClock->AddRef(); return S_OK; }
    STDMETHODIMP EnumPins(IEnumPins** ppEnum);
    STDMETHODIMP FindPin(LPCWSTR id, IPin** pp) {
        if (!id || !pp) return E_POINTER; *pp = nullptr;
        if (_wcsicmp(id, L"Input") == 0)  { *pp = m_in;  m_in->AddRef();  return S_OK; }
        if (_wcsicmp(id, L"Output") == 0) { *pp = m_out; m_out->AddRef(); return S_OK; }
        return VFW_E_NOT_FOUND;
    }
    STDMETHODIMP QueryFilterInfo(FILTER_INFO* p) {
        if (!p) return E_POINTER;
        wcsncpy_s(p->achName, _countof(p->achName), kFilterName, _TRUNCATE);
        p->pGraph = m_pGraph; if (m_pGraph) m_pGraph->AddRef(); return S_OK;
    }
    STDMETHODIMP JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR) {
        if (pGraph && !m_trayHooked)      { m_trayHooked = true;  DlssNrTray::Instance().FilterAdded(); }
        else if (!pGraph && m_trayHooked) { m_trayHooked = false; DlssNrTray::Instance().FilterRemoved(); }
        m_pGraph = pGraph; return S_OK;
    }
    STDMETHODIMP QueryVendorInfo(LPWSTR* p) {
        if (!p) return E_POINTER;
        const wchar_t* v = L"DLSS5Tool"; size_t n = (wcslen(v) + 1) * sizeof(wchar_t);
        *p = (LPWSTR)CoTaskMemAlloc(n); if (!*p) return E_OUTOFMEMORY;
        memcpy(*p, v, n); return S_OK;
    }
    // ---- Panel refresh & graph actions ----
    static void RefreshThunk(void* ctx, bool) { ((CDlssNrFilter*)ctx)->RequestRefresh(); }
    void RequestRefresh() {
        if (m_shutdown || InterlockedCompareExchange(&m_rebuildQueued, 1, 0) != 0) return;
        AddRef();
        if (!TrySubmitThreadpoolCallback(&CDlssNrFilter::PoolRebuild, this, nullptr)) {
            InterlockedExchange(&m_rebuildQueued, 0); RefreshIfNeeded(); Release();
        }
    }
    static VOID CALLBACK PoolRebuild(PTP_CALLBACK_INSTANCE, PVOID ctx) {
        auto* s = (CDlssNrFilter*)ctx; InterlockedExchange(&s->m_rebuildQueued, 0); s->RefreshIfNeeded(); s->Release();
    }
    struct GraphActTask { CDlssNrFilter* self; int action; };
    static void GraphActionThunk(void* ctx, int action) {
        auto* s = (CDlssNrFilter*)ctx;
        if (!s || s->m_shutdown) return;
        if (action == kGraphActReinfer) { s->RequestRefresh(); return; }
        auto* t = new GraphActTask{ s, action }; s->AddRef();
        if (!TrySubmitThreadpoolCallback(&CDlssNrFilter::PoolGraphAct, t, nullptr)) { s->RunGraphAction(action); s->Release(); delete t; }
    }
    static VOID CALLBACK PoolGraphAct(PTP_CALLBACK_INSTANCE, PVOID ctx) {
        auto* t = (GraphActTask*)ctx; t->self->RunGraphAction(t->action); t->self->Release(); delete t;
    }
    void RunGraphAction(int action) {
        if (m_shutdown || !m_pGraph) return;
        if (action == kGraphActTogglePause) {
            IMediaControl* mc = nullptr;
            if (SUCCEEDED(m_pGraph->QueryInterface(IID_IMediaControl, (void**)&mc)) && mc) {
                if (m_state == State_Running) mc->Pause(); else mc->Run();
                mc->Release();
            }
        } else if (action == kGraphActStepOne) {
            IVideoFrameStep* vfs = nullptr;
            if (SUCCEEDED(m_pGraph->QueryInterface(IID_IVideoFrameStep, (void**)&vfs)) && vfs) {
                if (SUCCEEDED(vfs->CanStep(0, nullptr))) vfs->Step(1, nullptr);
                vfs->Release();
            }
        }
    }
    void RefreshIfNeeded() {
        if (m_shutdown || !DlssNrPreviewWant() || !(m_state == State_Paused || DlssNrPreviewFrozen())) return;
        for (int g = 0; g < 4; ++g) {
            const LONG rev = m_engine.ParameterRevision();
            RebuildPreview();
            if (m_engine.ParameterRevision() == rev) break;
        }
    }
    void RebuildPreview() {
        DrainGpuOnly(); // wait for GPU completion only, NEVER wait on paused renderer!
        EnterCriticalSection(&m_streamCs);
        int w = 0, h = 0, slotIdx = -1, stride = 0; uint64_t fid = 0; bool isP010 = false, copied = false; size_t yuvNeed = 0;
        EnterCriticalSection(&g_prevCs);
        slotIdx = DlssNrPreviewSelectedSlotLocked();
        if (slotIdx >= 0) {
            const auto& sl = g_prevRing[slotIdx];
            if (sl.valid && sl.hasNv12 && sl.origNv12 && sl.w > 0 && sl.h > 0) {
                w = sl.w; h = sl.h; isP010 = sl.isP010; fid = sl.frameId;
                stride = dlssnr::StrideOf(w, isP010 ? 2 : 1);
                yuvNeed = dlssnr::YuvPlaneBufferBytes(w, h, isP010);
                if (sl.nv12Cap >= yuvNeed && EnsurePrevWork(yuvNeed * 2)) { memcpy(m_prevWork, sl.origNv12, yuvNeed); copied = true; }
            }
        }
        LeaveCriticalSection(&g_prevCs);
        if (copied) {
            BYTE* in = m_prevWork, * out = m_prevWork + yuvNeed;
            bool ok = !m_engine.OptEnabled()
                ? (memcpy(out, in, yuvNeed), true)
                : m_engine.ProcessYuv(in, stride, in + (size_t)stride * h, stride,
                                      out, stride, out + (size_t)stride * h, stride, w, h, true, isP010);
            if (ok) {
                const LONG rev = m_engine.ParameterRevision();
                EnterCriticalSection(&g_prevCs);
                if (slotIdx >= 0 && slotIdx < kPrevRingMax) {
                    auto& sl = g_prevRing[slotIdx];
                    if (sl.valid && sl.frameId == fid && sl.hasNv12 && sl.procNv12 && sl.nv12Cap >= yuvNeed) {
                        memcpy(sl.procNv12, out, yuvNeed); sl.processed = m_engine.OptEnabled();
                        sl.reInferred = true; sl.paramRev = rev; g_prevViewSeq = -1; DlssNrPreviewTouch();
                    }
                }
                LeaveCriticalSection(&g_prevCs);
            }
        }
        LeaveCriticalSection(&m_streamCs);
    }
    // ---- Streaming hot path (async double-buffered GPU pipeline) ----
    HRESULT DoReceive(IMediaSample* pIn) {
        if (!pIn) return E_POINTER;
        if (m_flushing) return E_ABORT;
        if (m_state == State_Stopped) return S_FALSE;
        if (FAILED(m_pipeLastHr)) return m_pipeLastHr;
        AM_MEDIA_TYPE* pSampleMt = nullptr;
        if (pIn->GetMediaType(&pSampleMt) == S_OK && pSampleMt) {
            if (IsSupportedType(pSampleMt) && m_in->UpdateMediaType(pSampleMt)) {
                DrainGpuOnly();
                if (m_out) m_out->SetOutStridePx(0);
                FreeMediaType(m_lastType); CopyMediaType(m_lastType, pSampleMt);
                m_hasLastType = m_pendingOutMt = true;
                int nw = 0, nh = 0; m_in->Geometry(&nw, &nh);
                int cMat = 0, cTf = 0; bool cFull = false, cExpl = false;
                ExtractColorInfo(pSampleMt, nw, nh, &cMat, &cFull, &cTf, &cExpl);
                m_engine.SetColorSpace(cMat, cFull, cTf, m_engine.HdrPeakNits(), cExpl);
            }
            FreeMediaType(*pSampleMt); CoTaskMemFree(pSampleMt);
        }
        const AM_MEDIA_TYPE* mt = m_in->MediaType();
        if (!mt) return VFW_E_NOT_CONNECTED;
        int w = 0, h = 0; m_in->Geometry(&w, &h);
        if (!dlssnr::IsValidVideoGeometry(w, h)) return E_UNEXPECTED;
        const bool isYuv = IsYuvType(mt), isNv12 = IsNv12Type(mt), isP010 = IsP010Type(mt);
        const int bpp = BytesPerPixel(mt);
        const int stride = dlssnr::StrideOf(w, isP010 ? 2 : (isYuv ? 1 : bpp));
        const size_t need = (size_t)SampleSizeOf(mt, w, h);
        ApplyRequests();
        IMediaSideDataLocal* inSide = nullptr;
        if (SUCCEEDED(pIn->QueryInterface(IID_IMediaSideData_G, (void**)&inSide)) && inSide) {
            const BYTE* sd = nullptr; size_t sz = 0; float peak = 0.0f; bool hasHdr = false;
            if (SUCCEEDED(inSide->GetSideData(IID_MediaSideDataHDRContentLightLevel_G, &sd, &sz)) && sd && sz >= sizeof(MediaSideDataHDRCLLLocal)) {
                auto* cll = (const MediaSideDataHDRCLLLocal*)sd;
                if (cll->MaxCLL >= 200u && cll->MaxCLL <= 10000u) peak = (float)cll->MaxCLL;
                hasHdr = true;
            }
            if (SUCCEEDED(inSide->GetSideData(IID_MediaSideDataHDR_G, &sd, &sz)) && sd && sz >= sizeof(MediaSideDataHDRLocal)) {
                auto* hdr = (const MediaSideDataHDRLocal*)sd;
                if (peak <= 0.0f && hdr->max_display_mastering_luminance >= 200.0 && hdr->max_display_mastering_luminance <= 10000.0)
                    peak = (float)hdr->max_display_mastering_luminance;
                hasHdr = true;
            }
            if (hasHdr) m_engine.UpdateHdrFromSideData(peak > 0.0f ? peak : 1000.0f);
        }
        const double tEnter = NowMsLocal();
        if (ShouldDropLateFrame(pIn, w, h, isNv12 || isP010, isP010)) {
            if (inSide) inSide->Release();
            InterlockedIncrement(&m_droppedLate);
            ++m_profDrops;
            PublishTelemetry(w, h, bpp, false, kReasonNone, true);
            return S_OK;
        }
        BYTE* pSrc = nullptr;
        if (FAILED(pIn->GetPointer(&pSrc)) || !pSrc || pIn->GetSize() < (long)need) {
            if (inSide) inSide->Release();
            return E_UNEXPECTED;
        }
        if (!m_out->Allocator()) { if (inSide) inSide->Release(); return VFW_E_NOT_CONNECTED; }
        IMediaSample* pOut = nullptr;
        HRESULT hr = m_out->Allocator()->GetBuffer(&pOut, nullptr, nullptr, 0);
        if (FAILED(hr) || !pOut) { if (inSide) inSide->Release(); return hr; }
        // Honor downstream renderer dynamic padded-stride media types (EVR / VMR9 / VMR7 / D3D11).
        AM_MEDIA_TYPE* pOutMt = nullptr;
        if (pOut->GetMediaType(&pOutMt) == S_OK && pOutMt) {
            if (const auto* ob = BitmapHeaderOf(pOutMt)) {
                const int ow = abs(ob->biWidth);
                if (ow >= w && ow <= dlssnr::kMaxVideoDim) m_out->SetOutStridePx(ow);
            }
            FreeMediaType(*pOutMt); CoTaskMemFree(pOutMt);
        }
        const int outW = (m_out->OutStridePx() >= w) ? m_out->OutStridePx() : w;
        const int outStride = dlssnr::StrideOf(outW, isP010 ? 2 : (isYuv ? 1 : bpp));
        const size_t outNeed = isYuv ? ((size_t)outStride * (size_t)(h + (h + 1) / 2)) : ((size_t)outStride * (size_t)h);
        BYTE* pDst = nullptr;
        hr = pOut->GetPointer(&pDst);
        if (FAILED(hr) || !pDst || pOut->GetSize() < (long)outNeed) { pOut->Release(); if (inSide) inSide->Release(); return FAILED(hr) ? hr : E_UNEXPECTED; }
        // Prepare sample metadata + inline HDR side-data wrapper.
        REFERENCE_TIME ptsS = 0, ptsE = 0, mS = 0, mE = 0;
        const bool hasPts = SUCCEEDED(pIn->GetTime(&ptsS, &ptsE));
        if (hasPts) pOut->SetTime(&ptsS, &ptsE);
        if (SUCCEEDED(pIn->GetMediaTime(&mS, &mE))) pOut->SetMediaTime(&mS, &mE);
        pOut->SetSyncPoint(pIn->IsSyncPoint() == S_OK);
        pOut->SetPreroll(pIn->IsPreroll() == S_OK);
        pOut->SetDiscontinuity(pIn->IsDiscontinuity() == S_OK);
        pOut->SetActualDataLength((long)outNeed);
        if (m_pendingOutMt && m_hasLastType && outW == w) { pOut->SetMediaType(&m_lastType); m_pendingOutMt = false; }
        IMediaSample* pDeliver = pOut;
        if (inSide) {
            static const GUID kSideGuids[] = {
                IID_MediaSideDataHDR_G, IID_MediaSideDataHDRContentLightLevel_G,
                IID_MediaSideDataHDR10Plus_G, IID_MediaSideDataDOVIRPU_G, IID_MediaSideDataDOVIMetadata_G,
            };
            IMediaSideDataLocal* outSide = nullptr;
            pOut->QueryInterface(IID_IMediaSideData_G, (void**)&outSide);
            for (const GUID& gid : kSideGuids) {
                const BYTE* sd = nullptr; size_t sz = 0;
                if (SUCCEEDED(inSide->GetSideData(gid, &sd, &sz)) && sd && sz > 0) {
                    if (!outSide) {
                        auto* w2 = new CSideDataSample(pOut);
                        outSide = static_cast<IMediaSideDataLocal*>(w2); outSide->AddRef();
                        pDeliver = static_cast<IMediaSample*>(w2);
                    }
                    outSide->SetSideData(gid, sd, sz);
                }
            }
            if (outSide) outSide->Release();
            inSide->Release(); inSide = nullptr;
        }
        IPin* pDown = m_out->Connected();
        if (!pDown || m_flushing) {
            if (pDeliver != pOut) pDeliver->Release();
            pOut->Release();
            return m_flushing ? E_ABORT : VFW_E_NOT_CONNECTED;
        }
        IMemInputPin* pSink = m_out->Sink();
        bool ownedSink = false;
        if (!pSink) { hr = pDown->QueryInterface(IID_IMemInputPin, (void**)&pSink); ownedSink = SUCCEEDED(hr) && pSink; }
        const int safeDeliv = dlssnr::SafeDelivCap(m_out->AllocBuffers(), dlssnr::kPipeSlots, kDelivCap);
        const bool canGpu = m_engine.OptEnabled() && m_engine.Ready() && (isNv12 || isP010) &&
                            m_engine.Width() == w && m_engine.Height() == h && m_engine.Is10Bit() == isP010;
        if (canGpu && safeDeliv > 0 && m_state == State_Running && m_compThread && m_delivThread && pSink) {
            const int slot = m_engine.SubmitYuv(pSrc, stride, pSrc + (size_t)stride * h, stride,
                                                w, h, m_needReset != 0, isP010);
            if (slot >= 0) {
                m_needReset = false;
                if (!ownedSink) pSink->AddRef();
                PipeJob job{};
                job.slot = slot; job.pOut = pOut; job.pDeliver = pDeliver; job.pSink = pSink;
                job.pDst = pDst; job.w = w; job.h = h; job.inStride = stride; job.outStride = outStride; job.bpp = bpp;
                job.isNv12 = isNv12; job.isP010 = isP010; job.isYuv = isYuv;
                job.hasPts = hasPts; job.ptsStart = ptsS;
                job.paramRev = m_engine.ParameterRevision();
                job.colorMatrix = m_engine.ColorMatrix(); job.fullRange = m_engine.ColorFullRange();
                job.transferFunc = m_engine.TransferFunc();
                job.tEnter = tEnter; job.tSubmit = NowMsLocal();
                if (DlssNrPreviewWant()) {
                    job.origCopy = (BYTE*)malloc(need);
                    if (job.origCopy) memcpy(job.origCopy, pSrc, need);
                }
                EnqueueGpuJob(job);
                return S_OK;
            }
        }
        // ---- Synchronous GPU / passthrough path (keeps strict FIFO via DeliveryThread) ----
        DrainGpuOnly();
        int reason = kReasonNone;
        bool done = false;
        EnterCriticalSection(&m_streamCs);
        if (!m_engine.OptEnabled())        { reason = kReasonDisabled; m_needReset = true; SetStatusLocal("disabled"); }
        else if (!m_engine.Ready())        { reason = m_engine.GaveUp() ? kReasonGiveUp : kReasonNotReady; SetStatusLocal(m_engine.GaveUp() ? "engine init FAILED" : "loading model..."); }
        else if (m_engine.Width() != w || m_engine.Height() != h || m_engine.Is10Bit() != isP010) {
            reason = kReasonSizeMismatch; m_engine.RequestInit(w, h, isP010 ? 1 : 0); SetStatusLocal("re-initializing engine...");
        } else if (!isNv12 && !isP010)     { reason = kReasonBpp; SetStatusLocal("input not NV12/P010 - passthrough"); }
        else {
            done = m_engine.ProcessYuv(pSrc, stride, pSrc + (size_t)stride * h, stride,
                                       pDst, outStride, pDst + (size_t)outStride * h, outStride, w, h, m_needReset != 0, isP010);
            if (done) {
                m_needReset = false;
                const double hw = dlssnr::LastGpuMs();
                if (hw > 0.0) m_engine.RecordProcessMs(hw);
            } else { reason = kReasonProcessFail; SetStatusLocal("engine error - passthrough"); }
        }
        if (!done) {
            if (outStride == stride) memcpy(pDst, pSrc, need);
            else {
                const int rows = isYuv ? (h + (h + 1) / 2) : h;
                const size_t rowB = (size_t)(stride < outStride ? stride : outStride);
                for (int y = 0; y < rows; ++y) memcpy(pDst + (size_t)y * outStride, pSrc + (size_t)y * stride, rowB);
            }
        }
        LeaveCriticalSection(&m_streamCs);
        if (m_pClock) { REFERENCE_TIME clk = 0; if (SUCCEEDED(m_pClock->GetTime(&clk))) m_drop.MarkDone(clk); }
        DlssNrPreviewFrame(pSrc, pDst, w, h, bpp, isNv12, isP010, isYuv, stride, outStride, (int64_t)ptsS, hasPts, done,
                           m_engine.ParameterRevision(), m_engine.ColorMatrix(), m_engine.ColorFullRange(), m_engine.TransferFunc());
        PublishTelemetry(w, h, bpp, done, reason);
        if (pSink && !m_flushing && m_delivThread && safeDeliv > 0) {
            if (!ownedSink) pSink->AddRef();
            PipeJob job{};
            job.slot = -1; job.pOut = pOut; job.pDeliver = pDeliver; job.pSink = pSink;
            job.w = w; job.h = h; job.bpp = bpp; job.processed = done; job.reason = reason;
            EnqueueDelivJob(job);
            return S_OK;
        }
        if (pSink && !m_flushing) hr = pSink->Receive(pDeliver);
        if (ownedSink) pSink->Release();
        if (pDeliver != pOut) pDeliver->Release();
        pOut->Release();
        return hr;
    }
    void OnInputConnected() {
        if (m_out) m_out->SetOutStridePx(0);
        if (m_in && m_in->MediaType()) {
            FreeMediaType(m_lastType); CopyMediaType(m_lastType, m_in->MediaType()); m_hasLastType = true;
            int w = 0, h = 0; m_in->Geometry(&w, &h);
            int cMat = 0, cTf = 0; bool cFull = false, cExpl = false;
            ExtractColorInfo(m_in->MediaType(), w, h, &cMat, &cFull, &cTf, &cExpl);
            m_engine.SetColorSpace(cMat, cFull, cTf, 1000.0f, cExpl);
            if (m_out && m_out->Connected()) m_pendingOutMt = true;
        }
    }
    void OnInputDisconnected() { DrainAll(true); m_needReset = true; }
    HRESULT OnInputEndOfStream() { DrainAll(false); return m_out ? m_out->EndOfStream() : S_OK; }
    void OnInputFlush() {
        m_flushing = true; m_needReset = true;
        if (m_out) {
            if (m_out->Allocator()) m_out->Allocator()->Decommit();
            m_out->BeginFlush(); // unblock DeliveryThread in pSink->Receive() first!
        }
        DrainAll(true);
    }
    void OnInputEndFlush() {
        if (m_out && m_out->Allocator() && m_state != State_Stopped) m_out->Allocator()->Commit();
        m_flushing = false; m_needReset = true; m_pipeLastHr = S_OK;
        if (m_out) m_out->EndFlush();
    }
    void OnInputNewSegment(REFERENCE_TIME s, REFERENCE_TIME e, double r) {
        DrainGpuOnly(); m_drop.ForgetAnchor(); if (m_out) m_out->NewSegment(s, e, r);
    }
    const AM_MEDIA_TYPE* LastType() const { return m_hasLastType ? &m_lastType : nullptr; }
private:
    static constexpr int kDelivCap = 4;
    struct PipeJob {
        int slot = -1, reason = 0;
        IMediaSample* pOut = nullptr, * pDeliver = nullptr;
        IMemInputPin* pSink = nullptr;
        BYTE* pDst = nullptr, * origCopy = nullptr;
        int w = 0, h = 0, inStride = 0, outStride = 0, bpp = 0, colorMatrix = 0, transferFunc = 0;
        bool isNv12 = false, isP010 = false, isYuv = false, hasPts = false, fullRange = false, processed = false;
        REFERENCE_TIME ptsStart = 0; LONG paramRev = 0;
        double tEnter = 0.0, tSubmit = 0.0, tCompDone = 0.0, compMs = 0.0, gpuHwMs = 0.0;
    };
    static void ReleaseJob(PipeJob& j) {
        if (j.origCopy) { free(j.origCopy); j.origCopy = nullptr; }
        if (j.pDeliver && j.pDeliver != j.pOut) j.pDeliver->Release();
        if (j.pOut)  j.pOut->Release();
        if (j.pSink) j.pSink->Release();
        j.pDeliver = j.pOut = nullptr; j.pSink = nullptr;
    }
    void EnqueueGpuJob(const PipeJob& j) {
        AcquireSRWLockExclusive(&m_gpuLock);
        while (m_gpuCount >= dlssnr::kPipeSlots && !m_pipeDiscard && !m_pipeQuit)
            SleepConditionVariableSRW(&m_gpuCvSpace, &m_gpuLock, INFINITE, 0);
        if (m_pipeDiscard || m_pipeQuit) {
            ReleaseSRWLockExclusive(&m_gpuLock);
            dlssnr::CompleteFrame(j.slot, nullptr, 0, nullptr, 0);
            PipeJob tmp = j; ReleaseJob(tmp);
            return;
        }
        m_gpuQ[m_gpuTail] = j;
        m_gpuTail = (m_gpuTail + 1) % dlssnr::kPipeSlots;
        ++m_gpuCount;
        ReleaseSRWLockExclusive(&m_gpuLock);
        WakeConditionVariable(&m_gpuCvReady);
    }
    void EnqueueDelivJob(const PipeJob& j) {
        const int cap = dlssnr::SafeDelivCap(m_out ? m_out->AllocBuffers() : kDelivCap + 2, dlssnr::kPipeSlots, kDelivCap);
        const int lim = cap > 0 ? cap : 1;
        AcquireSRWLockExclusive(&m_delivLock);
        while (m_delivCount >= lim && !m_pipeDiscard && !m_pipeQuit)
            SleepConditionVariableSRW(&m_delivCvSpace, &m_delivLock, INFINITE, 0);
        if (m_pipeDiscard || m_pipeQuit) {
            ReleaseSRWLockExclusive(&m_delivLock);
            PipeJob tmp = j; ReleaseJob(tmp);
            return;
        }
        m_delivQ[m_delivTail] = j;
        m_delivTail = (m_delivTail + 1) % kDelivCap;
        ++m_delivCount;
        ReleaseSRWLockExclusive(&m_delivLock);
        WakeConditionVariable(&m_delivCvReady);
    }
    // Wait ONLY for in-flight GPU work to finish (NEVER blocks on paused renderer!).
    void DrainGpuOnly() {
        if (!m_compThread) return;
        AcquireSRWLockExclusive(&m_gpuLock);
        while (m_gpuCount > 0 || m_compBusy) SleepConditionVariableSRW(&m_gpuCvEmpty, &m_gpuLock, INFINITE, 0);
        ReleaseSRWLockExclusive(&m_gpuLock);
    }
    // Drain both GPU completion and downstream delivery (only call on Flush/Stop/EOS/Destroy).
    void DrainAll(bool discard) {
        if (discard) {
            AcquireSRWLockExclusive(&m_gpuLock);   m_pipeDiscard = true; ReleaseSRWLockExclusive(&m_gpuLock);
            AcquireSRWLockExclusive(&m_delivLock); m_pipeDiscard = true; ReleaseSRWLockExclusive(&m_delivLock);
            WakeAllConditionVariable(&m_gpuCvSpace);
            WakeAllConditionVariable(&m_delivCvSpace);
        }
        DrainGpuOnly();
        if (m_delivThread) {
            AcquireSRWLockExclusive(&m_delivLock);
            while (m_delivCount > 0 || m_delivBusy) SleepConditionVariableSRW(&m_delivCvEmpty, &m_delivLock, INFINITE, 0);
            ReleaseSRWLockExclusive(&m_delivLock);
        }
        if (discard) {
            AcquireSRWLockExclusive(&m_gpuLock);   m_pipeDiscard = false; ReleaseSRWLockExclusive(&m_gpuLock);
            AcquireSRWLockExclusive(&m_delivLock); m_pipeDiscard = false; ReleaseSRWLockExclusive(&m_delivLock);
        }
    }
    void StopPipeThreads() {
        DrainAll(true);
        AcquireSRWLockExclusive(&m_gpuLock);   m_pipeQuit = true; ReleaseSRWLockExclusive(&m_gpuLock);
        AcquireSRWLockExclusive(&m_delivLock); m_pipeQuit = true; ReleaseSRWLockExclusive(&m_delivLock);
        WakeAllConditionVariable(&m_gpuCvReady);
        WakeAllConditionVariable(&m_delivCvReady);
        if (m_compThread)  { WaitForSingleObject(m_compThread,  10000); CloseHandle(m_compThread);  m_compThread  = nullptr; }
        if (m_delivThread) { WaitForSingleObject(m_delivThread, 10000); CloseHandle(m_delivThread); m_delivThread = nullptr; }
    }
    static DWORD WINAPI CompleteThreadProc(LPVOID ctx) { ((CDlssNrFilter*)ctx)->CompleteWorkerLoop(); return 0; }
    static DWORD WINAPI DeliverThreadProc (LPVOID ctx) { ((CDlssNrFilter*)ctx)->DeliverWorkerLoop();  return 0; }
    // Stage 2: waits GPU fence + copies readback -> pOut, frees GPU slot IMMEDIATELY,
    // then hands pOut to DeliveryThread without ever touching pSink->Receive().
    void CompleteWorkerLoop() {
        for (;;) {
            PipeJob j{};
            AcquireSRWLockExclusive(&m_gpuLock);
            while (m_gpuCount == 0 && !m_pipeQuit) SleepConditionVariableSRW(&m_gpuCvReady, &m_gpuLock, INFINITE, 0);
            if (m_gpuCount == 0 && m_pipeQuit) { ReleaseSRWLockExclusive(&m_gpuLock); return; }
            j = m_gpuQ[m_gpuHead];
            m_gpuHead = (m_gpuHead + 1) % dlssnr::kPipeSlots;
            --m_gpuCount;
            m_compBusy = true;
            const bool discard = m_pipeDiscard || m_flushing;
            ReleaseSRWLockExclusive(&m_gpuLock);
            WakeConditionVariable(&m_gpuCvSpace);
            const double tC0 = NowMsLocal();
            const bool ok = discard
                ? dlssnr::CompleteFrame(j.slot, nullptr, 0, nullptr, 0)
                : dlssnr::CompleteFrame(j.slot, j.pDst, j.outStride, j.pDst + (size_t)j.outStride * j.h, j.outStride);
            const double tC1 = NowMsLocal();
            if (ok && !discard && !m_flushing) {
                if (m_pClock) { REFERENCE_TIME clk = 0; if (SUCCEEDED(m_pClock->GetTime(&clk))) m_drop.MarkDone(clk); }
                if (j.origCopy) {
                    DlssNrPreviewFrame(j.origCopy, j.pDst, j.w, j.h, j.bpp, j.isNv12, j.isP010, j.isYuv, j.inStride, j.outStride,
                                       (int64_t)j.ptsStart, j.hasPts, true, j.paramRev, j.colorMatrix, j.fullRange, j.transferFunc);
                    free(j.origCopy); j.origCopy = nullptr;
                }
                const double hw = dlssnr::LastGpuMs();
                j.processed = true; j.reason = kReasonNone;
                j.tCompDone = tC1;  j.compMs = tC1 - tC0;
                j.gpuHwMs   = (hw > 0.0) ? hw : j.compMs;
                EnqueueDelivJob(j);
            } else {
                ReleaseJob(j);
            }
            AcquireSRWLockExclusive(&m_gpuLock);
            m_compBusy = false;
            const bool empty = (m_gpuCount == 0);
            ReleaseSRWLockExclusive(&m_gpuLock);
            if (empty) WakeAllConditionVariable(&m_gpuCvEmpty);
        }
    }
    // Stage 3: sole caller of downstream pSink->Receive() (strict FIFO, may block when paused).
    void DeliverWorkerLoop() {
        for (;;) {
            PipeJob j{};
            AcquireSRWLockExclusive(&m_delivLock);
            while (m_delivCount == 0 && !m_pipeQuit) SleepConditionVariableSRW(&m_delivCvReady, &m_delivLock, INFINITE, 0);
            if (m_delivCount == 0 && m_pipeQuit) { ReleaseSRWLockExclusive(&m_delivLock); return; }
            j = m_delivQ[m_delivHead];
            m_delivHead = (m_delivHead + 1) % kDelivCap;
            --m_delivCount;
            m_delivBusy = true;
            const bool discard = m_pipeDiscard || m_flushing;
            ReleaseSRWLockExclusive(&m_delivLock);
            WakeConditionVariable(&m_delivCvSpace);
            if (!discard && !m_flushing && j.pSink && j.pDeliver) {
                const double tD0 = NowMsLocal();
                HRESULT hr = j.pSink->Receive(j.pDeliver);
                const double tD1 = NowMsLocal();
                if (!m_flushing && FAILED(hr)) m_pipeLastHr = hr;
                if (j.slot >= 0 && j.processed) {
                    if (j.gpuHwMs > 0.0) m_engine.RecordProcessMs(j.gpuHwMs);
                    const double period = m_profPrevValid ? (j.tCompDone - m_profPrevDone) : 0.0;
                    if (!m_profPrevValid || period <= 0.0 || period > 500.0) {
                        m_profCount = m_profDrops = 0; m_profPeriod = m_profSub = m_profComp = m_profDeliv = m_profHw = 0.0;
                        m_profPrevValid = true;
                    } else {
                        m_profPeriod += period; m_profSub += (j.tSubmit - j.tEnter);
                        m_profComp += j.compMs; m_profDeliv += (tD1 - tD0); m_profHw += j.gpuHwMs;
                        if (++m_profCount >= 60) {
                            const double inv = 1.0 / m_profCount, avgP = m_profPeriod * inv;
                            LogRaw("filter: async timing (%df avg, %d drops): period=%.2f ms (%.1f fps) | gpu_hw=%.2f submit=%.2f comp=%.2f deliver=%.2f ms",
                                   m_profCount, m_profDrops, avgP, avgP > 0.0 ? 1000.0 / avgP : 0.0,
                                   m_profHw * inv, m_profSub * inv, m_profComp * inv, m_profDeliv * inv);
                            m_profCount = m_profDrops = 0; m_profPeriod = m_profSub = m_profComp = m_profDeliv = m_profHw = 0.0;
                        }
                    }
                    m_profPrevDone = j.tCompDone;
                    if (((++m_statusTick & 7) == 1) || m_lastPubReason != kReasonNone) {
                        char buf[128]; _snprintf_s(buf, sizeof(buf), _TRUNCATE, "ACTIVE %dx%d  %.1f ms/frame", j.w, j.h, m_engine.LastProcessMs());
                        SetStatusLocal(buf);
                    }
                    m_lastPubReason = kReasonNone;
                    PublishTelemetry(j.w, j.h, j.bpp, true, kReasonNone);
                }
            }
            ReleaseJob(j);
            AcquireSRWLockExclusive(&m_delivLock);
            m_delivBusy = false;
            const bool empty = (m_delivCount == 0);
            ReleaseSRWLockExclusive(&m_delivLock);
            if (empty) WakeAllConditionVariable(&m_delivCvEmpty);
        }
    }
    void ApplyRequests() {
        if (!g_shared) return;
        const long seq = g_shared->reqSeq;
        if (seq == m_lastSeq) return;
        m_lastSeq = seq;
        m_cfg.enabled = g_shared->reqEnabled != 0;
        m_engine.SetOptions(m_cfg.enabled, g_shared->reqStyle, Clamp01(g_shared->reqIntensity),
                            Clamp01(g_shared->reqLocalTone), Clamp01(g_shared->reqLocalStruct),
                            m_engine.OptSkin(), m_engine.OptAutoMask());
        g_shared->reqApplied = seq;
    }
    bool ShouldDropLateFrame(IMediaSample* pIn, int w, int h, bool isSupportedYuv, bool isP010) {
        const bool on = m_engine.OptDropFrames();
        if (on != m_dropWasOn) { m_dropWasOn = on; m_drop.ForgetAnchor(); }
        if (!on) return false;
        if (!m_engine.OptEnabled() || !m_engine.Ready() || !isSupportedYuv ||
            m_engine.Width() != w || m_engine.Height() != h || m_engine.Is10Bit() != isP010 ||
            m_state != State_Running || !m_pClock || pIn->IsPreroll() == S_OK) {
            m_drop.ForgetAnchor(); return false;
        }
        REFERENCE_TIME ts = 0, te = 0, now = 0;
        if (pIn->GetTime(&ts, &te) != S_OK || FAILED(m_pClock->GetTime(&now))) return false;
        bool reanchored = false;
        const bool drop = m_drop.Decide(now, ts, pIn->IsDiscontinuity() == S_OK, m_engine.LastProcessMs(),
                                        FrameIntervalOf(m_in ? m_in->MediaType() : nullptr),
                                        m_engine.OptMaxLagMs(), &reanchored);
        if (reanchored) LogRaw("filter: drop policy re-anchored (lag %.1f ms)", m_drop.lastLagMs);
        return drop;
    }
    void PublishTelemetry(int w, int h, int bpp, bool processed, int reason, bool dropped = false) {
        if (!g_shared) return;
        SharedState* s = g_shared;
        InterlockedIncrement(&s->heartbeat);
        InterlockedIncrement(&s->framesSeen);
        if (dropped)        InterlockedIncrement(&s->framesDropped);
        else if (processed) InterlockedIncrement(&s->framesProcessed);
        else                InterlockedIncrement(&s->framesPassthrough);
        s->engineReady = m_engine.Ready() ? 1 : 0; s->engineGaveUp = m_engine.GaveUp() ? 1 : 0;
        s->engineW = m_engine.Width(); s->engineH = m_engine.Height();
        s->videoW = w; s->videoH = h; s->inputBpp = bpp;
        s->enabled = m_engine.OptEnabled() ? 1 : 0;
        s->lastProcessMs = m_engine.LastProcessMs();
        const REFERENCE_TIME iv = m_drop.EffectiveInterval(FrameIntervalOf(m_in ? m_in->MediaType() : nullptr));
        m_engine.SetFrameIntervalMs(iv > 0 ? ((double)iv / 10000.0) : 0.0);
        const long seen = s->framesSeen, drp = s->framesDropped;
        s->dropEnabled = m_engine.OptDropFrames() ? 1 : 0;
        s->dropPct     = seen > 0 ? (float)(100.0 * (double)drp / (double)seen) : 0.0f;
        s->dropLagMs   = m_drop.lastLagMs;
        s->layersRequested = m_engine.OptLayerCount(); s->layersActive = dlssnr::ActiveLayers();
        s->modelRequested  = m_engine.OptModel();      s->modelApplied = m_engine.AppliedModel();
        s->pid = (long)GetCurrentProcessId();
        if (m_statusDirty || reason != m_lastSentReason) {
            m_statusDirty = false; m_lastSentReason = reason;
            SetStatus(reason, m_statusText);
        }
    }
    bool EnsurePrevWork(size_t bytes) {
        if (m_prevWorkCap >= bytes && m_prevWork) return true;
        BYTE* p = (BYTE*)realloc(m_prevWork, bytes);
        if (!p) return false;
        m_prevWork = p; m_prevWorkCap = bytes; return true;
    }
    void SetStatusLocal(const char* s) {
        if (strcmp(m_statusText, s) != 0) { strncpy_s(m_statusText, sizeof(m_statusText), s, _TRUNCATE); m_statusDirty = true; }
    }
    LONG             m_ref = 1;
    FILTER_STATE     m_state = State_Stopped;
    IFilterGraph*    m_pGraph = nullptr;
    IReferenceClock* m_pClock = nullptr;
    CInputPin*       m_in = nullptr;
    COutputPin*      m_out = nullptr;
    Config           m_cfg;
    Engine&          m_engine;
    volatile bool    m_needReset = true, m_flushing = false, m_shutdown = false;
    dlssnr::DropPolicy m_drop;
    bool             m_dropWasOn = false;
    volatile long    m_droppedLate = 0;
    // 2-stage async pipeline: Stage 2 (CompleteThread) -> Stage 3 (DeliveryThread)
    SRWLOCK            m_gpuLock = SRWLOCK_INIT, m_delivLock = SRWLOCK_INIT;
    CONDITION_VARIABLE m_gpuCvReady = CONDITION_VARIABLE_INIT, m_gpuCvSpace = CONDITION_VARIABLE_INIT, m_gpuCvEmpty = CONDITION_VARIABLE_INIT;
    CONDITION_VARIABLE m_delivCvReady = CONDITION_VARIABLE_INIT, m_delivCvSpace = CONDITION_VARIABLE_INIT, m_delivCvEmpty = CONDITION_VARIABLE_INIT;
    PipeJob            m_gpuQ[dlssnr::kPipeSlots]{}, m_delivQ[kDelivCap]{};
    int                m_gpuHead = 0, m_gpuTail = 0, m_gpuCount = 0;
    int                m_delivHead = 0, m_delivTail = 0, m_delivCount = 0;
    bool               m_compBusy = false, m_delivBusy = false;
    volatile bool      m_pipeDiscard = false, m_pipeQuit = false;
    HANDLE             m_compThread = nullptr, m_delivThread = nullptr;
    volatile HRESULT   m_pipeLastHr = S_OK;
    bool   m_profPrevValid = false;
    double m_profPrevDone = 0.0, m_profPeriod = 0.0, m_profSub = 0.0, m_profComp = 0.0, m_profDeliv = 0.0, m_profHw = 0.0;
    int    m_profCount = 0, m_profDrops = 0;
    volatile LONG    m_rebuildQueued = 0;
    CRITICAL_SECTION m_streamCs{};
    BYTE*            m_prevWork = nullptr; size_t m_prevWorkCap = 0;
    AM_MEDIA_TYPE    m_lastType{};
    bool             m_hasLastType = false, m_pendingOutMt = false, m_trayHooked = false, m_statusDirty = true;
    long             m_lastSeq = 0;
    unsigned int     m_statusTick = 0;
    int              m_lastPubReason = -1, m_lastSentReason = -1;
    char             m_statusText[128] = "starting up";
};
void    CInputPin::OnConnected()     { if (m_pFilter) m_pFilter->OnInputConnected(); }
HRESULT CInputPin::DoReceive(IMediaSample* p) { return m_pFilter ? m_pFilter->DoReceive(p) : E_UNEXPECTED; }
HRESULT CInputPin::OnEndOfStream()   { return m_pFilter ? m_pFilter->OnInputEndOfStream() : S_OK; }
HRESULT CInputPin::OnBeginFlush()    { if (m_pFilter) m_pFilter->OnInputFlush(); return S_OK; }
HRESULT CInputPin::OnEndFlush()      { if (m_pFilter) m_pFilter->OnInputEndFlush(); return S_OK; }
HRESULT CInputPin::OnNewSegment(REFERENCE_TIME s, REFERENCE_TIME e, double r) { if (m_pFilter) m_pFilter->OnInputNewSegment(s, e, r); return S_OK; }
void    CInputPin::OnDisconnected()  { if (m_pFilter) m_pFilter->OnInputDisconnected(); SetAllocator(nullptr); }
const AM_MEDIA_TYPE* COutputPin::MediaType() const {
    if (!m_pFilter) return nullptr;
    const auto* live = m_pFilter->Input() ? m_pFilter->Input()->MediaType() : nullptr;
    return live ? live : m_pFilter->LastType();
}
// ---------------------------------------------------------------------------
// IEnumPins (overflow-safe Skip) + ClassFactory + Registration + DllMain
// ---------------------------------------------------------------------------
class CEnumPins : public IEnumPins {
public:
    explicit CEnumPins(CDlssNrFilter* f) : m_ref(1), m_pos(0) { m_pins[0] = f->Input(); m_pins[1] = f->Output(); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumPins) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef()  { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG r = InterlockedDecrement(&m_ref); if (r == 0) delete this; return r; }
    STDMETHODIMP Next(ULONG c, IPin** pp, ULONG* fetched) {
        if (!pp) return E_POINTER;
        ULONG n = 0; while (n < c && m_pos < 2) { pp[n] = m_pins[m_pos++]; pp[n++]->AddRef(); }
        if (fetched) *fetched = n; return (n == c) ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG c) { const ULONG rem = (m_pos <= 2) ? (2u - m_pos) : 0; if (c > rem) { m_pos = 2; return S_FALSE; } m_pos += c; return S_OK; }
    STDMETHODIMP Reset() { m_pos = 0; return S_OK; }
    STDMETHODIMP Clone(IEnumPins** pp) {
        if (!pp) return E_POINTER;
        auto* p = new CEnumPins(m_pins[0], m_pins[1]); p->m_pos = m_pos; *pp = p; return S_OK;
    }
private:
    CEnumPins(IPin* a, IPin* b) : m_ref(1), m_pos(0) { m_pins[0] = a; m_pins[1] = b; }
    LONG m_ref; ULONG m_pos; IPin* m_pins[2];
};
STDMETHODIMP CDlssNrFilter::EnumPins(IEnumPins** pp) {
    if (!pp) return E_POINTER;
    *pp = new CEnumPins(this); return *pp ? S_OK : E_OUTOFMEMORY;
}
class CClassFactory : public IClassFactory {
public:
    explicit CClassFactory(const CLSID& id) : m_ref(1), m_clsid(id) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef()  { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG r = InterlockedDecrement(&m_ref); if (r == 0) delete this; return r; }
    STDMETHODIMP CreateInstance(IUnknown* pOuter, REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        if (pOuter) return CLASS_E_NOAGGREGATION;
        IUnknown* p = IsEqualCLSID(m_clsid, CLSID_DlssNrFilter) ? static_cast<IUnknown*>(static_cast<IBaseFilter*>(new CDlssNrFilter()))
                    : (IsEqualCLSID(m_clsid, CLSID_DlssNrPage)   ? static_cast<IUnknown*>(static_cast<IPropertyPage*>(new CDlssNrPage())) : nullptr);
        if (!p) return CLASS_E_CLASSNOTAVAILABLE;
        HRESULT hr = p->QueryInterface(riid, ppv); p->Release(); return hr;
    }
    STDMETHODIMP LockServer(BOOL b) { if (b) InterlockedIncrement(&g_lockCount); else InterlockedDecrement(&g_lockCount); return S_OK; }
private:
    LONG m_ref; CLSID m_clsid;
};
STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (!IsEqualCLSID(rclsid, CLSID_DlssNrFilter) && !IsEqualCLSID(rclsid, CLSID_DlssNrPage)) return CLASS_E_CLASSNOTAVAILABLE;
    auto* p = new CClassFactory(rclsid); HRESULT hr = p->QueryInterface(riid, ppv); p->Release(); return hr;
}
STDAPI DllCanUnloadNow() { return (g_lockCount == 0) ? S_OK : S_FALSE; }
static HRESULT RegisterOneClsid(REFCLSID id, const wchar_t* desc, bool reg) {
    wchar_t clsid[64], key[MAX_PATH], dll[MAX_PATH];
    StringFromGUID2(id, clsid, _countof(clsid));
    _snwprintf_s(key, _countof(key), _TRUNCATE, L"CLSID\\%s", clsid);
    if (!reg) { RegDeleteTreeW(HKEY_CLASSES_ROOT, key); return S_OK; }
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, key, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) return E_FAIL;
    RegSetValueExW(hk, nullptr, 0, REG_SZ, (const BYTE*)desc, (DWORD)((wcslen(desc) + 1) * sizeof(wchar_t)));
    RegCloseKey(hk);
    _snwprintf_s(key, _countof(key), _TRUNCATE, L"CLSID\\%s\\InprocServer32", clsid);
    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, key, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) return E_FAIL;
    _snwprintf_s(dll, _countof(dll), _TRUNCATE, L"%s\\dlssnr_dshow.dll", g_dir);
    RegSetValueExW(hk, nullptr, 0, REG_SZ, (const BYTE*)dll, (DWORD)((wcslen(dll) + 1) * sizeof(wchar_t)));
    const wchar_t* tm = L"Both";
    RegSetValueExW(hk, L"ThreadingModel", 0, REG_SZ, (const BYTE*)tm, (DWORD)((wcslen(tm) + 1) * sizeof(wchar_t)));
    RegCloseKey(hk);
    return S_OK;
}
static HRESULT RegisterComServer(bool reg) {
    HRESULT a = RegisterOneClsid(CLSID_DlssNrFilter, kFilterName, reg);
    HRESULT b = RegisterOneClsid(CLSID_DlssNrPage, L"DLSS Neural Render Settings", reg);
    return FAILED(a) ? a : b;
}
STDAPI DllRegisterServer() {
    InitModuleDir(g_hModule);
    HRESULT hrCom = RegisterComServer(true);
    LogRaw("register: RegisterComServer hr=0x%08X", (unsigned)hrCom);
    IFilterMapper2* pMapper = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER, IID_IFilterMapper2, (void**)&pMapper);
    if (FAILED(hr)) { LogRaw("register: CoCreateInstance(FilterMapper2) hr=0x%08X", (unsigned)hr); return FAILED(hrCom) ? hrCom : hr; }
    dlssnr::RegDesc rd;
    dlssnr::BuildFilterRegDesc(rd, &MEDIASUBTYPE_P010_G);
    hr = pMapper->RegisterFilter(CLSID_DlssNrFilter, kFilterName, nullptr, &CLSID_LegacyAmFilterCategory, nullptr, &rd.rf2);
    pMapper->Release();
    LogRaw("register: IFilterMapper2::RegisterFilter hr=0x%08X", (unsigned)hr);
    if (FAILED(hr)) return hr;
    return FAILED(hrCom) ? hrCom : S_OK;
}
STDAPI DllUnregisterServer() {
    InitModuleDir(g_hModule);
    IFilterMapper2* pMapper = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER, IID_IFilterMapper2, (void**)&pMapper))) {
        pMapper->UnregisterFilter(&CLSID_LegacyAmFilterCategory, nullptr, CLSID_DlssNrFilter);
        pMapper->Release();
    }
    RegisterComServer(false);
    return S_OK;
}
// ---------------------------------------------------------------------------
// Zero-Copy D3D11<->D3D12 C Bridge Exports (for MPC-VR integration)
// ---------------------------------------------------------------------------
static volatile LONG g_zcAttached = 0;
static volatile LONG g_zcIs10Bit  = 0;
extern "C" int __stdcall DlssNrZc_Attach(HANDLE hSharedFence) {
    InitModuleDir(g_hModule);
    OpenShared();
    char log[MAX_PATH]; _snprintf_s(log, sizeof(log), _TRUNCATE, "%ls\\%ls", g_dir, kLogName);
    Engine& eng = Engine::Instance();
    eng.LockEngine();
    const bool ok = dlssnr::OpenSharedFence(hSharedFence, g_dir, log);
    eng.UnlockEngine();
    if (!ok) return 0;
    eng.NewSession();
    eng.SeedOptionsOnce(ReadConfig());
    if (InterlockedIncrement(&g_zcAttached) == 1) DlssNrTray::Instance().FilterAdded();
    LogRaw("zc: bridge attached");
    return 1;
}
extern "C" void __stdcall DlssNrZc_ReleaseTextures() {
    Engine& eng = Engine::Instance();
    eng.LockEngine();
    dlssnr::CloseSharedTextures();
    eng.UnlockEngine();
}
extern "C" void __stdcall DlssNrZc_Detach() {
    Engine& eng = Engine::Instance();
    eng.LockEngine();
    dlssnr::CloseSharedResources();
    eng.UnlockEngine();
    if (InterlockedDecrement(&g_zcAttached) == 0) DlssNrTray::Instance().FilterRemoved();
    LogRaw("zc: bridge detached");
}
extern "C" void __stdcall DlssNrZc_Configure(int w, int h, int is10Bit, int colorMatrix,
                                             int fullRange, int transferFunc, float peakNits,
                                             double frameIntervalMs) {
    if (!dlssnr::IsValidVideoGeometry(w, h)) return;
    g_zcIs10Bit = is10Bit ? 1 : 0;
    Engine& eng = Engine::Instance();
    eng.SetColorSpace(colorMatrix, fullRange != 0, transferFunc, peakNits, true);
    eng.SetFrameIntervalMs(frameIntervalMs);
    eng.RequestInit(w, h, is10Bit ? 1 : 0);
    if (g_shared) {
        g_shared->videoW = w; g_shared->videoH = h;
        g_shared->inputBpp = is10Bit ? 2 : 1;
        g_shared->pid = (long)GetCurrentProcessId();
    }
}
extern "C" int __stdcall DlssNrZc_Process(HANDLE hInTex, HANDLE hOutTex, int inDxgiFmt, int outDxgiFmt,
                                          int w, int h, uint64_t waitFenceVal, uint64_t signalFenceVal,
                                          int reset) {
    Engine& eng = Engine::Instance();
    const int rc = eng.ProcessShared(hInTex, hOutTex, inDxgiFmt, outDxgiFmt, w, h, waitFenceVal, signalFenceVal, reset != 0);
    if (g_shared) {
        InterlockedIncrement(&g_shared->heartbeat);
        InterlockedIncrement(&g_shared->framesSeen);
        if (rc == 1) InterlockedIncrement(&g_shared->framesProcessed);
        else         InterlockedIncrement(&g_shared->framesPassthrough);
        g_shared->engineReady = eng.Ready() ? 1 : 0;
        g_shared->engineGaveUp = eng.GaveUp() ? 1 : 0;
        g_shared->engineW = eng.Width(); g_shared->engineH = eng.Height();
        g_shared->videoW = w; g_shared->videoH = h;
        g_shared->inputBpp = g_zcIs10Bit ? 2 : 1;
        g_shared->enabled = eng.OptEnabled() ? 1 : 0;
        g_shared->lastProcessMs = eng.LastProcessMs();
        g_shared->layersRequested = eng.OptLayerCount(); g_shared->layersActive = dlssnr::ActiveLayers();
        g_shared->modelRequested  = eng.OptModel();      g_shared->modelApplied = eng.AppliedModel();
        g_shared->pid = (long)GetCurrentProcessId();
        static unsigned int zTick = 0;
        if (rc == 1 && ((++zTick & 15) == 1)) {
            char buf[128]; _snprintf_s(buf, sizeof(buf), _TRUNCATE, "ACTIVE (ZeroCopy) %dx%d  %.1f ms/frame", w, h, eng.LastProcessMs());
            SetStatus(kReasonNone, buf);
        }
    }
    return rc;
}
extern "C" int __stdcall DlssNrZc_Status(int* outEnabled, int* outReady, int* outScalePct,
                                         int* outParamRev, float* outGpuMs) {
    Engine& eng = Engine::Instance();
    const bool en = eng.OptEnabled(), rd = eng.Ready();
    if (outEnabled)  *outEnabled  = en ? 1 : 0;
    if (outReady)    *outReady    = rd ? 1 : 0;
    if (outScalePct) *outScalePct = eng.AppliedScale();
    if (outParamRev) *outParamRev = (int)eng.ParameterRevision();
    if (outGpuMs)    *outGpuMs    = eng.LastProcessMs();
    return (en && rd) ? 1 : 0;
}
#include "../renderer_d3d12/dlssnr_dshow_d3d12_bridge.inl"
BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
#if defined(_M_X64) || defined(_M_IX86)
        int f[4] = {}; __cpuid(f, 1); g_convSSSE3 = (f[2] & (1 << 9)) != 0;
#endif
        InitModuleDir(hModule);
    } else if (reason == DLL_PROCESS_DETACH) {
        CloseShared();
        if (g_logLockInit) { g_logLockInit = false; DeleteCriticalSection(&g_logLock); }
    }
    return TRUE;
}
