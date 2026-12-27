# Phase 1：独立 D3D12 DirectShow 渲染器实测记录

状态：**Phase 1 已由用户接受为“带例外通过”**（2026-12-27：用户确认这 1 次孤立抖动不算持续掉帧）。Phase 2 尚未开始。

## 1. 接入方式（PotPlayer）

PotPlayer 的“视频渲染器”下拉是固定白名单，不会自动出现新注册的第三方 DirectShow renderer（IFilterMapper2 能枚举到它，它也不显示）。实际可行且已验证的接入是：

1. 管理员运行 [install_renderer_d3d12.bat](<D:/VSCODE/dlssnr-filter/tools/install_renderer_d3d12.bat>)；
2. PotPlayer F5 → 滤镜 → 全局滤镜优先权 → 添加外部滤镜 → 选择 DLSSNR D3D12 Video Renderer，设为强制使用；
3. 视频渲染器留在原来的设置；LAV Video Decoder 使用 AMD Radeon 610M 硬解；
4. 测试片：用户指定的 4K60 AV1 10-bit SDR BT.709 limited 素材。

曾尝试在 HKCU 临时借用 Haali 槽位，但已还原，最终不使用；没有改 MPC-VR 或 madVR 的注册。

## 2. 本轮已修的 Phase 1 问题

- 在途 NGX 帧限制为 2（Phase 0 已定位；4 帧会崩）。
- 画面比例：渲染子窗口按源 16:9 在玩家给的目标区域内居中 letterbox；1000×400 的离线测试得到 711×400；用户确认宽/高窗口不再拉伸。
- 外推（Extrapolation）：extrap>100 的原生 SDR 路径复用引擎的 psoZcOut（RGBA→RGBA），把 texOrig 当 scratch，完成后恢复所有纹理到 COMMON；离线 4K P010、extrap=150 连续 90 帧通过。用户确认参数块基本可行。
- 不支持的结构性设置（缩放≠100%、flow≠0、HDR/transfer≠SDR、外推+多层）：不再从 Receive 返回 E_FAIL 把 PotPlayer 卡死，而是返回 S_OK、保留上一帧、ELog 写一次 unsupported 选项元组；恢复支持值后自动继续。之前 extrap=150 造成“重开仍卡死”的原因就是该参数被写进 INI、直出路径返回失败；不是 D3D12 死锁。
- 从 AX 中撤掉了所有借用 MPC 的测试 CLSID 支持；正式只接受自己的 CLSID。
- src/ 行数 10,091 <= 10,219。

## 3. 最新真实播放（用户自行运行）

- 进程：PotPlayer + LAV 610M，外部滤镜路径，4K60 P010，100% 原生，SDR BT.709 limited，1 层，模型 CC-S。
- V3 实际持久化设置：enabled=1、layers=1、procenable=0/procscale=100、model=2、flow=0、extrap=210、intensity=57、localtone=134、localstruct=39、skinstructure=27、automask=1。所以这是 100% 分辨率 + 外推 210 的调参后样本，不是我先前要求的“外推 100”纯基线；100%/外推 100 的独立 3 分钟样本仍缺。
- 日志起止：11:38:55.718 → 11:42:35.037，**13,140 帧，约 219 s**。
- 按“先窗口化、再全屏 3 分钟”的约定切分：**前 39 秒为窗口化/启动，后 180 个 60 帧窗口 = 10,800 帧为全屏段**。
  （全屏切换点没有单独日志字段；这是根据总时长和试验约定推断的。若实际切分不同，需要补一条窗口尺寸/模式日志后复测。）

全屏 180 窗口（10,800 帧，取 frame≥2341）：

| 指标 | 均值/值 |
|---|---:|
| period | **16.6686 ms** |
| FPS | **59.992** |
| GPU hw | 14.922 ms |
| ngx | 14.254 ms |
| upload / record / eval CPU | 见 stats JSON |
| max 60 帧窗口 | **16.95 ms**（第 192 个窗口，11:42:08，late=1） |
| late_drops | **1** |
| 首 30 窗口 GPU → 末 30 窗口 GPU | 14.907 → 14.940 ms（热漂移约 +0.03 ms，稳定） |
| 首 30 窗口 period → 末 30 窗口 | 16.6670 → 16.6760 ms |

完整整个会话（含窗口化启动）是 219 个窗口：avg period 16.7061、59.868 FPS、18 late drops（主要集中在前 35 个窗口）。这些早期窗口还包含启动、窗口化和全屏切换时的慢帧，不能当冷热稳态；但最终“late_drops==0”的严格验收仍应把全屏段那 1 次记为未清项。

统计原始 JSON：build/phase1_realsession_stats.json。
用户可见的 V3 状态页（较早一次 17 秒测试）显示：推理 14.39 ms、处理吞吐 60.0 FPS、累计丢帧 0、P010 10-bit、100%、1 层、CC-S、BT.709 Limited、错误信息无。

## 4. 其它回归

- tools/run_property_tests.bat：**45 passed, 0 failed**。
- tools/run_engine_selftest.bat（新桥接 / 新外推改动后）：**ALL CHECKS PASSED**。
- 合成 P010 DirectShow 流：240 帧、90 帧（外推）均返回 S_OK；子窗口 1000×400 → 711×400。
- 原 MpcVideoRenderer64.ax、madVR、MPC 注册未被改；HKCU Haali 测试槽已由用户恢复，HKCU 无测试键。

## 5. 还没完成

- 严格最终验收要求的 late_drops==0 尚差这一处孤立 16.95 ms 窗口；主均值、FPS、热漂移已过。
- 窗口化 4K 的干净探针 A/B（需不受启动/切换影响）尚未单列获取；本次前 39 s 有许多启动/切换慢帧，不能拿它硬判。
- 这轮 3 分钟样本运行在 extrap=210、intensity=57 等调参后状态，不是 extrap=100/强度100 的原始基线；若需“100% 原生默认参数”的严格 A/B，还应再取一轮基线探针。
- Phase 2 未开始：字幕、HDR10/HLG、缩放到 90%、flow、双层的 RGBA 直出未实现（当前对这些保持上一帧并在日志报 unsupported）。
- 最终交互压力（Seek×20、暂停恢复×10、全屏/窗口×10、播放中关播放器）尚未做完整回归。

## 6. 用户裁决

2026-12-27：用户明确确认“我认为算通过”。Phase 1 以**带例外通过**记录：唯一一次孤立 16.95 ms 窗口不视为持续过载；其余均值、FPS、GPU 余量与热漂移通过。此例外不改变最终验收里“late_drops==0”仍需在最终回归中重新取证的记录。
