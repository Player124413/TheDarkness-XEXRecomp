#!/usr/bin/env python3
"""
Generate image_symbols.h matching sdk/tools/recomp/codegen.cpp (CodeGen::WriteSymbols)
from config/game.toml + sdk/xdk/<ver>/layout.toml.
Used when building libdarkness_android.so without a pre-existing generated/game/image_symbols.h.
"""
from __future__ import annotations

import argparse
import os
import sys
import tomllib
from pathlib import Path

ABSENT_BASE = 0xFFFF0000


def fnv1a_64(data: bytes) -> int:
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def load_layout_keys(xdk_dir: Path, cfg_layout: dict[str, int]) -> list[str]:
    keys = set(cfg_layout.keys())
    if xdk_dir.is_dir():
        for entry in xdk_dir.iterdir():
            lt = entry / "layout.toml"
            if lt.is_file():
                try:
                    t = tomllib.loads(lt.read_text(encoding="utf-8"))
                    if isinstance(t.get("layout"), dict):
                        keys.update(t["layout"].keys())
                except Exception:
                    pass
    return sorted(keys)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", type=Path, required=True)
    ap.add_argument("--xdk", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()

    cfg = tomllib.loads(args.config.read_text(encoding="utf-8"))
    xex_path = cfg.get("xex", {}).get("path", "assets/default.xex")
    xex_name = os.path.basename(xex_path)

    updates = []
    for u in cfg.get("update", []):
        if isinstance(u, dict) and "sha1" in u:
            updates.append(str(u["sha1"]))

    symbols = dict(sorted(cfg.get("symbols", {}).items()))
    data = dict(sorted(cfg.get("data", {}).items()))
    layout = dict(sorted(cfg.get("layout", {}).items()))
    xdk_ver = cfg.get("xex", {}).get("xdk")
    if xdk_ver:
        lt = args.xdk / str(xdk_ver) / "layout.toml"
        if lt.is_file():
            t = tomllib.loads(lt.read_text(encoding="utf-8"))
            for k, v in t.get("layout", {}).items():
                layout.setdefault(k, v)

    layout_keys = load_layout_keys(args.xdk, layout)

    lines: list[str] = [
        "#pragma once\n",
        '#include "cpu/dispatch.h"\n',
        f'#define IMAGE_XEX "{xex_name}"\n',
        f'#define IMAGE_UPDATES "{" ".join(updates)}"  // the title update packages it may be built with\n',
    ]

    index = 0
    absent_count = 0
    for name, va in symbols.items():
        if va:
            a = int(va)
        else:
            a = ABSENT_BASE + absent_count
            absent_count += 1
        lines.append(f"#define SYM_{name} dispatch::Symbol({index})\n#define HAS_{name} {1 if va else 0}\n")
        index += 1
        lines.append(f"#define SUB_{name} sub_{a:08X}\n#define IMP_{name} __imp__sub_{a:08X}\n")

    for name, va in data.items():
        lines.append(f"#define SYM_{name} dispatch::Symbol({index})\n#define HAS_{name} {1 if va else 0}\n")
        index += 1

    if not layout_keys:
        for name, v in sorted(layout.items()):
            lines.append(f"#define XDK_{name} 0x{int(v):X}\n")
    else:
        lines.append(f"#define IMAGE_LAYOUT_KEYS {len(layout_keys)}\n")
        for i, name in enumerate(layout_keys):
            lines.append(f"#define XDK_{name} (::dispatch::Layout({i}))\n")

    body = "".join(lines)
    key = f"{fnv1a_64(body.encode('utf-8')):016X}"
    body += f'#define IMAGE_SYMBOLS_KEY "{key}"\n'

    args.out.parent.mkdir(parents=True, exist_ok=True)
    if not args.out.exists() or args.out.read_text(encoding="utf-8") != body:
        args.out.write_text(body, encoding="utf-8")
    print(f"Wrote {args.out} (symbols={len(symbols)}, data={len(data)}, layout_keys={len(layout_keys)}, key={key})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
