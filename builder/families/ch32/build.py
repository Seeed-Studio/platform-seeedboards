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

"""Board-level build wrapper for the CH32 family.

The skeleton (toolchain selection, firmware targets, upload dispatch,
the flash-protection / ISP / minichlink targets) is the locked
Community-PIO-CH32V platform-ch32v builder/main.py, executed via
env.SConscript below with env.PioPlatform() wrapped in an
UpstreamPlatformProxy (the router in builder/main.py mounts it around
this script).

The XIAO CH32X035 deltas are applied around the upstream execution:

* before it - the framework script runs inside the upstream
  BuildProgram() - arduino_hooks.prepare() puts the board support
  package and its defines in place (builder/families/ch32/
  arduino_hooks.py; the three hooks that finish the job run from
  families/ch32.py get_build_hooks);
* a UF2 upload is rewritten into the upstream "custom" passthrough
  before the upstream dispatch sees it: builder/tools/uf2upload.py
  touches the board's CDC port at 1200 bps (strictly by VID:PID) and
  copies the image to the XIAO035BOOT drive;
* after it, the .uf2 is built from the .bin with builder/tools/
  uf2conv.py (the uf2 target, part of a plain `pio run`), the USB
  VID:PID descriptor patch runs on the .bin, and the upload alias is
  attached to the .uf2.

Neither the upstream file nor the framework package is modified.
"""

import struct
import subprocess
import sys
from os.path import join

from SCons.Script import Builder, Import

Import("env")

from families import resolve_board_family  # noqa: E402  (sys.path: host platform dir)
from families.upstream import upstream_dir  # noqa: E402


board = env.BoardConfig()
family = resolve_board_family(board, env.get("BOARD", ""))
host_dir = family.host_dir()
platform = env.PioPlatform()  # the UpstreamPlatformProxy while in here

# builder/ is not a package: sibling modules come into reach the same
# way builder/frameworks/zephyr.py reaches zephyr_fixes — this family's
# builder dir on sys.path (SCons deletes __file__ in SConscript frames,
# so the host path comes from family.host_dir()).
sys.path.insert(0, join(host_dir, "builder", "families", "ch32"))
import arduino_hooks  # noqa: E402


#
# USB device descriptor VID/PID patch (post-link)
#
# The openwch core hardcodes the WCH defaults (0x1A86:0xFE0C) as plain
# #defines in cores/arduino/usbfs_x035/usb_desc.h -- no #ifndef guard, so a
# -D on the command line is silently redefined away -- and the core package
# stays unmodified by policy. Boards that carry their own VID/PID
# (build.usb_vid / build.usb_pid in the manifest) get it applied after
# linking: read the core's MyDevDescr symbol address from the .elf and
# rewrite the descriptor bytes in the .bin, before the UF2 conversion or a
# probe upload picks the image up.
def _patch_usb_vid_pid(env, bin_path, elf_path, vid, pid, image_base, nm_tool):
    result = subprocess.run(
        [nm_tool, "--defined-only", elf_path],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if result.returncode != 0:
        sys.stderr.write("Error: %s failed: %s\n" % (nm_tool, result.stderr.strip()))
        env.Exit(1)

    sym_addr = None
    for line in result.stdout.splitlines():
        fields = line.split()
        if len(fields) >= 3 and fields[-1] == "MyDevDescr":
            sym_addr = int(fields[0], 16)
            break
    if sym_addr is None:
        sys.stderr.write(
            "Error: MyDevDescr not found in %s -- the openwch core layout "
            "changed, the USB VID/PID patch needs a review.\n" % elf_path
        )
        env.Exit(1)

    # objcopy -O binary maps the image base to file offset 0.
    offset = sym_addr - image_base + 8  # idVendor/idProduct in the descriptor
    with open(bin_path, "rb") as f:
        image = bytearray(f.read())
    # Validate we are really looking at a USB device descriptor
    # (bLength 0x12, bDescriptorType 0x01) before touching anything.
    if offset < 8 or offset + 4 > len(image) \
            or image[offset - 8] != 0x12 or image[offset - 7] != 0x01:
        sys.stderr.write(
            "Error: MyDevDescr at 0x%08X does not look like a device "
            "descriptor in %s (offset 0x%X) -- refusing to patch USB "
            "VID:PID.\n" % (sym_addr, bin_path, offset)
        )
        env.Exit(1)

    old_vid = image[offset] | (image[offset + 1] << 8)
    old_pid = image[offset + 2] | (image[offset + 3] << 8)
    new_vid = int(vid, 0)
    new_pid = int(pid, 0)
    if old_vid == new_vid and old_pid == new_pid:
        return  # already patched (bin up to date, post action re-run)
    image[offset:offset + 4] = struct.pack("<HH", new_vid, new_pid)
    with open(bin_path, "wb") as f:
        f.write(image)
    print(
        "USB device descriptor VID:PID patched: 0x%04X:0x%04X -> 0x%04X:0x%04X"
        % (old_vid, old_pid, new_vid, new_pid)
    )


def _patch_usb_descriptor(target_bin):
    """Hook the descriptor patch behind the .bin build. Gated on the CDC
    stack being in the firmware (build.usb_cdc): with CDC off the core
    links no USB code at all, there is no descriptor to patch."""
    usb_vid = str(board.get("build.usb_vid", ""))
    usb_pid = str(board.get("build.usb_pid", ""))
    if not (arduino_hooks.board_flag(board, "build.usb_cdc", True)
            and usb_vid and usb_pid):
        return

    image_base = int(str(board.get("upload.offset_address", "0x4000")), 0)
    # The upstream skeleton names the compiler after its triple
    # (<triple>-gcc); nm sits next to it under the same name.
    compiler = env.subst("$CC")
    nm_tool = join(
        platform.get_package_dir("toolchain-riscv") or "",
        "bin",
        compiler[:-3] + "nm" if compiler.endswith("gcc") else compiler,
    )

    def _patch(target, source, env):  # pylint: disable=unused-argument
        _patch_usb_vid_pid(
            env,
            str(target[0]),
            str(source[0]),
            usb_vid,
            usb_pid,
            image_base,
            nm_tool,
        )

    env.AddPostAction(
        target_bin,
        env.VerboseAction(_patch, "Patching USB VID:PID in $TARGET"),
    )


def _configure_uf2_upload():
    """Pre-set UPLOADCMD for the upstream "custom" passthrough. The app CDC
    identity for uf2upload.py's strict port resolution is the same VID:PID
    the descriptor patch writes into the binary, so the 1200-bps touch can
    only ever reach this board.

    No env.AutodetectUploadPort() and no pre-action: PlatformIO's generic
    finder can return a port that is not this board (observed handing an
    unrelated USB adapter to the touch with the board absent).
    uf2upload.py resolves the port itself, strictly by the manifest
    VID:PID (same scheme as the nRF54 uploader), and with no matching
    board CDC attached - or with the CDC stack off (build.usb_cdc =
    false, manual bootloader entry) - it touches nothing and just waits
    for the UF2 drive."""
    hwids = board.get("build.hwids", [])
    touch_vid = str(board.get("build.usb_vid", "") or (hwids[0][0] if hwids else ""))
    touch_pid = str(board.get("build.usb_pid", "") or (hwids[0][1] if hwids else ""))
    upload_cmd = (
        '"$PYTHONEXE" "%s" "%s" --label "%s" --port "${UPLOAD_PORT}"'
        % (
            join(host_dir, "builder", "tools", "uf2upload.py"),
            # Not $SOURCE: the passthrough's source is the ELF the upstream
            # skeleton registered; the file that goes to the drive is the
            # .uf2. Left for the action to substitute: PROGNAME is still
            # "program" here, the upstream skeleton sets it further down.
            join("$BUILD_DIR", "${PROGNAME}.uf2"),
            uf2_config.get("volume_label", "XIAO035BOOT"),
        )
    )
    if touch_vid and touch_pid:
        upload_cmd += " --vid %s --pid %s" % (touch_vid, touch_pid)
    env.Replace(UPLOADCMD=upload_cmd)


def _graft_uf2():
    """The UF2 image chain the upstream skeleton does not have: bin -> .uf2
    via builder/tools/uf2conv.py with the family id and app base from the
    board manifest, part of the default build so a plain `pio run` produces
    the drag-and-drop image."""
    env.Replace(
        UF2_BASE_ADDR=str(board.get("upload.offset_address", "0x4000")),
        UF2_FAMILY_ID=str(uf2_config.get("family_id", "0x699B62EC")),
    )
    env.Append(
        BUILDERS={
            "BinToUf2": Builder(
                action=env.VerboseAction(
                    '"$PYTHONEXE" "%s" -i $SOURCES -b ${UF2_BASE_ADDR} '
                    "--family-id ${UF2_FAMILY_ID} -o $TARGET"
                    % join(host_dir, "builder", "tools", "uf2conv.py"),
                    "Building $TARGET",
                ),
                suffix=".uf2",
            ),
        }
    )
    # The upstream ElfToBin() node: spelled the way the skeleton spells it
    # (join("$BUILD_DIR", "${PROGNAME}") + the suffix), and a File node is
    # unique per path, so this is the node it created.
    target_bin = env.File(join("$BUILD_DIR", "${PROGNAME}.bin"))
    _patch_usb_descriptor(target_bin)
    target_uf2 = env.BinToUf2(join("$BUILD_DIR", "${PROGNAME}"), target_bin)
    env.AddPlatformTarget(
        "uf2", target_uf2, [], "Build UF2 Image",
        "Build UF2 image for UF2 bootloader upload",
    )
    env.Depends(env.Alias("buildprog"), target_uf2)
    env.Depends(env.Alias("nobuild"), target_uf2)
    if uf2_upload:
        env.Depends(env.Alias("upload"), target_uf2)


uf2_config = board.get("upload.uf2", {})
uf2_upload = env.subst("$UPLOAD_PROTOCOL") == "uf2"

if "arduino" in env.get("PIOFRAMEWORK", []):
    # Before the upstream BuildProgram() runs the framework script.
    arduino_hooks.prepare(env, board, host_dir)

if uf2_upload:
    _configure_uf2_upload()
    env.Replace(UPLOAD_PROTOCOL="custom")

env.SConscript(join(upstream_dir(family), "builder", "main.py"), exports="env")

if uf2_config or "uf2" in board.get("upload.protocols", []):
    _graft_uf2()
