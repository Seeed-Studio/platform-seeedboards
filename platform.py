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
# ESP32-related package/toolchain selection logic in this repository is
# based in part on pioarduino project work:
# https://github.com/pioarduino/platform-espressif32
# Modified by Seeed Studio.

import os
import subprocess
import sys
from pathlib import Path

from platformio.public import PlatformBase, to_unix_path
from importlib import import_module
from platformio.package.manager.tool import ToolPackageManager
from platformio.proc import get_pythonexe_path
from platformio.project.config import ProjectConfig



IS_WINDOWS = sys.platform.startswith("win")
# Set Platformio env var to use windows_amd64 for all windows architectures
# only windows_amd64 native espressif toolchains are available
# needs platformio core >= 6.1.16b2 or pioarduino core 6.1.16+test
if IS_WINDOWS:
    os.environ["PLATFORMIO_SYSTEM_TYPE"] = "windows_amd64"

sys.path.append(os.path.dirname(os.path.abspath(__file__)))

Architecture = ""

# Per-board Zephyr framework package name and Zephyr board.name live in each
# board's manifest (build.zephyr.package / build.zephyr.variant). Builders read
# build.zephyr.package directly; see get_zephyr_board_name below and
# zephyr/README.md.

class SeeedstudioPlatform(PlatformBase):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self._esp_tools_prepared = False
        self._esp_python_deps_prepared = False

    def configure_default_packages(self, variables, targets):

        global Architecture
        if not variables.get("board"):
            return super().configure_default_packages(variables, targets)

        board_name = variables.get("board")
        self._configure_zephyr_package_for_board(board_name, variables)

        if "esp32" in board_name:
            Architecture = "esp"
        if "ch32" in board_name:
            Architecture = "ch32"
        if board_name == "seeed-xiao-ra4m1":
            Architecture = "renesas"
        if board_name == "seeed-xiao-rp2040" or board_name == "seeed-xiao-rp2350":
            Architecture = "rpi"
        if "nrf" in board_name:
            Architecture = "nrf"
        if "samd" in board_name:
            Architecture = "samd"
        if "mg24" in board_name:
            Architecture = "siliconlab"
        if "stm32" in board_name:
            Architecture = "stm32"

        if Architecture:
            try:
                board_module = import_module(f"platform_cfg.{Architecture}_cfg")
                configure_board = getattr(board_module, f"configure_{Architecture}_default_packages")
                configure_board(self, variables, targets)
            except (ImportError, AttributeError) as e:

                print(f"Error: {e} for board {board_name}")

        if Architecture == "esp":
            self._prefer_local_esp_tools()
            self._ensure_esptoolpy_runtime_dependencies()

        result = super().configure_default_packages(variables, targets)

        if Architecture == "esp" and self._prepare_esp_tools():
            result = super().configure_default_packages(variables, targets)

        return result

    def _configure_zephyr_package_for_board(self, board_name, variables):
        frameworks = variables.get("pioframework", [])
        if "zephyr" not in frameworks or "zephyr" not in self.frameworks:
            return

        package_name = self.board_config(board_name).get("build.zephyr.package", "")
        if not package_name:
            sys.stderr.write(
                "Error: board '%s' uses the zephyr framework but boards/%s.json "
                "has no build.zephyr.package. Add it (e.g. "
                "\"framework-zephyr-nrf54lm20\") — see zephyr/README.md.\n"
                % (board_name, board_name))
            sys.exit(1)

        self.frameworks["zephyr"]["package"] = package_name

    def get_zephyr_board_name(self, board_name):
        """Return the Zephyr board.name (e.g. 'xiao_stm32c5') for a PIO board id.

        Derived from the board manifest's build.zephyr.variant: the first
        component of `board[@revision]/soc/...` is the board.name, which keys
        the per-board fixes under zephyr/{patches,overrides}/<board>/ and in
        zephyr/fixes.yml (a board revision collapses to its shared board dir).
        Returns '' if the board declares no variant (no local fixes to apply).
        """
        if not board_name:
            return ""
        variant = self.board_config(board_name).get("build.zephyr.variant", "")
        return variant.split("/")[0].split("@")[0] if variant else ""

    def _iter_required_esp_tools(self):
        return [
            name
            for name, options in self.packages.items()
            if name != "tool-esp_install"
            and name.startswith(("tool-", "toolchain-"))
            and not options.get("optional", True)
        ]

    def _prefer_local_esp_tools(self):
        packages_dir = Path(self._get_packages_dir())
        if not packages_dir.exists():
            return

        for tool_name in self._iter_required_esp_tools():
            pkg_meta = packages_dir / tool_name / "package.json"
            if pkg_meta.exists() and tool_name in self.packages:
                self.packages[tool_name]["version"] = str(packages_dir / tool_name)
                self.packages[tool_name]["optional"] = False

    def _prepare_esp_tools(self):
        if self._esp_tools_prepared:
            return False

        packages_dir = Path(self._get_packages_dir())
        core_dir = Path(self._get_core_dir())
        if not packages_dir.exists() or not core_dir.exists():
            return False

        self._ensure_esp_installer(packages_dir)

        changed = False
        for tool_name in self._iter_required_esp_tools():
            if self._expand_and_link_esp_tool(tool_name, packages_dir, core_dir):
                changed = True

        self._esp_tools_prepared = True
        return changed

    def _ensure_esptoolpy_runtime_dependencies(self):
        if self._esp_python_deps_prepared:
            return

        self._esp_python_deps_prepared = True

        python_exe = get_pythonexe_path()
        if not python_exe:
            return
        # esptool runs from the $PYTHONEXE (penv) python with the
        # tool-esptoolpy dir on PYTHONPATH. That tool copy is expanded by
        # idf_tools.py and brings no bundled Python deps, so install the
        # optional runtime modules it imports: rich_click (CLI formatting)
        # and intelhex (image merge / bootloader.bin generation).
        for dep, module in (("rich_click<2", "rich_click"),
                            ("intelhex", "intelhex")):
            try:
                import_module(module)
            except ImportError:
                try:
                    subprocess.run(
                        [
                            python_exe,
                            "-m",
                            "pip",
                            "install",
                            dep,
                            "--disable-pip-version-check",
                            "--no-input",
                        ],
                        check=True,
                    )
                except Exception as e:
                    print(f"Warning: failed to install {dep} for esptoolpy: {e}")

    def _get_packages_dir(self):
        config = ProjectConfig.get_instance()
        return config.get("platformio", "packages_dir")

    def _get_core_dir(self):
        config = ProjectConfig.get_instance()
        return config.get("platformio", "core_dir")

    def _ensure_esp_installer(self, packages_dir):
        installer = packages_dir / "tool-esp_install" / "tools" / "idf_tools.py"
        if installer.exists():
            return

        package_data = self.packages.get("tool-esp_install", {})
        version = package_data.get("version")
        if not version:
            return

        try:
            ToolPackageManager().install(version)
        except Exception as e:
            print(f"Warning: failed to install tool-esp_install: {e}")

    def _expand_and_link_esp_tool(self, tool_name, packages_dir, core_dir):
        pkg_dir = packages_dir / tool_name
        tools_json = pkg_dir / "tools.json"
        if not tools_json.exists():
            return False

        installer = packages_dir / "tool-esp_install" / "tools" / "idf_tools.py"
        core_tool_dir = core_dir / "tools" / tool_name

        if not (core_tool_dir / "package.json").exists():
            if not installer.exists():
                print(f"Warning: idf_tools.py not found, cannot expand {tool_name}")
                return False

            cmd = [
                get_pythonexe_path(),
                str(installer),
                "--quiet",
                "--non-interactive",
                "--tools-json",
                str(tools_json),
                "install",
            ]
            result = subprocess.run(
                cmd,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                check=False,
            )

            if result.returncode != 0:
                tail = (result.stderr or result.stdout or "").strip()[-1000:]
                print(f"Warning: failed to expand {tool_name} via idf_tools.py: {tail}")
                return False

        if not (core_tool_dir / "package.json").exists():
            return False

        changed = False
        try:
            pkg_meta = pkg_dir / "package.json"
            if not pkg_meta.exists():
                ToolPackageManager().install(f"file://{core_tool_dir}")
                changed = True

            if tool_name in self.packages:
                linked_version = str(packages_dir / tool_name)
                if self.packages[tool_name].get("version") != linked_version:
                    changed = True
                self.packages[tool_name]["version"] = str(packages_dir / tool_name)
                self.packages[tool_name]["optional"] = False
        except Exception as e:
            print(f"Warning: failed to link expanded tool {tool_name}: {e}")
            return False

        return changed


    def get_boards(self, id_=None):
        result = super().get_boards(id_)
        if not result:
            return result
        if id_:
            return self._add_dynamic_options(result)
        else:
            for key in result:
                result[key] = self._add_dynamic_options(result[key])
        return result


    def _add_dynamic_options(self, board):
        # get_boards() also enumerates boards this platform does not own:
        # PIO's upload-port autodetect queries every installed platform, and
        # the base class attributes the project's boards/ to all of them
        # (issue #132). Such boards pass through unchanged — never None.
        # The family is matched per board into a local variable: the old
        # module global made the result depend on enumeration order.
        board_name = board.id
        architecture = ""
        if "esp32" in board_name:
            architecture = "esp"
        if "ch32" in board_name:
            architecture = "ch32"
        if board_name == "seeed-xiao-ra4m1":
            architecture = "renesas"

        if board_name == "seeed-xiao-rp2040" or board_name == "seeed-xiao-rp2350":
            architecture = "rpi"

        if "nrf" in board_name:
            architecture = "nrf"
        if "samd" in board_name:
            architecture = "samd"
        if "mg24" in board_name:
            architecture = "siliconlab"
        if "stm32" in board_name:
            architecture = "stm32"

        if not architecture:
            return board

        # Dynamically import the board config function
        try:
            board_module = import_module(f"platform_cfg.{architecture}_cfg")
            configure_tool = getattr(board_module, f"_add_{architecture}_default_debug_tools")
            return configure_tool(self, board)
        # KeyError: a foreign board that happens to match a routing substring
        # reaches a family configurator whose manifest assumptions it breaks
        # (e.g. an ESP board without an "upload" section) — pass it through
        # too until the substring dispatch is replaced (see the family work).
        except (ImportError, AttributeError, KeyError) as e:
            print(f"Error: in _add_dynamic_options {e} for board {board_name}")
            return board



    def configure_debug_session(self, debug_config):
        global Architecture

        if Architecture:
            # Dynamically import the board config function
            try:
                board_module = import_module(f"platform_cfg.{Architecture}_cfg")
                configure_debug_seesion = getattr(board_module, f"configure_{Architecture}_debug_session")
                configure_debug_seesion(self, debug_config)
            except (ImportError, AttributeError) as e:
                print(f"Error: in configure_debug_session {e} for board {Architecture}")
