# Extra script: make Zephyr discover the CANnectivity module (the gs_usb USB
# device class, `include/cannectivity/usb/class/gs_usb.h`).
#
# Module resolution order (no machine-specific absolute path is hardcoded):
#   1. $CANNECTIVITY_MODULE                  — explicit override (point at any
#                                              standalone CANnectivity checkout)
#   2. <repo>/zephyr/modules/cannectivity/   — the module vendored in this repo
#      (portable default; resolved relative to the project directory, which sits
#      at examples/seeed-xiao-stm32c5/zephyr-can/zephyr-xiao-console-for-canfd-analyzer-canable)
#
# Zephyr reads ZEPHYR_EXTRA_MODULES as a semicolon-separated list of module ROOT
# dirs (each root must contain zephyr/module.yml). For a clean clone of this
# repo, the default below is all you need — no local clone required.

import os

Import("env")

project_dir = env["PROJECT_DIR"]

# example dir -> ../../../../ = repo root -> zephyr/modules/cannectivity
_DEFAULT = os.path.normpath(os.path.join(
    project_dir, "..", "..", "..", "..", "zephyr", "modules", "cannectivity"))

MODULE = os.environ.get("CANNECTIVITY_MODULE") or _DEFAULT

if not os.path.isdir(os.path.join(MODULE, "zephyr")):
    print("!! set_modules.py: CANnectivity module not found at %s" % MODULE)
    print("!! Set $CANNECTIVITY_MODULE to a CANnectivity checkout, or run from")
    print("!! inside the platform-seeedboards repo (zephyr/modules/cannectivity/).")
    print("!! gs_usb build will fail: <cannectivity/usb/class/gs_usb.h>")
else:
    env["ENV"]["ZEPHYR_EXTRA_MODULES"] = MODULE
    print(">> set_modules.py: ZEPHYR_EXTRA_MODULES = %s" % MODULE)