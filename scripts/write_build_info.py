#!/usr/bin/env python3
"""Write build-info.json next to the published firmware images.

The web installer reads it to label the manifests with the firmware versions
and the source commit (PinoutLimited/webflasher, scripts/fetch_altruist_firmware.sh).
Versions are the SOFTWARE_VERSION_BASE values from defines.h.
"""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMMIT_PATTERN = re.compile(r"^[0-9a-fA-F]{40}$")


def version_base(text: str, prefix: str) -> str:
    match = re.search(rf'#define SOFTWARE_VERSION_BASE "({re.escape(prefix)}[^"]+)"', text)
    if not match:
        raise SystemExit(f"SOFTWARE_VERSION_BASE with prefix {prefix} not found in defines.h")
    return match.group(1)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--channel", choices=("stable", "testing"), required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if not COMMIT_PATTERN.fullmatch(args.commit):
        raise SystemExit("--commit must be a full 40-character SHA")

    defines = (ROOT / "defines.h").read_text(encoding="utf-8")
    info = {
        "channel": args.channel,
        "commit": args.commit.lower(),
        "urban_version": version_base(defines, "R-URB_"),
        "insight_version": version_base(defines, "R-INS_"),
    }
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(info))


if __name__ == "__main__":
    main()
