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
