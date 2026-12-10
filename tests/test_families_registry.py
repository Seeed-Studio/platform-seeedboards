"""Tests for the chip family registry's platform-side behavior.

The registry contract itself — valid family ids on every board, error
wording, script mapping — is enforced by scripts/ci/verify_board_manifests.py
and exercised by the example builds in CI; no unit tests duplicate them.
What only a unit test can cover is what those never run: PIO's
upload-port autodetect (issue #132), and another platform's install
sitting next to ours.

The repo root goes on sys.path appended — never inserted — so the top-level
platform.py cannot shadow the stdlib platform module (see
test_family_esp_debug_tools.py for the shadowing hazard).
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


def _write_platform_checkout(path, name, version, spec, is_git_checkout):
    """A platforms-dir entry as PIO leaves it after an install: the
    manifest and the .piopm metadata recording where it came from; a
    git checkout also carries the upstream builder and a .git."""
    import json

    path.mkdir(parents=True)
    (path / "platform.json").write_text(json.dumps({
        "name": name, "title": "fixture", "description": "fixture",
        "version": version}), encoding="utf-8")
    (path / ".piopm").write_text(json.dumps({
        "type": "platform", "name": name, "version": version,
        "spec": spec}), encoding="utf-8")
    if is_git_checkout:
        (path / "builder" / "frameworks").mkdir(parents=True)
        (path / "builder" / "frameworks" / "arduino.py").write_text(
            "# fixture\n", encoding="utf-8")
        (path / ".git").mkdir()


def _tree(root):
    """Every file under root with its content, as a user would see it."""
    return {
        str(path.relative_to(root)): path.read_bytes()
        for path in sorted(root.rglob("*")) if path.is_file()}


def test_upstream_platform_leaves_a_users_own_install_alone(tmp_path, monkeypatch):
    """A machine that already has the official espressif32 platform: an
    ESP32 build must leave the user's platforms directory exactly as it
    is — on the first build, when our upstream checkout is installed,
    and after the lock has moved, when the stale checkout is replaced.
    PIO resolves platform packages by name, so an install or uninstall
    on the shared directory lands on the user's own copy and breaks
    their projects.

    CI's runners have no other platform installed, so only this test
    runs the case. It drives the platform the way `pio run` does and
    looks only at what a user can see: the directories PIO manages and
    the script the build is handed. The package registry and git are
    faked at the system boundary; nothing of ours is."""
    import json
    import os
    import shutil
    import subprocess
    from types import SimpleNamespace

    from platformio.package.manager.platform import PlatformPackageManager
    from platformio.package.meta import PackageSpec

    esp32 = ChipFamily.get("esp32")
    upstream = esp32.upstream_platform
    # as PIO records a git spec, and the same repo at another revision
    locked_uri = PackageSpec(esp32.upstream_version).uri
    stale_spec = locked_uri.rsplit("#", 1)[0] + "#" + "0" * 40
    locked_sha = esp32.upstream_version.rsplit("#", 1)[-1]
    board = "seeed-xiao-esp32-c3"
    build = {"board": board, "pioframework": ["arduino"]}

    core_dir = tmp_path / "core"
    users_dir = core_dir / "platforms"
    _write_platform_checkout(
        users_dir / "espressif32@55.2.0", "espressif32", "55.2.0",
        {"owner": "pioarduino", "id": 1, "name": "espressif32",
         "requirements": None, "uri": None}, is_git_checkout=False)
    users_tree = _tree(users_dir)
    monkeypatch.setenv("PLATFORMIO_CORE_DIR", str(core_dir))

    installed, uninstalled, install_dirs = [], [], []

    def _install(self, spec, skip_dependencies=False, **_):
        installed.append(str(spec))
        install_dirs.append(self.package_dir)
        target = pathlib.Path(self.package_dir) / (upstream + "@src-fixture")
        _write_platform_checkout(
            target, upstream, "55.3.312",
            {"owner": None, "id": None, "name": upstream,
             "requirements": None, "uri": PackageSpec(spec).uri},
            is_git_checkout=True)
        return PlatformPackageManager(
            package_dir=self.package_dir).get_package(PackageSpec(spec))

    def _uninstall(self, package, skip_dependencies=False, **_):
        uninstalled.append(package.metadata.spec.uri)
        shutil.rmtree(package.path)
        return package

    monkeypatch.setattr(PlatformPackageManager, "install", _install)
    monkeypatch.setattr(PlatformPackageManager, "uninstall", _uninstall)

    real_run = subprocess.run

    def _run(args, *rest, **kwargs):
        # the checkout's HEAD answers the lock
        if args[:1] == ["git"] and "rev-parse" in args:
            return SimpleNamespace(
                returncode=0, stdout=locked_sha + "\n", stderr="")
        return real_run(args, *rest, **kwargs)

    monkeypatch.setattr(subprocess, "run", _run)

    def build_esp32():
        PlatformFactory.new(str(REPO)).configure_default_packages(build, [])

    def users_platforms():
        return [(p.metadata.name, str(p.metadata.version))
                for p in PlatformPackageManager().get_installed()]

    # first build: our checkout is installed, theirs is not touched
    build_esp32()

    assert len(installed) == 1 and uninstalled == []
    assert install_dirs[0] != str(users_dir)
    assert _tree(users_dir) == users_tree
    # their PlatformIO still sees only their own platform, not ours
    assert users_platforms() == [("espressif32", "55.2.0")]
    assert PlatformPackageManager().get_package(
        PackageSpec(esp32.upstream_version)) is None
    # and the build is handed a script outside their directory
    platform = PlatformFactory.new(str(REPO))
    script = ChipFamily.get("esp32").framework_script(
        platform, "arduino", platform.board_config(board))
    assert os.path.isfile(script)
    assert not os.path.abspath(script).startswith(
        os.path.abspath(str(users_dir)) + os.sep)

    # the lock moves: our checkout is now stale (same repo, other
    # revision) and gets replaced — again without touching theirs
    (ours,) = PlatformPackageManager(
        package_dir=install_dirs[0]).get_installed()
    (pathlib.Path(ours.path) / ".piopm").write_text(json.dumps({
        "type": "platform", "name": upstream, "version": "55.3.312",
        "spec": {"owner": None, "id": None, "name": upstream,
                 "requirements": None, "uri": stale_spec}}),
        encoding="utf-8")

    build_esp32()

    assert uninstalled == [stale_spec]
    assert installed == [esp32.upstream_version] * 2
    assert _tree(users_dir) == users_tree
    assert users_platforms() == [("espressif32", "55.2.0")]
