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

"""UF2 target wiring shared by every TinyUF2 board in this platform.

The two UF2 tools are standalone scripts run as subprocesses: uf2conv.py
turns the .bin into a .uf2, uf2upload.py touches the board's CDC port at
1200 bps and copies the image to the bootloader's drive. This module is
the SCons glue between a board manifest and their command lines, so the
manifest keys and the arguments mean the same thing for every family:

  upload.offset_address      app base behind the bootloader      -> -b
  upload.uf2.family_id       UF2 family id                      -> --family-id
  upload.uf2.volume_label    the bootloader drive's label       -> --label
  build.usb_vid / usb_pid    the app CDC identity (else the
                             first build.hwids pair)             -> --vid / --pid

A family calls add_image() for the image target and upload_command()
for the command; how the upload target itself is registered stays with
the family (its own skeleton registers it, a wrapper around an upstream
one attaches to the upstream alias).

Nothing here knows a chip family, a vendor or a board: everything comes
from the manifest.
"""

import sys
from os.path import join

from SCons.Script import Builder


def has_uf2(board):
    """The board ships with a UF2 bootloader: an upload.uf2 block, or uf2
    among its upload protocols."""
    return bool(board.get("upload.uf2", {})) or "uf2" in board.get("upload.protocols", [])


def add_image(env, board, target_bin, repo_dir):
    """The .uf2 node built from target_bin (uf2conv.py, at the manifest's app
    base and family id) and the `uf2` platform target. Attaching the node to
    buildprog / upload is the caller's: it owns the target graph.

    repo_dir is this platform repo's root - family.host_dir() for a family
    that wraps an upstream platform (there platform.get_dir() is the
    upstream package), platform.get_dir() otherwise.
    """
    family_id = board.get("upload.uf2", {}).get("family_id", "")
    base = board.get("upload.offset_address", "")
    if not family_id or not base:
        sys.stderr.write(
            "Error: board '%s' has a UF2 bootloader but its manifest lacks "
            "upload.offset_address or upload.uf2.family_id.\n" % board.id
        )
        env.Exit(1)

    env.Replace(UF2_BASE_ADDR=str(base), UF2_FAMILY_ID=str(family_id))
    env.Append(
        BUILDERS={
            "BinToUf2": Builder(
                action=env.VerboseAction(
                    '"$PYTHONEXE" "%s" -i $SOURCES -b ${UF2_BASE_ADDR} '
                    "--family-id ${UF2_FAMILY_ID} -o $TARGET"
                    % join(repo_dir, "builder", "tools", "uf2conv.py"),
                    "Building $TARGET",
                ),
                suffix=".uf2",
            ),
        }
    )
    target_uf2 = env.BinToUf2(join("$BUILD_DIR", "${PROGNAME}"), target_bin)
    env.AddPlatformTarget(
        "uf2", target_uf2, [], "Build UF2 Image",
        "Build UF2 image for UF2 bootloader upload",
    )
    return target_uf2


def upload_command(env, board, repo_dir, source):
    """The uf2upload.py command line for source (the .uf2 path; a string
    with $variables is fine, it is substituted when the action runs).

    The touch port is resolved strictly by the board's CDC identity: the
    app enumerates with the manifest VID:PID, so the 1200-bps touch can
    only ever reach this board. No env.AutodetectUploadPort() and no
    pre-action: PlatformIO's generic finder can return a port that is not
    this board (observed handing an unrelated USB adapter to the touch
    with the board absent). An explicit upload_port still wins, and with
    no matching CDC attached - or with the CDC stack not in the firmware -
    uf2upload.py touches nothing and just waits for the drive (manual
    bootloader entry).
    """
    label = board.get("upload.uf2", {}).get("volume_label", "")
    if not label:
        sys.stderr.write(
            "Error: board '%s' has a UF2 bootloader but its manifest lacks "
            "upload.uf2.volume_label.\n" % board.id
        )
        env.Exit(1)

    hwids = board.get("build.hwids", [])
    vid = str(board.get("build.usb_vid", "") or (hwids[0][0] if hwids else ""))
    pid = str(board.get("build.usb_pid", "") or (hwids[0][1] if hwids else ""))
    command = (
        '"$PYTHONEXE" "%s" "%s" --label "%s" --port "${UPLOAD_PORT}"'
        % (join(repo_dir, "builder", "tools", "uf2upload.py"), source, label)
    )
    if vid and pid:
        command += " --vid %s --pid %s" % (vid, pid)
    return command
