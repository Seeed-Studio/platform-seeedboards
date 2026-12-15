#!/usr/bin/env python3
"""List the installed files of a PlatformIO package with their digests.

The Zephyr CI job runs this before and after building the examples and
expects identical output. framework-zephyr is shared with the user's other
Zephyr platforms, so the fixes this platform applies to it are leased for
one build and restored when the build ends
(builder/frameworks/zephyr/lease.py). An edit that bypasses the lease shows
up here as a changed or missing line.

Not listed: _pio/ (west modules), .west/ (workspace metadata), .seeed/
(lease state), __pycache__/ and .cache/ (Zephyr's toolchain capability
cache) — build state rather than installed files. The board definitions the
builder copies into boards/seeed/ are leased like every other edit, so they
are listed and must be gone after the last build.

Usage:
    python scripts/ci/framework_digest.py <package dir> > before.txt
    python scripts/ci/framework_digest.py <package dir> | diff before.txt -
"""

from __future__ import annotations

import hashlib
import os
import sys

NOT_INSTALLED = ("_pio", ".west", ".seeed", ".cache")


def installed_files(package_dir: str):
    """Yield (path, relative path with forward slashes) for each installed file."""
    for dirpath, dirnames, filenames in os.walk(package_dir):
        prefix = os.path.relpath(dirpath, package_dir).replace(os.sep, "/")
        top_level = prefix == "."
        prefix = "" if top_level else prefix + "/"
        dirnames[:] = sorted(
            name
            for name in dirnames
            if name != "__pycache__" and (not top_level or name not in NOT_INSTALLED)
        )
        for name in sorted(filenames):
            yield os.path.join(dirpath, name), prefix + name


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    for path, relative in installed_files(argv[1]):
        with open(path, "rb") as fp:
            digest = hashlib.sha256()
            for chunk in iter(lambda: fp.read(1 << 16), b""):
                digest.update(chunk)
        print(f"{digest.hexdigest()}  {relative}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
