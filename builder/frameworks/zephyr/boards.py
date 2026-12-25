# SPDX-License-Identifier: Apache-2.0
"""Zephyr board-definition provisioner.

Board definitions live under ``zephyr/<family>/boards/<vendor>/`` in the
platform repository. Zephyr's CMake tooling discovers them from the framework
package, so this module refresh-copies the platform-owned boards into
``framework-zephyr/boards/seeed/`` through the caller's FrameworkLease.
"""

import glob
import os
import shutil
from os.path import join


def _board_copy_mode():
    """Return the board synchronization policy used by the builder."""
    # The framework package is persistent across PlatformIO projects. Refresh
    # every bundled board so DTS, pinctrl, Kconfig, or metadata changes are not
    # hidden by a stale framework copy.
    return "refresh"


def copy_boards(platform_dir, framework_dir, lease):
    """Copy all platform-owned Zephyr boards into the framework package.

    Copies are written through ``lease`` so the shared framework package is
    restored after the build. Old copies under ``boards/arm`` are removed
    because that location is not owned by this platform.
    """
    platform_board_source_roots = [
        path for path in sorted(glob.glob(
            join(platform_dir, "zephyr", "*", "boards", "*")))
        if os.path.isdir(path)
    ]
    if not platform_board_source_roots:
        return

    framework_boards_dir = join(framework_dir, "boards", "arm")
    framework_vendor_boards_dir = join(framework_dir, "boards", "seeed")
    os.makedirs(framework_vendor_boards_dir, exist_ok=True)
    board_copy_mode = _board_copy_mode()

    for platform_boards_dir in platform_board_source_roots:
        for board_name_dir in os.listdir(platform_boards_dir):
            src = join(platform_boards_dir, board_name_dir)
            dst = join(framework_vendor_boards_dir, board_name_dir)
            stale_arm_dst = join(framework_boards_dir, board_name_dir)
            if not os.path.isdir(src):
                continue
            if os.path.isdir(stale_arm_dst):
                shutil.rmtree(stale_arm_dst)
            if board_copy_mode == "missing-only" and os.path.exists(dst):
                continue
            lease.copy_tree(src, dst)
            print(f"Copied board: {board_name_dir} -> {dst}")
