# dlssnr-filter

**将 NVIDIA 神经渲染网络（DLSS "NR"）接入 DirectShow 播放器（PotPlayer / MPC-BE / MPC-HC），支持播放与暂停实时调参。**

在 **RTX 5070 Ti Laptop + `nvngx_dlssnr.dll 310.9.16.0`（默认 `CC-S` 网络）** 下，采用独立纯 D3D12 渲染器（方案 B，`app\DlssNrRenderer64.ax`）可实现 **4K 60fps 100% 满帧直出（`13.4 ~ 14.6 ms` GPU / `59.99 ~ 60.0 FPS`）**。

### 核心特性

- **纯 D3D12 直出零回读（方案 B）**：`NV12/P010 上传 → 计算着色器 → NGX DLSSNR → EditJoint/直拷 → IDXGISwapChain3::Present`，跳过 GPU→CPU 回读与 D3D11/EVR 桥接，无上限吞吐残差 `< 0.02 ms`。
- **单 Feature 动态 Subrect 热切换 + `EditJoint`（σs=0.9）**：支持手动比例与**显示器 / 窗口物理分辨率自适应上限**（任意 16px 对齐、高 DPI 物理像素换算、500ms 拖拽防抖）；分辨率热切换耗时 **`0.7 ~ 1.1 ms`**（零会话重建），5×5 边缘感知 `EditJoint` 消除 2px 神经棋盘格与噪点沸腾。
- **~0.5 秒秒开直通 + 解耦异步热身**：冷启动 `~0.5 s` 即出 60fps 原画（同进程切视频/切分辨率 `~25 ms`），后台低优先级线程异步初始化 NGX 后零顿挫切入；总开关关闭（`enabled=0`）时**完全跳过 NGX 加载**。
- **零额外每帧 CPU 拷贝 + 播放/暂停即时调参**：暂停拖动 V3 面板滑块直接复用显存 `yTex/uvTex` 重绘主画面并联动独立分屏对比窗；支持 `NV12` / `P010`、BT.601/709/2020、HDR10/HLG、非方形像素 DAR（`IBasicVideo2`）与 `IBasicVideo::GetCurrentImage`。
- **多层串联**：最多 8 层串联，每层拥有独立参数与独立 NGX Feature（独立时域历史，避免平坦区帧频脉动）。

---

## 所需文件

```text
app\dlssnr_dshow.dll          ← 本仓库编译产物（GPU 引擎 + V3 面板 + 托盘 + 传统 Transform 滤镜）
app\DlssNrRenderer64.ax       ← 本仓库编译产物（方案 B 独立纯 D3D12 视频渲染器，4K60 推荐）
app\dlssnr_dshow.ini.template ← 配置模板（面板运行时写回 app\dlssnr_dshow.ini，不进仓库）
app\nvngx_dlssnr.dll          ← ★ 需自行准备（推荐 310.9.16.0+ 以启用 CC-S 快速网络）
app\nvngxruntime.dll          ← ★ 随上者一起取得
```

> **本仓库不含、也不得再分发任何 NVIDIA 二进制**，详见 [`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md)。缺失上述两个 DLL 时滤镜自动降级为原画直通。

---

## 编译、注册与接入

### 1. 编译

需要 Visual Studio 2022（C++ 工作负载）与编译期 **NVIDIA NGX SDK**（不进仓库，运行时不加载）：

```text
deps\sdk_include\   nvsdk_ngx.h 等头文件
deps\sdk_lib\       nvsdk_ngx_s.lib
```

```bat
tools\build.bat                 :: 生成 app\dlssnr_dshow.dll
tools\build_renderer_d3d12.bat  :: 生成 app\DlssNrRenderer64.ax
```

将 `nvngx_dlssnr.dll` 与 `nvngxruntime.dll` 放入 `app\` 目录。

### 2. 注册（管理员权限）

```bat
tools\register_renderer_d3d12.bat    :: 注册方案 B 独立 D3D12 渲染器（反注册：unregister_renderer_d3d12.bat）
tools\register_filter.bat            :: 注册传统 Transform 滤镜（反注册加 /u）
```

> 所有滤镜均注册为 `MERIT_DO_NOT_USE`，不会被播放器自动插入，避免影响系统其他 DirectShow 链路。

### 3. 三种接入路线

| 路线 | 组件 | 4K60 实测能力（RTX 5070 Ti + 310.9.16 `CC-S`） | 字幕 / OSD | 适用场景 |
| --- | --- | --- | --- | --- |
| **方案 B：独立 D3D12 渲染器（推荐）** | `app\DlssNrRenderer64.ax` | **4K 100% 满帧 60.0 FPS**（`gpu_hw 13.4–14.6 ms`） | PotPlayer 外部滤镜下不支持原生字幕/OSD | 极致性能、纯 4K60、窗口自适应 |
| **方案 A：MPC-VR 零拷贝桥接** | `tools\mpc_vr_overlay\` → `MpcVideoRenderer64.ax` | 90% 稳 60 FPS；100% 约 53–56 FPS（D3D11/同步链残差 ~4.1 ms） | **支持** PotPlayer 原生字幕/OSD | 需要字幕/OSD 且兼顾性能 |
| **传统 Transform 滤镜** | `app\dlssnr_dshow.dll` | 75% 稳 60 FPS；100% 约 40–50 FPS（含 GPU→CPU 回读） | **支持**（挂在 EVR / MPC-VR 前） | 兼容老播放器或简单挂载 |

**PotPlayer 接入方案 B（推荐）**：
1. `选项 → 滤镜控制 → 全局滤镜优先权 → 添加外部滤镜`，选择 `app\DlssNrRenderer64.ax`（`DLSSNR D3D12 Video Renderer`），设为**强制使用**。
2. 解码器无品牌绑定，任何可输出系统内存 **`NV12`（8-bit）** 或 **`P010`（10-bit）** 的解码器均可生效（如 LAV D3D11/DXVA2 Copy-Back、软解等；若强锁纯 Native 硬解无法输出内存帧则会绕过）。双显卡笔记本推荐 LAV 选用**核显 Copy-Back** 解码，把独显算力留给 DLSSNR，并关闭 PotPlayer 内置图像处理滤镜。
3. **已知限制**：在 PotPlayer 外部滤镜优先权模式下，PotPlayer 不调用公开字幕接口（`ISubRender`），只查询未公开私有 IID，因此方案 B 不显示 PotPlayer 原生字幕与 Tab OSD（详见 [`docs/phase2-closure.md`](docs/phase2-closure.md)）。

---

## 控制面板与关键参数

播放时系统托盘自动出现图标（无需 Python / 额外进程）：双击打开 V3 控制面板，右键可快速开关、切模型/层数、查看日志；面板内可打开独立的分屏对比窗口（节流推帧 + 持久化读回缓冲，关闭时零开销）。

配置文件 `app\dlssnr_dshow.ini`（模板见 `app\dlssnr_dshow.ini.template`）：

| 键 | 范围 / 默认 | 说明 |
| --- | --- | --- |
| `enabled` | `0/1`（默认 `1`） | 总开关；`0` 时原画直通且不加载 NGX |
| `layers` | `1–8`（默认 `1`） | 串联层数；第 2..8 层参数带 `layer<N>_` 前缀 |
| `style` / `intensity` | `0–3` / `0–100` | 风格与强度（`>100%` 为网络死区） |
| `localtone` / `localstruct` | `0–200`（默认 `100`） | 局部色调 / 局部结构 |
| `skinstructure` / `automask` | `0–200` / `0–1` | 皮肤结构（需 `automask=1` 生效）与自动遮罩 |
| `procenable` / `procscale` | `0/1` / `25–100` | 手动降分辨率开关与比例（方案 B 走动态 Subrect，~1 ms 热切换） |
| `rescap` / `rescapmul` | `0–2` / `0–1` | 方案 B 分辨率上限：`0`=视频原分辨率、`1`=显示器物理上限、`2`=窗口物理上限（500ms 防抖、高 DPI 换算、720p 下限）；`rescapmul=1` 与 `procscale` 叠乘 |
| `procups` | `0–2`（默认 `2`） | `2`=Log2 改变量 + 5×5 `EditJoint`（σs=0.9, σr=0.5，去 2px 棋盘格）；`1`=改变量双线性；`0`=经典放大 |
| `extrap` | `100–400`（默认 `100`） | 算术外推倍率（约 `0.4 ms`，近似 2/3/4 层对应 `180/240/285`，不等价于真实叠层） |
| `model` | `0–8`（默认 `0`） | `0`=DLL 默认（310.9.16 为 `CC-S`）、`1`=`WEIGHTS_HT`、`2`=`WEIGHTS_CC_SMALL_FP8`、`3–8`=原始预设号 |
| `flow` | `0–2`（默认 `0`） | 抗闪烁光流：`0`=关、`1`=HLSL 金字塔、`2`=硬件 NVOF（直出路径回退 HLSL） |
| `hdrprotect` | `0–100`（默认 `90`） | HDR10/HLG 比例重建高光保护 |
| `dropframes` / `maxlagms` | `0/1` / `ms` | 传统 Transform 滤镜超时丢帧保同步策略 |

---

## 实测性能数据

测试平台：**RTX 5070 Ti Laptop GPU**、驱动 616.56、`nvngx_dlssnr.dll 310.9.16.0`（默认 `CC-S` 网络）。
*(注：早期文档中的 4K `34.7 ms / 29 fps` 是旧 `310.8.0 WEIGHTS_HT` 重网络 + 旧单线程串行 Transform 滤镜的历史基线。)*

### 1. 方案 B 独立纯 D3D12 渲染器（`DlssNrRenderer64.ax` + `310.9.16 CC-S`）

| 场景 / 档位 | 网络 Subrect | GPU 耗时（`gpu_hw`） | 稳态周期 / 帧率 | 说明 |
| --- | --- | ---: | ---: | --- |
| **4K60 全屏门禁（P010 100%，3 分钟）** | `3840×2160` | **`13.46 ms`**（NGX `13.11 ms`） | **`16.67 ms / 59.998 FPS`** | 10,800 帧稳态；无上限残差 **`0.016 ms`**（NV12 `0.014 ms`） |
| **4K60 实时流回归（P010 100%）** | `3840×2160` | **`14.53 ms`**（NGX `14.11 ms`） | **`16.35 ~ 16.67 ms / 60.0 FPS`** | 零额外每帧 CPU 拷贝，`sched_ms = 0.04 ms`，`late_drops = 0` |
| **4K60 + 90% 动态 Subrect + `EditJoint`** | `3456×1952` | **`12.58 ms`**（NGX `11.48 ms`） | **`16.67 ms / 60.0 FPS`** | `EditJoint` + 输出仅 `0.72 ms` |
| **4K → 2K 动态 Subrect** | `2560×1440` | **`6.26 ms`** | **60.0 FPS 满帧** | 窗口自适应典型负载 |
| **4K → 1080p 动态 Subrect + `EditJoint`** | `1920×1080` | **`3.88 ~ 4.20 ms`** | **60.0 FPS 满帧** | 噪点沸腾/时域稳定度追平 4K→1080 超采，耗时降 ~3.5× |
| **4K → 720p 下限 Subrect** | `1280×720` | **`2.21 ms`** | **60.0 FPS 满帧** | 窗口自适应最小下限 |
| **原画直通（热身期 / `enabled=0`）** | `3840×2160` | **`0.32 ms`** | **60.0 FPS 满帧** | 冷启动 **`0.52 ~ 0.72 s`** 出首帧；同进程切视频/切格式 **`~25 ms`** |
| **动态 Subrect 热切换延迟** | 任意 16px 对齐 | **`0.69 ~ 1.10 ms`** | **零掉帧** | 对比重建 Feature（`172 ~ 196 ms`）提速 ~180× |

### 2. 1080p 多层串联对比（`tools\run_engine_selftest.bat`，稳态 60 帧）

| 层数 | `310.9.16 CC-S`（现行默认） | `310.8.0 HT`（旧重网络） | 1080p60 能否满帧 |
| --- | ---: | ---: | --- |
| 1（默认） | **`5.46 ms`** | 9.2 ms | **满帧 60 FPS** |
| 2 | **`9.75 ms`** | 17.6 ms | **满帧 60 FPS** |
| 3 | **`14.08 ms`** | 26.0 ms | **满帧 60 FPS** |
| 4 | **`18.39 ms`** | 34.5 ms | ~54 fps |

- **时域稳定性**：1920×1080 60 帧稳态下，1 层 / 2 层平坦区逐帧标准差仅 **0.018 / 0.026** 灰阶（峰峰值 **0.078 / 0.108**）。
- **4K 高负载项**：4K 100% 2 层 `gpu_hw ≈ 33.5 ms`（~30 FPS），4K 75% 2 层约 `17.8 ms`；光流 `flow != 0` 在 4K 90% 下约 `31–39 FPS`。
- **`EditJoint` 去棋盘格效果**（2D FFT 频谱 & 光流二阶时域闪烁实测）：2px 棋盘格峰值能量 `4.05 → 1.13`，1080p Subrect 时域沸腾指标（`8.35 / 2.941`）追平 4K 处理后下采 1080p（`8.33 / 2.948`）。
- 完整探针与阶段报告见 [`docs/dlssnr-zero-copy-probe.md`](docs/dlssnr-zero-copy-probe.md)、[`docs/phase0-d3d12-swapchain-gate.md`](docs/phase0-d3d12-swapchain-gate.md)、[`docs/phase1-d3d12-directshow-renderer.md`](docs/phase1-d3d12-directshow-renderer.md) 与 [`docs/ENGINEERING_NOTES.md`](docs/ENGINEERING_NOTES.md)。

---

## 验证与工具

| 用途 | 入口 | 说明 |
| --- | --- | --- |
| 构建 / 注册 | `tools\build.bat`、`tools\build_renderer_d3d12.bat`、`tools\register_renderer_d3d12.bat` | 编译与注册引擎 DLL 与方案 B 渲染器 |
| CPU 属性测试（58 项） | `tools\run_property_tests.bat` | 无 GPU 依赖：INI/层逻辑、自适应分辨率与防抖、NV12/P010 边界、丢帧策略、SIMD 逐字节、COM |
| GPU 引擎自检 | `tools\run_engine_selftest.bat` | 像素级校验参数生效、多层独立性、异步双缓冲逐位一致、模型预设与双次 Shutdown |
| 方案 B 渲染器回归 | `tools\test_renderer_clock.cpp`、`test_renderer_padding.cpp`、`test_renderer_stream.cpp` | 30fps 时钟/暂停 Seek/V3 暂停刷新、Padding/Stride、对比预览与 `GetCurrentImage` |
| 纯 D3D12 门禁基准 | `tools\build_bench_d3d12_swapchain.bat` | 独立 SwapChain 4K60 门禁与无上限残差测量 |
| 实时遥测 | `python tools\read_telemetry.py` | 读取共享内存实时指标 |
| DLL 侦查与更新检查 | `python tools\inspect_nr_dll.py`、`tools\check_dlssnr_update.bat` | 解析本地 `nvngx_dlssnr.dll` 内置权重并对照 RankFTW/RHI 清单检查新版（不下载/不替换 DLL） |

---

## 致谢

本项目能够顺利推进，首要致谢 **RankFTW / [RHI](https://github.com/RankFTW/RHI)**。

**RankFTW / RHI** 是社区唯一将 DLSS「NR」运行时按版本索引起来的镜像（`dlss_manifest.json` 与 `rhi-repo` 的 `dlssnr-*` tag）。由于 NVIDIA 官方 [DLSS SDK](https://github.com/NVIDIA/DLSS) 不提供 NR DLL 与版本目录，本项目的逐版对照（310.8.0 `HT` vs 310.9.16 `CC-S`）、多模型切换及 `check_dlssnr_update.py` 均得益于此。

> 致谢不等于授权：镜像上的二进制版权仍归 NVIDIA，本仓库据此**不收录、也不再分发任何 NVIDIA 文件**（见 [`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md)）。

---

## 授权

自有代码采用 **MIT**（见 [`LICENSE`](LICENSE)）。
本仓库**不包含、也不得再分发**任何 NVIDIA 软件，详见 [`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md)。

DLSS、RTX Video 是 NVIDIA Corporation 的商标与技术。本项目与 NVIDIA 无隶属关系，亦未获其背书。
