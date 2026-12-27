# Phase 2：GetCurrentImage 与暂停重绘（进度）

## 已实现
- `IBasicVideo::GetCurrentImage(long* pBufferSize, long* pDIBImage)`：遵循 SDK 的调用方缓冲区语义。
  - `pDIBImage == nullptr`：回填所需字节数，返回 S_OK。
  - 缓冲区不足：`*pBufferSize = need`，返回 E_OUTOFMEMORY。
  - 成功：写入 BITMAPINFOHEADER + bottom-up 32-bit BI_RGB DIB；W×H×4 图像；pBufferSize 回填实际大小。
  - 数据源：取当前 swapchain 最新已呈现的 buffer（GetCurrentBackBufferIndex()-1 mod BufferCount），等待 engine idle 后用 D3D12 readback staging 复制；支持 R8G8B8A8_SRGB 格式和 R10G10B10A2；R10 按 10→8 位换算。
- `ApplyRect`：暂停态窗口尺寸/位置变动后调用 `m_swap->Present(0,0)` 重绘（仍保持动态 Subrect/DPI 采集代码原样）。

## 测试
- `tools/test_renderer_stream.cpp` 增加 GetCurrentImage 断言：30 帧后 size query=33,177,640；DIB hr=S_OK, w=3840,h=2160,bits=32,compression=0 → PASS。
- `tools\build_renderer_d3d12.bat` 编译通过。

## 仍未完成
- V3 暂停调参即时刷新（需要参数修订通知 + 保存末帧输入后重渲染）
- 字幕/OSD（PotPlayer 覆盖验证、ISubRenderCallback / ISubPicAllocatorPresenter3）
- 画面对比窗口预览取帧
- HDR10/HLG（SetColorSpace1 + SetHDRMetaData + direct_scale_out/原生路径 HDR 比例重建与色彩校验）
