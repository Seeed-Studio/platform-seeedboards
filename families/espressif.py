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

"""Espressif ESP32 chip family.

Platform-side package matrix and debug-tool behavior are owned here
(inlined from the retired platform_cfg/esp_cfg.py). The ESP32
tool-expansion logic (pioarduino tool-esp_install / idf_tools.py
based isolated expansion) moved here from
platform.py and is owned by this family.

Note: keep this module importable without PlatformIO installed — the
registry (and scripts/ci/verify_board_manifests.py) imports it at module
load; platformio imports stay inside functions.
"""

import json
import os
import shlex
import subprocess
import sys
from os.path import dirname, join
from pathlib import Path

from .base import ChipFamily
from .upstream import ensure_upstream, upstream_dir


def _iter_required_esp_tools(platform):
    return [
        name
        for name, options in platform.packages.items()
        if name != "tool-esp_install"
        and name.startswith(("tool-", "toolchain-"))
        and not options.get("optional", True)
    ]


def _parse_python_deps(source):
    """Read dependency declarations without executing upstream setup code."""
    import ast
    tree = ast.parse(source)
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(
                isinstance(t, ast.Name) and t.id == "python_deps" for t in node.targets):
            result = {}
            for key, value in zip(node.value.keys, node.value.values):
                if isinstance(value, ast.IfExp):
                    # The pinned upstream only branches for Windows ARM64.
                    import sysconfig
                    arm64 = sys.platform == "win32" and sysconfig.get_platform() == "win-arm64"
                    value = value.orelse if arm64 else value.body
                result[ast.literal_eval(key)] = ast.literal_eval(value)
            return result
    return {}


class Esp32Family(ChipFamily):
    family_ids = ("esp32",)

    # Host-side adapters this family mounts for the upstream builder
    # (each depends on an upstream implementation detail — re-audit this
    # list when the lock moves):
    #   1. UpstreamPlatformProxy   — upstream locates its companion
    #      modules via env.PioPlatform().get_dir() (families/upstream.py)
    #   2. setup_python_env        — upstream main.py calls it on the
    #      host platform object
    #   3. _expand_stub_tools_via_upstream — selected tools.json files are expanded in isolated directories
    #   4. seed_penv_deps          — upstream builder imports the seeded
    #      packages and declares them in penv_setup.python_deps
    #   5. _ensure_idf_uv          — upstream espidf.py creates the IDF
    #      virtual environment with the penv's uv at <core_dir>/penv
    upstream_platform = "espressif32"
    upstream_version = (
        "https://github.com/pioarduino/platform-espressif32.git"
        "#23ebbebac3f515c481396c69217d0eca4f0dfa37"  # 61.04.00
    )
    # Dropped from the package table by the RISC-V-only row of
    # MCU_TOOLCHAINS.
    owned_packages = ("toolchain-xtensa-esp-elf", "toolchain-esp32ulp")

    # Toolchains per MCU class: (mcus, required, dropped). A required
    # toolchain is marked non-optional for the build; a dropped one leaves
    # the package table; one in neither stays optional, for whatever else
    # pulls it in (a project with a ulp/ directory, on the S2/S3).
    MCU_TOOLCHAINS = (
        (("esp32",),
         ("toolchain-xtensa-esp-elf",),
         ()),
        (("esp32s2", "esp32s3"),
         ("toolchain-xtensa-esp-elf", "toolchain-riscv32-esp"),
         ()),
        (("esp32c2", "esp32c3", "esp32c5", "esp32c6", "esp32h2", "esp32p4", "esp32s31"),
         ("toolchain-riscv32-esp",),
         ("toolchain-xtensa-esp-elf", "toolchain-esp32ulp")),
    )

    # penv packages seeded from the upstream builder's own dependency
    # list (builder/penv_setup.py -> python_deps). Keys index that dict
    # (pip package names); values are the import names used for the
    # already-installed check. Version constraints come from upstream,
    # so bumping them is not maintained here. Only what the upstream
    # builder imports at build time is seeded; the rest of its list is
    # optional tooling. esptool itself is launched from its declared package.
    PENV_SEED = {
        "littlefs-python": "littlefs", "fatfs-ng": "fatfs", "pyyaml": "yaml",
        "rich-click": "rich_click", "intelhex": "intelhex", "rich": "rich",
        "cryptography": "cryptography", "certifi": "certifi", "ecdsa": "ecdsa",
        "bitstring": "bitstring", "reedsolo": "reedsolo", "pyelftools": "elftools",
        "esp-idf-size": "esp_idf_size", "esp-coredump": "esp_coredump",
    }

    # penv tools the upstream ESP-IDF builder runs without declaring
    # them: espidf.py creates its IDF virtual environment with the
    # penv's `uv` at <core_dir>/penv (a path it composes itself).
    # Upstream guarantees it by running its own penv setup, which we do
    # not run (see setup_python_env), so the PyPI wheel is seeded into
    # the penv instead, where it lands exactly there. Kept apart from
    # PENV_SEED: that map follows the upstream python_deps list, and
    # `uv` is not on it.
    IDF_PENV_TOOLS = {"uv": ">=0.1.0"}

    def __init__(self):
        self._penv_seeded = False

    # -- platform side --------------------------------------------------

    @classmethod
    def _toolchains_for(cls, mcu):
        """(required, dropped) toolchains for an MCU, per MCU_TOOLCHAINS.
        An MCU no row names is not one of this platform's boards: nothing
        is marked for it and the Xtensa toolchain leaves the table."""
        for mcus, required, dropped in cls.MCU_TOOLCHAINS:
            if mcu in mcus:
                return required, dropped
        return (), ("toolchain-xtensa-esp-elf",)

    def configure_default_packages(self, platform, variables, targets):
        # ESP32 package matrix (inlined from the retired
        # platform_cfg/esp_cfg.py; attribution: pioarduino).
        board_config = platform.board_config(variables.get("board"))
        mcu = variables.get("board_build.mcu",
                            board_config.get("build.mcu", "esp32"))

        def _mark_required(package_name):
            if package_name in platform.packages:
                platform.packages[package_name]["optional"] = False

        frameworks = variables.get("pioframework", [])
        if sys.version_info < (3, 10):
            raise RuntimeError("The ESP32 builder requires Python 3.10 or newer")
        import platformio
        from packaging.version import Version
        if Version(platformio.__version__) < Version("6.2.0"):
            raise RuntimeError("The ESP32 builder requires pioarduino Core 6.2.0 or newer")
        if "arduino" in frameworks:
            _mark_required("framework-arduinoespressif32")
            _mark_required("framework-arduinoespressif32-libs")
        _mark_required("tool-esptoolpy")
        _mark_required("tool-esp_install")

        # Make tool-xtensa-esp-elf-gdb and tool-riscv32-esp-elf-gdb required
        for gdb_package in ("tool-xtensa-esp-elf-gdb", "tool-riscv32-esp-elf-gdb"):
            _mark_required(gdb_package)

        # Which toolchains this MCU builds with
        required, dropped = self._toolchains_for(mcu)
        for name in required:
            _mark_required(name)
        for name in dropped:
            self.drop_package(platform, name)

        # ROM ELF files: espidf.py references this package via ESP_ROM_ELF_DIR
        # during ESP-IDF builds; leaving it undeclared/uninstalled raises
        # KeyError (pioarduino upstream installs it for all ESP builds)
        _mark_required("tool-esp-rom-elfs")

        # esp32c2 / esp32c61 have no prebuilt Arduino libs; they need the
        # matching skeleton packages
        if mcu == "esp32c2":
            _mark_required("framework-arduino-c2-skeleton-lib")
        if mcu == "esp32c61":
            _mark_required("framework-arduino-c61-skeleton-lib")

        # CMake and Ninja also serve Zephyr. Select pioarduino's versions
        # only for ESP-IDF builds, including Arduino as an IDF component.
        upstream = ensure_upstream(self)
        if "espidf" in frameworks:
            with open(join(upstream, "platform.json"), encoding="utf-8") as fp:
                packages = json.load(fp)["packages"]
            for name in ("tool-cmake", "tool-ninja"):
                platform.packages[name] = dict(packages[name], optional=False)
        self.seed_penv_deps()
        if "espidf" in frameworks:
            self._ensure_idf_uv()

    def post_configure_packages(self, platform, variables, targets):
        return self._expand_stub_tools_via_upstream(platform)

    def add_default_debug_tools(self, platform, board):
        # ESP32 debug-tool injection (inlined from the retired
        # platform_cfg/esp_cfg.py; attribution: pioarduino).
        if not board.get("upload.protocols", []):
            board.manifest["upload"]["protocols"] = ["esptool", "espota"]
        if not board.get("upload.protocol", ""):
            board.manifest["upload"]["protocol"] = "esptool"

        debug = board.manifest.get("debug", {})
        non_debug_protocols = ["esptool", "espota", "uf2", "dfu", "custom"]
        supported_debug_tools = [
            "cmsis-dap",
            "esp-prog",
            "esp-bridge",
            "iot-bus-jtag",
            "jlink",
            "minimodule",
            "olimex-arm-usb-tiny-h",
            "olimex-arm-usb-ocd-h",
            "olimex-arm-usb-ocd",
            "olimex-jtag-tiny",
            "tumpa",
        ]

        if board.get("build.mcu", "") in ("esp32c3", "esp32c5",
                                          "esp32c6", "esp32s3", "esp32h2", "esp32s31"):
            supported_debug_tools.append("esp-builtin")

        upload_protocol = board.manifest.get("upload", {}).get("protocol")
        upload_protocols = board.manifest.get("upload", {}).get("protocols", [])
        if debug:
            upload_protocols.extend(supported_debug_tools)
        if upload_protocol and upload_protocol not in upload_protocols:
            upload_protocols.append(upload_protocol)
        board.manifest["upload"]["protocols"] = upload_protocols

        if "tools" not in debug:
            debug["tools"] = {}

        for link in upload_protocols:
            if link in non_debug_protocols or link in debug["tools"]:
                continue

            if link in ("jlink", "cmsis-dap"):
                openocd_interface = link
            elif link in ("esp-prog", "ftdi"):
                openocd_interface = "ftdi/esp32_devkitj_v1"
            elif link == "esp-bridge":
                openocd_interface = "esp_usb_bridge"
            elif link == "esp-builtin":
                openocd_interface = "esp_usb_jtag"
            else:
                openocd_interface = "ftdi/" + link

            server_args = [
                "-s",
                "$PACKAGE_DIR/share/openocd/scripts",
                "-f",
                "interface/%s.cfg" % openocd_interface,
                "-f",
                "%s/%s"
                % (
                    ("target", debug.get("openocd_target"))
                    if "openocd_target" in debug
                    else ("board", debug.get("openocd_board"))
                ),
            ]

            debug["tools"][link] = {
                "server": {
                    "package": "tool-openocd-esp32",
                    "executable": "bin/openocd",
                    "arguments": server_args,
                },
                "init_break": "thb app_main",
                "init_cmds": [
                    "define pio_reset_halt_target",
                    "   monitor reset halt",
                    "   flushregs",
                    "end",
                    "define pio_reset_run_target",
                    "   monitor reset",
                    "end",
                    "target extended-remote $DEBUG_PORT",
                    "$LOAD_CMDS",
                    "pio_reset_halt_target",
                    "$INIT_BREAK",
                ],
                "onboard": link in debug.get("onboard_tools", []),
                "default": link == debug.get("default_tool"),
            }

        board.manifest["debug"] = debug
        return board

    def configure_debug_session(self, platform, debug_config):
        # ESP32 flash-image load commands (inlined from the retired
        # platform_cfg/esp_cfg.py; attribution: pioarduino).
        from platformio.public import to_unix_path

        build_extra_data = debug_config.build_data.get("extra", {})
        app_only = build_extra_data.get("uf2_app_only", False)
        flash_images = [] if app_only else build_extra_data.get("flash_images", [])

        if "openocd" in (debug_config.server or {}).get("executable", ""):
            debug_config.server["arguments"].extend(
                ["-c", "adapter speed %s" % (debug_config.speed or "5000")]
            )

        ignore_conds = [
            debug_config.load_cmds != ["load"],
            not flash_images and not app_only,
            not all([os.path.isfile(item["path"]) for item in flash_images]),
        ]

        if any(ignore_conds):
            return

        load_cmds = [
            'monitor program_esp "{{{path}}}" {offset} verify'.format(
                path=to_unix_path(item["path"]), offset=item["offset"]
            )
            for item in flash_images
        ]
        load_cmds.append(
            'monitor program_esp "{%s.bin}" %s verify'
            % (
                to_unix_path(debug_config.build_data["prog_path"][:-4]),
                build_extra_data.get("application_offset", "0x10000"),
            )
        )
        debug_config.load_cmds = load_cmds

    # -- ESP stub-package expansion -------------------------------------

    def _expand_stub_tools_via_upstream(self, platform):
        """Expand selected stubs in version-specific staging directories.

        Never invoke upstream install_tool(), whose cleanup removes other
        versions from the shared packages directory. Use the pinned installer
        as a subprocess and leave package-manager-owned stubs untouched.
        """
        import hashlib
        import shutil
        from platformio.proc import get_pythonexe_path
        from platformio.project.config import ProjectConfig

        core = Path(ProjectConfig.get_instance().get("platformio", "core_dir"))
        installer = platform.get_package_dir("tool-esp_install")
        # Configuration also runs before dependency installation and for clean.
        # Defer expansion until the selected installer version is installed.
        if not installer:
            return False
        changed = False
        for name in _iter_required_esp_tools(platform):
            pkg = platform.get_package_dir(name)
            if not pkg or not (Path(pkg) / "tools.json").is_file():
                continue
            pkg = Path(pkg)
            key = hashlib.sha256((pkg / "tools.json").read_bytes()).hexdigest()[:16]
            stage = core / "seeed-esp-tools" / name / key
            payload = stage / "tools" / name
            if not (payload / "package.json").is_file():
                stage.mkdir(parents=True, exist_ok=True)
                child_env = dict(os.environ, IDF_TOOLS_PATH=str(stage))
                subprocess.run([
                    get_pythonexe_path(), join(installer, "tools", "idf_tools.py"),
                    "--non-interactive", "--tools-json", str(pkg / "tools.json"),
                    "install"], env=child_env, check=True)
                if not payload.is_dir():
                    raise RuntimeError("Installer produced no payload for %s" % name)
                shutil.copyfile(pkg / "package.json", payload / "package.json")
            platform.packages[name]["version"] = "symlink://" + str(payload)
            # Build configuration also runs after dependency installation. Register
            # a newly expanded payload now so this same invocation can resolve it.
            if not platform.get_package_dir(name):
                platform.install_package(name)
            changed = True
        return changed

    # -- builder side ----------------------------------------------------

    def build_script(self, platform, board):
        if board.get("upload.uf2", {}):
            return join(self.host_dir(), "builder", "families", "espressif", "build.py")
        return join(upstream_dir(self), "builder", "main.py")

    def get_build_hooks(self, framework, board=None):
        if framework == "espidf" and board and board.get("upload.uf2", {}):
            return [self._preserve_uf2_base]
        return []

    @staticmethod
    def _preserve_uf2_base(env, board):
        # Let upstream assemble app-only esptool and OpenOCD commands.
        env.Replace(UF2_FACTORY_IMAGES=env.get("FLASH_EXTRA_IMAGES", []), FLASH_EXTRA_IMAGES=[])

    def setup_python_env(self, platform, env):
        """Host adapter for the upstream builder's
        `platform.setup_python_env(env)` call (its main.py line ~52).

        Returns the already-working pair (penv python, esptool path)
        WITHOUT running the upstream penv machinery: pioarduino's
        setup_penv_minimal assumes it owns the shared PlatformIO penv
        and its uv sync removed core packages (certifi, uvicorn, ...)
        when run here. The penv is PIO core's, not ours to manage.

        The esptool half is this platform's own tool-esptoolpy package,
        run through the launcher _resolve_esptool generates: the upstream
        builder execs OBJCOPY directly (no $PYTHONEXE prefix), so it must
        be a real executable path."""
        # main.py imports this module before the framework dispatcher runs.
        import importlib.util
        if "penv_setup" not in sys.modules:
            spec = importlib.util.spec_from_file_location(
                "penv_setup", join(upstream_dir(self), "builder", "penv_setup.py"))
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            sys.modules["penv_setup"] = module
        penv_python = getattr(platform, "_penv_python", None)
        esptool_path = getattr(platform, "_esptool_path", None)
        if not penv_python:
            from platformio.proc import get_pythonexe_path
            penv_python = get_pythonexe_path()
        if not esptool_path:
            esptool_path = self._resolve_esptool(platform, penv_python)
        platform._penv_python = penv_python
        platform._esptool_path = esptool_path
        if penv_python:
            env.Replace(PYTHONEXE=penv_python)
        return penv_python, esptool_path

    def _resolve_esptool(self, platform, penv_python):
        """Launcher for this platform's own esptool: the tool-esptoolpy
        package, never a lookup on $PATH.

        Other ESP32 platforms (the official espressif32, pioarduino)
        install their own esptool into the shared penv, and a $PATH
        lookup hands their version to our builds instead of the one this
        platform pins. The package directory comes from the host
        platform's package table — PIO may suffix the directory, so it
        is resolved, never composed as a path."""
        pkg_dir = platform.get_package_dir("tool-esptoolpy")
        if not (pkg_dir and penv_python
                and os.path.isfile(join(pkg_dir, "esptool", "__main__.py"))):
            sys.stderr.write(
                "Error: ESP32 builds need this platform's tool-esptoolpy "
                "package and it is not usable (no 'esptool' package found "
                "at %s). Re-run the build online, or install the platform "
                "packages with `pio pkg install`.\n"
                % (pkg_dir or "<packages_dir>/tool-esptoolpy"))
            sys.exit(1)
        return self._write_esptool_wrapper(pkg_dir, penv_python)

    @staticmethod
    def _esptool_wrapper_path(esptool_pkg_dir, penv_python):
        from platformio.project.config import ProjectConfig
        import hashlib
        core_dir = ProjectConfig.get_instance().get("platformio", "core_dir")
        key = hashlib.sha256((esptool_pkg_dir + "\0" + penv_python).encode()).hexdigest()[:16]
        wrapper = "esptool.cmd" if sys.platform == "win32" else "esptool"
        return join(core_dir, ".cache", "esptool-wrapper", key, wrapper)

    def _write_esptool_wrapper(self, esptool_pkg_dir, penv_python):
        """(Re)create the esptool launcher under the core cache dir.

        Runs the package as `python -m esptool` with its directory on
        PYTHONPATH — not through its deprecated esptool.py shim.
        Rewritten whenever the embedded paths change, so package or
        penv moves invalidate it automatically."""
        if sys.platform == "win32":
            body = ('@set "PYTHONPATH=%s;%%PYTHONPATH%%"\r\n'
                    '@"%s" -m esptool %%*\r\n' % (esptool_pkg_dir, penv_python))
        else:
            # shlex.quote uses single quotes on POSIX, preventing command
            # substitution ($() / backticks) inside double-quoted paths.
            body = ('#!/bin/sh\n'
                    'PYTHONPATH=%s${PYTHONPATH:+:$PYTHONPATH}\n'
                    'export PYTHONPATH\n'
                    'exec %s -m esptool "$@"\n'
                    % (shlex.quote(esptool_pkg_dir), shlex.quote(penv_python)))
        wrapper = self._esptool_wrapper_path(esptool_pkg_dir, penv_python)
        try:
            os.makedirs(os.path.dirname(wrapper), exist_ok=True)
            try:
                with open(wrapper, encoding="utf-8", errors="replace") as fp:
                    if fp.read() == body:
                        return wrapper
            except OSError:
                pass  # not created yet — write it below
            with open(wrapper, "w", encoding="utf-8", newline="") as fp:
                fp.write(body)
            os.chmod(wrapper, 0o755)
        except OSError as e:
            print("Warning: could not write esptool wrapper %s: %s"
                  % (wrapper, e))
            return ""
        return wrapper

    def seed_penv_deps(self):
        """Idempotently pre-seed the penv with the build-time Python
        packages the upstream builder imports (see PENV_SEED). Version
        constraints are read from the upstream's own python_deps list —
        this never runs the upstream penv machinery (see
        setup_python_env), it only consumes its dependency declaration.
        """
        if self._penv_seeded:
            return
        self._penv_seeded = True

        upstream_deps = self._upstream_python_deps()
        if upstream_deps is None:
            return

        from platformio.proc import get_pythonexe_path
        python_exe = get_pythonexe_path()
        if not python_exe:
            return
        for pip_name, module in self.PENV_SEED.items():
            # Probe the PENV, not this PIO process: the host
            # interpreter may already have the module (preseeded on CI,
            # or a plain `pip install platformio` env) while the penv
            # that actually runs the upstream builder's tools does not.
            constraint = upstream_deps.get(pip_name, "")
            probe = subprocess.run([python_exe, "-c",
                "from importlib.metadata import version; from packaging.specifiers import SpecifierSet; "
                "import sys; sys.exit(0 if version(sys.argv[1]) in SpecifierSet(sys.argv[2]) else 1)",
                pip_name, constraint], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            if probe.returncode == 0 and self._penv_can_import(python_exe, module):
                continue
            if not self._pip_install(python_exe, pip_name + constraint):
                raise RuntimeError("Cannot satisfy upstream dependency " + pip_name + constraint)

    @staticmethod
    def _pip_install(python_exe, requirement):
        """pip-install one requirement into the penv. Returns False on
        failure — the callers decide whether that is fatal."""
        try:
            subprocess.run(
                [python_exe, "-m", "pip", "install", requirement,
                 "--disable-pip-version-check", "--no-input"],
                check=True)
            return True
        except Exception as e:
            print("Warning: failed to install %s for upstream builder: %s"
                  % (requirement, e))
            return False

    def _ensure_idf_uv(self):
        """Seed the penv tools the upstream ESP-IDF builder runs (see
        IDF_PENV_TOOLS), and stop before SCons when they cannot be met.

        espidf.py runs uv from <core_dir>/penv — a path it composes
        itself, not one handed to it through the package table. Only the
        default layout matches: there the penv IS <core_dir>/penv. With
        a custom platformio core_dir the penv lives elsewhere and no
        install can meet that path; the build would die inside SCons
        with upstream's "Missing the Python executable", so it stops
        here instead, with the reason."""
        from platformio.proc import get_pythonexe_path
        from platformio.project.config import ProjectConfig

        penv_python = get_pythonexe_path()
        if not penv_python:
            return
        windows = sys.platform == "win32"
        core_dir = ProjectConfig.get_instance().get("platformio", "core_dir")
        expected_penv = join(core_dir, "penv")
        uv_path = join(expected_penv, "Scripts" if windows else "bin",
                       "uv.exe" if windows else "uv")
        if os.path.isfile(uv_path):
            return
        penv_dir = dirname(dirname(penv_python))
        if not (os.path.isdir(expected_penv)
                and os.path.samefile(expected_penv, penv_dir)):
            sys.stderr.write(
                "Error: ESP-IDF builds run the upstream builder, which "
                "takes `uv` from <core_dir>/penv (%s). This PlatformIO "
                "penv is at %s instead, so that path cannot be met. Use "
                "the default core_dir (the penv's parent directory), or "
                "unset PLATFORMIO_CORE_DIR.\n" % (uv_path, penv_dir))
            sys.exit(1)
        self._pip_install(penv_python, "uv" + self.IDF_PENV_TOOLS["uv"])
        if not os.path.isfile(uv_path):
            sys.stderr.write(
                "Error: ESP-IDF builds need `uv` in the PlatformIO penv "
                "and installing it failed (expected %s). Install it "
                "manually: \"%s\" -m pip install \"uv%s\"\n"
                % (uv_path, penv_python, self.IDF_PENV_TOOLS["uv"]))
            sys.exit(1)

    @staticmethod
    def _penv_can_import(python_exe, module):
        try:
            result = subprocess.run(
                [python_exe, "-c", "import %s" % module],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        except OSError:
            return False
        return result.returncode == 0

    def _upstream_python_deps(self):
        """Read the installed upstream python_deps declaration (ast
        only, never executed — see _parse_python_deps)."""
        try:
            with open(join(upstream_dir(self),
                           "builder", "penv_setup.py"),
                      encoding="utf-8") as fp:
                deps = _parse_python_deps(fp.read())
        except OSError:
            return None
        if not deps:
            print("Warning: upstream python_deps is missing or not a "
                  "literal dict; penv seeding is disabled")
        return deps or None

    def framework_script(self, platform, framework, board):
        """Both ESP32 frameworks load upstream pioarduino scripts
        (platform espressif32, locked by upstream_version, installed into
        our upstream pool by families/upstream.py) — no local copies."""
        if framework not in ("arduino", "espidf"):
            return None
        script = join(upstream_dir(self), "builder", "frameworks", framework + ".py")
        if not os.path.isfile(script):
            sys.stderr.write(
                "Error: ESP32 %s builds require the upstream '%s' "
                "platform package (locked by upstream_version); expected "
                "its builder at %s\n"
                % (framework, self.upstream_platform, script))
            sys.exit(1)
        return script
