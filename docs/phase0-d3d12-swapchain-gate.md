# 方案 B Phase 0：独立纯 D3D12 SwapChain 基准记录

最终状态：**Phase 0 GO（2026-12-27）**。首轮按题面字面判据为 FAIL，其经过与后台对照作为历史保留；用户接受修正判据后，第二次全屏门禁与 PresentMon 均已通过，见 §8。Phase 1 自此开始。

## 1. 交付物

- `renderer_d3d12/bench_d3d12_swapchain.cpp`：独立 Win32 + D3D12 基准。
- `tools/build_bench_d3d12_swapchain.bat`：MSVC 构建；输出 `build/bench_d3d12_swapchain.exe`。
- `build/phase0_fullscreen_gate_p010.*`：已获用户同意的 180 秒无边框全屏门禁原始数据。
- `build/phase0_hidden4_mmcss_p010.*`：180 秒隐藏窗口 MMCSS 对照。
- `build/phase0_warm15_hidden.*`：15 秒预热 + 15 秒稳定段对照。
- `build/phase0_hidden_uncapped_p010.*` / `..._hidden_uncapped.*`：无上限吞吐诊断。
- `build/tools/PresentMon-2.6.1-x64.exe`：仅用于后续呈现模式验证，未加入运行依赖。

该基准把现有 `src/dlssnr_engine.cpp` include 到单独的测试翻译单元，直接使用引擎的
`g.dev` / `g.queue`、PSO、描述符、Y/UV 纹理和 NGX feature。这样测得的是引擎真实的 D3D12
设备和转换/NGX 路径；没有改 `src/`，也没有新增引擎导出（Phase 1 才需要正式 ABI）。

每帧路径：

```
system-memory NV12/P010
  -> CPU CopyRowsToUpload (write-combined upload heap)
  -> CopyTextureRegion -> yTex/uvTex
  -> nv12_to_rgba (nv12_to_rgba PSO)
  -> NGX EvaluateFeature (1 layer, 100%, SDR BT.709 limited)
  -> CopyResource -> IDXGISwapChain3 back buffer
  -> Present(1, 0)
```

SwapChain：4 buffers，`DXGI_SWAP_EFFECT_FLIP_DISCARD`，
`DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING`，
每帧等待 frame-latency waitable object，`SetMaximumFrameLatency(3)`。
显示：主屏 `\\.\DISPLAY2`，Redmi 27 NU，3840x2160 @ 60.000 Hz，SDR；
SwapChain 输出格式 NV12 路线为 R8G8B8A8_UNORM、P010 路线为 R10G10B10A2_UNORM，
设置 `DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709`。

每个命令槽用 5 个 D3D12 timestamp：上传/拷贝、转换、NGX、backbuffer 写回；
CPU 侧另外用 QPC 记录等待、上传、录制、Present。**Waitable/vsync 等待不计入 gpu_hw。**

## 2. 两个已定位的测量陷阱

1. **同时录制超过 2 个 NGX 帧会崩溃。** 初版使用 4 个在途命令槽，前两帧成功，第 3 帧在
   `EvaluateFeature` 内抛 C++ 异常（0xE06D7363 / 退出 0xC0000409）。把在途帧限制到
   `kPipeSlots=2`（与现有 `SubmitFrame` 相同）后，短测与 10,800 帧长跑均不再出现该崩溃。
   不能把这个错误算成“4K60 压不进 16.67 ms”。
2. **在 60 Hz 锁定下用 `period - gpu_hw` 当开销是无效的。** 本测试中
   `period = 16.6676 ms`、`gpu_hw = 13.4595 ms`，差值 3.2081 ms 中绝大部分是
   frame-latency waitable 的 13.6456 ms 垂直同步空闲。GPU 越快，这个“残差”反而越大。
   真正要看非重叠开销，应在同一管线关闭垂直同步/用 `Present(0, ALLOW_TEARING)` 做
   吞吐测试：P010 `15.4584 - 15.4420 = 0.0164 ms`，NV12 `15.0605 - 15.0469 = 0.0137 ms`。
   方案 A 的 `period - gpu_hw` 是 4.1 ms 是因为它当时在 19.1 ms/帧的过载区；方案 B 已经
   回到 60 Hz 锁定区，两者不能沿用同一个减法。

## 3. 已获授权的一次完整全屏门禁

时间：2026-12-27（Asia/Shanghai），用户明确选择“现在开始全屏门禁（约 3 分钟）”。
运行前后没有并行基准，也没有其他可见窗口操作；窗口退出后主屏立即恢复。

命令：

```powershell
.\build\bench_d3d12_swapchain.exe --fullscreen --p010 --seconds 180 --warmup 5 `
  --csv build\phase0_fullscreen_gate_p010 --engine-log build\phase0_fullscreen_gate_p010_engine.log
```

结果（`build/phase0_fullscreen_gate_p010.summary.txt`）：

| 指标 | 数值 |
|---|---:|
| 实测 / 目标帧数 | 10,800 / 10,800 |
| 实测时长 | 180.010 s |
| 平均 period | 16.667627 ms |
| 平均 FPS | 59.996542 |
| GPU gpu_hw | 13.459507 ms |
| ↳ upload DMA | 0.114920 ms |
| ↳ NV12/P010→RGBA | 0.126522 ms |
| ↳ NGX | 13.113955 ms |
| ↳ backbuffer 写回 | 0.104110 ms |
| CPU 上传 | 2.257069 ms |
| CPU 录制（含 NGX 调用） | 0.460096 ms |
| Present CPU | 0.302275 ms |
| waitable 等待 | 13.645630 ms |
| 最大单帧 period | 33.711400 ms |
| late drops（>25 ms） | 1 |
| 最大 60 帧窗平均 | 16.761223 ms |
| 最大滚动 60 帧平均 | 16.955142 ms |
| period−gpu_hw | 3.208121 ms |
| Present 非 S_OK / occluded | 0 / 0 |
| **按题面逐字判据** | **FAIL**（exit 2） |

`gpu_hw` 13.46 ms 说明 GPU 侧确实有余量，也复现了题面估计的 13.4–14.8 ms 量级。
但唯一 late drop 来自第 603 帧（`eval_cpu_ms=16.93`）导致第 604 帧
`period=33.7114 ms`；包含它的 60 帧窗口平均达到 16.7612 ms，另外 `period−gpu_hw`
字面值 3.2081 ms 不超过 1.20 的要求也不可能在 60 Hz 锁定下成立。

## 4. 后台对照：那个孤立尖峰是什么

所有 15–20 秒 P010/NV12 对照都在**约第 603/604 帧**出现同一次 `EvaluateFeature` 内停等，
随后一帧 period 约 28–35 ms；线程周期计数只消耗约 0.4–0.7 ms CPU，说明主要是
off-CPU/阻塞等待，而不是算力过载。关闭进度输出、把预热改为 1 秒、换 NV12，均不改变
触发帧；使用 MMCSS “Games” critical 也不消除。它只在每次进程起始约 10 秒出现一次，
不是每 60 帧或每 10 秒复发。

- `build/phase0_hidden4_mmcss_p010.*`（180 s + 5 s warmup）：10,800 帧，period 16.667218 ms，
  59.998015 FPS，gpu_hw 14.642136 ms，max 60f-window 16.699355 ms；仍然只有第 604 帧
  max_frame 28.8318 ms / late_drops 1。第 603 帧 eval wall=12.4457 ms、thread cycles=768,960。
- `build/phase0_warm15_hidden.*`（15 s warmup 后测 15 s）：同一第 604 帧停等落在 warmup；
  稳定段 900 帧，period 16.667436 ms，59.997232 FPS，gpu_hw 14.816887 ms，
  max_frame 17.5627 ms，late_drops **0**，max 60f-window 16.678423 ms。
- 还有一次非隔离的 180 s 隐藏跑（`phase0_hidden3_p010`）与当时的目录扫描重叠：
  period 16.670266 ms / 59.987047 FPS / late_drops 3 / max_frame 50.5114 ms；
  不能作为隔离证据，已标注为受污染样本。

结论：**5 秒预热太短**；一次性起始停等被记入门禁。计划中“热态下不出现持续掉帧”的
意图可以由 15 秒预热 + 稳态段满足，但“late_drops == 0”的最终验收需要明确是否允许
把这类一次性的起始停等留在 warmup。目前未获得第二次全屏运行的授权，所以没有重跑，
也没有把修正口径当成已批准。

复盘：把 `phase0_hidden4_mmcss_p010` 的 10,800 帧按 15 s warmup 重切（只取 frame≥900，剩余
10,200 帧 / 170 s）后，period 16.667181 ms、59.998148 FPS、late_drops 0、最大 60 帧窗
16.699355 ms、最大单帧 19.6027 ms。说明剔除这次一次性起始停等后，已有 170 s 稳态样本无
late drop；最大窗距 16.70 ms 门限只剩 0.000645 ms，复跑仍需观察。基准的默认 warmupSec
现已改为 15 秒。

## 5. 修正后的建议判据（待用户确认）

将两种测量分开，不能再用锁定 60Hz 的周期减 GPU 时间：

1. **锁定 60Hz 的 3 分钟全屏稳态**：15 s warmup、180 s 测量；每 60 帧窗平均
   `period <= 16.70 ms`、整体 `>=59.9 FPS`、`late_drops==0`、无持续掉帧；等待
   waitable，`Present(1,0)`。并用 PresentMon 检查呈现模式与显示间隔。
2. **无上限吞吐残差**：同一管线 `Present(0, ALLOW_TEARING)`，`period-gpu_hw <= 1.20 ms`；
   已有隐藏结果 P010 0.0164 ms、NV12 0.0137 ms，均通过。更好的做法是在下一次得到授权时
   同时在无边框全屏做一小段 uncapped 吞吐取样。

待下一次授权的全屏命令：

```powershell
# 另开一个仅后台的 PresentMon 抓取，不抢窗口，在 bench 之前启动。
.\build\tools\PresentMon-2.6.1-x64.exe --process_name bench_d3d12_swapchain `
  --timed 210 --terminate_after_timed --output_file build\phase0_pm_fullscreen.csv

.\build\bench_d3d12_swapchain.exe --fullscreen --mmcss --p010 --seconds 180 --warmup 15 `
  --csv build\phase0_fullscreen_gate2_p010 --engine-log build\phase0_fullscreen_gate2_engine.log
```

PresentMon 的隐藏窗口小样本已经验证可用：模式为 `Composed: Flip`（隐藏窗口当然不是
Independent Flip），说明该工具可以读取 PresentMode；全屏样本尚未采集。

## 6. 基线与工具链复核

- MSVC：`E:\MSVC\Product\VC\Auxiliary\Build\vcvars64.bat`，Windows SDK 10.0.28000。
- 该机主屏 3840x2160@60；副屏 2560x1600@300；当前 SDR（HDR supported but not enabled）。
- D3D12 device/queue 是现有引擎按厂商 ID 选中的 NVIDIA adapter（RTX 5070 Ti Laptop GPU，
  driver 621.40；用户给的“RTX 5070 Ti”是此机的实际 GPU 型号）。
- 没有改 `src/`；`src/` Measure-Object -Line 为 **10,079**（上限 10,219）。
- 现有 `tools\run_property_tests.bat`：**45 passed, 0 failed**。
- 现有 `tools\run_engine_selftest.bat`（未改源的现有 exe）：
  **ALL CHECKS PASSED**，含 async 与 sync bit-identical 检查。
- 现有 `MpcVideoRenderer64.ax` 未动。
- 未注册新滤镜、未改 PotPlayer、未写 Phase 1 胶水。

## 7. 第二轮前的未完成项（现已闭环）

- 第一轮按题面字面判据是 FAIL；没有擅自放行，也没有据此启动 Phase 1。原始证据保留。
- 当时未验证无边框全屏是否为 Independent Flip；第二轮已由 PresentMon 验证，见 §8。
- 第一轮后用户选择了“先不重跑，继续后台诊断”，所以只做了隐藏窗口诊断；没有把隐藏窗口当成最终门禁。
- 第一轮的 `period−gpu_hw` 3.2081 ms 是 60 Hz 锁定下的 vsync 空闲，不是剩余开销。此解释和“分别用锁定周期+uncapped 残差判定”的修正判据已被用户接受。

## 8. 第二轮全屏门禁（最终 GO）

用户明确接受修正判据、允许再次占用主屏，并指示通过后直接进入 Phase 1。

```powershell
# 先启动后台 PresentMon（不占窗口），2 秒后启动全屏 bench。
.\build\tools\PresentMon-2.6.1-x64.exe --session_name DshPhase0Gate2 ^
  --process_name bench_d3d12_swapchain --timed 240 --terminate_after_timed ^
  --terminate_on_proc_exit --no_console_stats ^
  --output_file build\phase0_pm_fullscreen_gate2.csv

.\build\bench_d3d12_swapchain.exe --fullscreen --mmcss --corrected-gate --p010 ^
  --seconds 180 --warmup 15 --csv build\phase0_fullscreen_gate2_p010 ^
  --engine-log build\phase0_fullscreen_gate2_engine.log
```

结果（`build/phase0_fullscreen_gate2_p010.summary.txt`，退出码 0）：

| 指标 | 数值 |
|---|---:|
| 预热 / 实测 | 900 / 10,800 帧 |
| 实测时长 | 180.005 s |
| 平均 period | 16.667127 ms |
| 平均 FPS | 59.998342 |
| GPU gpu_hw | 13.138521 ms |
| ↳ upload DMA / 转换 | 0.113650 / 0.126887 ms |
| ↳ NGX | 12.800628 ms |
| ↳ backbuffer 写回 | 0.097356 ms |
| CPU 上传 / 录制 / Present | 2.272334 / 0.410840 / 0.218513 ms |
| waitable 等待 | 13.762811 ms |
| 最大单帧 period | 24.908600 ms |
| late_drops（>25 ms） | 0 |
| 最大 60 帧窗平均 | 16.676188 ms |
| 最大滚动 60 帧平均 | 16.803697 ms |
| period−gpu_hw（vsync 空闲，仅诊断） | 3.528606 ms |
| Present 非 S_OK / occluded | 0 / 0 |
| corrected gate | **PASS**（`full_gate_pass=1`） |

PresentMon（`build\phase0_pm_fullscreen_gate2.csv`）共 11,698 行：

- `Hardware: Independent Flip`：**11,694** 帧。
- `Composed: Flip`：仅启动阶段 4 帧；之后一直 Independent Flip。
- 显示间隔：中位 16.6678 ms，p95 16.8081 ms，p99 16.8904 ms，最大 17.3552 ms；
  >20 ms 0 帧，>25 ms 0 帧。

**判定：Phase 0 GO。** 60 Hz 锁定的周期/FPS/late_drop/Independent Flip 判据全部通过；
无上限吞吐残差沿用用户已接受的 P010 0.0164 ms / NV12 0.0137 ms 证据并通过 <=1.20 ms。
`period−gpu_hw` 字面值在锁定模式下继续只作诊断，不再用作开销判据。Phase 1 开始。
