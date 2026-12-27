# Phase 2 收尾记录（接受已知限制）

日期：2026-12-27
用户裁决：**选 1 —— 接受在 PotPlayer 外部滤镜接入方式下不支持原生字幕/OSD 的已知限制，结束 Phase 2。**

## Phase 2 已完成项目
- Dynamic Subrect + EditJoint + 显示器/窗口自适应（另一 Agent 基线）；90% 缩放已验证。
- flow 接入动态 Subrect：HLSL flow 可用；NVOF 选项在直出路径显式回退 HLSL。
- HDR10 / HLG：`SetColorSpace1`、`SetHDRMetaData`、`direct_scale_out` HDR 比例重建；PQ/HLG/PQ+90% 合成测试通过。
- V3 暂停调参即时刷新：`paused V3 refresh 3840x2160 P010 (rev=3)`，CLOCK_TEST PASS。
- 画面对比窗口预览：D3D12 处理帧 + 原图送入 Studio Compare ring；模拟 30 帧 `PreviewCount=8`。
- `IBasicVideo::GetCurrentImage`（调用方 DIB 缓冲区，3840×2160 32-bit PASS）；暂停窗口重绘。
- Phase 1 代码审查 4 个底层 Bug 修复（时钟/暂停 Seek、关闭开关直通、frameWait 句柄、rcSource/stride）。
- 统一回归：58 项属性测试 PASS；engine selftest ALL CHECKS PASSED；CLOCK_TEST、padding、stream+GetCurrentImage PASS。

## 已知限制（用户接受）
- **PotPlayer 原生字幕 / OSD 在该 renderer 的外部滤镜接入方式下不可用。**
  - 实际测试：字幕不显示，按 Tab 的 OSD 也不显示。
  - 日志：graph 中只有 Source / LAV Video / DLSSNR D3D12 Video Renderer / 音频链路；无字幕 filter，PotPlayer 从未 QueryInterface(ISubRender)。
  - 我们已实现并 Mock 验证 ISubRender → D3D9 离屏字幕 → layered overlay，但 PotPlayer 根本不调用。
  - 播放/OSD 期间 PotPlayer 查询了未公开的私有 IID（46623AC5-…、A04C8154-…、D2842331-…），不在 Windows SDK、COM 注册表或 madVR 公开头文件，Sourcegraph 亦无定义，无法安全实现。
- flow 性能：90% Subrect 下合成测试约 31–39 FPS，未达 60fps（功能可用）。
- 未做：最终压力总验收、`exp_dynamic_res/` 清理、Git 提交（按约定由另一 Agent 统一收尾）。

## 收尾决定
- Phase 2 功能范围按“已完成 + 上述已接受限制”关闭；无需再实现 PotPlayer 原生字幕/OSD。
