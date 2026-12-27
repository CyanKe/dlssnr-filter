# Phase 2：flow（光流）接入动态 Subrect — 本轮进度

## 已完成
- 在 `dlssnr_engine_d3d12.inl` 的 toRgba 之后、NGX 之前，对 `flowMode != 0` 调用引擎已有的 `RecordHlslOpticalFlow(cl, W, H, SW, SH, effectiveReset)`。
- flow 金字塔仍为全尺寸；`RecordHlslOpticalFlow` 会把结果上采样到当前动态 `SW×SH` 子矩形，并在 NGX 之前恢复原 root constants（W/H/SW/SH、Gain 等）以及 `DLSSNR.MVecScaleX/Y=1.0`。
- `DirectSetSubrectParams(SW,SH)` 会设置 MVecSubrect；flow 的 `zeroMV` 与当前 Subrect 参数兼容。
- flow 已从“unsupported V3 config”门禁移除。
- `flowMode=2 (NVOF)` 在动态 Subrect 直出路径内显式回退到 HLSL flow（一次 ELog）；不冒充 NVOF 硬件路径。

## 验证
- `flow=1 + proc enable=1 / procscale=90 + rescap=0`，4K P010 合成流 120 帧 PASS，日志：`dynamic Subrect hot-resize 3840x2160 -> 3456x1952`，并无 unsupported。
  - 但实测 `gpu_hw≈25.6–30.4ms`、约 31–39 FPS（`ngx=24.5–29.8`），未达到 60fps；flow 当前功能可用，性能不达标。
- `flow=2 + 90%`，4K P010 合成流 30 帧 PASS，日志：“NVOF selected; dynamic Subrect direct path uses HLSL flow fallback”。
- 回归：prop tests 58 passed, 0 failed；engine_selftest ALL CHECKS PASSED。
- 临时测试的 INI 已恢复：flow=0、procenable=0、procscale=50、layers=2/model=0 等 baseline 值保持原样（由另一 Agent 设置）。

## 尚未完成（继续做）
- 字幕与 OSD（PotPlayer 覆盖验证、ISubRenderCallback / ISubPicAllocatorPresenter3）
- 画面对比窗口预览取帧
- HDR10 / HLG（SetColorSpace1 + SetHDRMetaData + direct_scale_out/原生路径 HDR 比例重建与色彩校验）
- IBasicVideo::GetCurrentImage
- 暂停态窗口重绘 / V3 暂停调参即时刷新
