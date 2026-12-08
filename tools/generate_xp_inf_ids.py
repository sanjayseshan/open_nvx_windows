#!/usr/bin/env python3
"""Generate XP Turing/Ampere/Ada INF matches from the OpenRM 535 GPU table."""

from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TABLE = ROOT / "src_driver/include/nvx_gpu_table.h"
PREFIXES = {"1e", "1f", "21", "20", "22", "24", "25", "26", "27", "28"}


def devices() -> list[tuple[str, str]]:
    text = TABLE.read_text(encoding="utf-8")
    rows = re.findall(r'\{\s*0x([0-9a-fA-F]{4}),\s*"([^"\r\n]+)"\s*\}', text)
    selected = [(dev.upper(), name) for dev, name in rows if dev[:2].lower() in PREFIXES]
    ids = [dev for dev, _ in selected]
    if len(ids) != len(set(ids)):
        raise SystemExit("duplicate PCI device ID in OpenRM GPU table")
    if not selected:
        raise SystemExit("no Turing/Ampere/Ada device IDs found")
    return selected


def model_block(rows: list[tuple[str, str]]) -> str:
    return "\n".join(
        f'%NVX_{dev}% = nvx_Inst, PCI\\VEN_10DE&DEV_{dev}' for dev, _ in rows
    )


def strings_block(rows: list[tuple[str, str]]) -> str:
    fixed = [
        'NVIDIA              = "NVIDIA Corporation (XDDM Community Port)"',
        'DiskId              = "NVIDIA OpenRM 535 XDDM Installation Disk"',
        'NVX_GENERIC         = "NVIDIA Display Adapter (OpenRM XDDM)"',
    ]
    return "\n".join(
        fixed + [f'NVX_{dev:<4}            = "{name} (OpenRM XDDM)"' for dev, name in rows]
    )


def update(
    path: Path,
    model_sections: tuple[str, ...],
    rows: list[tuple[str, str]],
    unused_sections: tuple[str, ...] = (),
) -> None:
    text = path.read_text(encoding="utf-8")
    for section in unused_sections:
        text, count = re.subn(
            rf"(?ms)^\[{re.escape(section)}\]\s*\n.*?(?=^\[|\Z)", "", text
        )
        if count > 1:
            raise SystemExit(f"duplicate [{section}] in {path}")
    for section in model_sections:
        pattern = re.compile(
            rf"(?ms)^\[{re.escape(section)}\]\s*\n.*?(?=^\[|\Z)"
        )
        match = pattern.search(text)
        if not match:
            raise SystemExit(f"missing [{section}] in {path}")
        replacement = f"[{section}]\n; Generated from OpenRM 535 Turing/Ampere/Ada IDs.\n{model_block(rows)}\n\n"
        text = text[: match.start()] + replacement + text[match.end() :]

    pattern = re.compile(r"(?ms)^\[Strings\]\s*\n.*?\Z")
    match = pattern.search(text)
    if not match:
        raise SystemExit(f"missing [Strings] in {path}")
    text = text[: match.start()] + "[Strings]\n" + strings_block(rows) + "\n"
    text = text.replace("%NV3070%", "%NVX_GENERIC%")
    text = re.sub(r"(?m)^; Architecture:.*$", "; Architecture: OpenRM 535 Turing/Ampere/Ada device IDs", text)
    path.write_text(text, encoding="utf-8")


def main() -> None:
    rows = devices()
    update(ROOT / "dist_full/nvx.inf", ("NVIDIA.Mfg", "NVIDIA.Mfg.NTamd64"), rows)
    update(
        ROOT / "dist32/nvx.inf",
        ("NVIDIA.Mfg", "NVIDIA.Mfg.NTx86"),
        rows,
        unused_sections=("NVIDIA.Mfg.NTamd64",),
    )
    print(f"Generated {len(rows)} XP Turing/Ampere/Ada PCI matches from {TABLE.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
