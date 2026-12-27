#pragma once
// Internal (not exported) D3D12 direct path available to the same module that
// contains dlssnr_engine.cpp. Kept in renderer_d3d12/ to stay inside the source budget.
#include <windows.h>
#include <stdint.h>
#include "dlssnr_engine_d3d12.h"
namespace dlssnr {
bool D3D12GetObjects(void** ppDevice, void** ppQueue);
bool D3D12WaitIdle();
void D3D12SetOriginalCompare(bool on);
void D3D12SetDisplayCaps(int monW, int monH, int winW, int winH, bool minimized);
bool D3D12ActiveSubrect(int* outW, int* outH);
bool D3D12NgxCoreReady();
bool D3D12PassthroughReady();
bool D3D12PreparePassthrough(int width, int height, const wchar_t* moduleDir, const char* logPath, bool is10Bit);
bool D3D12WarmupNgxCoreUnlocked();
bool D3D12FinishNgxInit(int width, int height, bool is10Bit, int modelPreset);
bool D3D12ReadbackLastYuv(void* outY, int outYStride, void* outUV, int outUVStride,
                          int width, int height, bool is10Bit);
int  D3D12ProcessToSwapChain(const void* inY, int inYStride, const void* inUV, int inUVStride,
                             int width, int height, bool is10Bit, bool reset,
                             void* swapChain3, void* frameWaitable,
                             unsigned syncInterval, unsigned presentFlags,
                             double expectedPeriodMs, DlssNrD3D12FrameStats* out);
}
