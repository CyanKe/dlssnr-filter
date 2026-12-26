# 方案 A 零拷贝路径分阶段探针结果

测量日期：2026-12-27。对象：4K60 AV1 10-bit 测试片，DLSSNR 100%，
3840×2160，MPC-VR 8-bit 输出，当前“AMD 610M 硬解”组合。
本配置中 MPC-VR 收到的是**系统内存样本**（`copy_d3flag=0`），不是
`IMediaSampleD3D11`；因此 `CopySample` 走的是 `MemCopyToTexSrcVideo`
（Map + 行拷贝 + Unmap）路径。

## 探针怎么开

- 默认关闭；只有进程环境里设置 `DLSSNR_PROBE=1` 时才写
  `app/dlssnr_probe.log`。不开这个变量时处理路径不变。
- 主要代码：
  - `deps/mpc-vr/Source/DlssNrProbe.h`：QPC 累计、D3D11 timestamp query 环、60 帧窗口输出
  - `deps/mpc-vr/Source/DX11VideoProcessor.cpp`：`ProcessSample` / `Render` / `Process` /
    `CopySample` 各段计时
  - `deps/mpc-vr/Source/DlssNrBridge.h`：共享纹理拷贝、Signal/Flush、引擎调用、等待计时
  - `deps/mpc-vr/Source/VideoRenderer.cpp`：`Receive` 入口、`PrepareReceive`、`WaitForRenderTime`
  - `src/dlssnr_engine.cpp`：`zc timing` 原有窗口追加 CPU 记录/提交/NGX 调用计时
- 输出字段和源代码里的 `Field` 名一一对应；探针自身每个窗口的边界开销
  `probe_boundary` 约 0.015 ms，已从探针的 `period` 中扣除。

## 六次 probe-on 运行的总账

`period − gpu_hw` 六次平均分别为 4.04、4.06、4.27、4.11、4.13、4.15 ms。
窗口间 GPU 频率/负载会让绝对值从 18.18 ms 漂到 19.11 ms，但差值稳定在约 4.1 ms。
因此“~4.1 ms”不是单一常量，下面按第 6 次稳定运行（13 个 60 帧窗口）拆开：

| 项目 | ms | 说明 |
|---|---:|---|
| 周期 `period` | 19.109 | 探针扣除自身边界开销后的 60 帧平均 |
| D3D12 `gpu_hw` | 14.994 | pre 0.107 + ngx 14.764 + post 0.122 |
| **`period − gpu_hw`** | **4.115** | 本次要解释的残差 |
| ↳ 提交前端 | 1.376 | 从 `ProcessSample` 入口到 D3D12 命令提交完（`br_fn` 返回到位） |
| ↳ D3D11 输出拷贝 | 0.263 | D3D11 GPU timestamp：`gpu_out` |
| ↳ GPU 完成后的空档 | 2.476 | 用减法得到，落在样本返回后的 `recvgap` 内 |

闭环：1.376 + 14.994 + 0.263 + 2.476 = 19.109 ms。
第 1 次运行（18.177 period / 14.183 gpu_hw）对应为
1.487 + 14.183 + 0.258 + 2.249 = 18.177 ms，结构相同。

### 1.376 ms 提交前端里面

| 操作 | ms | 来源 |
|---|---:|---|
| `CopySample` 的 CPU 上传路径 | 0.569 | 其中 `copy_cpupath` = 0.567，`copy_meta` = 0.001 |
| ↳ `MemCopyToTexSrcVideo`（Map/行拷贝/Unmap） | 0.567 | `copy_cpupath`；当前是系统内存样本 |
| `Render` 调用 `Process` 之前的零碎工作 | 0.025 | `rpre` |
| `Process` 进入 bridge 之前的零碎工作 | 0.023 | `procpre`，其中 `vpsub` 0.018 |
| bridge 总耗时 | 0.761 | 含下面四项 |
| ↳ D3D11 `Signal` | 0.177 | `sig_call` |
| ↳ D3D11 `Flush` | 0.006 | `flush` |
| ↳ `DlssNrZc_Process` → 引擎记录/提交 | 0.567 | `br_fn`；引擎 `rec_cpu` 0.481 + `sub_cpu` 0.081 |
| ↳ ↳ 其中 NGX `EvaluateFeature` 的 CPU 调用 | **0.338** | `eval_cpu`，已包含在 `rec_cpu` 里 |
| ↳ D3D11 fence Wait 入队 | 0.002 | `br_wait`，这是 GPU 侧等待，不是 CPU 阻塞 |
| bridge 内其它 | ~0.009 | 差值 |

小计（到 `br_fn` 完成）：
0.569 + 0.025 + 0.023 + 0.761 − 0.002 = **1.376 ms**。

### D3D11 GPU 侧（D3D11 timestamp）

- `gpu_vp` 单独读数为 0.000；`gpu_cpin`（VP 之后的输入共享拷贝）为 0.124。
  这个 0 不能解读为 VP 免费：硬件视频引擎的 Blt 没有被这一对 timestamp
  单独拆出来；保守把 0–0.124 ms 视作“VP + 输入拷贝”的整个 D3D11 前置 GPU 量级。
- `gpu_out` 0.263：D3D11 `Wait` 之后的 backbuffer 拷贝。
- `gpu_post` 0.000：本次 `DrawSubtitles` 等可测 GPU 量为 0。

### 为什么说剩下 2.5 ms 是“GPU 完成后的空档”

- 这次运行的 `after`（本帧 `ProcessSample` 退到下一帧 `ProcessSample` 进）= 9.134 ms。
- 其中 `recvgap`（上一帧 `ProcessSample` 退到下一次 `Receive` 进）= 9.012 ms；
  `Receive` 前准备 0.007 ms，`WaitForRenderTime` 仅 0.013 ms。
- 也就是说，剩下的大头不是 MPC-VR 的某个函数里，而是样本退回去之后、下一次
  `Receive` 进来之前的等待/上游（源/解码器/PotPlayer）节拍。
- 对照实验：把 DLSSNR 的 `enabled` 临时设为 0（测完已恢复并校验哈希：
  `enabled=1` 已还原）时，`period=16.664`、60.0 fps、`render=0.179 ms`、
  `recvgap=8.016 ms`、`WaitForRenderTime=7.86 ms`。说明源/解码器本身可以
  以 60 fps 供帧；是 DLSSNR 开启后渲染线程被占用更久，源线程补下一帧的
  8–9 ms 与渲染块叠加越过了 16.67 ms。
- 因此不能把 `Present` 单次阻塞（本次 8.515 ms）直接加到 4.1 ms 里：
  `Present` 的大半时间与 GPU 工作重叠。`WaitForRenderTime`/`Present`/
  `recvgap` 之间是相互挤占的时间，不是独立相加的开销。

## 对“绕过 D3D11VP”的含义

- 直接命中并可能省掉的是 D3D11 VP + 输入拷贝这 0–0.124 ms 的 GPU 量级，
  外加很小的一点 CPU（`vpsub` 0.018 等）；D3D11 输出拷贝 0.263 ms 仍需保留。
- **最大的已命名单项 CPU 上传 0.567 ms 不会被这次绕过消掉**：当前给 MPC-VR 的
  是系统内存帧，MPC-VR 还在 Map/拷贝/Unmap；D3D12 引擎之后也必须从某个
  已上传的纹理读取。除非同时改成真正的 D3D11 零拷贝解码样本，否则它还在。
- D3D12 记录+提交 0.56 ms（其中 NGX Evaluate CPU 0.34 ms）、D3D11 Signal
  0.18 ms，以及 2.5 ms 的 GPU 后空档，也不在“绕过 D3D11VP”的作用域里。
- 结论：仅按这次测得的构成，绕过 D3D11VP 的收益是 ~0.1–0.2 ms 量级，
  不是 1 ms 量级；在动它之前，更值得先查的是系统内存上传路径、NGX
  Evaluate 的 CPU 记录成本以及上游样本节拍。方案 B 若仍接收系统内存帧，
  同样躲不开上传成本。
