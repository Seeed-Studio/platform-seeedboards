import sys

from platformio import util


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


def configure_ch32_default_packages(self, variables, targets):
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
    self.packages["toolchain-riscv"]["version"] = (
        CH32_RISCV_TOOLCHAIN[sys_type] + gcc_branch
    )
    # The compiler is not optional for a CH32 build: nothing else (no
    # framework package mapping, no upload/debug tool) references
    # toolchain-riscv, so a clean environment would skip installing it
    # and die at the first compile.
    self.packages["toolchain-riscv"]["optional"] = False

    if not board:
        return

    board_config = self.board_config(board)
    default_protocol = board_config.get("upload.protocol") or ""
    resolved_protocol = variables.get("upload_protocol", default_protocol)

    if "arduino" in frameworks:
        build_core = variables.get(
            "board_build.core", board_config.get("build.core", "")
        )
        # Only the openwch core is carried (ch32_arduino.py hard-errors on
        # anything else); wire the framework package to it.
        self.frameworks["arduino"]["package"] = "framework-arduino-openwch-ch32"

    # Uploader tools activate only when their protocol is actually selected,
    # so a UF2-only project never downloads them.
    if resolved_protocol == "wch-link":
        self.packages["tool-openocd-riscv-wch"]["optional"] = False
    if resolved_protocol == "isp":
        self.packages["tool-wchisp"]["optional"] = False
    if resolved_protocol == "minichlink":
        self.packages["tool-minichlink"]["optional"] = False
        self.packages["tool-minichlink"]["version"] = CH32_MINICHLINK_TOOL[sys_type]

    # Debugging wants the OpenOCD (WCH-Link) or minichlink package even
    # when uploading via UF2; neither is the upload protocol, so nothing
    # else would install them.
    debug_tool = variables.get("debug_tool", "")
    if "wch-link" in debug_tool:
        self.packages["tool-openocd-riscv-wch"]["optional"] = False
    if "minichlink" in debug_tool:
        self.packages["tool-minichlink"]["optional"] = False
        self.packages["tool-minichlink"]["version"] = CH32_MINICHLINK_TOOL[sys_type]


def _add_ch32_default_debug_tools(self, board):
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


def configure_ch32_debug_session(self, debug_config):
    if debug_config.speed:
        server = debug_config.server or {}
        if "openocd" in server.get("executable", "").lower():
            server["arguments"].extend(["-c", "adapter speed %s" % debug_config.speed])
