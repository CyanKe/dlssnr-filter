#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_dlssnr_update.py - is the nvngx_dlssnr.dll in app\\ the newest one out there?

WHY THIS NEEDS A SCRIPT
-----------------------
`nvngx_dlssnr.dll` has no entry in NVIDIA's public SDK repository: the DLSS SDK
tree (github.com/NVIDIA/DLSS, latest tag 310.9.16 as of 2026-11-16) ships
nvngx_dlss.dll / nvngx_dlssd.dll / nvngx_dlssg.dll and **no** NR DLL. The NR
runtime reaches users inside game updates, and the community mirror
RankFTW/rhi-repo is the only place that indexes them in one list.

So "is there a newer one?" is answered by comparing two things:

  * the FileVersion of the local DLL, read from its own RT_VERSION resource
    (the same parse tools\\inspect_nr_dll.py does, imported rather than copied),
  * the newest `dlssnr-*` entry the mirror publishes - both the manifest JSON
    and the repo's tag list, because a tag can appear before the manifest is
    refreshed.

THE VERSION IS NOT THE WHOLE STORY
----------------------------------
310.8.0 carries one network (WEIGHTS_HT); 310.9.16 carries two (WEIGHTS_HT +
WEIGHTS_CC_SMALL_FP8) and is the "October 2026 model" with A/B selection.
Builds also differ per architecture: 310.8.0 is RTX 50 only, 310.8.2/310.8.3
cover 20/30/40/50. A newer number that carries no kernels for your card is not
an upgrade - run tools\\inspect_nr_dll.py on the candidate before swapping, and
let the panel's status page confirm what the engine actually built.

Usage:
    python tools\\check_dlssnr_update.py
    python tools\\check_dlssnr_update.py --dll app\\nvngx_dlssnr.dll --json
    python tools\\check_dlssnr_update.py --manifest saved_manifest.json   # offline
    python tools\\check_dlssnr_update.py --no-tags        # manifest only

Exit codes:
    0   local DLL is the newest build the mirror knows about (or unknown/absent)
    10  a newer build is published
    11  local DLL is newer than anything the mirror carries (report it upstream)
    2   could not read the local DLL, or no source could be reached
"""

import argparse
import json
import re
import sys
import urllib.error
import urllib.request
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from inspect_nr_dll import read_version        # noqa: E402  (same directory)

REPO_ROOT = HERE.parent
DEFAULT_DLL = REPO_ROOT / "app" / "nvngx_dlssnr.dll"
MANIFEST_URL = "https://raw.githubusercontent.com/RankFTW/RHI/main/dlss_manifest.json"
TAGS_URL = "https://api.github.com/repos/RankFTW/rhi-repo/tags?per_page=100"
USER_AGENT = "dlssnr-filter-update-check"
NUMVER_RE = re.compile(r"(\d+(?:\.\d+){1,3})")


def parse_version(text):
    """"310.9.16 (20/30/40/50)" -> (310, 9, 16); "310.8.SF-v2" -> (310, 8)."""
    m = NUMVER_RE.search(str(text or ""))
    if not m:
        return ()
    return tuple(int(p) for p in m.group(1).split("."))


def cmp_versions(a, b):
    """-1 / 0 / 1, padding the shorter tuple with zeros."""
    n = max(len(a), len(b))
    a = a + (0,) * (n - len(a))
    b = b + (0,) * (n - len(b))
    return (a > b) - (a < b)


def fetch(url, timeout):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT,
                                              "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def local_build(path):
    if not path.is_file():
        return None
    data = path.read_bytes()
    info = read_version(path, data)
    ver = info.get("FixedFileVersion") or info.get("FileVersion") or ""
    return {
        "path": str(path.relative_to(REPO_ROOT) if path.is_relative_to(REPO_ROOT) else path),
        "bytes": len(data),
        "fixed": info.get("FixedFileVersion", ""),
        "fileversion": info.get("FileVersion", ""),
        "version": parse_version(info.get("FixedFileVersion") or info.get("FileVersion")),
    }


def manifest_builds(raw):
    doc = json.loads(raw.decode("utf-8-sig"))
    out = []
    for e in doc.get("dlssnr") or []:
        label = str(e.get("version", ""))
        out.append({"label": label, "version": parse_version(label),
                    "url": e.get("url", ""), "source": "manifest"})
    return out


def tag_builds(raw):
    tags = json.loads(raw.decode("utf-8-sig"))
    out = []
    for t in tags:
        name = str(t.get("name", ""))
        if not name.lower().startswith("dlssnr-"):
            continue
        label = name[len("dlssnr-"):]
        out.append({"label": label, "version": parse_version(label),
                    "url": "https://github.com/RankFTW/rhi-repo/releases/tag/" + name,
                    "source": "tags"})
    return out


def newest(builds):
    best = None
    for b in builds:
        if not b["version"]:
            continue
        if best is None or cmp_versions(b["version"], best["version"]) > 0:
            best = b
    return best


def main():
    try:
        sys.stdout.reconfigure(errors="replace")
    except Exception:
        pass

    ap = argparse.ArgumentParser(description="Check the local nvngx_dlssnr.dll against the RankFTW/RHI mirror.")
    ap.add_argument("--dll", type=Path, default=DEFAULT_DLL, help="local DLL (default: app\\nvngx_dlssnr.dll)")
    ap.add_argument("--manifest", type=Path, help="read a saved dlss_manifest.json instead of fetching (offline)")
    ap.add_argument("--no-tags", action="store_true", help="skip the rhi-repo tag list")
    ap.add_argument("--timeout", type=float, default=20.0)
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args()

    report = {"checked_at": datetime.now().isoformat(timespec="seconds"),
              "local": None, "builds": [], "sources": {}, "newest": None,
              "verdict": "", "code": 0}

    # ---- local ------------------------------------------------------------
    try:
        report["local"] = local_build(a.dll)
    except Exception as e:                       # unreadable / not a PE
        print(f"cannot read {a.dll}: {e}", file=sys.stderr)
        return 2

    # ---- mirror -----------------------------------------------------------
    builds = []
    if a.manifest:
        try:
            builds += manifest_builds(a.manifest.read_bytes())
            report["sources"]["manifest"] = str(a.manifest)
        except Exception as e:
            print(f"cannot parse {a.manifest}: {e}", file=sys.stderr)
    else:
        try:
            builds += manifest_builds(fetch(MANIFEST_URL, a.timeout))
            report["sources"]["manifest"] = MANIFEST_URL
        except Exception as e:
            report["sources"]["manifest"] = f"unreachable: {e}"

    if not a.no_tags and not a.manifest:
        try:
            builds += tag_builds(fetch(TAGS_URL, a.timeout))
            report["sources"]["tags"] = TAGS_URL
        except Exception as e:
            report["sources"]["tags"] = f"unreachable: {e}"

    # De-duplicate on (version, label) keeping the first occurrence (manifest wins).
    seen, unique = set(), []
    for b in builds:
        key = (b["version"], b["label"])
        if key in seen:
            continue
        seen.add(key)
        unique.append(b)
    builds = sorted(unique, key=lambda b: (len(b["version"]), b["version"]), reverse=True)
    report["builds"] = builds
    report["newest"] = newest(builds)

    local = report["local"]
    if not builds:
        report["verdict"] = "no mirror data: cannot compare (local build untouched)"
        report["code"] = 0 if local else 2
    elif not local:
        report["verdict"] = "no local DLL: nothing to compare, mirror state listed below"
        report["code"] = 0
    else:
        c = cmp_versions(local["version"], report["newest"]["version"])
        if c < 0:
            report["verdict"] = f"update available: {local['fixed']} -> {report['newest']['label']}"
            report["code"] = 10
        elif c == 0:
            report["verdict"] = f"up to date: {local['fixed']} is the newest build the mirror carries"
            report["code"] = 0
        else:
            report["verdict"] = (f"local {local['fixed']} is newer than the mirror's "
                                 f"{report['newest']['label']} - worth reporting upstream")
            report["code"] = 11

    if a.json:
        print(json.dumps(report, indent=2))
        return report["code"]

    # ---- human output -----------------------------------------------------
    print("local")
    if local:
        print(f"  {local['path']}")
        print(f"  version : {local['fixed'] or '?'}   FileVersion={local['fileversion'] or '?'}")
        print(f"  size    : {local['bytes']:,} bytes ({local['bytes'] / 1048576:.1f} MiB)")
    else:
        print(f"  (missing: {a.dll})")

    print("\nmirror")
    for name, state in report["sources"].items():
        print(f"  {name:9s}: {state}")
    if builds:
        print()
        for b in builds:
            mark = "  <- newest" if b is report["newest"] else ""
            print(f"  {b['label']:26s} {b['source']:8s}{mark}")

    print("\nverdict")
    print(f"  {report['verdict']}")
    print("  note: a higher number alone is not an upgrade - check the networks and the"
          " per-architecture kernels with tools\\inspect_nr_dll.py before swapping.")
    return report["code"]


if __name__ == "__main__":
    raise SystemExit(main())
