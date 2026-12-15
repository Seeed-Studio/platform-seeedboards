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

"""WCH CH32 chip family (XIAO CH32X035, Arduino on the openwch core).

Owns the package matrix, the default debug-tools table and the debug
session tweak, plus the upstream builder lock: the board-level skeleton
is the Community-PIO-CH32V platform-ch32v builder/main.py, executed by
builder/families/ch32/build.py with the XIAO deltas around it (the
board support package and its defines before, the UF2 image / upload
and the USB descriptor patch after). The Arduino framework script is
upstream's builder/frameworks/arduino.py (core dispatch plus the
sysclock validation); what the board adds around the core's own build
script is builder/families/ch32/arduino_hooks.py.

The lock is the develop snapshot of 2026-10-30 (f26b06a). develop has
since grown calls into upstream's own platform.py class (toolchain
selection, flash/RAM split, option bytes) that the UpstreamPlatformProxy
does not serve, so a bump is an adapter rework, not a pin change.

Package notes: the openwch core is pinned to openwch/arduino_core_ch32
directly (upstream's pin at the time was a stale fork snapshot without
the X035 CDC stack); the per-host toolchain URL and the GCC 12 branch
are ours; the upload and debug tools install only when their protocol
or debug tool is selected, so a UF2-only project never downloads them.
"""

import sys
from os.path import join

from platformio import util

from .base import ChipFamily
from .upstream import ensure_upstream, upstream_dir

# Per-OS toolchain URLs (Community-PIO-CH32V builds). The "#gcc12" branch
# suffix selects the GCC12 tool; only macOS x86_64 has no GCC12 build yet.
# PlatformIO keys a VCS package install by this exact string, so the branch
# tag is what makes an existing installation pick up a newer tool.
CH32_RISCV_TOOLCHAIN = {
    "windows_amd64": "https://github.com/Community-PIO-CH32V/toolchain-riscv-windows.git",
    "windows_x86": "https://github.com/Community-PIO-CH32V/toolchain-riscv-windows.git",
    "linux_x86_64": "https://github.com/Community-PIO-CH32V/toolchain-riscv-linux.git",
    "darwin_x86_64": "https://github.com/Community-PIO-CH32V/toolchain-riscv-mac.git",
    "darwin_arm64": "https://github.com/Community-PIO-CH32V/toolchain-riscv-mac.git",
}

# Same reasoning as the toolchain dict: minichlink publishes per-OS branches.
CH32_MINICHLINK_TOOL = {
    "windows_amd64": "https://github.com/Community-PIO-CH32V/tool-minichlink.git#windows",
    "windows_x86": "https://github.com/Community-PIO-CH32V/tool-minichlink.git#windows",
    "linux_x86_64": "https://github.com/Community-PIO-CH32V/tool-minichlink.git#linux",
    "darwin_x86_64": "https://github.com/Community-PIO-CH32V/tool-minichlink.git#mac",
    "darwin_arm64": "https://github.com/Community-PIO-CH32V/tool-minichlink.git#mac_arm64",
}


class Ch32Family(ChipFamily):
    family_ids = ("ch32",)
    owned_packages = ()

    # Upstream assumptions (re-audit when bumping upstream_version). The
    # board runs the upstream builder dynamically; this is everything
    # builder/families/ch32/ lines up around it:
    #   1. UpstreamPlatformProxy  — upstream main.py and arduino.py reach
    #      the platform through get_package_dir() / get_package_version()
    #      only; host paths (BSP, builder/tools) come from family.host_dir()
    #      (families/upstream.py)
    #   2. Compiler triple        — main.py derives it from the second
    #      field of get_package_version("toolchain-riscv") ("12" ->
    #      riscv-wch-elf, else riscv-none-embed); the GCC 12 pin below keeps
    #      that version shape
    #   3. Firmware nodes         — main.py renames PROGNAME to "firmware"
    #      only after our pre-step and builds .bin / .hex / .lst from
    #      join("$BUILD_DIR", "${PROGNAME}"); build.py re-finds the .bin
    #      node by that path (VID:PID patch) and leaves the .uf2 path to
    #      the action ($BUILD_DIR/${PROGNAME}.uf2)
    #   4. "custom" passthrough   — this snapshot has no UF2 branch (it
    #      warns "unknown protocol"); main.py keeps `upload_protocol ==
    #      "custom"` as a VerboseAction("$UPLOADCMD") with the ELF as
    #      source and registers the upload target itself, so build.py
    #      rewrites UPLOAD_PROTOCOL before the dispatch and attaches the
    #      .uf2 to the alias afterwards (builder/tools/uf2_targets.py)
    #   5. Aliases                — main.py registers nobuild and buildprog
    #      (target_bin); build.py Depends the .uf2 on them
    #   6. Package names          — main.py looks up toolchain-riscv,
    #      tool-openocd-riscv-wch, tool-wchisp and tool-minichlink
    #      (declared in platform.json) and tool-wlink (not carried: the
    #      proxy answers None, families/upstream.py; the wlink / SDI
    #      targets it registers are dead here)
    #   7. Arduino framework      — builder/frameworks/arduino.py dispatches
    #      on build.core (openwch only; arduino_hooks.prepare rejects the
    #      rest) to the core's tools/platformio-build.py and ends with
    #      common_clk_config.validate_and_define_sysclk; the hooks in
    #      arduino_hooks.py run after it (get_build_hooks)
    #   8. openwch core script    — reads CPPDEFINES (F_CPU,
    #      CH32X035_USB_CDC, USER_BTN_RESET / NO_USER_BTN_RESET) at run
    #      time and Append()s its own Link.ld onto LDSCRIPT_PATH, so
    #      arduino_hooks.prepare() sets the defines and the board script
    #      before the framework script and restore_board_ldscript puts the
    #      script back before BuildProgram() reads it
    upstream_platform = "ch32v"
    upstream_version = (
        "https://github.com/Community-PIO-CH32V/platform-ch32v.git"
        "#f26b06a375c5a8b4dd58af5265538e88aa2a68c7"
    )

    # -- package matrix --------------------------------------------------

    def configure_default_packages(self, platform, variables, targets):
        board = variables.get("board")
        frameworks = variables.get("pioframework", [])
        sys_type = util.get_systype()

        # The toolchain publishes per-OS repositories; a system type outside
        # the map (e.g. linux_aarch64) has no build at all. Fail with a clear
        # message instead of a KeyError deep in package setup.
        if sys_type not in CH32_RISCV_TOOLCHAIN:
            sys.stderr.write(
                "Error: no CH32 RISC-V toolchain build for system type '%s' "
                "(supported: %s).\n"
                % (sys_type, ", ".join(sorted(CH32_RISCV_TOOLCHAIN)))
            )
            sys.exit(1)

        # GCC12 everywhere except macOS Intel (no build published); GCC8 there.
        gcc_branch = "#gcc12" if sys_type != "darwin_x86_64" else ""
        platform.packages["toolchain-riscv"]["version"] = (
            CH32_RISCV_TOOLCHAIN[sys_type] + gcc_branch
        )
        # The compiler is not optional for a CH32 build: nothing else (no
        # framework package mapping, no upload/debug tool) references
        # toolchain-riscv, so a clean environment would skip installing it
        # and die at the first compile.
        platform.packages["toolchain-riscv"]["optional"] = False

        board_config = platform.board_config(board)
        default_protocol = board_config.get("upload.protocol") or ""
        resolved_protocol = variables.get("upload_protocol", default_protocol)

        if "arduino" in frameworks:
            # Only the openwch core is carried (arduino_hooks.prepare rejects
            # any other build.core); wire the framework package to it.
            platform.frameworks["arduino"]["package"] = "framework-arduino-openwch-ch32"

        # Uploader tools activate only when their protocol is actually selected,
        # so a UF2-only project never downloads them.
        if resolved_protocol == "wch-link":
            platform.packages["tool-openocd-riscv-wch"]["optional"] = False
        if resolved_protocol == "isp":
            platform.packages["tool-wchisp"]["optional"] = False
        if resolved_protocol == "minichlink":
            platform.packages["tool-minichlink"]["optional"] = False
            platform.packages["tool-minichlink"]["version"] = CH32_MINICHLINK_TOOL[sys_type]

        # Debugging wants the OpenOCD (WCH-Link) or minichlink package even
        # when uploading via UF2; neither is the upload protocol, so nothing
        # else would install them.
        debug_tool = variables.get("debug_tool", "")
        if "wch-link" in debug_tool:
            platform.packages["tool-openocd-riscv-wch"]["optional"] = False
        if "minichlink" in debug_tool:
            platform.packages["tool-minichlink"]["optional"] = False
            platform.packages["tool-minichlink"]["version"] = CH32_MINICHLINK_TOOL[sys_type]

        # Every ch32 build runs the upstream builder skeleton; make sure
        # the locked checkout is present.
        ensure_upstream(self)

    # -- debug -----------------------------------------------------------

    def add_default_debug_tools(self, platform, board):
        debug = board.manifest.setdefault("debug", {})
        debug_tools = debug.setdefault("tools", {})

        for tool in ("wch-link", "minichlink"):
            if tool in debug_tools:
                continue

            if tool == "wch-link":
                server_args = [
                    "-s", "$PACKAGE_DIR/bin",
                    "-s", "$PACKAGE_DIR/scripts",
                    "-f", debug.get("openocd_config", "wch-riscv.cfg"),
                    # Reserve a TCP port for GDB instead of pipe mode: the GCC12
                    # GDB cannot start OpenOCD in pipe mode. All other ports off.
                    "-c", "gdb_port 3333; tcl_port disabled; telnet_port disabled",
                ]
                debug_tools[tool] = {
                    "init_cmds": [
                        "define pio_reset_halt_target",
                        "   monitor reset halt",
                        "end",
                        "define pio_reset_run_target",
                        "   monitor reset",
                        "end",
                        "set mem inaccessible-by-default off",
                        "set arch riscv:rv32",
                        # compatible with only WCH's gdb version, decodes code
                        # generated with "xw" correctly
                        "set disassembler-options xw",
                        "set remotetimeout unlimited",
                        "set breakpoint always-inserted on",
                        "target extended-remote $DEBUG_PORT",
                        "$INIT_BREAK",
                        "$LOAD_CMDS",
                    ],
                    "server": {
                        "package": "tool-openocd-riscv-wch",
                        "executable": "bin/openocd",
                        "arguments": server_args,
                    },
                    "port": "localhost:3333",
                }
            else:  # minichlink
                debug_tools[tool] = {
                    "server": {
                        "package": "tool-minichlink",
                        "executable": "minichlink",
                        "arguments": [
                            "-b",  # Reboot out of Halt
                            "-a",  # Reboot into Halt
                            "-G",  # "Terminal + GDB"
                        ],
                    },
                    # The minichlink GDB server does not support the "load"
                    # command, so preflash with the regular upload command.
                    "load_cmds": "preload",
                    "init_cmds": [
                        "define pio_reset_halt_target",
                        "end",
                        "define pio_reset_run_target",
                        "end",
                        "set mem inaccessible-by-default off",
                        "set arch riscv:rv32",
                        "set disassembler-options xw",
                        "set remotetimeout unlimited",
                        "set breakpoint always-inserted on",
                        "target extended-remote $DEBUG_PORT",
                        "$INIT_BREAK",
                        "$LOAD_CMDS",
                    ],
                    "port": "localhost:3333",
                    "read_pattern": "GDBServer Running",
                }

            debug_tools[tool]["onboard"] = tool in debug.get("onboard_tools", [])
            debug_tools[tool]["default"] = tool in debug.get("default_tools", [])

        board.manifest["debug"] = debug
        return board

    def configure_debug_session(self, platform, debug_config):
        if debug_config.speed:
            server = debug_config.server or {}
            if "openocd" in server.get("executable", "").lower():
                server["arguments"].extend(["-c", "adapter speed %s" % debug_config.speed])

    # -- builder side ----------------------------------------------------

    def build_script(self, platform, board):
        # host_dir(), not platform.get_dir(): resolving inside the
        # wrapped window would point at the upstream package.
        return join(self.host_dir(), "builder", "families", "ch32", "build.py")

    def framework_script(self, platform, framework, board):
        if framework != "arduino":
            return None
        return join(upstream_dir(self), "builder", "frameworks", "arduino.py")

    def get_build_hooks(self, framework, board=None):
        if framework != "arduino":
            return []
        # builder/ is not a package: the hooks module comes into reach
        # the same way builder/frameworks/zephyr.py reaches zephyr_fixes
        # — its directory on sys.path.
        hooks_dir = join(self.host_dir(), "builder", "families", "ch32")
        if hooks_dir not in sys.path:
            sys.path.insert(0, hooks_dir)
        import arduino_hooks
        return [arduino_hooks.restore_board_ldscript,
                arduino_hooks.wrap_cdc_touch,
                arduino_hooks.build_bsp_sources]
