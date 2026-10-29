# SPDX-License-Identifier: Apache-2.0
"""
Zephyr framework patch applier (executor A).

Pure executor: applies one unified-diff patch to files under the framework
root. Reads no manifest, knows nothing about board/version, does no directory
scan — it only receives "which patch, to which framework root". Idempotent: a
hunk already present is skipped. Writes through the caller's FrameworkLease,
so the edit is undone when the build process ends.

Dispatched by builder/frameworks/zephyr_fixes.py. Interface:
    apply_patch(src_patch, framework_dir, lease, target_relpath=None)
"""

import os
from os.path import join


def patch_target(src_patch):
    """Framework-relative target path from the patch's own ``+++`` line.

    A patch file's NAME is only a label (multiple patches may touch the same
    target, e.g. platformio-build.py.01-*.patch .. 05-*.patch); the ``+++``
    header is the one source of truth for where it lands.
    """
    with open(src_patch, "r", encoding="utf-8", newline="") as f:
        for line in f.read().splitlines():
            if line.startswith("+++ "):
                target = line[4:].strip()
                return _strip_patch_path(target.split("\t", 1)[0])
    return None


def apply_patch(src_patch, framework_dir, lease, target_relpath=None):
    """Apply a unified-diff patch to the framework package (idempotent).

    Each hunk's target file is determined by its ``+++`` line (stripped of a/ b/
    prefixes), relative to framework_dir. target_relpath is informational only
    (for logs); it does not override the patch's own paths.

    Returns: {"applied": int, "already-applied": int}.
    Raises RuntimeError if a hunk does not match (build should fail).
    """
    stats = _apply_unified_patch(src_patch, framework_dir, lease)
    name = os.path.basename(src_patch)
    if stats["applied"] > 0:
        print("Applied Zephyr patch: %s (%d hunk(s))" % (name, stats["applied"]))
    elif stats["already-applied"] + stats["already-applied-deletion"] > 0:
        print("Patch already applied, skipped: %s" % name)
    return stats


# --- idempotent unified-diff application (unchanged from original impl) ---

def _strip_patch_path(path):
    if path.startswith("a/") or path.startswith("b/"):
        return path[2:]
    return path


def _detect_newline(text):
    if "\r\n" in text:
        return "\r\n"
    if "\r" in text:
        return "\r"
    return "\n"


def _find_block(lines, block):
    if not block:
        return 0

    limit = len(lines) - len(block) + 1
    for index in range(max(limit, 0)):
        if lines[index:index + len(block)] == block:
            return index

    return -1


def _read_text_lines(file_path):
    with open(file_path, "r", encoding="utf-8", newline="") as f:
        text = f.read()

    return text.splitlines(), _detect_newline(text), text.endswith(("\n", "\r"))


def _render_text_lines(lines, newline, trailing_newline):
    text = newline.join(lines)
    if trailing_newline:
        text += newline
    return text


def _apply_patch_hunk(file_path, old_lines, new_lines, lease,
                      has_additions=True):
    lines, newline, trailing_newline = _read_text_lines(file_path)

    # "Already applied" detection depends on the hunk shape:
    # - hunks WITH '+' lines (insertion/replacement): the new block is the
    #   applied-state marker. Check it FIRST -- for pure-context insertions
    #   the old block keeps matching after the hunk lands, so checking old
    #   first re-inserted the block on every rebuild (observed 4x
    #   duplication in a production package cache).
    # - hunks WITHOUT '+' lines (deletions): the new block is context-only
    #   (or empty), which exists in the unpatched file by construction --
    #   new-block presence proves nothing. The applied-state marker is the
    #   OLD block being gone. _find_block returns 0 for an empty block, so
    #   new-first would skip deletions outright (including deletions at a
    #   hunk edge where the context-only new block trivially matches).
    if has_additions and new_lines and _find_block(lines, new_lines) >= 0:
        return "already-applied"

    old_index = _find_block(lines, old_lines)
    if old_index >= 0:
        lines[old_index:old_index + len(old_lines)] = new_lines
        lease.write_text(
            file_path, _render_text_lines(lines, newline, trailing_newline))
        return "applied"

    if not has_additions or not new_lines:
        # Distinct from "already-applied": the old block is gone (deleted)
        # but nothing in this hunk proves WHY. Callers with a baseline can
        # disambiguate (pristine target = the patch never applied = patch
        # itself is wrong); without one it stays a silent skip, unchanged.
        return "already-applied-deletion"

    raise RuntimeError("patch hunk did not match %s" % file_path)


def _apply_unified_patch(patch_path, target_root, lease):
    with open(patch_path, "r", encoding="utf-8", newline="") as f:
        patch_lines = f.read().splitlines()

    target_relpath = None
    old_lines = []
    new_lines = []
    hunk_has_additions = False
    stats = {"applied": 0, "already-applied": 0,
             "already-applied-deletion": 0}

    def flush_hunk():
        nonlocal hunk_has_additions
        if target_relpath is None or (not old_lines and not new_lines):
            return

        file_path = join(target_root, target_relpath)
        result = _apply_patch_hunk(file_path, old_lines, new_lines, lease,
                                   hunk_has_additions)
        stats[result] += 1
        old_lines.clear()
        new_lines.clear()
        hunk_has_additions = False

    for line in patch_lines:
        if line.startswith("+++ "):
            flush_hunk()
            target = line[4:].strip()
            if target == "/dev/null":
                raise RuntimeError("creating files from patches is not supported: %s" % patch_path)
            target_relpath = _strip_patch_path(target.split("\t", 1)[0])
            continue

        if line.startswith("@@ "):
            flush_hunk()
            continue

        if target_relpath is None:
            continue

        if line.startswith(" "):
            old_lines.append(line[1:])
            new_lines.append(line[1:])
        elif line.startswith("-"):
            old_lines.append(line[1:])
        elif line.startswith("+"):
            new_lines.append(line[1:])
            hunk_has_additions = True
        elif line.startswith("\\ No newline at end of file"):
            continue
        elif line.startswith(("diff --git ", "index ", "--- ")):
            continue

    flush_hunk()
    return stats
