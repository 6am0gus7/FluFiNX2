#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Builds the native C++ PC preparation engine (nx2-prep / nx2-prep.exe)."""
from __future__ import annotations

import argparse
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
BUILD_DIR = ROOT / "build" / "pc_tool"
EXE_NAME = "nx2-prep.exe" if os.name == "nt" else "nx2-prep"

SOURCES = [
    ROOT / "tools" / "pc_tool" / "nx2_prep.cpp",
    ROOT / "src" / "input.cpp",
    ROOT / "src" / "sw1_container.cpp",
]
HEADERS = [
    ROOT / "tools" / "pc_tool" / "lz4_compress.hpp",
    ROOT / "tools" / "pc_tool" / "fs_detect.hpp",
    ROOT / "include" / "nx2link" / "input.hpp",
    ROOT / "include" / "nx2link" / "crypto.hpp",
    ROOT / "include" / "nx2link" / "lz4b.h",
    ROOT / "include" / "nx2link" / "sw1_container.hpp",
]
ZSTD_C = ROOT / "third_party" / "zstd" / "zstddeclib.c"


def find_compiler(explicit: str | None, c_mode: bool = False) -> str:
    if explicit:
        return explicit
    names = ("gcc", "clang", "cc") if c_mode else ("g++", "clang++", "c++")
    for name in names:
        hit = shutil.which(name)
        if hit:
            return hit
    raise RuntimeError(f"Could not find a {'C' if c_mode else 'C++17'} compiler (tried {', '.join(names)})")


def is_stale(target: pathlib.Path, inputs: list[pathlib.Path]) -> bool:
    if not target.exists():
        return True
    t_mtime = target.stat().st_mtime
    return any(p.exists() and p.stat().st_mtime > t_mtime for p in inputs)


def build(cxx: str | None = None, cc: str | None = None, force: bool = False) -> pathlib.Path:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    zstd_obj = BUILD_DIR / "zstd.o"
    target = BUILD_DIR / EXE_NAME

    if force or is_stale(zstd_obj, [ZSTD_C]):
        c_bin = find_compiler(cc, c_mode=True)
        cmd = [c_bin, "-O2", "-DZSTD_DISABLE_ASM", "-c", str(ZSTD_C), "-o", str(zstd_obj)]
        subprocess.run(cmd, check=True)

    all_inputs = SOURCES + HEADERS + [zstd_obj]
    if force or is_stale(target, all_inputs):
        cxx_bin = find_compiler(cxx, c_mode=False)
        tmp_target = target.with_suffix(target.suffix + ".tmp")
        cmd = [
            cxx_bin,
            "-std=c++17",
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-DNX2_PC_TOOL",
            f"-I{ROOT / 'include'}",
            f"-I{ROOT / 'third_party' / 'zstd'}",
            f"-I{ROOT / 'tools' / 'pc_tool'}",
            *[str(s) for s in SOURCES],
            str(zstd_obj),
            "-o",
            str(tmp_target),
        ]
        if os.name == "nt":
            cmd.extend(["-static-libgcc", "-static-libstdc++"])
        subprocess.run(cmd, check=True)
        os.replace(tmp_target, target)

    return target


def main() -> int:
    parser = argparse.ArgumentParser(description="Build the native nx2-prep engine")
    parser.add_argument("--compiler", help="C++ compiler (default: g++/clang++)")
    parser.add_argument("--cc", help="C compiler for zstd (default: gcc/clang)")
    parser.add_argument("--force", action="store_true", help="Force full rebuild")
    args = parser.parse_args()
    out = build(args.compiler, args.cc, args.force)
    print(out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
