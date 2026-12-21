#!/usr/bin/env python3
"""
Cross-compile statically recompiled PowerPC game code (from your legally acquired
Xbox 360 copy of The Darkness) into Android arm64-v8a libdarkness_code.so.

Usage:
    python3 android/tools/build_game_code.py \
        --gen generated/game \
        --ndk $ANDROID_NDK_HOME \
        --out android/out/libdarkness_code.so \
        --jobs 8
"""
from __future__ import annotations

import argparse
import concurrent.futures
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path


def find_clang(ndk: Path, api: int) -> Path:
    system = platform.system().lower()
    host_tag = {
        "linux": "linux-x86_64",
        "darwin": "darwin-x86_64",
        "windows": "windows-x86_64",
    }.get(system, "linux-x86_64")
    suffix = ".cmd" if system == "windows" else ""
    clang = ndk / "toolchains" / "llvm" / "prebuilt" / host_tag / "bin" / f"aarch64-linux-android{api}-clang++{suffix}"
    if not clang.exists() and system == "darwin":
        alt = ndk / "toolchains" / "llvm" / "prebuilt" / "darwin-arm64" / "bin" / f"aarch64-linux-android{api}-clang++{suffix}"
        if alt.exists():
            return alt
    return clang


def compile_one(args: tuple[Path, Path, Path, list[str]]) -> tuple[Path, int, str]:
    clang, src, obj, flags = args
    cmd = [str(clang), *flags, "-c", str(src), "-o", str(obj)]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    return src, proc.returncode, proc.stderr


def main() -> int:
    parser = argparse.ArgumentParser(description="Build ARM64 Android libdarkness_code.so from generated/game")
    parser.add_argument("--gen", type=Path, required=True, help="Directory with ppc_recomp.*.cpp and ppc_func_mapping.cpp")
    parser.add_argument("--ndk", type=Path, default=Path(os.environ.get("ANDROID_NDK_HOME", "")), help="Android NDK root path")
    parser.add_argument("--api", type=int, default=26, help="Android API level (default: 26)")
    parser.add_argument("--out", type=Path, default=Path("out/android/libdarkness_code.so"), help="Output .so path")
    parser.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 4), help="Parallel compile workers")
    parser.add_argument("--opt", choices=["O1", "O2", "O3"], default="O2", help="Optimization level")
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parents[2]
    runtime_dir = repo_root / "sdk" / "runtime"
    compat_dir = repo_root / "sdk" / "harness" / "compat"
    gen_dir = args.gen.resolve()

    if not (gen_dir / "ppc_func_mapping.cpp").exists():
        print(f"ERROR: {gen_dir}/ppc_func_mapping.cpp not found. Run xex_recomp on your default.xex first.", file=sys.stderr)
        return 1

    clang = find_clang(args.ndk.resolve(), args.api)
    if not clang.exists():
        print(f"ERROR: NDK Clang not found at {clang}. Set --ndk or ANDROID_NDK_HOME.", file=sys.stderr)
        return 1

    sources = sorted(gen_dir.glob("ppc_recomp.*.cpp")) + [gen_dir / "ppc_func_mapping.cpp"]
    obj_dir = args.out.resolve().parent / "obj_arm64"
    obj_dir.mkdir(parents=True, exist_ok=True)
    args.out.resolve().parent.mkdir(parents=True, exist_ok=True)

    # Strict PowerPC FP rounding semantics (no FMA contraction, no errno) + ARMv8-A SIMD
    flags = [
        "-std=c++20",
        f"-{args.opt}",
        "-march=armv8-a+simd",
        "-fPIC",
        "-ffp-contract=off",
        "-fno-math-errno",
        "-fno-strict-aliasing",
        "-DPPC_GAME_CODE=1",
        "-w",
        f"-I{runtime_dir}",
        f"-I{gen_dir}",
        f"-I{compat_dir}",
    ]

    jobs: list[tuple[Path, Path, Path, list[str]]] = []
    objs: list[Path] = []
    for src in sources:
        obj = obj_dir / f"{src.stem}.o"
        objs.append(obj)
        if not obj.exists() or obj.stat().st_mtime < src.stat().st_mtime:
            jobs.append((clang, src, obj, flags))

    print(f"Compiling {len(jobs)}/{len(sources)} partitions for arm64-v8a using {args.jobs} jobs ({args.opt})...")
    failed = 0
    if jobs:
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            for src, rc, err in pool.map(compile_one, jobs):
                if rc != 0:
                    failed += 1
                    print(f"FAIL: {src.name}\n{err}", file=sys.stderr)
                else:
                    print(f"  OK: {src.name}")

    if failed:
        print(f"ERROR: {failed} partition(s) failed to compile.", file=sys.stderr)
        return 1

    print(f"Linking {args.out} (16 KB page aligned for Android 15+, DT_NEEDED libdarkness_android.so)...")
    # Create a tiny stub libdarkness_android.so so ld.lld stamps DT_NEEDED: libdarkness_android.so
    # without needing the APK's libdarkness_android.so to exist yet. On Android Bionic,
    # System.loadLibrary("darkness_android") loads it first (RTLD_LOCAL), so this DT_NEEDED
    # entry is mandatory for libdarkness_code.so to resolve ppc_* and strong sub_* overrides.
    stub_dir = obj_dir / "stub_host"
    stub_dir.mkdir(parents=True, exist_ok=True)
    stub_c = stub_dir / "stub.c"
    stub_so = stub_dir / "libdarkness_android.so"
    stub_c.write_text("void __darkness_stub_anchor(void) {}\n", encoding="utf-8")
    subprocess.run([
        str(clang), "-shared", "-fPIC", "-x", "c", str(stub_c),
        "-Wl,-soname,libdarkness_android.so",
        "-Wl,-z,max-page-size=16384",
        "-o", str(stub_so),
    ], check=True)

    link_cmd = [
        str(clang),
        "-shared",
        "-o", str(args.out.resolve()),
        "-Wl,-soname,libdarkness_code.so",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--undefined-version",
        "-Wl,--allow-shlib-undefined",
        *[str(o) for o in objs],
        f"-L{stub_dir}",
        "-Wl,--no-as-needed",
        "-ldarkness_android",
    ]
    proc = subprocess.run(link_cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        print(f"LINK ERROR:\n{proc.stderr}", file=sys.stderr)
        return 1

    # Print DT_NEEDED / SONAME for CI verification
    readelf = clang.parent / "llvm-readelf"
    if readelf.exists():
        info = subprocess.run([str(readelf), "-d", str(args.out.resolve())], capture_output=True, text=True)
        for line in info.stdout.splitlines():
            if "SONAME" in line or "NEEDED" in line:
                print("  ELF:", line.strip())

    size_mb = args.out.resolve().stat().st_size / (1024 * 1024)
    print(f"SUCCESS: Built {args.out} ({size_mb:.2f} MB)")
    print("Bundle this file into android/app/src/main/jniLibs/arm64-v8a/libdarkness_code.so before building the APK.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
