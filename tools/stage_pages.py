#!/usr/bin/env python3
"""Puts the built browser demo into the GitHub Pages site, under /demo/ beside the USB installer.

    python3 tools/stage_pages.py SITE_DIR DEMO_DIST

SITE_DIR is the installer site (web/). DEMO_DIST is demo/build/dist. The release workflow runs this in its
publish job, so what the Pages artifact holds is exactly what this prints. It refuses to publish a site
whose installer files are missing or whose player is incomplete. The version the player shows is checked
where it is built, by the tour (tour.mjs --expect-version).
"""
from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path

PLAYER = ["index.html", "demo.js", "embed.js", "openrowcoach_demo.js", "openrowcoach_demo.wasm"]
INSTALLER = ["index.html", "manifest-tab5.json", "manifest-tab5x.json", "manifest-sticks3.json", "manifest-sticks3_cal.json"]


def tree(root: Path) -> list[str]:
    lines = []
    for path in sorted(root.rglob("*")):
        if path.is_file():
            lines.append(f"{path.relative_to(root).as_posix():48} {path.stat().st_size:>10,} bytes")
    return lines


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("site", type=Path)
    parser.add_argument("dist", type=Path)
    args = parser.parse_args()

    missing = [name for name in INSTALLER if not (args.site / name).is_file()]
    if missing:
        print(f"The installer site {args.site} lacks {', '.join(missing)}; not publishing.", file=sys.stderr)
        return 1
    missing = [name for name in PLAYER if not (args.dist / name).is_file()]
    if missing:
        print(f"The demo build {args.dist} lacks {', '.join(missing)}; not publishing.", file=sys.stderr)
        return 1

    target = args.site / "demo"
    if target.exists():
        shutil.rmtree(target)
    target.mkdir()
    for name in PLAYER:
        shutil.copy2(args.dist / name, target / name)

    print(f"Pages site {args.site} (the player is served at /demo/):")
    print("\n".join(tree(args.site)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
