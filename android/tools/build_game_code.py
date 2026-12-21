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
import re
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path


def collect_hle_overrides(repo_root: Path, cfg_path: Path, host_so: Path | None, clang: Path) -> set[int]:
    """Collect guest VAs that have strong HLE/game overrides in libdarkness_android.so.

    On Android Bionic, ELF dynamic symbol lookup searches the defining .so first and treats
    STB_WEAK and STB_GLOBAL equally — so libdarkness_code.so's own PPC_WEAK_FUNC(sub_X, __imp__sub_X)
    shadows libdarkness_android.so's strong HLE override sub_X unless we strip the weak wrapper
    and let sub_X resolve as an undefined import via DT_NEEDED: libdarkness_android.so.
    """
    vas: set[int] = set()
    syms: dict[str, int] = {}
    if cfg_path.is_file():
        cfg = tomllib.loads(cfg_path.read_text(encoding="utf-8"))
        for k, v in cfg.get("symbols", {}).items():
            if v:
                syms[k] = int(v)

    pat_hle = re.compile(r"\b(?:HLE_FUNC|PPC_FUNC\s*\(\s*GUEST)\s*\(\s*(\w+)\s*\)")
    runtime_dir = repo_root / "sdk" / "runtime"
    if runtime_dir.is_dir():
        for p in runtime_dir.rglob("*.cpp"):
            txt = p.read_text(encoding="utf-8", errors="ignore")
            for m in pat_hle.finditer(txt):
                va = syms.get(m.group(1), 0)
                if va:
                    vas.add(va)

    pat_sub = re.compile(r"\bPPC_(?:UNOPTIMISED_)?FUNC\s*\(\s*sub_([0-9A-Fa-f]{8})\s*\)")
    for root in (repo_root / "src", runtime_dir):
        if not root.is_dir():
            continue
        for p in root.rglob("*.cpp"):
            if p.name == "menu.cpp":  # desktop ImGui menu excluded from Android CMakeLists.txt
                continue
            txt = p.read_text(encoding="utf-8", errors="ignore")
            for m in pat_sub.finditer(txt):
                vas.add(int(m.group(1), 16))

    if host_so and host_so.is_file():
        nm = clang.parent / "llvm-nm"
        if nm.exists():
            out = subprocess.run([str(nm), "-D", "--defined-only", str(host_so)], capture_output=True, text=True)
            for line in out.stdout.splitlines():
                parts = line.split()
                if len(parts) >= 3 and parts[1] == "T" and re.fullmatch(r"sub_[0-9A-Fa-f]{8}", parts[2]):
                    vas.add(int(parts[2][4:], 16))
    return vas


def strip_overridden_weaks(src: Path, dst_dir: Path, override_vas: set[int]) -> tuple[Path, int]:
    """Return a copy of src with PPC_WEAK_FUNC(sub_X, ...) removed for overridden VAs."""
    if not override_vas:
        return src, 0
    txt = src.read_text(encoding="utf-8", errors="ignore")
    if "PPC_WEAK_FUNC(" not in txt and "PPC_TRACED_FUNC(" not in txt:
        return src, 0
    pat = re.compile(r"^[ \t]*PPC_(?:WEAK|TRACED)_FUNC\s*\(\s*sub_([0-9A-Fa-f]{8})\s*,[^\n]*\n?", re.MULTILINE)
    removed = 0

    def repl(m: re.Match[str]) -> str:
        nonlocal removed
        va = int(m.group(1), 16)
        if va in override_vas:
            removed += 1
            return f"/* Android HLE override imported from libdarkness_android.so: sub_{va:08X} */\n"
        return m.group(0)

    new_txt = pat.sub(repl, txt)
    if removed == 0:
        return src, 0
    dst_dir.mkdir(parents=True, exist_ok=True)
    dst = dst_dir / src.name
    if not dst.exists() or dst.read_text(encoding="utf-8") != new_txt:
        dst.write_text(new_txt, encoding="utf-8")
    return dst, removed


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
    parser.add_argument("--config", type=Path, default=None, help="Path to config/game.toml (defaults to repo config/game.toml)")
    parser.add_argument("--host-so", type=Path, default=None, help="Optional built libdarkness_android.so to discover strong sub_* overrides")
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parents[2]
    runtime_dir = repo_root / "sdk" / "runtime"
    compat_dir = repo_root / "sdk" / "harness" / "compat"
    gen_dir = args.gen.resolve()
    cfg_path = (args.config.resolve() if args.config else repo_root / "config" / "game.toml")

    if not (gen_dir / "ppc_func_mapping.cpp").exists():
        print(f"ERROR: {gen_dir}/ppc_func_mapping.cpp not found. Run xex_recomp on your default.xex first.", file=sys.stderr)
        return 1

    clang = find_clang(args.ndk.resolve(), args.api)
    if not clang.exists():
        print(f"ERROR: NDK Clang not found at {clang}. Set --ndk or ANDROID_NDK_HOME.", file=sys.stderr)
        return 1

    sources = sorted(gen_dir.glob("ppc_recomp.*.cpp")) + [gen_dir / "ppc_func_mapping.cpp"]
    obj_dir = args.out.resolve().parent / "obj_arm64"
    patched_dir = obj_dir / "patched_gen"
    obj_dir.mkdir(parents=True, exist_ok=True)
    args.out.resolve().parent.mkdir(parents=True, exist_ok=True)

    override_vas = collect_hle_overrides(repo_root, cfg_path, args.host_so, clang)
    print(f"Android ELF HLE interposition: {len(override_vas)} strong host overrides discovered (stripping weak stubs in libdarkness_code.so)")

    # Strict PowerPC FP rounding semantics (no FMA contraction, no errno) + ARMv8-A SIMD
    flags = [
        "-std=c++20",
        f"-{args.opt}",
        "-march=armv8-a+simd",
        "-fPIC",
        "-fomit-frame-pointer",
        "-DNDEBUG",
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
    total_stripped = 0
    for src in sources:
        compile_src, n_stripped = strip_overridden_weaks(src, patched_dir, override_vas)
        total_stripped += n_stripped
        obj = obj_dir / f"{src.stem}.o"
        objs.append(obj)
        if not obj.exists() or obj.stat().st_mtime < compile_src.stat().st_mtime:
            jobs.append((clang, compile_src, obj, flags))
    print(f"  Stripped {total_stripped} PPC_WEAK_FUNC definitions so libdarkness_android.so HLE overrides win on Bionic")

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
