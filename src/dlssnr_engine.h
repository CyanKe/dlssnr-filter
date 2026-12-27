// dlssnr_engine.h -- built-in D3D12 + NGX DLSSNR engine (NV12 8-bit & P010 10-bit).
//
// Process-lifetime constraints:
//  * NGX may only be initialized once per process; Shutdown() drops frame
//    resources/features while keeping the D3D12 device and NGX core alive.
//  * nvngx_dlssnr.dll stays loaded for process lifetime (never FreeLibrary'd).
//  * d3dcompiler_47.dll is loaded dynamically so its absence degrades cleanly.
#pragma once
#include <windows.h>
#include <stdint.h>

#include "dlssnr_layers.h"

namespace dlssnr {

struct LayerOptions {
    int   style        = 0;
    float intensity    = 1.0f;
    float localTone    = 1.0f;
    float localStruct  = 1.0f;
    float skinStruct   = 0.0f;
    int   autoMask     = 0;
    int   uiCorrection = 0;
};

struct Options {
    LayerOptions layers[kMaxLayers];
    int          layerCount    = 1;     // 1..kMaxLayers
    int          extrapPct     = 100;   // 100..400 (100 = off)
    int          procUps       = 2;     // 0=Classic, 1=Ratio bilinear, 2=Joint bilateral
    int          flowMode      = 0;     // 0=Off, 1=HLSL pyramid, 2=NVOF hw
    bool         autoSceneReset = true;
    int          colorMatrix   = 0;     // 0=BT.709, 1=BT.601, 2=BT.2020
    bool         fullRange     = false;
    int          transferFunc  = 0;     // 0=SDR, 1=ST.2084 PQ, 2=HLG
    float        hdrPeakNits   = 1000.0f;
    int          hdrProtectPct = 90;    // 0..100
    bool         enabled = true;        // false: original passthrough (no NGX)
    bool         procEnabled = false;   // manual scale enable (used by D3D12 dynamic Subrect)
    int          procScalePct = 50;     // 25..100
    int          resCapMode = 0;        // 0=Source video, 1=Monitor, 2=Window
    bool         resCapMultiply = true; // true=multiply cap with procscale, false=original procscale
};

enum ColorMatrix  { kColorBt709 = 0, kColorBt601 = 1, kColorBt2020 = 2 };
enum TransferFunc { kTransferSdr = 0, kTransferPq = 1, kTransferHlg = 2 };
enum FlowMode     { kFlowOff = 0, kFlowHlsl = 1, kFlowNvof = 2 };
enum              { kPipeSlots = 2 };

bool Init(int width, int height, const wchar_t* moduleDir, const char* logPath,
          int scalePercent = 100, int modelPreset = 0, bool is10Bit = false);
void Shutdown();

bool Ready();
bool Is10Bit();
int  Width();
int  Height();
int  ProcWidth();
int  ProcHeight();
int  ProcScalePercent();
int  ActiveLayers();
int  ModelPreset();
bool ModelFellBack();

void SetModuleDir(const wchar_t* dir);

enum { kDllWeightMax = 8, kDllWeightNameMax = 48 };
struct DllWeight {
    char name[kDllWeightNameMax];
    int  preset;
};
int  DllWeights(DllWeight* out, int cap);
void DllVersion(wchar_t* out, int cch);

void SetOptions(const Options& o);

struct GuidanceProbe {
    float mvX           = 0.0f;
    float mvY           = 0.0f;
    float mvScaleX      = 1.0f;
    float mvScaleY      = 1.0f;
    float depthValue    = 0.0f;
    int   depthInverted = 1;
};
void SetGuidanceProbe(const GuidanceProbe& p);

bool        NvofAvailable();
const char* NvofStatus();
float       LastSceneSad();
bool        LastSceneCut();
double      LastGpuMs();

// Synchronous per-frame API (kept compatible with selftest & tools).
bool ProcessNv12(const uint8_t* inY,  int inYStride,
                 const uint8_t* inUV, int inUVStride,
                 uint8_t* outY,       int outYStride,
                 uint8_t* outUV,      int outUVStride,
                 bool reset);

bool ProcessP010(const uint8_t* inY,  int inYStride,
                 const uint8_t* inUV, int inUVStride,
                 uint8_t* outY,       int outYStride,
                 uint8_t* outUV,      int outUVStride,
                 bool reset);

// Pipelined async API (2-slot double-buffered staging + command submission).
// SubmitFrame uploads input planes and queues GPU work without waiting on the
// fence; returns slot index [0..kPipeSlots-1] or -1 on error. Every slot >= 0
// must be retired with CompleteFrame(slot, ...). Pass outY==nullptr to discard
// output during flush/abort.
int  SubmitFrame(const uint8_t* inY,  int inYStride,
                 const uint8_t* inUV, int inUVStride,
                 bool reset, bool expect10Bit);
bool CompleteFrame(int slot, uint8_t* outY, int outYStride,
                   uint8_t* outUV, int outUVStride);
void DrainPipeline();

// Zero-copy D3D11<->D3D12 shared-resource API (used by MPC-VR bridge).
bool OpenSharedFence(HANDLE hSharedFence, const wchar_t* moduleDir, const char* logPath);
void CloseSharedTextures();
void CloseSharedResources();
bool ProcessSharedRgba(HANDLE hInTex, HANDLE hOutTex, int inDxgiFmt, int outDxgiFmt,
                       int width, int height, uint64_t waitFenceVal, uint64_t signalFenceVal,
                       bool reset);

} // namespace dlssnr
