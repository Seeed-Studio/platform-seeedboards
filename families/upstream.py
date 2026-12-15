# Copyright 2026-present Seeed Studio
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Upstream platform pool management and SCons proxy execution.

Families that load builder scripts from an upstream PlatformIO platform
declare two class attributes (``upstream_platform`` and
``upstream_version``) and delegate all installation, lock verification,
directory resolution, and SCons proxy wrapping to this module.

Our upstream checkouts live in a pool of their own
(``<core_dir>/seeed-upstream``), apart from the user's
``<core_dir>/platforms`` directory, so PlatformIO's install / lock /
uninstall machinery never touches a platform the user installed.

Keep this module importable without PlatformIO installed: platformio
imports stay inside functions.
"""

import subprocess
import sys
from os.path import isabs, isdir, isfile, join


UPSTREAM_POOL_DIRNAME = "seeed-upstream"


class UpstreamPlatformProxy:
    """Presents an upstream platform package as the PioPlatform object.

    Upstream builders locate companion modules and assets via
    env.PioPlatform().get_dir() — the HOST platform directory.
    Handing them this proxy makes get_dir() resolve to the upstream
    package so every such lookup lands inside the upstream copy, while
    everything else (packages, install_tool, debug) forwards to the
    real host platform.
    """

    def __init__(self, host, target_dir):
        self._host = host
        self._upstream_dir = target_dir

    def get_dir(self):
        return self._upstream_dir

    def get_package_dir(self, name):
        # PlatformBase answers KeyError for a package name outside its
        # packages dict. An upstream builder may name a package this
        # platform does not carry (platform-ch32v asks for tool-wlink
        # while registering its targets); to that script the package is
        # simply not installed.
        if name not in self._host.packages:
            return None
        return self._host.get_package_dir(name)

    def __getattr__(self, name):
        return getattr(self._host, name)


def _upstream_pm():
    """PlatformIO's platform manager pointed at our upstream pool, so
    its install / lock / uninstall machinery never touches the user's
    platforms directory."""
    from platformio.package.manager.platform import PlatformPackageManager
    from platformio.project.config import ProjectConfig

    core_dir = ProjectConfig.get_instance().get("platformio", "core_dir")
    return PlatformPackageManager(join(core_dir, UPSTREAM_POOL_DIRNAME))


def upstream_dir(family):
    """Directory of the family's installed upstream platform package.

    Resolved through the package manager over our own pool (see
    _upstream_pm), not composed as a path: PIO may suffix the
    directory. Falls back to the conventional path while nothing is
    installed (first run, error messages)."""
    from platformio.package.meta import PackageSpec

    pm = _upstream_pm()
    pkg = pm.get_package(PackageSpec(family.upstream_version))
    return pkg.path if pkg else join(pm.package_dir, family.upstream_platform)


def _upstream_matches_lock(family):
    """True when the installed upstream checkout is the locked commit.

    Primary source is the .upstream-lock marker written after a
    successful install: it survives directory copies (offline
    distribution, CI cache extraction), unlike the .git checkout
    which only exists for git-clone installs. Falls back to
    rev-parse for pre-marker installs."""
    target_dir = upstream_dir(family)
    locked_sha = family.upstream_version.rsplit("#", 1)[-1]
    try:
        with open(join(target_dir, ".upstream-lock"), encoding="utf-8") as fp:
            return fp.read().strip().lower() == locked_sha.lower()
    except OSError:
        pass
    if not isdir(join(target_dir, ".git")):
        return False
    try:
        result = subprocess.run(
            ["git", "-C", target_dir, "rev-parse", "HEAD"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, check=True)
    except (OSError, subprocess.CalledProcessError):
        return False
    return result.stdout.strip().lower().startswith(locked_sha[:7].lower())


def _write_upstream_lock_marker(family):
    """Persist the lock marker so copied/deployed checkouts (no
    .git) are recognized without network access."""
    try:
        with open(join(upstream_dir(family), ".upstream-lock"),
                  "w", encoding="utf-8") as fp:
            fp.write(family.upstream_version.rsplit("#", 1)[-1])
    except OSError as e:
        print("Warning: could not write upstream lock marker: %s" % e)


def ensure_upstream(family):
    """Install the family's locked upstream platform into our pool.

    Upstream platform repos ship a platform.json manifest (no
    package.json), so the regular tool-package channel refuses them;
    PlatformPackageManager accepts platform.json and installs into
    our own pool, apart from the user's platforms dir (see
    _upstream_pm). Dependencies are skipped — this platform owns
    its package set, never the upstream one. The locked spec lives
    in family.upstream_version (kept on the family class, not in
    platform.json's packages: it is a source reference, not a
    core-installable package). When the lock moves, a stale install is
    uninstalled first so the upgrade is maintainer-driven but automatic
    in effect.

    Only call this when a build actually loads builder scripts from
    the upstream platform, so a failed install is fatal in
    configure (fail fast, with the spec and remedy in the message)
    instead of surfacing as a missing builder deep inside SCons.
    """
    if not family.upstream_platform or not family.upstream_version:
        return None
    if _upstream_matches_lock(family):
        _write_upstream_lock_marker(family)
        return upstream_dir(family)

    def _fail(reason):
        sys.stderr.write(
            "Error: this build needs the upstream '%s' platform "
            "package (locked spec: %s) and it is not installed: %s\n"
            "Fix: retry online (auto-installed on first build), or "
            "pre-seed %s from a machine that has it.\n"
            % (family.upstream_platform, family.upstream_version, reason,
               join(_upstream_pm().package_dir, family.upstream_platform)))
        sys.exit(1)

    try:
        from platformio.package.meta import PackageSpec

        pm = _upstream_pm()
        # Remove a stale install from a previous lock (same repo,
        # other revision) — by package item, never by name: by name
        # PIO picks the highest version, which is the USER's registry
        # install of the same platform whenever that one is newer.
        # skip_dependencies: the upstream platform's uninstall would
        # otherwise remove shared packages that this platform
        # installed itself.
        locked_repo = PackageSpec(family.upstream_version).uri.split("#")[0]
        for pkg in pm.get_installed():
            meta = pkg.metadata
            if not meta:
                continue
            spec = meta.spec
            if (meta.name == family.upstream_platform
                    and spec.external
                    and spec.uri.split("#")[0] == locked_repo):
                pm.uninstall(pkg, skip_dependencies=True)
        pm.install(family.upstream_version, skip_dependencies=True)
    except Exception as e:
        _fail("install failed: %s" % e)

    if not _upstream_matches_lock(family):
        _fail("installed version does not match the lock")

    _write_upstream_lock_marker(family)
    return upstream_dir(family)


def run_with_upstream_proxy(family, env, script):
    """Run an SCons script with env.PioPlatform() wrapped in an
    UpstreamPlatformProxy for the duration of the call when the family
    has an installed upstream platform.

    Idempotent: nested dispatches (e.g. an upstream builder/main.py
    invoking our builder/frameworks/arduino.py while the proxy is
    already mounted) keep the existing proxy instead of double-wrapping.
    """
    original = None
    if family.upstream_platform:
        target_dir = upstream_dir(family)
        if isfile(join(target_dir, "platform.json")):
            host = env.PioPlatform()
            if not isinstance(host, UpstreamPlatformProxy):
                # PIO core resolves a framework's relative script against
                # get_dir(), which the proxy points at the upstream package:
                # rewrite them against this repo first, or the dispatch would
                # load the upstream's framework shims instead of ours.
                for fw_opts in (host.frameworks or {}).values():
                    fw_script = fw_opts.get("script")
                    if fw_script and not isabs(fw_script):
                        fw_opts["script"] = join(host.get_dir(), fw_script)
                original = env.PioPlatform
                proxy = UpstreamPlatformProxy(host, target_dir)
                env.PioPlatform = lambda: proxy
    try:
        env.SConscript(script, exports="env")
    finally:
        if original is not None:
            env.PioPlatform = original
