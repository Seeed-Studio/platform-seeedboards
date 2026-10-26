"""Tests for the chip family registry's platform-side behavior.

The registry contract itself — valid family ids on every board, error
wording, script mapping — is enforced by scripts/ci/verify_board_manifests.py
and exercised by the example builds in CI; no unit tests duplicate them.
What only a unit test can cover is the one path those never run: PIO's
upload-port autodetect (issue #132).

The repo root goes on sys.path appended — never inserted — so the top-level
platform.py cannot shadow the stdlib platform module (see
test_platform_cfg_esp.py for the shadowing hazard).
"""

import pathlib
import sys

import pytest

pytest.importorskip("platformio")

REPO = pathlib.Path(__file__).resolve().parents[1]
if str(REPO) not in sys.path:
    sys.path.append(str(REPO))

from families import ChipFamily  # noqa: E402
from platformio.platform.factory import PlatformFactory  # noqa: E402


def test_get_boards_passes_foreign_boards_through(tmp_path, monkeypatch, capsys):
    """issue #132: the upload-port finder calls get_boards() on every
    installed platform, and the base class also enumerates the project's
    boards/ dir — so boards this platform does not own reach
    _add_dynamic_options. None of them may abort the enumeration: the
    original bug stored None and crashed PIO's device finder, so OTHER
    platforms' projects could not upload whenever this platform was
    installed; a fatal family resolution, or an uncaught KeyError from a
    family's debug-tool defaults, exits the same way. CI only builds
    examples with explicit boards, so nothing else runs this path."""
    import json

    boards_dir = tmp_path / "boards"
    boards_dir.mkdir()
    foreign = {
        # no build.chip_family: belongs to no family
        "foreign-board": {
            "name": "Foreign board",
            "url": "https://example.com/foreign",
            "vendor": "someone else",
            "build": {"arduino": {"hdr": "{}"}},
        },
        # declares one of our family ids but is a trimmed copy of a Seeed
        # manifest: the esp32 debug-tool defaults write into "upload"
        "trimmed-copy": {
            "name": "Trimmed copy",
            "url": "https://example.com/trimmed",
            "vendor": "someone else",
            "build": {"chip_family": "esp32", "mcu": "esp32c3"},
        },
    }
    for board_id, manifest in foreign.items():
        (boards_dir / (board_id + ".json")).write_text(
            json.dumps(manifest), encoding="utf-8")

    platform = _platform_seeing_project_boards(monkeypatch, boards_dir)
    boards = platform.get_boards()

    assert all(board is not None for board in boards.values())
    for board_id, manifest in foreign.items():
        assert boards[board_id].manifest["build"] == manifest["build"]
    # own boards still get their family defaults in the same enumeration
    assert "esptool" in boards["seeed-xiao-esp32-c3"].get("upload.protocols", [])
    # the trimmed copy was reported, not dropped silently
    assert "trimmed-copy" in capsys.readouterr().out


def _platform_seeing_project_boards(monkeypatch, boards_dir):
    """The in-process platform with the project boards_dir pointed at
    boards_dir (the real ProjectConfig has no writable platformio
    section outside a project)."""
    platform = PlatformFactory.new(str(REPO))
    config = platform.config

    class _ProjectBoardsDir:
        def get(self, section, option, default=None):
            if (section, option) == ("platformio", "boards_dir"):
                return str(boards_dir)
            if default is None:
                return config.get(section, option)
            return config.get(section, option, default)

    monkeypatch.setattr(platform, "config", _ProjectBoardsDir())
    return platform


class _Env:
    def __init__(self):
        self.replaced = {}

    def Replace(self, **kwargs):
        self.replaced.update(kwargs)


class _Platform:
    pass


def test_setup_python_env_never_returns_bare_esptool(monkeypatch, tmp_path):
    """PIO 6.2's where_is_program() returns the BARE program name when
    lookup fails, and the tool-esptoolpy package root (prepended to
    $PATH for uploader packages) contains an `esptool` DIRECTORY — the
    upstream builder execs OBJCOPY directly, so a bare name made dash
    execve that directory and die with `esptool: Permission denied` in
    CI. Whatever the PATH lookup says, the returned path must be a
    real executable file (here: the generated penv-python wrapper). The
    package path carries a space and a shell substitution on purpose:
    POSIX launchers must quote embedded paths, or the shell evaluates
    them when the wrapper runs."""
    import os
    import shlex

    from families import espressif as esp_mod

    packages = tmp_path / "tool pkg$(dir)" / "packages"
    (packages / "tool-esptoolpy").mkdir(parents=True)
    esptool_py = packages / "tool-esptoolpy" / "esptool.py"
    esptool_py.write_text("#!/usr/bin/env python\n", encoding="utf-8")
    wrapper = tmp_path / "esptool-wrapper" / (
        "esptool.cmd" if sys.platform == "win32" else "esptool")

    monkeypatch.setattr(esp_mod, "_get_packages_dir", lambda: str(packages))
    monkeypatch.setattr(
        esp_mod.Esp32Family, "_esptool_wrapper_path",
        staticmethod(lambda: str(wrapper)))
    # PIO 6.2 not-found behavior: the bare program name comes back
    monkeypatch.setattr("platformio.proc.where_is_program", lambda p: p)

    penv_python, esptool_path = ChipFamily.get("esp32").setup_python_env(
        _Platform(), _Env())

    assert penv_python
    assert esptool_path
    assert esptool_path != "esptool"
    assert os.path.isfile(esptool_path)
    assert not os.path.isdir(esptool_path)
    assert os.access(esptool_path, os.X_OK)
    body = wrapper.read_text(encoding="utf-8")
    assert str(esptool_py) in body
    assert penv_python in body
    if sys.platform != "win32":
        assert shlex.quote(str(esptool_py)) in body
        assert shlex.quote(penv_python) in body


def test_setup_python_env_prefers_real_path_entry_point(monkeypatch, tmp_path):
    """An esptool actually on $PATH (e.g. installed in the penv) wins
    and is returned as-is — no wrapper is written."""
    import os

    from families import espressif as esp_mod

    entry = tmp_path / "bin" / "esptool"
    entry.parent.mkdir()
    entry.write_text("#!/bin/sh\n", encoding="utf-8")
    if sys.platform != "win32":
        entry.chmod(0o755)
    monkeypatch.setattr(
        "platformio.proc.where_is_program", lambda p: str(entry))
    monkeypatch.setattr(
        esp_mod.Esp32Family, "_esptool_wrapper_path",
        staticmethod(lambda: pytest.fail("wrapper must not be written")))

    _, esptool_path = ChipFamily.get("esp32").setup_python_env(
        _Platform(), _Env())
    assert os.path.normpath(esptool_path) == os.path.normpath(str(entry))


def test_is_usable_executable_rejects_bare_names_and_dirs(tmp_path):
    from families.espressif import Esp32Family

    assert not Esp32Family._is_usable_executable("esptool")
    assert not Esp32Family._is_usable_executable("")  # noqa: PLC1901
    assert not Esp32Family._is_usable_executable(str(tmp_path))  # directory
    real = tmp_path / "prog"
    real.write_text("#!/bin/sh\n", encoding="utf-8")
    if sys.platform != "win32":
        real.chmod(0o755)
    assert Esp32Family._is_usable_executable(str(real))


def test_penv_can_import_probes_the_target_interpreter():
    """The seed check must run inside the penv interpreter — probing
    the PIO host process let a CI-preseeded system python mask a penv
    that was missing the package for real."""
    from families.espressif import Esp32Family

    assert Esp32Family._penv_can_import(sys.executable, "json")
    assert not Esp32Family._penv_can_import(
        sys.executable, "no_such_module_for_sure")


def _fake_platform_install(path, version, spec):
    """A platforms-dir entry as PIO leaves it: the manifest plus the
    .piopm metadata recording where the install came from."""
    import json

    path.mkdir(parents=True)
    (path / "platform.json").write_text(json.dumps({
        "name": "espressif32", "title": "fixture",
        "description": "fixture", "version": version}), encoding="utf-8")
    (path / ".piopm").write_text(json.dumps({
        "type": "platform", "name": "espressif32", "version": version,
        "spec": spec}), encoding="utf-8")


def test_upstream_platform_installs_into_its_own_pool(tmp_path, monkeypatch):
    """Our upstream checkouts live in <core_dir>/seeed-upstream, never in
    the user's platforms directory: installing the same platform name into
    the shared directory lets PIO move the user's own install aside
    (<name>@<version>) and resolve their unpinned projects to ours."""
    import os
    from pathlib import Path

    from platformio.package.manager.platform import PlatformPackageManager
    from platformio.package.meta import PackageSpec

    from families.espressif import Esp32Family

    esp32 = ChipFamily.get("esp32")
    core_dir = tmp_path / "core"
    user_dir = core_dir / "platforms"
    _fake_platform_install(
        user_dir / "espressif32", "55.2.0",
        {"owner": "pioarduino", "id": 1, "name": "espressif32",
         "requirements": None, "uri": None})
    monkeypatch.setenv("PLATFORMIO_CORE_DIR", str(core_dir))
    installed_into = []

    def _fake_install(self, spec, skip_dependencies=False):
        installed_into.append(self.package_dir)
        _fake_platform_install(
            Path(self.package_dir) / "espressif32", "55.3.312",
            {"owner": None, "id": None, "name": "espressif32",
             "requirements": None, "uri": "git+" + esp32.upstream_version})
        return PlatformPackageManager(
            package_dir=self.package_dir).get_package(PackageSpec(spec))

    monkeypatch.setattr(PlatformPackageManager, "install", _fake_install)
    lock_checks = iter([False, True])  # nothing in the pool yet, locked after
    monkeypatch.setattr(Esp32Family, "_upstream_matches_lock",
                        lambda self: next(lock_checks))
    monkeypatch.setattr(Esp32Family, "_write_upstream_lock_marker",
                        lambda self: None)

    resolved = Esp32Family()._ensure_upstream_platform(None)

    pool = core_dir / "seeed-upstream"

    def same(a, b):
        return os.path.normcase(os.path.normpath(str(a))) == os.path.normcase(
            os.path.normpath(str(b)))

    assert len(installed_into) == 1 and same(installed_into[0], pool)
    assert same(resolved, pool / "espressif32")
    # the user's own install is exactly as it was, and does not resolve to ours
    assert sorted(os.listdir(user_dir)) == ["espressif32"]
    assert PlatformPackageManager().get_package(
        PackageSpec(esp32.upstream_version)) is None


def test_lock_change_removes_only_our_stale_install(tmp_path, monkeypatch):
    """Reinstalling after a lock change removes our stale install by
    package item. By name, PIO's uninstall resolves to the highest
    version installed — the USER's registry install of the same platform
    whenever that one is newer — and deletes it."""
    from types import SimpleNamespace

    from platformio.package.manager.platform import PlatformPackageManager

    from families.espressif import Esp32Family

    def _pkg(name, external, uri):
        return SimpleNamespace(metadata=SimpleNamespace(
            name=name, spec=SimpleNamespace(external=external, uri=uri)))

    esp32 = ChipFamily.get("esp32")
    locked_repo = "git+" + esp32.upstream_version.rsplit("#", 1)[0]
    registry = _pkg("espressif32", False, None)
    stale = _pkg("espressif32", True, locked_repo + "#" + "0" * 40)
    unrelated = _pkg("nordicnrf52", True, "git+https://example.com/n.git#1")
    removed, installed = [], []
    monkeypatch.setattr(PlatformPackageManager, "get_installed",
                        lambda self: [registry, stale, unrelated])
    monkeypatch.setattr(PlatformPackageManager, "uninstall",
                        lambda self, pkg, skip_dependencies=False:
                        removed.append(pkg))
    monkeypatch.setattr(PlatformPackageManager, "install",
                        lambda self, spec, skip_dependencies=False:
                        installed.append(spec))
    upstream_dir = tmp_path / "espressif32"
    (upstream_dir / ".git").mkdir(parents=True)
    monkeypatch.setattr(Esp32Family, "_upstream_platform_dir",
                        lambda self: str(upstream_dir))
    monkeypatch.setattr(Esp32Family, "_write_upstream_lock_marker",
                        lambda self: None)
    lock_checks = iter([False, True])  # stale before the install, locked after
    monkeypatch.setattr(Esp32Family, "_upstream_matches_lock",
                        lambda self: next(lock_checks))

    Esp32Family()._ensure_upstream_platform(None)

    assert removed == [stale]
    assert installed == [esp32.upstream_version]
