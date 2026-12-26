// dlssnr_nvof.h -- Dynamic loader for NVIDIA Optical Flow SDK 5.0 (D3D12).
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
namespace dlssnr {
struct NvOFHandle_st; struct NvOFGPUBufferHandle_st; struct NvOFPrivDataHandle_st;
typedef NvOFHandle_st* NvOFHandle; typedef NvOFGPUBufferHandle_st* NvOFGPUBufferHandle; typedef NvOFPrivDataHandle_st* NvOFPrivDataHandle;
enum NvOfStatus : int { kNvOfSuccess = 0, kNvOfErrInvalidVersion = 7 };
enum NvOfBool : int { kNvOfFalse = 0, kNvOfTrue = 1 };
enum NvOfMode : int { kNvOfModeOpticalFlow = 1 };
enum NvOfPerfLevel : int { kNvOfPerfSlow = 5, kNvOfPerfMedium = 10, kNvOfPerfFast = 20 };
enum NvOfOutGridSize : int { kNvOfOutGrid1 = 1, kNvOfOutGrid2 = 2, kNvOfOutGrid4 = 4 };
enum NvOfHintGridSize : int { kNvOfHintGridUndef = 0 };
enum NvOfBufferUsage : int { kNvOfUsageInput = 1, kNvOfUsageOutput = 2 };
enum NvOfBufferFormat : int { kNvOfFormatUndefined = 0, kNvOfFormatGrayscale8 = 1, kNvOfFormatNv12 = 2 };
struct NvOfRoiRect    { uint32_t start_x, start_y, width, height; };
struct NvOfFencePoint { ID3D12Fence* fence; uint64_t value; };
struct NvOfInitParams {
    uint32_t width, height; NvOfOutGridSize outGridSize; NvOfHintGridSize hintGridSize;
    NvOfMode mode; NvOfPerfLevel perfLevel; NvOfBool enableExternalHints, enableOutputCost;
    NvOFPrivDataHandle hPrivData; int disparityRange; NvOfBool enableRoi; int predDirection;
    NvOfBool enableGlobalFlow; int inputBufferFormat; uint32_t reserved[16];
};
struct NvOfRegResourceParamsD3D12 { ID3D12Resource* resource; NvOfFencePoint inputFencePoint; NvOFGPUBufferHandle* hOFGpuBuffer; NvOfFencePoint outputFencePoint; };
struct NvOfUnregResourceParamsD3D12 { NvOFGPUBufferHandle hOFGpuBuffer; };
struct NvOfExecInParamsD3D12 {
    NvOFGPUBufferHandle inputFrame, referenceFrame, externalHints;
    NvOfBool disableTemporalHints; uint32_t padding; NvOFPrivDataHandle hPrivData;
    uint32_t padding2, numRois; NvOfRoiRect* roiData; uint32_t padding3, numFencePoints; NvOfFencePoint* fencePoint;
};
struct NvOfExecOutParamsD3D12_50 {
    NvOFGPUBufferHandle outputBuffer, outputCostBuffer; NvOFPrivDataHandle hPrivData;
    NvOFGPUBufferHandle bwdOutputBuffer, bwdOutputCostBuffer, globalFlowBuffer; uint32_t padding[2]; NvOfFencePoint* fencePoint;
};
// SDK 5.0 D3D12 ABI locks (wrong offset crashes driver on registration/execute).
static_assert(sizeof(NvOfFencePoint) == 16, "NV_OF_FENCE_POINT");
static_assert(offsetof(NvOfRegResourceParamsD3D12, hOFGpuBuffer) == 24 && sizeof(NvOfRegResourceParamsD3D12) == 48, "reg params");
static_assert(offsetof(NvOfExecInParamsD3D12, numFencePoints) == 60 && sizeof(NvOfExecInParamsD3D12) == 72, "exec-in");
static_assert(offsetof(NvOfExecOutParamsD3D12_50, fencePoint) == 56 && sizeof(NvOfExecOutParamsD3D12_50) == 64, "exec-out");
static_assert(offsetof(NvOfInitParams, inputBufferFormat) == 56, "init params");
struct NvOfD3D12ApiList {
    NvOfStatus (WINAPI* nvCreateOpticalFlowD3D12)(ID3D12Device*, NvOFHandle*);
    NvOfStatus (WINAPI* nvOFInit)(NvOFHandle, const void*);
    NvOfStatus (WINAPI* nvOFGetSurfaceFormatCountD3D12)(NvOFHandle, NvOfBufferUsage, NvOfMode, uint32_t*);
    NvOfStatus (WINAPI* nvOFGetSurfaceFormatD3D12)(NvOFHandle, NvOfBufferUsage, NvOfMode, DXGI_FORMAT*);
    NvOfStatus (WINAPI* nvOFRegisterResourceD3D12)(NvOFHandle, NvOfRegResourceParamsD3D12*);
    NvOfStatus (WINAPI* nvOFUnregisterResourceD3D12)(NvOfUnregResourceParamsD3D12*);
    NvOfStatus (WINAPI* nvOFExecuteD3D12)(NvOFHandle, const NvOfExecInParamsD3D12*, void*);
    NvOfStatus (WINAPI* nvOFDestroy)(NvOFHandle);
    NvOfStatus (WINAPI* nvOFGetLastError)(NvOFHandle, char*, uint32_t*);
    NvOfStatus (WINAPI* nvOFGetCaps)(NvOFHandle, int, uint32_t*, uint32_t*);
    void* reserved[16];
};
typedef NvOfStatus (WINAPI* FnNvOfCreateInstanceD3D12)(uint32_t, NvOfD3D12ApiList*);
class NvofSession {
public:
    bool Ready() const { return m_ready; }
    const char* Status() const { return m_status; }
    int OutWidth() const { return m_outW; }
    int OutHeight() const { return m_outH; }
    int GridSize() const { return m_grid; }
    ID3D12Resource* InTex(int i) const { return m_inTex[i & 1]; }
    ID3D12Resource* OutTex() const { return m_outTex; }
    ID3D12CommandAllocator* CmdAlloc() const { return m_alloc; }
    ID3D12GraphicsCommandList* CmdList() const { return m_cmd; }
    bool Init(ID3D12Device* dev, ID3D12CommandQueue*, int w, int h) {
        Shutdown();
        m_w = w; m_h = h; m_outW = (w + 3) / 4; m_outH = (h + 3) / 4;
        if (!m_dll) m_dll = LoadLibraryW(L"nvofapi64.dll");
        if (!m_dll) { SetStatus("nvofapi64.dll not found"); return false; }
        auto createInst = (FnNvOfCreateInstanceD3D12)GetProcAddress(m_dll, "NvOFAPICreateInstanceD3D12");
        if (!createInst) { SetStatus("NvOFAPICreateInstanceD3D12 missing"); return false; }
        const uint32_t apiVer = (5u << 4);
        memset(&m_fn, 0, sizeof(m_fn));
        NvOfStatus st = createInst(apiVer, &m_fn);
        if (st != kNvOfSuccess || !m_fn.nvCreateOpticalFlowD3D12 || !m_fn.nvOFInit ||
            !m_fn.nvOFRegisterResourceD3D12 || !m_fn.nvOFExecuteD3D12 || !m_fn.nvOFDestroy) {
            _snprintf_s(m_status, sizeof(m_status), _TRUNCATE, "CreateInstance 5.0 failed (%d)", (int)st);
            return false;
        }
        m_apiVer = apiVer;
        if ((st = m_fn.nvCreateOpticalFlowD3D12(dev, &m_of)) != kNvOfSuccess || !m_of) {
            _snprintf_s(m_status, sizeof(m_status), _TRUNCATE, "nvCreateOpticalFlowD3D12 failed (%d)", (int)st);
            return false;
        }
        if (!CheckFormat(kNvOfUsageInput, DXGI_FORMAT_R8_UNORM) || !CheckFormat(kNvOfUsageOutput, DXGI_FORMAT_R16G16_SINT)) {
            Shutdown(); return false;
        }
        const NvOfOutGridSize tryGrids[3] = { kNvOfOutGrid4, kNvOfOutGrid2, kNvOfOutGrid1 };
        NvOfOutGridSize grid = kNvOfOutGrid4;
        for (NvOfOutGridSize gsz : tryGrids) {
            NvOfInitParams ip{}; ip.width = (uint32_t)w; ip.height = (uint32_t)h; ip.outGridSize = gsz;
            ip.mode = kNvOfModeOpticalFlow; ip.perfLevel = kNvOfPerfMedium; ip.inputBufferFormat = kNvOfFormatGrayscale8;
            if ((st = m_fn.nvOFInit(m_of, &ip)) == kNvOfSuccess) { grid = gsz; break; }
        }
        m_grid = (int)grid; m_outW = (w + m_grid - 1) / m_grid; m_outH = (h + m_grid - 1) / m_grid;
        if (st != kNvOfSuccess) { RecordLastErr("nvOFInit", st); Shutdown(); return false; }
        for (int i = 0; i < 2; ++i) m_inTex[i] = CreatePlainTex(dev, DXGI_FORMAT_R8_UNORM, (UINT)w, (UINT)h);
        m_outTex = CreatePlainTex(dev, DXGI_FORMAT_R16G16_SINT, (UINT)m_outW, (UINT)m_outH);
        if (!m_inTex[0] || !m_inTex[1] || !m_outTex ||
            FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_alloc))) ||
            FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_alloc, nullptr, IID_PPV_ARGS(&m_cmd)))) {
            SetStatus("nvof resource/cmd alloc failed"); Shutdown(); return false;
        }
        m_cmd->Close();
        for (int i = 0; i < 2; ++i) {
            NvOfRegResourceParamsD3D12 rp{}; rp.resource = m_inTex[i]; rp.hOFGpuBuffer = &m_inBuf[i];
            if ((st = m_fn.nvOFRegisterResourceD3D12(m_of, &rp)) != kNvOfSuccess || !m_inBuf[i]) { RecordLastErr("RegisterIn", st); Shutdown(); return false; }
        }
        {
            NvOfRegResourceParamsD3D12 rp{}; rp.resource = m_outTex; rp.hOFGpuBuffer = &m_outBuf;
            if ((st = m_fn.nvOFRegisterResourceD3D12(m_of, &rp)) != kNvOfSuccess || !m_outBuf) { RecordLastErr("RegisterOut", st); Shutdown(); return false; }
        }
        _snprintf_s(m_status, sizeof(m_status), _TRUNCATE, "ready (API 5.0, %dx%d -> %dx%d grid=%d)", w, h, m_outW, m_outH, m_grid);
        m_ready = true; return true;
    }
    bool Execute(int curSlot, int refSlot, ID3D12Fence* fence, uint64_t waitVal, uint64_t signalVal, bool disableTemporal) {
        if (!m_ready) return false;
        NvOfFencePoint inFp{ fence, waitVal }, outFp{ fence, signalVal };
        NvOfExecInParamsD3D12 inP{};
        inP.inputFrame = m_inBuf[curSlot & 1]; inP.referenceFrame = m_inBuf[refSlot & 1];
        inP.disableTemporalHints = disableTemporal ? kNvOfTrue : kNvOfFalse;
        inP.numFencePoints = 1; inP.fencePoint = &inFp;
        NvOfExecOutParamsD3D12_50 outP{}; outP.outputBuffer = m_outBuf; outP.fencePoint = &outFp;
        NvOfStatus st = m_fn.nvOFExecuteD3D12(m_of, &inP, &outP);
        if (st != kNvOfSuccess) { RecordLastErr("nvOFExecuteD3D12", st); return false; }
        return true;
    }
    // Teardown order: unregister -> release D3D12 resources -> nvOFDestroy (driver faults if reversed).
    void Shutdown() {
        m_ready = false;
        if (m_of && m_fn.nvOFUnregisterResourceD3D12) {
            NvOFGPUBufferHandle* hs[] = { &m_inBuf[0], &m_inBuf[1], &m_outBuf };
            for (auto* h : hs) if (*h) { NvOfUnregResourceParamsD3D12 u{ *h }; m_fn.nvOFUnregisterResourceD3D12(&u); *h = nullptr; }
        }
        if (m_cmd)    { m_cmd->Release();    m_cmd    = nullptr; }
        if (m_alloc)  { m_alloc->Release();  m_alloc  = nullptr; }
        for (auto& t : m_inTex) if (t) { t->Release(); t = nullptr; }
        if (m_outTex) { m_outTex->Release(); m_outTex = nullptr; }
        if (m_of && m_fn.nvOFDestroy) { m_fn.nvOFDestroy(m_of); m_of = nullptr; }
    }
private:
    static ID3D12Resource* CreatePlainTex(ID3D12Device* dev, DXGI_FORMAT fmt, UINT w, UINT h) {
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC d{ D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, w, h, 1, 1, fmt, {1,0}, D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_NONE };
        ID3D12Resource* t = nullptr;
        return SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&t))) ? t : nullptr;
    }
    bool CheckFormat(NvOfBufferUsage usage, DXGI_FORMAT want) {
        if (!m_fn.nvOFGetSurfaceFormatCountD3D12 || !m_fn.nvOFGetSurfaceFormatD3D12) return true;
        uint32_t n = 0; DXGI_FORMAT fmts[32]{};
        if (m_fn.nvOFGetSurfaceFormatCountD3D12(m_of, usage, kNvOfModeOpticalFlow, &n) != kNvOfSuccess || !n) return false;
        if (n > 32) n = 32;
        if (m_fn.nvOFGetSurfaceFormatD3D12(m_of, usage, kNvOfModeOpticalFlow, fmts) != kNvOfSuccess) return false;
        for (uint32_t i = 0; i < n; ++i) if (fmts[i] == want) return true;
        _snprintf_s(m_status, sizeof(m_status), _TRUNCATE, "format %d unsupported (usage=%d)", (int)want, (int)usage);
        return false;
    }
    void SetStatus(const char* s) { strncpy_s(m_status, sizeof(m_status), s, _TRUNCATE); }
    void RecordLastErr(const char* op, NvOfStatus st) {
        char d[128] = ""; if (m_of && m_fn.nvOFGetLastError) { uint32_t sz = sizeof(d); m_fn.nvOFGetLastError(m_of, d, &sz); }
        _snprintf_s(m_status, sizeof(m_status), _TRUNCATE, "%s err=%d %s", op, (int)st, d);
    }
    HMODULE m_dll = nullptr; uint32_t m_apiVer = 0; NvOfD3D12ApiList m_fn{}; NvOFHandle m_of = nullptr;
    ID3D12Resource* m_inTex[2]{}, * m_outTex = nullptr; NvOFGPUBufferHandle m_inBuf[2]{}, m_outBuf = nullptr;
    ID3D12CommandAllocator* m_alloc = nullptr; ID3D12GraphicsCommandList* m_cmd = nullptr;
    int m_w = 0, m_h = 0, m_outW = 0, m_outH = 0, m_grid = 4; bool m_ready = false;
    char m_status[160] = "not initialised";
};
} // namespace dlssnr
