# Third-party components and redistribution / 第三方组件与再分发

This document is an engineering inventory, **not legal advice**. A component being
downloadable or usable on your own machine does **not** by itself grant permission to
redistribute it in this project's source tree or in binary releases.

本文是工程侧清单，**不构成法律意见**。某个组件可以下载或在本机使用，并不自动表示可以把
它再次放进本项目源码或二进制 Release。

---

## Project source / 项目源码

- The source in `src/` and `tools/` is licensed under **MIT** (see `LICENSE`).
- The repository must **not** contain: NVIDIA runtime DLLs, NVIDIA SDK headers or static
  libraries, model files, logs, `deps/`, or build output (`*.obj`, `*.lib`, `*.exp`).
- `deps/` is a **local development cache**. It is not part of the distributable source.
  It is listed in `.gitignore` for that reason.

- `src/`、`tools/` 中的源码采用 **MIT** 许可（见 `LICENSE`）。
- 仓库**不得**包含：NVIDIA 运行库 DLL、NVIDIA SDK 头文件或静态库、模型文件、日志、
  `deps/`、以及编译产物（`*.obj`、`*.lib`、`*.exp`）。
- `deps/` 只是**本机开发依赖缓存**，不属于可分发源码，因此已在 `.gitignore` 中排除。

---

## Component matrix / 组件清单

| Component | Local use | In this source repo | Public binary redistribution |
| --- | --- | --- | --- |
| This project's own code (`src/`, `tools/`) | MIT | **Yes — that is the point** | Allowed under MIT terms |
| `nvngx_dlssnr.dll` — **community build**, no official public release | The engine; must be placed in `app\` by the user | **No — gitignored** | **Do not redistribute.** Neither NVIDIA's terms nor the community build's provenance permit it; treat as internal-use only |
| NVIDIA NGX runtime — `nvngx_vsr.dll`, `nvngx_truehdr.dll`, `nvngxruntime.dll` | Runs locally once present | **No — gitignored** | **Not permitted.** `LicenseRef-NvidiaProprietary` |
| NVIDIA NGX SDK — headers under `deps/sdk_include/`, `nvsdk_ngx_s.lib` | Needed to **build this filter** (compile-time only — the shipped `dlssnr_dshow.dll` does not load or need the SDK) | **No — gitignored** | **Not permitted** without an express NVIDIA agreement |
| NVIDIA RTX Video SDK 1.1 — `NVVideoEffects.dll`, `NVCVImage.dll`, `nvVFXVideoSuperRes.dll`, `deps/rtx_video_sdk/` | Runs locally once present | **No — gitignored** | **Not permitted** as part of this package |

> **Note on `nvngx_dlssnr.dll`:** this is the one component with no clean answer. It is
> NVIDIA's DLSS "NR" snippet, but the specific binary this project was developed against
> is a **community build** rather than an official NVIDIA release, so we cannot point at
> a licence that clearly grants redistribution — and we cannot point at an official
> download either. The safe position, and the one this repository takes, is: the user
> supplies it, the repository never contains it, and no binary package is published that
> bundles it.
>
> **关于 `nvngx_dlssnr.dll`：** 这是唯一一个没有干净答案的组件。它本身是 NVIDIA 的
> DLSS「NR」组件，但本项目开发所用的那个具体文件是**社区构建版**而非 NVIDIA 官方发行，
> 因此既找不到明确允许再分发的许可，也找不到官方下载渠道。本仓库采取的安全立场是：
> 由用户自行提供、仓库永不包含它、也不发布任何捆绑它的二进制包。

The controlling texts are the exact licence files shipped with each SDK/runtime.
The relevant NVIDIA notices are reproduced in the component headers themselves, e.g.
`nvsdk_ngx.h`:

> SPDX-License-Identifier: LicenseRef-NvidiaProprietary
> NVIDIA CORPORATION, its affiliates and licensors retain all intellectual property and
> proprietary rights in and to this material, related documentation and any modifications
> thereto. Any use, reproduction, disclosure or distribution of this material and related
> documentation without an express license agreement from NVIDIA CORPORATION or its
> affiliates is strictly prohibited.

Note that **use** is listed alongside distribution. That is why `deps/` and every NVIDIA
binary are excluded from the repository: the intent is that the *user* obtains them under
their own NVIDIA entitlement, exactly as they would for any other DLSS-enabled application.

注意其中把 **use** 与 distribution 并列。这正是 `deps/` 与所有 NVIDIA 二进制都被排除在
仓库之外的原因：设计意图是让**用户自行**依其 NVIDIA 授权取得这些文件，与其他任何启用
DLSS 的程序一致。

---

## What the user must supply / 需要用户自备的部分

To run the tool you need, on your own machine:

1. An NVIDIA RTX GPU with a recent driver (this is where the NGX runtimes come from).
2. `nvngx_dlssnr.dll` — the DLSS "NR" snippet. **Not distributed here, and there is
   no official public download for it.** The build this project is developed against
   is a **community build**, not an NVIDIA release, so its provenance and its
   redistribution status are both unclear. Obtain it yourself; do not expect this
   repository to ship it or to tell you where to get it.
3. Nothing else. The filter and its control panel are self-contained: the panel
   is a native Win32 window inside the DLL, so there is **no Python** and no extra
   runtime to install.
4. Optional: the official RTX Video SDK 1.1, only if you want the VSR / TrueHDR paths.
   Source: <https://catalog.ngc.nvidia.com/orgs/nvidia/multimedia/models/dlpp/versions/1.5>

Place the engine DLL **next to `dlssnr_dshow.dll` in `app\`** — the filter resolves
it relative to its own module directory.

要让工具运行，你需要在自己的机器上准备：

1. NVIDIA RTX 显卡 + 较新的驱动（NGX 运行库即来自驱动）。
2. `nvngx_dlssnr.dll` —— DLSS「NR」组件。**本仓库不附带，而且它没有官方公开下载渠道。**
   本项目开发所用的是**社区构建版**，既非 NVIDIA 官方发行，其来源与再分发地位都不明确。
   请自行取得；不要指望本仓库提供它，也不要指望本仓库告诉你从哪里获取。
3. 无需其他运行库。滤镜与控制面板自包含：面板就是 DLL 内的一个原生 Win32 窗口，
   **不需要 Python**，也不需要额外运行时。
4. 可选：官方 RTX Video SDK 1.1（仅在需要 VSR / TrueHDR 时）。
   来源：<https://catalog.ngc.nvidia.com/orgs/nvidia/multimedia/models/dlpp/versions/1.5>

把 NVIDIA 的 DLL 放在 **`app\` 目录下、与 `dlssnr_dshow.dll` 同级** —— 滤镜是按自身
模块目录解析它们的。

---

## Where NR builds are indexed / NR 构建的索引来源

This repository never points at a download for `nvngx_dlssnr.dll`, but the *version index* is not
a secret, and pretending it does not exist would leave users unable to answer "is my copy the
newest one?". The community mirror **[RankFTW/RHI](https://github.com/RankFTW/RHI)** keeps
`dlss_manifest.json` — one `dlssnr` entry per build, newest first — and publishes each build as its
own tag in `rhi-repo` (`dlssnr-310.9.16`, `dlssnr-310.8.SF-v2`, `dlssnr-310.8.Lecram`, ...).
NVIDIA's own [DLSS SDK repository](https://github.com/NVIDIA/DLSS) ships Super Resolution, Ray
Reconstruction and Frame Generation only; **no NR DLL exists in any of its tags**, and NR runtime
versions reach users inside game updates. That is why the mirror is the only usable version list.

`tools/check_dlssnr_update.py` reads exactly those two public artifacts (the manifest JSON and the
`dlssnr-*` tag names) to compare them with the FileVersion of the local DLL. It downloads no
binary, replaces nothing and treats no manifest field as integrity evidence — **the RHI manifest
carries no checksums**, so bytes must be verified against a GitHub release asset digest or your
own hash.

本仓库从不指向 `nvngx_dlssnr.dll` 的下载地址，但**版本索引**不是秘密，装作它不存在只会让用户
无法回答"我这一份是不是最新的"。社区镜像 **[RankFTW/RHI](https://github.com/RankFTW/RHI)**
维护 `dlss_manifest.json`（每个构建一条 `dlssnr` 记录，最新的在最前），并在 `rhi-repo` 里用
`dlssnr-310.9.16`、`dlssnr-310.8.SF-v2`、`dlssnr-310.8.Lecram` 这样的 tag 分别发布。
NVIDIA 自己的 [DLSS SDK 仓库](https://github.com/NVIDIA/DLSS) 只发 Super Resolution、Ray
Reconstruction 与 Frame Generation，**任何 tag 里都没有 NR 这一个 DLL**，NR 运行时的版本是跟着
游戏更新发出去的 —— 所以这份镜像是目前唯一可用的版本清单。

`tools/check_dlssnr_update.py` 读的就是这两个公开产物（manifest 的 JSON 与 `dlssnr-*` 的 tag 名），
与本地 DLL 的 FileVersion 对照。它不下载任何二进制、不替换任何文件，也不把清单里的任何字段
当作完整性凭据 —— **RHI 的 manifest 不带 checksum**，校验字节要靠 GitHub release asset 自带的
digest 或你自己的哈希。

### Acknowledgement / 致谢

**To RankFTW and everyone who keeps the RHI mirror alive:** this project's engine work was
developed build-by-build against what that list indexes — which build carries `WEIGHTS_HT`, which
one adds `WEIGHTS_CC_SMALL_FP8`, which one is RTX 50 only, and which is actually newer than the
copy on disk. Without it none of that comparison exists, and both the model selector in the panel
and the update check in `tools/` would be guessing. Thank you for keeping the index.

**致谢 RankFTW 与维护 RHI 镜像的每一个人：** 本项目的引擎开发是逐版对照那份清单做出来的 ——
哪个构建带 `WEIGHTS_HT`、哪个多一个 `WEIGHTS_CC_SMALL_FP8`、哪个只给 RTX 50、手上这一份是不是
真的更新。没有这份索引，这些对照全都不存在，面板里的模型选择和 `tools/` 里的版本检查也只能靠猜。
谢谢你们把这份索引维护下来。

This is an acknowledgement, **not** a redistribution grant: RHI is a community host, not an NVIDIA
publisher, and the bytes it carries remain NVIDIA's (see the matrix above).

这是**致谢**，不是再分发授权：RHI 是社区宿主而非 NVIDIA 的发布渠道，它承载的文件版权仍归 NVIDIA
（见上表）。

---

## Pre-release checklist / 发布前检查

- [ ] `git ls-files` lists **no** `.dll`, `.lib`, or `.pdf` under the NVIDIA rules.
- [ ] `deps/` is absent from the index (`git ls-files deps` prints nothing).
- [ ] `app/` holds no DLL in the index (only `dlssnr_dshow.ini` is tracked).
- [ ] No logs (`*.log`, `host2_log.txt`, `vfx_log.txt`, `thdr_log.txt`) are tracked.
- [ ] `LICENSE` and this file are present and accurate for the shipped revision.

- [ ] `git ls-files` 中**没有**任何符合 NVIDIA 规则的 `.dll`、`.lib`、`.pdf`。
- [ ] `deps/` 不在索引中（`git ls-files deps` 应无输出）。
- [ ] `app/` 的索引中**没有** DLL（只跟踪 `dlssnr_dshow.ini`）。
- [ ] 没有任何日志（`*.log`、`host2_log.txt`、`vfx_log.txt`、`thdr_log.txt`）被跟踪。
- [ ] `LICENSE` 与本文存在，且与发布版本一致。
