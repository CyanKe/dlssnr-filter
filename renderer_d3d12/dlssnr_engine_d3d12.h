#pragma once
// Private bridge between DlssNrRenderer64.ax and the engine compiled into dlssnr_dshow.dll.
// The renderer only loads the DLL dynamically and never links against its import library.
#include <stdint.h>

struct DlssNrD3D12FrameStats {
    double periodMs;
    double waitableMs;
    double slotWaitMs;
    double uploadMs;
    double recordMs;
    double evalMs;
    double presentMs;
    double schedMs;
    double dmaGpuMs;
    double convertGpuMs;
    double preGpuMs;
    double ngxGpuMs;
    double presentPassGpuMs;
    double gpuHwMs;
    int    gpuValid;
    int    lateDrop;
};

#ifdef __cplusplus
extern "C" {
#endif
// Exported by dlssnr_dshow.dll. Attach increments the tray/UI refcount and seeds
// the existing V3 Engine from dlssnr_dshow.ini. Detach balances it.
int  __stdcall DlssNrD3D12_Attach(void);
void __stdcall DlssNrD3D12_Detach(void);
// AddRef'ed ID3D12Device / ID3D12CommandQueue; the engine keeps its own references.
int  __stdcall DlssNrD3D12_GetObjects(void** ppDevice, void** ppQueue);
// Snapshot the currently-applied engine geometry/format/readiness after a Configure.
int  __stdcall DlssNrD3D12_GetState(int* outW, int* outH, int* outIs10, int* outReady, int* outEnabled);
// Wait for direct-path GPU slots to become idle (call before reconfiguring/releasing).
int  __stdcall DlssNrD3D12_WaitIdle(void);
// Push latest monitor physical size & window client physical size for adaptive Subrect cap.
void __stdcall DlssNrD3D12_SetDisplayCaps(int monW, int monH, int winW, int winH, int minimized);
// Record upload -> conversion -> NGX -> backbuffer copy, submit on the engine's
// direct queue, wait for the frame-latency token (if supplied) and Present.
// Return 1 presented, 0 not-ready/unsupported, <0 error/device-removed.
int  __stdcall DlssNrD3D12_RenderFrame(const void* y, int yStride, const void* uv, int uvStride,
                                       int width, int height, int is10Bit, int reset,
                                       void* swapChain3, void* frameWaitable,
                                       unsigned syncInterval, unsigned presentFlags,
                                       double expectedPeriodMs, DlssNrD3D12FrameStats* out);
#ifdef __cplusplus
}
#endif
