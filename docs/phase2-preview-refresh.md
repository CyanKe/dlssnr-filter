# Phase 2：V3 暂停刷新与画面对比预览（进度）

## V3 暂停调参即时刷新 — 已验证
- 新增 `DlssNrD3D12_GetParamRevision` → `Engine::ParameterRevision()`。
- 每帧成功后缓存紧凑的最后输入；暂停阻塞 WaitForPts 每 100ms 检查 revision；变化 → `g_fnRenderFrame(..., reset=1)` 重渲染并 Present；rc=0/reinit 时不消耗 revision，下次继续重试。
- test_renderer_clock 在暂停阻塞阶段调用 `DlssNrZc_Configure` 改 colorMatrix 触发 PushOptions：日志 `paused V3 refresh 3840x2160 P010 (rev=3)`，CLOCK_TEST PASS。

## Studio Compare 预览取帧 — 已实现并合成验证
- bridge 新导出：`DlssNrD3D12_PreviewWanted`、`PreviewSetPaused`、`PreviewPush`、`PreviewCount`。
- renderer 在成功帧后若 compare 窗口打开：GetCurrentImage 取当前 RGBA swapchain → 转 BGR24 top-down；原图 YUV 从最后输入缓存 + PreviewYuvToBgr24；调用 `DlssNrPreviewFrame(... bpp=3 BGR route ...)` 进入现有 ring。
- 移除 `DlssNrPreviewWant` → `D3D12SetOriginalCompare` 的旧旁路（否则处理帧会变原图，无法对比）。主画面继续处理；对比窗口独立显示 orig/proc。
- 测试：DLSSNR_TEST_PREVIEW 模拟打开 g_prevOn，30 帧后 `PreviewCount=8`，GetCurrentImage PASS。
- 性能注意：预览读回走 GetCurrentImage/staging，且会 D3D12WaitIdle；对比模式会更慢，功能验证通过，性能未量化。

## 仍待完成
- 字幕 / OSD（PotPlayer 覆盖验证、ISubRenderCallback / ISubPicAllocatorPresenter3）；PotPlayer64.dll 含 ISubRenderCallback IIDs，但不含 ISubRender11 IIDs。
