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
# CH32 Arduino support ported from the Community-PIO-CH32V platform
# (platform-ch32v, snapshot develop @ 2a22d00):
# https://github.com/Community-PIO-CH32V/platform-ch32v
# Modified by Seeed Studio.

"""
Arduino (openwch CH32 core) framework support for the XIAO CH32X035.

Runs from inside BuildProgram() (builder/frameworks/arduino.py routes here
for "ch32" boards): sets the board support package and its defaults (USB
CDC with the TinyUF2 touch, the RESET-key reset), the UF2 app linker
script, then forwards to the core's own build script.

USB note: the openwch core carries two CDC stacks. The Adafruit TinyUSB
port only builds for the CH32V series (and WSerial.h rejects
CH32X035_USB_CDC + USE_TINYUSB outright), so the XIAO CH32X035 uses the
core's own usbfs_x035 stack: Serial is USBSerial, gated by the
CH32X035_USB_CDC define. The core build script auto-ignores the TinyUSB
library when no PIO_FRAMEWORK_ARDUINO_USB* define is set, which is
exactly what we want here.
"""

import sys
from os.path import join, isfile

from SCons.Script import DefaultEnvironment, SConscript

env = DefaultEnvironment()
board = env.BoardConfig()
platform = env.PioPlatform()
mcu = board.get("build.mcu")
core = board.get("build.core", "")

# https://github.com/openwch/arduino_core_ch32 -- the only CH32 Arduino
# core this platform carries.
if core != "openwch":
    sys.stderr.write(
        "Error: board '%s' uses Arduino core '%s'; this platform only ships "
        "the openwch core (build.core = openwch).\n" % (board.id, core)
    )
    env.Exit(1)

build_script = join(
    platform.get_package_dir("framework-arduino-openwch-ch32"),
    "tools", "platformio-build.py",
)
if not isfile(build_script):
    sys.stderr.write(
        "Error: Missing PlatformIO build script %s!\n" % build_script)
    env.Exit(1)

# Board support package: XIAO pin aliases, the RESET-key reset, the
# 1200-bps bootloader touch (wraps the core's UART2_USB_Init CDC hook) and
# the UF2 app linker script (flash base 0x4000, above the 16K TinyUF2
# bootloader).
BSP_DIR = join(platform.get_dir(), "bsp", "seeed-xiao-ch32x035")


def _flag(key, default):
    # A board manifest carries real booleans; a project override such as
    # board_build.usb_cdc = false arrives as text.
    value = board.get(key, default)
    if isinstance(value, str):
        return value.strip().lower() in ("1", "yes", "true", "on")
    return bool(value)


# USB CDC on by default: Serial is the core's USBSerial and the 1200-bps
# touch jumps into the bootloader, both with zero user configuration.
# Sketches that must not carry USB code at all (low-power demos) turn it
# off with board_build.usb_cdc = false -- the define, the core's CDC
# stack and the touch wrapper all disappear from the firmware.
usb_cdc = _flag("build.usb_cdc", True)

# The X035 has no NRST pin: K1 (build.user_btn) is a plain GPIO. A board
# that opts in (build.user_btn_reset) resets from the key out of the box:
# a tap restarts the sketch, a hold of 2 s reboots into the bootloader.
# board_build.user_btn_reset = false passes the core's own opt-out
# (NO_USER_BTN_RESET) and leaves the key to the sketch.
btn_reset = _flag("build.user_btn_reset", False)

# Apps live above the bootloader: default the linker script to the UF2
# base (matches upload.offset_address). A project can still point
# board_build.ldscript at its own script.
if not env.get("LDSCRIPT_PATH"):
    env.Replace(LDSCRIPT_PATH=join(BSP_DIR, "ch32x035_uf2.ld"))

env.Append(CPPPATH=[BSP_DIR])
# The core leaves F_CPU undefined (its fallback is the SystemCoreClock
# *variable*, which the preprocessor reads as 0, so USBSerial.cpp's
# "#if F_CPU != 48000000" always errors). Define it from the board
# manifest like the Arduino boards.txt would.
env.Append(CPPDEFINES=[("F_CPU", board.get("build.f_cpu", "48000000L"))])
if usb_cdc:
    # Must be set before the core build script runs: it gates the core's
    # own usbfs_x035 CDC stack (and WSerial.h maps Serial to SerialUSB).
    env.Append(CPPDEFINES=["CH32X035_USB_CDC"])
# The macros are the core's own (cores/arduino/ch32/user_btn_reset.c,
# openwch/arduino_core_ch32#314; the BSP carries a copy until the pinned
# core ships it). USER_BTN goes in by name: the pin number belongs to the
# variant (PB12 is 18 in the stock CH32X035G8U one), and the variant's
# #ifndef lets it through.
env.Append(
    CPPDEFINES=(
        ["USER_BTN_RESET", ("USER_BTN", board.get("build.user_btn", "PNUM_NOT_DEFINED"))]
        if btn_reset
        else ["NO_USER_BTN_RESET"]
    )
)

# Keep the LDSCRIPT_PATH the board/project configured. The openwch core
# build script Append()s its default Link.ld onto LDSCRIPT_PATH, which
# corrupts a custom board_build.ldscript (paths end up concatenated into
# one bogus file name). The old core set it conditionally.
_board_ldscript = env.subst("$LDSCRIPT_PATH")

SConscript(build_script)

if _board_ldscript:
    env.Replace(LDSCRIPT_PATH=_board_ldscript)

if usb_cdc:
    # Redirect the 1200-bps touch into the BSP. The core's CDC stack has
    # no bootloader hook; UART2_USB_Init (plain global in
    # cdc_bridge_stubs.c) is its "host changed the line coding" callback
    # and it is NOT a weak symbol, so redefining it would collide at link
    # time -- --wrap is the only clean hook that leaves the core
    # untouched. See bsp/seeed-xiao-ch32x035/ch32_tinyuf2_touch.c.
    env.Append(LINKFLAGS=["-Wl,--wrap=UART2_USB_Init"])

# The BSP sources, compiled after the core script (they include core
# headers). Each file gates itself on the same macro as the core code it
# hooks, so the manifest switches above are the only wiring: with CDC off
# the touch object is empty, with the key left to the sketch the reset
# object is empty and the core's weak pre_init() and tick hook stay.
env.BuildSources(join("$BUILD_DIR", "BspCh32X035"), BSP_DIR)

# For all Arduino cores: define the sysclock macro pair. The core reads
# build.clock_source / build.f_cpu from the board manifest and validates
# the combination; the macro is harmless for cores that never use it.
from common_clk_config import validate_and_define_sysclk
validate_and_define_sysclk(env)
