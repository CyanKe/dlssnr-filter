# Phase 2：字幕 / OSD（ISubRender → D3D9 离屏 → layered overlay）

## 发现
- PotPlayer64.dll 有 ISubRender 和 ISubRenderCallback..3 的 D3D9 系 IID；没有 ISubRender11 IID。

## 实现
- `CDlssNrRendererFilter` 继承并 QueryInterface `ISubRender`；`SetCallback` 保存 callback，创建 D3D9 设备，调 callback->SetDevice(dev)。
- `EnsureSubtitleDevice`：隐藏 STATIC window + Direct3DCreate9 + CreateDevice(HAL, hardware VP, multithread, FPU preserve, windowed 16x16)。
- `RenderSubtitleOverlay`：每成功帧后调用；创建/缓存 D3D9 A8R8G8B8 render target 与 SYSTEMMEM surface，尺寸为当前视频子窗口 client（ASPECT-FIT 后的显示区域）。
  - Clear transparent → BeginScene → QI Callback3 的 RenderEx2（否则 Callback2 RenderEx，否则 Callback Render）→ EndScene。
  - GetRenderTargetData → LockRect → premultiplied BGRA 复制 → 检查 alpha。
  - 有 alpha 时创建 top-level owned WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW (WS_POPUP) 窗口，UpdateLayeredWindow(AC_SRC_OVER, AC_SRC_ALPHA)，屏幕坐标由 ClientToScreen 得出；alpha 全 0 时隐藏。
- 不修改 D3D12/HDR/Subrect 主链路。SetCallback(null) 隐藏 overlay；窗口失效有保护。
- 保留 QueryInterface tattle 日志：`QueryInterface(ISubRender) -> S_OK`。

## 测试
- Mock ISubRenderCallback2 测试（DLSSNR_TEST_SUBTITLE=1）：30 帧 → `mock renders=30`；日志：`ISubRender::SetCallback` → `subtitle D3D9 device ready` → `ISubRender::SetDevice hr=0` → `subtitle overlay first shown 711x400`。
- 先前 child 窗口加 WS_EX_LAYERED 会 CreateWindow 错误 87，已改成 top-level owned overlay 后成功。
- 合成流 GetCurrentImage / SDR 回归仍 PASS。

## 待用户验证
- PotPlayer 实际调用我们的 ISubRender 是否发生（log QueryInterface(ISubRender)->S_OK + SetCallback）。
- 加载 build/dlssnr_subtitle_probe.srt 后字幕是否显示；Tab OSD 是否显示（OSD 可能仍由 PotPlayer 自绘）。
