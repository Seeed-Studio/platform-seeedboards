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

"""Chip family registry.

Family IDs are declared statically below and their modules are imported
lazily on first ChipFamily.get() / resolve(), so callers that only need
the set of valid family IDs (e.g. scripts/ci/verify_board_manifests.py)
never import family runtime modules. Adding a family = one new module
under families/ plus one entry in FAMILY_MODULES below.
"""

from .base import ChipFamily, FamilyResolutionError, resolve_board_family  # noqa: F401

FAMILY_MODULES = {
    "esp32": "families.espressif",
    "nrf": "families.nordic",
    "stm32": "families.stm32",
    "samd": "families.samd",
    "rpi": "families.rpi",
    "renesas": "families.renesas",
    "siliconlab": "families.siliconlab",
    "ch32": "families.ch32",
}

ChipFamily.register_modules(FAMILY_MODULES)
