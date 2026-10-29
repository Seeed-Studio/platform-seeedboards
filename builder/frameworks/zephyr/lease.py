# SPDX-License-Identifier: Apache-2.0
"""
Lease on the shared framework-zephyr package.

framework-zephyr is one PlatformIO package directory, shared by every
platform on the machine that resolves to the same version, and the
official vendor platforms build from it as installed. A fix written into
it would change what the user's other projects build and would outlive
the build that needed it. A FrameworkLease makes such an edit last one
build process: it locks the package, saves the installed copy of every
file before the first edit, and puts everything back when the process
exits. A build that was killed leaves its edits behind; the next build
restores them first.

Every edit to an installed file of the package must go through the
lease — an edit that bypasses it stays in the user's package. The board
definitions copied into boards/seeed/ go through it too: the Zephyr tree
ships boards of ours (xiao_nrf54l15), and a copy left behind would
replace the installed one for every other platform. Content this platform
adds beside the installed files (_pio/, .west/) needs no lease: it
changes nothing another platform builds.

An edited file gets its timestamp once the last edit is in (settle()).
Content the previous build already compiled keeps that build's time, so
an unchanged fix costs no rebuild; new content gets the time of this
build, so what was compiled from the old content is rebuilt, whatever
the clock of the fix file says.

Interface (the Zephyr builder creates one lease per build process):
    lease = FrameworkLease(framework_dir)
    lease.hold()                                    # lock + undo a killed build
    lease.write_text(path, text)                    # journaled edit
    lease.copy_file(src, dst)                       # journaled whole-file override
    lease.copy_tree(src, dst)                       # journaled board definition copy
    lease.settle()                                  # after the last edit, before the build
    lease.release()                                 # restore + unlock, runs at exit
"""

import atexit
import hashlib
import json
import os
import shutil
import time
from os.path import dirname, isdir, isfile, join, relpath

# Package-private state, next to PIO's own .west/ and _pio/. It lives and
# dies with the package: a reinstalled package has nothing to restore.
_STATE_DIR = ".seeed"
_SAVED_DIR = "saved"    # installed copies of the edited files
_TMP_DIR = "tmp"        # outside the installed tree: no half-written file is ever scanned
_LOCK_FILE = "zephyr.lock"
_STAMPS_FILE = "stamps.json"    # edited file -> [content digest, timestamp]
_ABSENT_SUFFIX = ".was-absent"
_TREE_SUFFIX = ".was-tree"

# One lock per package per process: a second lease on the same package
# shares it instead of waiting for itself. framework dir -> [fd, holders]
_LOCKS = {}


class FrameworkLease:
    def __init__(self, framework_dir):
        self.framework_dir = framework_dir
        self._saved = join(framework_dir, _STATE_DIR, _SAVED_DIR)
        self._tmp = join(framework_dir, _STATE_DIR, _TMP_DIR)
        self._stamps_file = join(framework_dir, _STATE_DIR, _STAMPS_FILE)
        self._held = False
        self._tmp_count = 0
        self._written = []    # edited files, in first-edited order

    # -- lifetime -----------------------------------------------------------
    def hold(self):
        """Lock the package for this process and undo a killed build's edits."""
        if self._held:
            return
        lock = _LOCKS.get(self.framework_dir)
        if lock is None:
            lock = [_acquire(self.framework_dir), 0]
            _LOCKS[self.framework_dir] = lock
        lock[1] += 1
        self._held = True
        atexit.register(self.release)
        if lock[1] == 1:
            self.restore()

    def release(self):
        """Put the package back and drop the lock."""
        if not self._held:
            return
        self._held = False
        try:
            self.restore()
        finally:
            lock = _LOCKS[self.framework_dir]
            lock[1] -= 1
            if not lock[1]:
                del _LOCKS[self.framework_dir]
                _unlock(lock[0])
                os.close(lock[0])

    # -- journaled edits ----------------------------------------------------
    def write_text(self, path, text):
        self._write(path, text.encode("utf-8"))

    def copy_file(self, src, dst):
        with open(src, "rb") as fp:
            data = fp.read()
        self._write(dst, data)

    def copy_tree(self, src, dst):
        """Replace the installed directory dst with a copy of src.

        Every installed file under dst is saved; the tree marker makes the
        restore drop the whole directory first, the copy's additions with it.
        """
        if isdir(dst) and not os.path.islink(dst):
            for path in _files_under(dst):
                self._save(path)
        elif os.path.lexists(dst):
            self._save(dst)
        os.makedirs(dirname(self._saved_path(dst)), exist_ok=True)
        with open(self._saved_path(dst) + _TREE_SUFFIX, "wb"):
            pass
        _remove(dst)
        shutil.copytree(src, dst)

    def _write(self, path, data):
        self._save(path)
        tmp = self._tmp_file()
        with open(tmp, "wb") as fp:
            fp.write(data)
        _replace(tmp, path)
        if path not in self._written:
            self._written.append(path)

    # -- timestamps ---------------------------------------------------------
    def settle(self):
        """Fix the timestamps of the edited files. Call after the last edit.

        The build system recompiles a source that is newer than its object.
        A file whose content is what the previous build already compiled
        gets that build's time back, so an unchanged fix costs no rebuild.
        A file with new content keeps the time of this build, so whatever
        was compiled from the old content is rebuilt, whatever the clock
        of the fix file says.
        """
        if not self._written:
            return
        stamps = _load_stamps(self._stamps_file)
        for path in self._written:
            with open(path, "rb") as fp:
                digest = hashlib.sha256(fp.read()).hexdigest()
            known = stamps.get(self._key(path))
            if known and known[0] == digest:
                os.utime(path, (known[1], known[1]))
            else:
                stamps[self._key(path)] = [digest, os.path.getmtime(path)]
        live = [self._key(path) for path in self._written]
        stamps = {key: value for key, value in stamps.items() if key in live}
        tmp = self._tmp_file()
        with open(tmp, "w", encoding="utf-8") as fp:
            json.dump(stamps, fp)
        os.replace(tmp, self._stamps_file)

    def _key(self, path):
        return relpath(path, self.framework_dir).replace(os.sep, "/")

    def _save(self, path):
        """Keep the installed copy of path before its first edit."""
        saved = self._saved_path(path)
        if isfile(saved) or isfile(saved + _ABSENT_SUFFIX):
            return
        if self._in_replaced_tree(path):
            return    # inside a directory this lease replaced: that comes back whole
        os.makedirs(dirname(saved), exist_ok=True)
        if isfile(path):
            tmp = self._tmp_file()
            shutil.copy2(path, tmp)    # keeps the installed mtime
            os.replace(tmp, saved)     # a half-written copy never passes for the original
        else:
            with open(saved + _ABSENT_SUFFIX, "wb"):
                pass

    def _in_replaced_tree(self, path):
        """True when a tree marker covers an ancestor of path.

        A later write into a copied board directory must not be journaled
        as an installed file: its 'original' is only the platform's own
        copy, and restoring it would leave that copy behind in the package.
        """
        folder = dirname(relpath(path, self.framework_dir))
        while folder:
            if isfile(join(self._saved, folder) + _TREE_SUFFIX):
                return True
            folder = dirname(folder)
        return False

    def _saved_path(self, path):
        relative = relpath(path, self.framework_dir)
        if relative.startswith(".."):
            raise ValueError(
                "%s is not inside the framework package %s"
                % (path, self.framework_dir)
            )
        return join(self._saved, relative)

    def _tmp_file(self):
        self._tmp_count += 1
        return join(self._tmp, "%d.tmp" % self._tmp_count)

    # -- restore ------------------------------------------------------------
    def restore(self):
        """Return every saved file and directory to the package."""
        restored, stuck = 0, []
        stuck_trees = []
        if isdir(self._saved):
            # A replaced directory goes first: what the copy added is not
            # journaled, so the whole tree is dropped before the installed
            # files return. A tree that cannot be dropped stays journaled
            # with the installed files under it, or their return would be
            # lost when the tree finally goes.
            for saved in _files_under(self._saved):
                if not saved.endswith(_TREE_SUFFIX):
                    continue
                relative = relpath(saved[: -len(_TREE_SUFFIX)], self._saved)
                try:
                    _remove(join(self.framework_dir, relative))
                    os.remove(saved)
                except OSError:
                    stuck_trees.append(relative)
            for saved in _files_under(self._saved):
                relative = relpath(saved, self._saved)
                if relative.endswith(_TREE_SUFFIX) or _under(relative, stuck_trees):
                    continue
                absent = relative.endswith(_ABSENT_SUFFIX)
                if absent:
                    relative = relative[: -len(_ABSENT_SUFFIX)]
                target = join(self.framework_dir, relative)
                try:
                    if absent:
                        if isfile(target):
                            os.remove(target)
                        os.remove(saved)
                    else:
                        # The installed copy returns with its own mtime.
                        os.makedirs(dirname(target), exist_ok=True)
                        _replace(saved, target)
                    restored += 1
                except OSError:
                    stuck.append(relative)
        stuck = stuck_trees + stuck
        if stuck:
            # What could not be put back stays journaled: the next build retries.
            print(
                "WARNING: could not restore %s in framework-zephyr (in use by "
                "another program?); the next build retries" % ", ".join(stuck),
                flush=True,
            )
        elif restored:
            print(
                "Restored %d patched file(s) in framework-zephyr" % restored,
                flush=True,
            )
        if not stuck:
            shutil.rmtree(self._saved, ignore_errors=True)
        _clear_dir(self._tmp)


def _acquire(framework_dir):
    """Take the package's exclusive lock; wait while another build holds it.

    The operating system drops the lock when the holder dies, so a killed
    build never blocks the next one.
    """
    os.makedirs(join(framework_dir, _STATE_DIR, _TMP_DIR), exist_ok=True)
    lock_fd = os.open(
        join(framework_dir, _STATE_DIR, _LOCK_FILE), os.O_RDWR | os.O_CREAT
    )
    waiting = False
    while True:
        try:
            if os.name == "nt":
                import msvcrt
                os.lseek(lock_fd, 0, os.SEEK_SET)
                msvcrt.locking(lock_fd, msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return lock_fd
        except OSError:
            if not waiting:
                print(
                    "Waiting for the Zephyr build that is already using %s ..."
                    % framework_dir,
                    flush=True,
                )
                waiting = True
            time.sleep(1)


def _unlock(lock_fd):
    if os.name == "nt":
        import msvcrt
        os.lseek(lock_fd, 0, os.SEEK_SET)
        msvcrt.locking(lock_fd, msvcrt.LK_UNLCK, 1)
    else:
        import fcntl
        fcntl.flock(lock_fd, fcntl.LOCK_UN)


def _replace(src, dst):
    """Move src over dst without ever exposing a half-written file."""
    for attempt in range(5):
        try:
            os.replace(src, dst)
            return
        except PermissionError:
            time.sleep(0.2 * (attempt + 1))    # Windows: the target is briefly held open
    shutil.copy2(src, dst)                     # last resort: not atomic
    os.remove(src)


def _remove(path):
    """Delete a file or a directory tree; raise if it is still there.

    The caller keeps whatever it could not remove journaled, so a tree
    that resists deletion here is retried by the next build instead of
    being forgotten with part of the copy left in the package.
    """
    if os.path.islink(path) or isfile(path):
        os.remove(path)
        return
    for attempt in range(5):
        try:
            shutil.rmtree(path)
            return
        except FileNotFoundError:
            return                              # it went away while we tried
        except OSError:
            if attempt == 4:
                raise                           # still there: the caller keeps it journaled
            time.sleep(0.5 * (attempt + 1))    # Windows: a file in it is briefly held open


def _load_stamps(path):
    try:
        with open(path, "r", encoding="utf-8") as fp:
            return json.load(fp)
    except (OSError, ValueError):
        return {}


def _under(relative, trees):
    """True when a journaled path sits inside one of the directories."""
    return any(
        relative == tree or relative.startswith(tree + os.sep) for tree in trees
    )


def _files_under(root):
    files = []
    for dirpath, _, names in os.walk(root):
        files.extend(join(dirpath, name) for name in names)
    return sorted(files)


def _clear_dir(path):
    shutil.rmtree(path, ignore_errors=True)
    os.makedirs(path, exist_ok=True)
