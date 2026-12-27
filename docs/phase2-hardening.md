# Phase 2 启动：Phase 1 代码审查 4 个底层 Bug 修复与第 1 项部分进展

日期：2026-12-27

## 已修并验证

### 1. 时钟同步与暂停 Seek
- `CDlssNrRendererFilter::Run(REFERENCE_TIME start)` 保存 `m_tStart`。
- `OnInputNewSegment(s,e,rate)` 保存 `m_segStart/m_segRate`。
- `WaitForPts` 用 `IReferenceClock::AdviseTime(m_tStart, adjustedStreamTime, m_ptsEvent, &cookie)` 替代 Sleep 轮询；rate!=1 时按 `segStart + (tStart-segStart)/rate` 调整。
- Pause/FlushEnd/NewSegment 设置 `m_pausedPreroll=1`：暂停下的第一帧立即渲染（不等待时钟），成功后清 preroll；下一帧在 `WaitForSingleObject(m_wakeEvent, INFINITE)` 阻塞，Run/Stop/Flush 唤醒。
- 实测（tools/test_renderer_clock.cpp，使用真实 CLSID_SystemClock）：warm 后 30fps 的 Receive 用时约 21.43/32.43ms（PTS 间隔 333333）；Pause+NewSegment 后首帧 2.72ms 立即出帧；第二帧阻塞超过 180ms，Run 后立即放行；CLOCK_TEST PASS。

### 2. 关闭开关直通 / 对比模式
- `dlssnr::Options` 新增 `enabled=true`；Engine::OptsLocked 写入 m_optEnabled，SetEnabled 变更为 PushOptions()。
- `D3D12ProcessToSwapChain` 计算 bypass = !opt.enabled || g_directOriginalCompare。bypass 时只做：上传→nv12_to_rgba→CopyResource→Present；不 EnsureFeatures、不调用 NGX/外推；toRgba 使用全分辨率（scale 设置被忽略）。
- 新增 `D3D12SetOriginalCompare(bool)`，由 dshow 桥接每帧把 `DlssNrPreviewWant()`（画面对比窗口状态）传入。
- 实测（临时 INI enabled=0，随后完整恢复）：日志出现 `d3d12 direct: enabled=0 or compare -> original passthrough (NGX skipped)`，5 帧 RESULT PASS。

### 3. 句柄泄露
- `ReleaseSwapchain()` 在释放 swapchain 前对 `m_frameWait` 调用 CloseHandle 并置空；置 m_rendererReady=false。

### 4. Padding Stride 与 rcSource
- 新增 `VideoGeometry { w,h (rcSource), bufW,bufH,stridePx=abs(biWidth), left,top }`；GetVideoGeometry 校验 rcSource 不越界。
- OnReceive 使用 strideBytes = stridePx * bpp、UV 平面起点 strideBytes * bufH、Y/UV 偏移 = rcSource.left/top；传给引擎的 width/height 为可见 rcSource 宽高。
- 实测（tools/test_renderer_padding.cpp）：临时 P010 媒体类型 biWidth=4096、rcSource=3840×2160；日志 `media type: 3840x2160 (buf 4096x2160 stride 4096 rc 0,0)`，5 帧 PASS，无绿边/斜纹的几何条件。

## 第 1 项进展
- 多层：`layers=2, extrap=100` 合成 4K P010 90 帧 PASS；但 gpu_hw=33.50ms / NGX=33.09ms，约 30.5 FPS，功能可用但 60fps 性能不达标。
- 外推+多层：已新增“NGX 前把原图代理 copy 到 texOrig，zc_out 写入空闲的 dst 纹理”路径，并移除旧门禁。临时 `layers=2, extrap=210` 30 帧 PASS，不再出现 unsupported V3 config。
- 目前仍 unsupported/保留上一帧：`scalePct != 100`（90% 缩放）、`flowMode != 0`、HDR transfer。

## 回归
- tools/run_property_tests.bat：45 passed, 0 failed。
- tools/run_engine_selftest.bat：ALL CHECKS PASSED。
- src/ 行数：10093（上限 10219）。
- 临时修改的 INI 已恢复：enabled=1, layers=1, extrap=210, procscale=100, flow=0, proc enable=0。
- 新增测试：tools/test_renderer_clock.cpp、tools/test_renderer_padding.cpp（build/ 下对应 exe）。
