# Phase 2：HDR10 / HLG 直出与颜色状态（进度）

## 已实现
- `direct_scale_out` 增加 HDR 分支：`YuvFloatToRgb(sY,sUV)` → PQ/HLG linear → `HdrLinearToProxy` → 对缩放 path 用 `EditBilinear/EditJointDirect` → `ApplyHdrRatio`（包含 Gain 外推与 HdrProtect）。
- HDR 不再从 `unsupported` 门禁拒绝；未缩放 HDR 走 direct scale_out Mode=0（raw NGX ratio），缩放 HDR 走 editPack path（procUps=0 时强制等价 bilinear edit）。
- `needOrigProxy` 在 HDR 多层时保存原代理；缩放 path 使用原 `g.editPack`。
- 新导出 `DlssNrD3D12_GetColorState`；渲染器 `UpdateSwapchainColorState()` 依据 transfer 设置 `SetColorSpace1`：PQ→`DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020`，HLG→`DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020`，SDR→G22 P709；HDR 时 QI `IDXGISwapChain4` 调 `SetHDRMetaData` 写 Rec.2020 primaries/white point、peak luminance。
- 色域空间不受支持时写日志并不静默使用错误 space。

## 验证
- PQ 1000nit 未缩放：30 帧 PASS；日志 `swapchain HDR space tf=1 cs=12 peak=1000 SetHDRMetaData hr=0x00000000`。
- HLG：30 帧 PASS；日志 `tf=2 cs=17 peak=1000 SetHDRMetaData hr=0`。
- PQ + 90% dynamic Subrect（editPack path）：60 帧 PASS；net 3456x1952，`gpu_hw≈25.9ms`。
- SDR 合成流 30 帧 PASS，GetCurrentImage PASS；property tests 58 passed；engine selftest ALL CHECKS PASSED。
- 临时 HDR 配置仅用 `DLSSNR_TEST_HDR` 环境开关在测试进程调用 `DlssNrZc_Configure`，没有改持久化 INI。

## 仍在进行
- 字幕 / OSD；对比预览；V3 暂停调参的真实 UI 验证（已编译/合成 smoke）。
