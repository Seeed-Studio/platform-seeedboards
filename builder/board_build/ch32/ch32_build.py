# Copyright 2014-present PlatformIO <contact@platformio.org>
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# Attribution:
# Main builder for CH32 boards, ported from the Community-PIO-CH32V
# platform (platform-ch32v, snapshot develop @ 2a22d00) and trimmed for
# the XIAO CH32X035 scope: the zephyr, espota, wlink and CH32H4
# filesystem branches are not carried; the UF2 upload path is new (same
# wiring as the STM32 family in this platform).
# https://github.com/Community-PIO-CH32V/platform-ch32v
# Modified by Seeed Studio.

import os
import struct
import subprocess
import sys
from os.path import join
from typing import List

from SCons.Script import (
    ARGUMENTS,
    COMMAND_LINE_TARGETS,
    AlwaysBuild,
    Builder,
    Default,
    DefaultEnvironment,
)

env = DefaultEnvironment()
platform = env.PioPlatform()
board_config = env.BoardConfig()
chip_name = str(board_config.get("build.mcu", "")).lower()

# USB CDC on by default (board manifest build.usb_cdc, overridable from a
# project via board_build.usb_cdc): gates the VID/PID descriptor patch and
# the serial-port autodetect on UF2 upload -- with CDC off the core links
# no USB code at all, there is no descriptor to patch and no port to find.
usb_cdc = board_config.get("build.usb_cdc", True)
if isinstance(usb_cdc, str):
    usb_cdc = usb_cdc.strip().lower() in ("1", "yes", "true", "on")

# Depending on whether we're using GCC8 or GCC12, the compiler executable's
# names need to be adapted. Attempt proper detection by looking at the
# package version.
is_gcc_12 = platform.get_package_version("toolchain-riscv").split(".")[1].startswith("12")
compiler_triple = "riscv-wch-elf" if is_gcc_12 else "riscv-none-embed"
env.Replace(
    AR="%s-gcc-ar" % compiler_triple,
    AS="%s-as" % compiler_triple,
    CC="%s-gcc" % compiler_triple,
    GDB="%s-gdb" % compiler_triple,
    CXX="%s-g++" % compiler_triple,
    OBJDUMP="%s-objdump" % compiler_triple,
    OBJCOPY="%s-objcopy" % compiler_triple,
    RANLIB="%s-ranlib" % compiler_triple,
    SIZETOOL="%s-size" % compiler_triple,
    ARFLAGS=["rc"],
    SIZEPROGREGEXP=r"^(?:\.text|\.data|\.rodata|\.text.align|\.init|\.loadcodelalign|\.highcode|\.loadcode|\.vector)\s+(\d+).*",
    SIZEDATAREGEXP=r"^(?:\.data|\.bss|\.noinit|\.loadcode|\.highcode|\.stack)\s+(\d+).*",
    SIZECHECKCMD="$SIZETOOL -A -d $SOURCES",
    SIZEPRINTCMD="$SIZETOOL --format=berkeley $SOURCES",
    PROGSUFFIX=".elf",
)

# Allow user to override via pre:script
if env.get("PROGNAME", "program") == "program":
    env.Replace(PROGNAME="firmware")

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
def _patch_usb_vid_pid(env, bin_path, elf_path, vid, pid, image_base):
    nm_tool = join(
        platform.get_package_dir("toolchain-riscv") or "",
        "bin",
        "%s-nm" % compiler_triple,
    )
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


env.Append(
    BUILDERS=dict(
        ElfToHex=Builder(
            action=env.VerboseAction(
                " ".join(["$OBJCOPY", "-O", "ihex", "$SOURCES", "$TARGET"]),
                "Building $TARGET",
            ),
            suffix=".hex",
        ),
        ElfToBin=Builder(
            action=env.VerboseAction(
                " ".join(["$OBJCOPY", "-O", "binary", "$SOURCES", "$TARGET"]),
                "Building $TARGET",
            ),
            suffix=".bin",
        ),
        BinToUf2=Builder(
            action=env.VerboseAction(
                '"$PYTHONEXE" "%s" -i $SOURCES -b ${UF2_BASE_ADDR} '
                "--family-id ${UF2_FAMILY_ID} -o $TARGET"
                % join(platform.get_dir(), "builder", "tools", "uf2conv.py"),
                "Building $TARGET",
            ),
            suffix=".uf2",
        ),
    )
)

#
# Target: Build executable and linkable firmware
#

target_elf = None
if "nobuild" in COMMAND_LINE_TARGETS:
    target_elf = join("$BUILD_DIR", "${PROGNAME}.elf")
    target_bin = join("$BUILD_DIR", "${PROGNAME}.bin")
else:
    target_elf = env.BuildProgram()
    # Build disassembly listing (additionally intermixed with code)
    for opt, name in [("", ""), ("-S", ".debug")]:
        env.AddPostAction(
            "$BUILD_DIR/${PROGNAME}.elf",
            env.VerboseAction(" ".join([
                    "$OBJDUMP",
                    opt,
                    "-M",  # disassemble compressed instructions correctly
                    "xw",
                    "-d",
                    '"%s"' % "$BUILD_DIR/${PROGNAME}.elf",
                    ">",
                    '"%s"' % ("$BUILD_DIR/${PROGNAME}" + name + ".lst")
            ]), "Building $BUILD_DIR/${PROGNAME}" + name + ".lst")
        )
    target_bin = env.ElfToBin(join("$BUILD_DIR", "${PROGNAME}"), target_elf)
    env.Depends(target_bin, "checkprogsize")

    usb_vid = str(board_config.get("build.usb_vid", ""))
    usb_pid = str(board_config.get("build.usb_pid", ""))
    if usb_cdc and usb_vid and usb_pid:
        def _patch_usb_descriptor(target, source, env):  # pylint: disable=unused-argument
            _patch_usb_vid_pid(
                env,
                str(target[0]),
                str(source[0]),
                usb_vid,
                usb_pid,
                int(str(board_config.get("upload.offset_address", "0x4000")), 0),
            )

        env.AddPostAction(
            target_bin,
            env.VerboseAction(
                _patch_usb_descriptor, "Patching USB VID:PID in $TARGET"
            ),
        )

AlwaysBuild(env.Alias("nobuild", target_bin))
target_buildprog_sources = [target_bin]

#
# Target: Print binary size
#

target_size = env.AddPlatformTarget(
    "size",
    target_elf,
    env.VerboseAction("$SIZEPRINTCMD", "Calculating size $SOURCE"),
    "Program Size",
    "Calculate program size",
)

#
# Target: Build UF2 image
#
# Same wiring as the STM32 family: bin -> .uf2 via builder/tools/uf2conv.py
# with the family id and app base from the board manifest. Part of the
# default build, so a plain `pio run` produces the drag-and-drop image.
uf2_config = board_config.get("upload.uf2", {})
if uf2_config or "uf2" in board_config.get("upload.protocols", []):
    env.Replace(
        UF2_BASE_ADDR=str(board_config.get("upload.offset_address", "0x4000")),
        UF2_FAMILY_ID=str(uf2_config.get("family_id", "0x699B62EC")),
    )
    target_uf2 = env.BinToUf2(join("$BUILD_DIR", "${PROGNAME}"), target_bin)
    env.AddPlatformTarget(
        "uf2", target_uf2, [], "Build UF2 Image",
        "Build UF2 image for UF2 bootloader upload",
    )
    target_buildprog_sources.append(target_uf2)
else:
    target_uf2 = None

target_buildprog = env.Alias("buildprog", target_buildprog_sources)

#
# Target: Upload
#

upload_protocol = env.subst("$UPLOAD_PROTOCOL")
debug_tools = board_config.get("debug.tools", {})
upload_actions = []
upload_target = target_elf

if upload_protocol == "uf2":
    tools_dir = join(platform.get_dir(), "builder", "tools")
    volume_label = uf2_config.get("volume_label", "XIAO035BOOT")
    # The app CDC identity for uf2upload.py's strict port resolution: the
    # same VID:PID the descriptor patch writes into the binary, so the
    # 1200-bps touch can only ever reach this board.
    hwids = board_config.get("build.hwids", [])
    touch_vid = usb_vid or (hwids[0][0] if hwids else "")
    touch_pid = usb_pid or (hwids[0][1] if hwids else "")
    upload_cmd = (
        '"$PYTHONEXE" "%s" "$SOURCE" --label \"%s\" --port "${UPLOAD_PORT}"'
        % (join(tools_dir, "uf2upload.py"), volume_label)
    )
    if touch_vid and touch_pid:
        upload_cmd += " --vid %s --pid %s" % (touch_vid, touch_pid)
    env.Replace(UPLOADCMD=upload_cmd)

    # No env.AutodetectUploadPort() and no pre-action here: PlatformIO's
    # generic finder can return a port that is not this board (observed
    # handing an unrelated USB adapter to the touch with the board
    # absent). uf2upload.py resolves the port itself, strictly by the
    # manifest VID:PID (same scheme as the nRF54 uploader), and with no
    # matching board CDC attached - or with the CDC stack off
    # (build.usb_cdc = false, manual bootloader entry) - it touches
    # nothing and just waits for the UF2 drive.

    upload_target = target_uf2
    upload_actions = [
        env.VerboseAction("$UPLOADCMD", "Uploading via UF2"),
    ]

# WCH-Link(E) via OpenOCD (the board's debug tool doubles as the uploader)
elif upload_protocol in debug_tools and upload_protocol != "minichlink":
    openocd_args = [
        "-c",
        "debug_level %d" % (2 if int(ARGUMENTS.get("PIOVERBOSE", 0)) else 1),
    ]
    openocd_args.extend(
        debug_tools.get(upload_protocol).get("server").get("arguments", [])
    )
    openocd_args.extend(
        [
            "-c", "init",
            "-c", "halt",
            "-c", "program {$SOURCE} verify reset",
            "-c", "shutdown"
        ]
    )
    env.Replace(
        UPLOADER="openocd",
        UPLOADERFLAGS=openocd_args,
        UPLOADCMD="$UPLOADER $UPLOADERFLAGS",
    )
    upload_actions = [env.VerboseAction("$UPLOADCMD", "Uploading $SOURCE")]

# WCHISP: on-chip ROM USB bootloader (hold K2/BOOT while plugging USB)
elif upload_protocol == "isp":
    env.Replace(
        UPLOADER="wchisp",
        UPLOADERFLAGS="",
        UPLOADCMD="$UPLOADER $UPLOADERFLAGS flash $SOURCE",
    )
    upload_actions = [env.VerboseAction("$UPLOADCMD", "Uploading $SOURCE")]
elif upload_protocol == "minichlink":
    # target address can be a hex value of a symbolic name like "flash",
    # "bootloader", "eeprom", "ram", "options"
    flash_start = board_config.get("upload.offset_address", "flash")
    env.Replace(
        UPLOADER="minichlink",
        UPLOADERFLAGS="",  # write binary
        UPLOADERPOSTFLAGS="%s -b" % str(flash_start),  # address, (re)boot from halt
        UPLOADCMD="$UPLOADER $UPLOADERFLAGS -w $SOURCE $UPLOADERPOSTFLAGS",
    )
    upload_target = target_bin
    upload_actions = [env.VerboseAction("$UPLOADCMD", "Uploading $SOURCE")]
# custom upload tool
elif upload_protocol == "custom":
    upload_actions = [env.VerboseAction("$UPLOADCMD", "Uploading $SOURCE")]

else:
    sys = __import__("sys")
    sys.stderr.write("Warning! Unknown upload protocol %s\n" % upload_protocol)

env.AddPlatformTarget("upload", upload_target, upload_actions, "Upload")

#
# Target: Disable / Enable / Check Code Read Protection, Erase
#
def generate_minichlink_action(args: List[str], action_name: str,
                               upload_protocol_is_minichlink: bool):
    minichlink_path = os.path.join(
        platform.get_package_dir("tool-minichlink") or "",
        "minichlink"
    )
    cmd = ["\"%s\"" % minichlink_path]
    # we don't want uploader flags pertaining to other uploaders like wch-linke.
    if upload_protocol_is_minichlink:
        cmd.append("$UPLOADERFLAGS")
    cmd.extend(args)
    return env.VerboseAction(" ".join(cmd), action_name)


def generate_wchisp_action(args: List[str], action_name: str):
    wchisp_path = os.path.join(
        platform.get_package_dir("tool-wchisp") or "",
        "wchisp"
    )
    cmd = ["\"%s\"" % wchisp_path]
    cmd.extend(args)
    return env.VerboseAction(" ".join(cmd), action_name)


def generate_openocd_action(args: List[str], action_name: str):
    # OpenOCD commands only supported through debugging adapters,
    # naturally.
    # Stuff like erasing / disabling code protection can still be done via
    # USB DFU / Serial bootloader tools, but we haven't integrated these yet.
    if upload_protocol not in debug_tools:
        print("Currently these actions require a debugging probe (e.g., WCH-Link(E)).")
        return None
    openocd_path = os.path.join(
        platform.get_package_dir("tool-openocd-riscv-wch") or "",
        "bin",
        "openocd"
    )

    cmd = [
        "\"%s\"" % openocd_path
    ]
    default_args: List[str] = debug_tools.get(upload_protocol).get("server").get("arguments", [])
    # small fixup with shell escaping. Quote args that have spaces in them.
    for (i, arg) in enumerate(default_args.copy()):
        if " " in arg and not arg.startswith('"'):
            default_args[i] = '"%s"' % arg
    cmd.extend(default_args)
    cmd.extend([
        "-c",
        "\"debug_level %d\"" % (3 if int(ARGUMENTS.get("PIOVERBOSE", 0)) else 2),
        "-c", "\"gdb_port disabled\"",
        "-c", "\"tcl_port disabled\"",
        "-c", "\"telnet_port disabled\"",
        "-c", "init",
        "-c", "halt"
    ])
    cmd.extend(args)
    cmd.extend([
        "-c", "shutdown"
    ])
    return env.VerboseAction(" ".join(cmd), action_name)

access_via_openocd = upload_protocol in debug_tools
if access_via_openocd and upload_protocol != "minichlink":
    env.AddPlatformTarget(
        "disable_flash_protection", None, generate_openocd_action([
            "-c", "\"flash probe 0\"",
            "-c", "\"flash protect 0 0 last off\"",
        ], "Disabling Flash Protection"),
        "Disable Flash Protection"
    )

    env.AddPlatformTarget(
        "enable_flash_protection", None, generate_openocd_action([
            "-c", "\"flash probe 0\"",
            "-c", "\"flash protect 0 0 last on\"",
        ], "Enabling Flash Protection"),
        "Enable Flash Protection"
    )

    env.AddPlatformTarget(
        "check_flash_protection", None, generate_openocd_action([
            "-c", "\"flash probe 0\"",
            "-c", "\"flash protect_check 0\"",
        ], "Checking Flash Protection"),
        "Check Flash Protection"
    )

elif upload_protocol == "isp":
    env.AddPlatformTarget(
        "info", None, generate_wchisp_action([
            "info"
        ], "Getting Device Info"),
        "Device Info (ISP)"
    )
    env.AddPlatformTarget(
        "disable_flash_protection", None, generate_wchisp_action([
            "config unprotect"
        ], "Disabling Flash Protection"),
        "Disable Flash Protection (ISP)"
    )
    env.AddPlatformTarget(
        "reset_cfg", None, generate_wchisp_action([
            "config reset"
        ], "Resetting Configuration Registers"),
        "Reset Configuration Registers (ISP)"
    )
    env.AddPlatformTarget(
        "reset", None, generate_wchisp_action([
            "reset"
        ], "Resetting Device"),
        "Reset (ISP)"
    )

# make minichlink SDI printf monitor show up even when it's not the
# selected upload protocol
is_minichlink = upload_protocol == "minichlink"
if is_minichlink:
    env.AddPlatformTarget(
        "sdi_printf_monitor", None, generate_minichlink_action([
            "-T"
        ], "Starting SDI Printf Monitor", is_minichlink),
        "Monitor SDI Printf (ch32fun)"
    )
    env.AddPlatformTarget(
        "enable_flash_protection", None, generate_minichlink_action([
            "-P"
        ], "Enabling Flash Protection", is_minichlink),
        "Enable Flash Protection"
    )
    env.AddPlatformTarget(
        "disable_flash_protection", None, generate_minichlink_action([
            "-p"
        ], "Disabling Flash Protection", is_minichlink),
        "Disable Flash Protection"
    )

#
# Target: Erase Flash
#
# ONE registration, covering whichever upload method the project uses, so
# "Erase Flash" is always offered and always means the same thing. The
# selected protocol decides: erasing with a tool the user has not got
# attached is no use (somebody uploading over the USB bootloader has no
# probe, and somebody using a probe may have no bootloader to fall back
# on). UF2 has no entry on purpose: the UF2 drive only accepts writes.
erase_action = None
erase_label = "Erase Flash"

if upload_protocol == "minichlink":
    # -E is "Erase chip" in minichlink's own option table.
    erase_action = generate_minichlink_action(
        ["-E"], "Erasing Chip", is_minichlink)
elif upload_protocol == "isp":
    erase_action = generate_wchisp_action(["erase"], "Erasing Device")
    erase_label = "Erase Flash (ISP)"
elif access_via_openocd:
    erase_action = generate_openocd_action([
        "-c", "\"flash probe 0\"",
        "-c", "\"flash erase_sector 0 0 last\"",
    ], "Erasing Flash")

if erase_action is not None:
    env.AddPlatformTarget("erase", None, erase_action, erase_label)

#
# Setup default targets
#

Default([target_buildprog, target_size])
