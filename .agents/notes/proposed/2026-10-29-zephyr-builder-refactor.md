# Zephyr builder: fixes as data, one module provisioner, board-owned DFU triggers

Status: proposed — implemented on `feature/zephyr-builder-refactor` (PR #130, draft, base `platform-1.2.1`); maintenance paused 2026-12-16 before the hardware matrix and the merge.

## Context

The Zephyr build is two layers: PlatformIO core runs our preprocessing
layer (`builder/frameworks/zephyr/`), which installs and repairs the engine
that lives in the shared `framework-zephyr` package
(`scripts/platformio/platformio-build.py`). Nobody upstream owns our layer, so
the only direction is internal decomposition: from "changes hidden in code" to
"data is the registration".

The problem list the series answers (plan of 2026-10-29):

| # | Problem | Where it went |
| --- | --- | --- |
| P1 | `_apply_patch_hunk` checked the old block first: pure-insertion hunks re-applied on every rebuild (a production cache carried the FindGnuLd insertion 4x) | new-block-first idempotence |
| P2 | five `_patch_platformio_*` string surgeries (~292 lines), no content gating, skipped silently on a needle miss | four `.patch` files under `zephyr/fixes/`, baseline-gated |
| P3 | `fixes.yml` registry gated on a version label, silent on any framework repackage | directory convention + `fixes.baseline` sha256 |
| P4, P5 | `_ensure_system_path_available` wrote PATH back unchanged; `_patch_cdc_vidpid` dead since the board copy became an unconditional refresh | deleted |
| P6 | `_provision_xiao_dfu_module` ran for every Zephyr board | gone with the module (1.2.0, dec0b6a) |
| P7 | `board_name == "seeed-xiao-stm32c5"` hardcode | canonical Zephyr board name (`build.zephyr.variant`) |
| P8 | `PIO_NCS_MODULES` set, never consumed | deleted |
| P9 | external module pins as code constants | `pin.yml` |
| P10 | two same-purpose 1200-bps reset modules; the STM32C5 one carried its own USB stack, a hardcoded VID:PID and an unconditional Kconfig default | board code per board (see Decision) |
| P11 | two pip subprocesses on every build | venv marker carries a dependency digest |
| P12 | `zephyr/README.md` described the retired registry | rewritten |

What 1.2.0 settled and this series builds on: the shared `framework-zephyr`
package with every edit leased for one build and restored after it
([2026-12-10-zephyr-shared-package](../implemented/2026-12-10-zephyr-shared-package.md));
the nRF54LM20 DFU trigger as board code under
`zephyr/nrf/boards/seeed/common/usb/`; the generic UF2 helpers in
`builder/tools/` shared by the stm32 and ch32 families.

## Decision

One commit per intent, in reading order (the stack starts with the
AGENTS.md commit-history rules it follows):

1. `fix(zephyr): stop pure-insertion patch hunks re-applying every rebuild` — P1, P4, P5.
2. `refactor(zephyr): directory-convention fixes (fixes v2), drop fixes.yml registry` — P3, P7. A fix lives at `zephyr/<family>/boards/seeed/<board>/fixes/<framework-relative-path>` (`.patch` = unified diff, no suffix = full-file override with a provenance header); framework-level fixes in `zephyr/fixes/` apply first. `fixes.baseline` records the pristine sha256 per target; drift fails the build with context, for patches and overrides alike. The nRF54LM20 VREGUSB warm-reboot patches moved with it into the nRF board directories.
3. `refactor(zephyr): engine patches become data under zephyr/fixes/` — P2. A patch's `+++` header is its target of record; file names are labels.
4. `refactor(zephyr): one provisioner, one registration channel for modules` — P6, P8, P9. `zephyr/modules/<name>/` is a module; `pin.yml` carries the gate (`boards` / `families` / `prj_conf_tokens`) and, for external sources, `remote`/`revision`/`override_env`. Vendored modules refresh-copy into the framework cache; external stubs clone the pinned revision (reconciled against a `.pin` record on every cache hit) and apply their own `fixes/`. Everything registers through `ZEPHYR_EXTRA_MODULES`, which reaches sysbuild child images; the CMakeCache injection patch is retired. `zephyr/modules/` now holds only CANnectivity and the two Edge AI stubs.
5. `refactor(stm32): the 1200-bps UF2 trigger becomes board code` — P10. `zephyr/stm32/boards/seeed/xiao_stm32c5/board.c` owns the USB identity and bring-up (`XIAO_STM32C5_USB_VID/PID`, derived `XIAO_STM32C5_USB_AUTOBRINGUP` = `USB_DEVICE_STACK_NEXT && !USBD_GS_USB`, so a sample with its own USB context such as the gs_usb CAN bridge keeps the board context out); `xiao_stm32c5_cdc_touch_dfu.c` rides along on the contexts that exist and enters TinyUF2 with the double-tap magic. `CDC_TOUCH_DFU` defaults to the bring-up. The nRF trigger stays as 1.2.0 shipped it; the families share no code.
6. `refactor(zephyr): env preparation becomes a step table, venv pip skips on digest` — P11. `PREP_STEPS` lists the prep chain; the marker records `deps_sha` only after both pip installs succeed and keeps `"version": "1.0.0"`, which must equal the engine's `ZEPHYR_ENV_VERSION` or the two layers recreate the venv in a ping-pong.
7. `refactor(zephyr): the builder moves under builder/frameworks/zephyr/, prefixes dropped` — the six files as `main.py`, `lease.py`, `modules.py`, `fixes.py`, `patch.py`, `override.py`; bare-name imports from the directory on `sys.path`, unchanged.

## Alternatives considered

- One generic `cdc_touch_dfu` module for every board, reboot backend selected by a `uf2_dbl_tap` device node (the first cut of P10). Dropped: a module only the PlatformIO builder injects is what 1.2.0 moved the nRF trigger away from, and it left two definitions of one Kconfig symbol in the tree.
- `uf2conv.py`/`uf2upload.py` into `builder/families/stm32/` with `builder/tools/` retired. Dropped: the ch32 family reaches them through `uf2_targets.py`; `builder/tools/` is their legitimate home.
- A private alias package for `framework-zephyr`. Rejected with #123 (the official platforms share the registry package).
- A `family.zephyr_provision()` hook for the Edge AI bits. Dropped: after the provisioner every module property is data, the hook would stay empty.

## Consequences

- A framework upgrade fails the build at the first drifted fix until the fix is re-cut against the new pristine baseline (the baseline files name the validated package).
- A patch file may only be applied through the walker; hand-edits to a cached package are undone by the lease on the next build.
- The STM32C5 trigger is ride-along: a sample that registers its own message callback on a context before the trigger gets no trigger on that context (one callback per context); the hardware double-tap reset remains the fallback.
- Caches from before 1.2.0 may still hold `_pio/modules/xiao_dfu_reset`, `uf2_dfu_reset` or `cdc_touch_dfu`; nothing registers them, they are inert.
- Known leftovers at the pause: a vendored module's own `fixes/` directory is not applied (only external clones get theirs); a developer override (`override_env`) is returned untouched, without the module's fixes; registration is environment-only, so a manual `ninja` reconfigure from the build directory drops the modules; `pin.yml` gate values are not shape-checked.

## Validation

Done on the rebased tree (2026-12-15): `pytest tests/ -q` 2 passed;
`verify_board_manifests.py` 25/0; `verify_zephyr_routing.py` OK; every
intermediate tree passes `compileall`; the relocated VREGUSB patch applied by
the new executor is byte-identical to `git apply` of the registry-era file;
smoke builds with the pristine 4.4.0 package (stm32c5 zephyr-blink, stm32c5
zephyr-can-bridge-gsusb with the board context and trigger compiled out,
20B zephyr-blink with MCUboot signing), package hashes pristine after each.

Not done: the STM32C5 hardware chain (1200-bps touch -> XIAOC5BOOT -> uf2
copy) with the ride-along trigger; trigger-off current on the stm32c5
power-measure samples; the 20B / 20A-V2 touch re-run on this base; the
edgeai-hello-ei sample (external clone path) on the rebased tree; the CI
workflows on the branch.

## Resuming

The branch head is on the `cumin777` fork (`feature/zephyr-builder-refactor`,
PR #130 against `platform-1.2.1`); the pre-rebase head of the series is kept
as `backup/zephyr-builder-refactor-pre-rebase-1215` on the same fork. Resume
with the hardware items above, dispatch the zephyr and board-manifest
workflows on the branch, bump `platform.json` on `platform-1.2.1` past the
1.2.0 tag, then merge and move this note to `implemented/`.

## Related files

- `builder/frameworks/zephyr/` (main, lease, modules, fixes, patch, override)
- `zephyr/fixes/`, `zephyr/<family>/boards/seeed/<board>/fixes/`, `zephyr/modules/`, `zephyr/README.md`
- `zephyr/stm32/boards/seeed/xiao_stm32c5/{board.c,xiao_stm32c5_cdc_touch_dfu.c,Kconfig.defconfig}`
- `scripts/ci/verify_zephyr_routing.py`, `scripts/ci/verify_board_manifests.py`
- PR #130 (story directory: problem -> commit)
