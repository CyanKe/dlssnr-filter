#!/usr/bin/env python3
"""Fast native MSVC builder for MPC Video Renderer (x64 Release) using fxc/cl/rc/link.
Avoids MSBuild/ATL-installer dependencies by using deps/mpc-vr/atl_shim/.
"""
import os, sys, shutil, subprocess, xml.etree.ElementTree as ET
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor

ROOT   = Path(__file__).resolve().parent.parent
MPCVR  = ROOT / "deps" / "mpc-vr"
OBJDIR = ROOT / "build" / "mpcvr_obj"
SHDIR  = MPCVR / "_bin" / "shaders"
OUT_AX = ROOT / "app" / "MpcVideoRenderer64.ax"

VCVARS = Path(r"E:\MSVC\Product\VC\Auxiliary\Build\vcvars64.bat")
NS = {"ms": "http://schemas.microsoft.com/developer/msbuild/2003"}

def get_msvc_env():
    cmd = f'cmd /c "call "{VCVARS}" >nul 2>&1 && set"'
    out = subprocess.check_output(cmd, shell=True, text=True, errors="ignore")
    env = {}
    for line in out.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            env[k] = v
    return env

def find_tool(name, env):
    p = env.get("PATH") or env.get("Path") or ""
    hit = shutil.which(name, path=p)
    if not hit:
        raise FileNotFoundError(f"{name} not found in MSVC PATH")
    return hit

def run(cmd, env, cwd=None):
    cmd = list(cmd)
    if cmd[0].lower() in ("cl.exe", "rc.exe", "link.exe"):
        cmd[0] = find_tool(cmd[0], env)
    r = subprocess.run(cmd, env=env, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="ignore")
    if r.returncode != 0:
        print(f"FAILED ({r.returncode}): {cmd}")
        print(r.stdout)
        sys.exit(r.returncode)
    return r.stdout

def ensure_revision_h():
    rev = MPCVR / "revision.h"
    if not rev.exists():
        rev.write_text('#pragma once\n#define REV_DATE 2026.12.26\n#define REV_HASH dlssnr0\n#define REV_BRANCH master\n#define REV_NUM 999\n', encoding="ascii")

def compile_shaders(env):
    SHDIR.mkdir(parents=True, exist_ok=True)
    fxc = Path(r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\fxc.exe")
    if not fxc.exists():
        fxc = Path("fxc.exe")
    tree = ET.parse(MPCVR / "Shaders" / "Shaders.vcxproj")
    jobs = []
    for fx in tree.findall(".//ms:FxCompile", NS):
        if "Include" not in fx.attrib:
            continue
        inc = fx.attrib["Include"]
        src = MPCVR / "Shaders" / inc
        stype = fx.findtext("ms:ShaderType", default="Pixel", namespaces=NS)
        smodel = fx.findtext("ms:ShaderModel", default="4.0", namespaces=NS)
        pfx = {"Pixel": "ps", "Vertex": "vs", "Compute": "cs"}[stype]
        prof = f"{pfx}_{smodel.replace('.', '_')}"
        out = SHDIR / (src.stem + ".cso")
        if not out.exists() or out.stat().st_mtime < src.stat().st_mtime:
            jobs.append([str(fxc), "/nologo", "/O2", "/T", prof, "/Fo", str(out), str(src)])

    # Extra variants from compile_shaders.cmd
    extra = [
        ("ps_3_0", "resizer_mitchell4_x.cso", "d3d9/interpolation_spline4.hlsl", ["/DMETHOD=0", "/DAXIS=0"]),
        ("ps_3_0", "resizer_mitchell4_y.cso", "d3d9/interpolation_spline4.hlsl", ["/DMETHOD=0", "/DAXIS=1"]),
        ("ps_3_0", "resizer_catmull4_x.cso",  "d3d9/interpolation_spline4.hlsl", ["/DMETHOD=1", "/DAXIS=0"]),
        ("ps_3_0", "resizer_catmull4_y.cso",  "d3d9/interpolation_spline4.hlsl", ["/DMETHOD=1", "/DAXIS=1"]),
        ("ps_3_0", "resizer_lanczos2_x.cso",  "d3d9/interpolation_lanczos2.hlsl", ["/DAXIS=0"]),
        ("ps_3_0", "resizer_lanczos2_y.cso",  "d3d9/interpolation_lanczos2.hlsl", ["/DAXIS=1"]),
        ("ps_3_0", "resizer_lanczos3_x.cso",  "d3d9/interpolation_lanczos3.hlsl", ["/DAXIS=0"]),
        ("ps_3_0", "resizer_lanczos3_y.cso",  "d3d9/interpolation_lanczos3.hlsl", ["/DAXIS=1"]),
        ("ps_3_0", "downscaler_box_x.cso",    "d3d9/convolution.hlsl", ["/DFILTER=0", "/DAXIS=0"]),
        ("ps_3_0", "downscaler_box_y.cso",    "d3d9/convolution.hlsl", ["/DFILTER=0", "/DAXIS=1"]),
        ("ps_3_0", "downscaler_bilinear_x.cso","d3d9/convolution.hlsl", ["/DFILTER=1", "/DAXIS=0"]),
        ("ps_3_0", "downscaler_bilinear_y.cso","d3d9/convolution.hlsl", ["/DFILTER=1", "/DAXIS=1"]),
        ("ps_3_0", "downscaler_hamming_x.cso","d3d9/convolution.hlsl", ["/DFILTER=2", "/DAXIS=0"]),
        ("ps_3_0", "downscaler_hamming_y.cso","d3d9/convolution.hlsl", ["/DFILTER=2", "/DAXIS=1"]),
        ("ps_3_0", "downscaler_bicubic05_x.cso","d3d9/convolution.hlsl", ["/DFILTER=3", "/DAXIS=0", "/DA=-0.5"]),
        ("ps_3_0", "downscaler_bicubic05_y.cso","d3d9/convolution.hlsl", ["/DFILTER=3", "/DAXIS=1", "/DA=-0.5"]),
        ("ps_3_0", "downscaler_bicubic15_x.cso","d3d9/convolution.hlsl", ["/DFILTER=3", "/DAXIS=0", "/DA=-1.5"]),
        ("ps_3_0", "downscaler_bicubic15_y.cso","d3d9/convolution.hlsl", ["/DFILTER=3", "/DAXIS=1", "/DA=-1.5"]),
        ("ps_3_0", "downscaler_lanczos_x.cso","d3d9/convolution.hlsl", ["/DFILTER=4", "/DAXIS=0"]),
        ("ps_3_0", "downscaler_lanczos_y.cso","d3d9/convolution.hlsl", ["/DFILTER=4", "/DAXIS=1"]),
        ("ps_3_0", "convert_yuy2.cso",        "d3d9/convert_color.hlsl", ["/DC_YUY2=3"]),
        ("ps_4_0", "ps_resizer_mitchell4_x.cso","d3d11/ps_interpolation_spline4.hlsl", ["/DMETHOD=0", "/DAXIS=0"]),
        ("ps_4_0", "ps_resizer_mitchell4_y.cso","d3d11/ps_interpolation_spline4.hlsl", ["/DMETHOD=0", "/DAXIS=1"]),
        ("ps_4_0", "ps_resizer_catmull4_x.cso", "d3d11/ps_interpolation_spline4.hlsl", ["/DMETHOD=1", "/DAXIS=0"]),
        ("ps_4_0", "ps_resizer_catmull4_y.cso", "d3d11/ps_interpolation_spline4.hlsl", ["/DMETHOD=1", "/DAXIS=1"]),
        ("ps_4_0", "ps_resizer_lanczos2_x.cso", "d3d11/ps_interpolation_lanczos2.hlsl", ["/DAXIS=0"]),
        ("ps_4_0", "ps_resizer_lanczos2_y.cso", "d3d11/ps_interpolation_lanczos2.hlsl", ["/DAXIS=1"]),
        ("ps_4_0", "ps_resizer_lanczos3_x.cso", "d3d11/ps_interpolation_lanczos3.hlsl", ["/DAXIS=0"]),
        ("ps_4_0", "ps_resizer_lanczos3_y.cso", "d3d11/ps_interpolation_lanczos3.hlsl", ["/DAXIS=1"]),
        ("ps_4_0", "ps_downscaler_box_x.cso",   "d3d11/ps_convolution.hlsl", ["/DFILTER=0", "/DAXIS=0"]),
        ("ps_4_0", "ps_downscaler_box_y.cso",   "d3d11/ps_convolution.hlsl", ["/DFILTER=0", "/DAXIS=1"]),
        ("ps_4_0", "ps_downscaler_bilinear_x.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=1", "/DAXIS=0"]),
        ("ps_4_0", "ps_downscaler_bilinear_y.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=1", "/DAXIS=1"]),
        ("ps_4_0", "ps_downscaler_hamming_x.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=2", "/DAXIS=0"]),
        ("ps_4_0", "ps_downscaler_hamming_y.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=2", "/DAXIS=1"]),
        ("ps_4_0", "ps_downscaler_bicubic05_x.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=3", "/DAXIS=0", "/DA=-0.5"]),
        ("ps_4_0", "ps_downscaler_bicubic05_y.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=3", "/DAXIS=1", "/DA=-0.5"]),
        ("ps_4_0", "ps_downscaler_bicubic15_x.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=3", "/DAXIS=0", "/DA=-1.5"]),
        ("ps_4_0", "ps_downscaler_bicubic15_y.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=3", "/DAXIS=1", "/DA=-1.5"]),
        ("ps_4_0", "ps_downscaler_lanczos_x.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=4", "/DAXIS=0"]),
        ("ps_4_0", "ps_downscaler_lanczos_y.cso","d3d11/ps_convolution.hlsl", ["/DFILTER=4", "/DAXIS=1"]),
        ("ps_4_0", "ps_convert_yuy2.cso",       "d3d11/ps_convert_color.hlsl", ["/DC_YUY2=3"]),
        ("ps_4_0", "ps_final_pass_10.cso",      "d3d11/ps_final_pass.hlsl", ["/DQUANTIZATION=1023"]),
        ("ps_4_0", "ps_convert_bitmap_to_pq1.cso","d3d11/ps_convert_bitmap_to_pq.hlsl", ["/DSDR_PEAK_LUM=50"]),
        ("ps_4_0", "ps_convert_bitmap_to_pq2.cso","d3d11/ps_convert_bitmap_to_pq.hlsl", ["/DSDR_PEAK_LUM=30"]),
    ]
    for prof, outname, rel, defs in extra:
        src = MPCVR / "Shaders" / rel
        out = SHDIR / outname
        if not out.exists() or out.stat().st_mtime < src.stat().st_mtime:
            jobs.append([str(fxc), "/nologo", "/O2", "/T", prof, "/Fo", str(out), str(src)] + defs)

    if jobs:
        print(f"Compiling {len(jobs)} shaders...")
        with ThreadPoolExecutor(max_workers=8) as ex:
            list(ex.map(lambda c: run(c, env, cwd=MPCVR / "Shaders"), jobs))

def parse_sources(proj_path):
    tree = ET.parse(proj_path)
    base = proj_path.parent
    return [base / el.attrib["Include"] for el in tree.findall(".//ms:ClCompile", NS) if "Include" in el.attrib]

def main():
    env = get_msvc_env()
    ensure_revision_h()
    compile_shaders(env)

    (OBJDIR / "bc").mkdir(parents=True, exist_ok=True)
    (OBJDIR / "mh").mkdir(parents=True, exist_ok=True)
    (OBJDIR / "vr").mkdir(parents=True, exist_ok=True)

    common_flags = [
        "/nologo", "/c", "/O2", "/Oi", "/MT", "/EHsc", "/std:c++20", "/MP",
        "/D_WINDOWS", "/DWINDOWS", "/DWINVER=0x0601", "/D_WIN32_WINNT=0x0601",
        "/D_USRDLL", "/DNOMINMAX", "/D_WIN64", "/DWIN64", "/DNDEBUG",
        "/D_CRT_SECURE_NO_WARNINGS", "/DUNICODE", "/D_UNICODE",
        "/wd4244", "/wd4267", "/wd4838", "/wd4996",
        f"/I{MPCVR / 'atl_shim'}",
    ]

    # 1. minhook
    mh_srcs = [str(p) for p in parse_sources(MPCVR / "external" / "minhook.vcxproj")]
    mh_objs = [OBJDIR / "mh" / (Path(s).stem + ".obj") for s in mh_srcs]
    if not all(o.exists() for o in mh_objs):
        print(f"Building minhook ({len(mh_srcs)} files)...")
        run(["cl.exe"] + common_flags + [f"/I{MPCVR / 'external' / 'minhook' / 'include'}", f"/Fo{OBJDIR / 'mh'}\\"] + mh_srcs, env)

    # 2. BaseClasses
    bc_srcs = [str(p) for p in parse_sources(MPCVR / "external" / "BaseClasses.vcxproj")]
    bc_objs = [OBJDIR / "bc" / (Path(s).stem + ".obj") for s in bc_srcs]
    if not all(o.exists() for o in bc_objs):
        print(f"Building BaseClasses ({len(bc_srcs)} files)...")
        run(["cl.exe"] + common_flags + [f"/I{MPCVR / 'external' / 'BaseClasses'}", f"/Fo{OBJDIR / 'bc'}\\"] + bc_srcs, env)

    # 3. Resources
    res_out = OBJDIR / "MpcVideoRenderer.res"
    print("Compiling resources...")
    run([
        "rc.exe", "/nologo", "/D_UNICODE", "/DUNICODE", "/DNDEBUG",
        f"/I{MPCVR / 'Include'}", f"/I{MPCVR / 'Source'}", f"/I{MPCVR}",
        f"/fo{res_out}", str(MPCVR / "Source" / "MpcVideoRenderer.rc")
    ], env, cwd=MPCVR / "Source")

    # 4. MpcVideoRenderer sources (with PCH)
    vr_srcs = [p for p in parse_sources(MPCVR / "Source" / "MpcVideoRenderer.vcxproj")]
    pch_src = [p for p in vr_srcs if p.name.lower() == "stdafx.cpp"][0]
    other_srcs = [str(p) for p in vr_srcs if p.name.lower() != "stdafx.cpp"]
    pch_file = OBJDIR / "vr" / "stdafx.pch"
    vr_inc = [
        f"/I{MPCVR / 'Include'}",
        f"/I{MPCVR / 'Source'}",
        f"/I{MPCVR / 'external' / 'BaseClasses'}",
        f"/I{MPCVR}",
        f"/I{ROOT / 'src'}",
    ]
    print("Compiling stdafx.cpp (PCH)...")
    run(["cl.exe"] + common_flags + vr_inc + ["/Ycstdafx.h", f"/Fp{pch_file}", f"/Fo{OBJDIR / 'vr'}\\"] + [str(pch_src)], env)
    print(f"Compiling MpcVideoRenderer ({len(other_srcs)} files)...")
    run(["cl.exe"] + common_flags + vr_inc + ["/Yustdafx.h", f"/Fp{pch_file}", f"/Fo{OBJDIR / 'vr'}\\"] + other_srcs, env)

    all_objs = [str(o) for o in mh_objs + bc_objs] + [str(OBJDIR / "vr" / (p.stem + ".obj")) for p in vr_srcs]
    libs = [
        "kernel32.lib", "user32.lib", "gdi32.lib", "advapi32.lib", "ole32.lib",
        "oleaut32.lib", "uuid.lib", "winmm.lib", "strmiids.lib", "comctl32.lib",
        "dxgi.lib", "d3d11.lib", "d3d9.lib", "dxva2.lib", "d3dcompiler.lib",
        "mfuuid.lib", "dwmapi.lib", "shlwapi.lib", "version.lib", "delayimp.lib",
    ]
    print(f"Linking {OUT_AX}...")
    run([
        "link.exe", "/nologo", "/DLL", "/OPT:REF", "/OPT:ICF",
        f"/DEF:{MPCVR / 'Source' / 'MpcVideoRenderer.def'}",
        "/DELAYLOAD:d3d9.dll", "/DELAYLOAD:dxva2.dll", "/DELAYLOAD:dxgi.dll", "/DELAYLOAD:d3d11.dll",
        f"/OUT:{OUT_AX}",
        str(res_out),
    ] + all_objs + libs, env)
    print(f"SUCCESS: {OUT_AX} ({OUT_AX.stat().st_size:,} bytes)")

if __name__ == "__main__":
    main()
