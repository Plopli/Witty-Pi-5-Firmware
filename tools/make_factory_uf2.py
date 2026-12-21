#!/usr/bin/env python3
"""Combine an RP2350 partition table and a Slot A raw binary into one factory UF2.

Because picotool v2.2.0-a4 does not include `uf2 combine`, this script builds a
flat flash image covering 0x000000..(slot_offset + len(app_bin)) with 0xFF
padding between the partition table and Slot A, then converts it to an
`absolute`-family UF2 starting at 0x10000000. The FAT12 region at 0x1F0000 is
never written.
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

FAT12_OFFSET = 0x1F0000
PT_MAX_BYTES = 0x1000
XIP_BASE = 0x10000000


def parse_int(value: str) -> int:
    return int(value, 0)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--picotool", required=True, help="Path to picotool executable")
    parser.add_argument("--pt-json", required=True, help="Path to partitions.json")
    parser.add_argument("--app-bin", required=True, help="Path to non-TBYB Slot A .bin")
    parser.add_argument("--slot-offset", type=parse_int, default=0x002000, help="Slot A flash offset")
    parser.add_argument("--slot-size", type=parse_int, default=0x0F7000, help="Slot A size in bytes")
    parser.add_argument("--out-uf2", required=True, help="Output factory UF2 path")
    args = parser.parse_args()

    app_data = Path(args.app_bin).read_bytes()
    if len(app_data) > args.slot_size:
        raise SystemExit(
            f"ERROR: app binary size ({len(app_data)}) exceeds Slot A size ({args.slot_size})"
        )
    if args.slot_offset + len(app_data) > FAT12_OFFSET:
        raise SystemExit(
            f"ERROR: factory image end (0x{args.slot_offset + len(app_data):x}) "
            f"overlaps FAT12 region (0x{FAT12_OFFSET:x})"
        )

    out_path = Path(args.out_uf2)
    out_path.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory() as tmpdir:
        pt_bin_path = os.path.join(tmpdir, "pt.bin")
        factory_bin_path = os.path.join(tmpdir, "factory.bin")

        subprocess.run(
            [args.picotool, "partition", "create", args.pt_json, pt_bin_path, "-t", "bin"],
            check=True,
        )
        pt_data = Path(pt_bin_path).read_bytes()
        if len(pt_data) > PT_MAX_BYTES:
            raise SystemExit(
                f"ERROR: partition table size ({len(pt_data)}) exceeds {PT_MAX_BYTES} bytes"
            )
        if len(pt_data) > args.slot_offset:
            raise SystemExit(
                f"ERROR: partition table size ({len(pt_data)}) exceeds slot offset (0x{args.slot_offset:x})"
            )

        with open(factory_bin_path, "wb") as f:
            f.write(pt_data)
            f.write(b"\xff" * (args.slot_offset - len(pt_data)))
            f.write(app_data)

        subprocess.run(
            [
                args.picotool, "uf2", "convert",
                factory_bin_path, "-t", "bin",
                str(out_path),
                "-o", f"0x{XIP_BASE:08x}",
                "--family", "absolute",
            ],
            check=True,
        )

    print(
        f"Generated {out_path} (pt={len(pt_data)} B @ 0x000000, "
        f"app={len(app_data)} B @ 0x{args.slot_offset:06x}, "
        f"end=0x{args.slot_offset + len(app_data):06x})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
