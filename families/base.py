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

"""ChipFamily abstract base, automatic registry, and board routing.

Contract:
- Every boards/<id>.json MUST declare ``build.chip_family`` whose value
  matches one of the registered families' ``family_ids``. There is
  intentionally no board-id substring fallback: an unknown or missing value
  fails loudly with the list of valid values and the file to fix.
- Registering a family = adding one module under ``families/`` plus one
  entry in ``families/__init__.py``'s ``FAMILY_MODULES`` table. Modules
  are imported lazily on first ``ChipFamily.get()`` / ``resolve()``;
  ``registered_ids()`` reads only the static table without importing any
  family module.
- The packages dict on the platform instance is global across families.
  A family must never drop another family's packages; use ``drop_package``
  which asserts ownership via ``owned_packages``.
- Families that load upstream builder scripts declare
  ``upstream_platform`` and ``upstream_version``; installation, pool
  resolution, and SCons proxy wrapping live in ``families/upstream.py``.
"""

import importlib
import sys
from os.path import abspath, dirname


class FamilyResolutionError(ValueError):
    """A board manifest lacks a usable ``build.chip_family`` value."""


class ChipFamily:
    """Base class for per-chip-family routing and behavior.

    Families are stateless singletons except for deliberately kept
    preparation flags (see ``families/espressif.py``), so the registry
    caches one instance per class.
    """

    # Override in subclasses; the first id is the canonical one used in
    # boards/*.json "build.chip_family".
    family_ids = ()

    # Upstream platform package name and locked spec (None = all builder
    # scripts are local; see families/upstream.py).
    upstream_platform = None
    upstream_version = None

    # Packages this family owns and may drop from the shared packages dict.
    owned_packages = ()

    _registry = {}  # family id -> class (loaded)
    _loaders = {}  # family id -> module path (lazy)
    _instances = {}  # class -> singleton instance

    def __init_subclass__(cls, **kwargs):
        super().__init_subclass__(**kwargs)
        ids = tuple(getattr(cls, "family_ids", ()) or ())
        if not ids:
            # Intermediate base classes (no ids) are not registrable.
            return
        for family_id in ids:
            existing = ChipFamily._registry.get(family_id)
            if existing is not None and existing is not cls:
                raise RuntimeError(
                    "duplicate family id '%s' registered by %s and %s"
                    % (family_id, existing.__name__, cls.__name__)
                )
            ChipFamily._registry[family_id] = cls

    # ------------------------------------------------------------------
    # Registry lookups
    # ------------------------------------------------------------------

    @classmethod
    def register_modules(cls, mapping):
        """Declare lazy family_id -> module_name entries without importing
        the family modules up front."""
        for family_id, module_name in mapping.items():
            existing = cls._loaders.get(family_id)
            if existing is not None and existing != module_name:
                raise RuntimeError(
                    "duplicate lazy family id '%s' mapped to %s and %s"
                    % (family_id, existing, module_name)
                )
            cls._loaders[family_id] = module_name

    @classmethod
    def get(cls, family_id):
        """Return the family instance for a canonical or alias id."""
        family_cls = cls._registry.get(family_id)
        if family_cls is None:
            module_name = cls._loaders.get(family_id)
            if module_name is None:
                valid = ", ".join(cls.registered_ids())
                raise FamilyResolutionError(
                    "unknown build.chip_family '%s'; valid values: %s"
                    % (family_id, valid)
                )
            importlib.import_module(module_name)
            family_cls = cls._registry.get(family_id)
            if family_cls is None:
                raise RuntimeError(
                    "module '%s' did not register family id '%s'"
                    % (module_name, family_id)
                )
        if family_cls not in cls._instances:
            cls._instances[family_cls] = family_cls()
        return cls._instances[family_cls]

    @classmethod
    def resolve(cls, board_config, board_id=""):
        """Resolve the family from a board manifest (PlatformBoardConfig
        or a mapping). Raises FamilyResolutionError with an actionable
        message when ``build.chip_family`` is missing or unknown.
        """
        family_id = board_config.get("build.chip_family", "")
        if not family_id:
            raise FamilyResolutionError(
                "board '%s' has no build.chip_family in boards/%s.json; "
                "add it to the \"build\" section (e.g. \"chip_family\": "
                "\"nrf\"). Valid values: %s"
                % (board_id, board_id, ", ".join(cls.registered_ids()))
            )
        return cls.get(family_id)

    @classmethod
    def registered_ids(cls):
        return tuple(sorted(set(cls._registry) | set(cls._loaders)))

    # ------------------------------------------------------------------
    # Handbook interface (defaults; families override as they adopt the
    # declarative contract)
    # ------------------------------------------------------------------

    def get_build_hooks(self, framework, board=None):
        """Hooks (callables taking (env, board)) applied after the
        framework script has run."""
        return []

    # ------------------------------------------------------------------
    # Platform-side hooks (each family owns these; inlined from the
    # retired platform_cfg/* modules)
    # ------------------------------------------------------------------

    def configure_default_packages(self, platform, variables, targets):
        pass

    def add_default_debug_tools(self, platform, board):
        return board

    def configure_debug_session(self, platform, debug_config):
        pass

    def post_configure_packages(self, platform, variables, targets):
        """Runs after PlatformBase.configure_default_packages; return True
        to have the platform re-run its super configuration."""
        return False

    # ------------------------------------------------------------------
    # Builder-side script mapping (SCons-time)
    # ------------------------------------------------------------------

    def build_script(self, platform, board):
        """Absolute path of the board-level build script
        (builder/families/<family>/...), or None to skip."""
        return None

    def framework_script(self, platform, framework, board):
        """Absolute path of the framework script to SConscript (an
        upstream-package script or a local one), or None."""
        return None

    def zephyr_pioplatform(self):
        """PlatformIO platform name the Zephyr build should present
        (PIOPLATFORM override), or None to keep this platform's name."""
        return None

    def host_dir(self):
        """This platform repo's root, derived from this file's location.

        Use instead of env.PioPlatform().get_dir() in SCons-time code:
        families that load an upstream builder run with PioPlatform
        wrapped (get_dir() = the upstream package), and any host path
        built from it would silently target the upstream copy."""
        return dirname(dirname(abspath(__file__)))

    # ------------------------------------------------------------------
    # Shared guarded helpers
    # ------------------------------------------------------------------

    def drop_package(self, platform, name):
        """Remove a package from the shared packages dict, asserting this
        family owns it (guards against deleting another family's
        packages)."""
        if name not in self.owned_packages:
            raise ValueError(
                "family %s does not own package '%s'; refusing to drop it"
                % (type(self).__name__, name)
            )
        platform.packages.pop(name, None)


def resolve_board_family(board_config, board_id=""):
    """Resolve wrapper used from platform.py and SCons builders: prints
    the actionable error and exits instead of raising."""
    try:
        return ChipFamily.resolve(board_config, board_id)
    except FamilyResolutionError as exc:
        sys.stderr.write("Error: %s\n" % exc)
        sys.exit(1)
