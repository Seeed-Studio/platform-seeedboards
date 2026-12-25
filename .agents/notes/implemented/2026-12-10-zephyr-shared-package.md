# One shared framework-zephyr package; edits to it are leased for one build

Status: implemented

## Context

Every Zephyr board builds against the registry package `framework-zephyr`,
pinned once in `platform.json` (4.4.0, `3.40400.260428`). The package used
to be aliased per board (`framework-zephyr-nrf54l15`,
`framework-zephyr-nrf54lm20`), which gave this platform a private tree to
patch.

That is not how the ecosystem works. `framework-zephyr` is one package
directory shared by every platform on the machine that resolves to the
same version: the official `platform-ststm32`, `platform-nordicnrf52` and
`platform-atmelsam` declare the same registry name and build from the
package as installed. A fix written into it changes what the user's other
projects build, and it outlives the build that needed it.

## Decision

- One package, pinned at platform level. There is no per-board package
  field, and a project must not override the package: a
  `platform_packages` range outranks the pin and resolves a newer Zephyr
  than the fixes are written for.
- Every edit to an installed file goes through `FrameworkLease`
  (`builder/frameworks/zephyr/lease.py`): the package is locked for the
  build process, the installed copy of each file is saved under
  `<package>/.seeed/saved/`, and everything is put back when the process
  exits. This covers the `platformio-build.py` compatibility patches, the
  `fixes/` patches and overrides (framework level and board level), and the board definitions
  copied into `boards/seeed/` — the Zephyr tree ships `xiao_nrf54l15`
  itself.
- An edited file gets its timestamp once the last edit is in. Content
  the previous build already compiled keeps that build's time, so an
  unchanged fix does not make ninja rebuild its objects; new content
  gets the time of this build, so what was compiled from the old
  content is rebuilt, whatever the clock of the fix file says
  (`<package>/.seeed/stamps.json` remembers digest and time per file).
- West modules and workspace metadata (`_pio/`, `.west/`) are added beside
  the installed files and stay.
- The Zephyr examples CI job digests the package before and after the
  builds (`scripts/ci/framework_digest.py`) and fails on any difference.

## Alternatives considered

- **A private alias package** (the previous design, one alias instead of
  two): isolates the edits completely, but it is the older practice, and
  it costs every user who also has an official Zephyr platform a second
  Zephyr tree with its own west modules (several GB).
- **Edits left in place**: rejected — they persist into the user's other
  projects and into later builds for boards that need no fixes.
- **Restore before each board's build instead of after the process**:
  rejected — SCons reads every environment's script before it runs any
  build command, so an early restore would unpatch a build that has not
  started yet.

## Consequences

- Zephyr builds that use the package run one at a time on a machine; a
  second build waits and prints a notice. The lock is an operating-system
  lock, so it dies with its holder.
- While a build runs, and after one is killed, the package carries its
  edits; the next build restores them first. A file that cannot be put
  back or removed (held open by another program) stays journaled and is
  retried by the next build, with a warning naming it. A package that
  an earlier (pre-lease) build of this platform already patched is not
  cleaned up: reinstall it.
- After a Zephyr upgrade the fixes expire with their `applies_to` gate as
  before; the lease is neutral, an expired fix is simply not written.

## Validation

- Windows, real builds against the platform. An STM32C5 build (five fixes,
  five script patches, four board copies) leaves the package byte-identical
  to the registry package; the next build recompiles nothing and produces
  the same `firmware.bin`; an nRF54LM20B build started alongside it waits
  for the lock, then succeeds and leaves the package unchanged.
- A build that dies without restoring leaves its edits, and the next one
  restores them before it starts. A copied tree that cannot be removed (a
  file in it held open) stays journaled together with the installed files
  under it and is gone after the next build (`FrameworkLease` driven
  directly by two processes).
- A fix whose content changes while its file keeps an old mtime is
  recompiled, exactly that object; an unchanged fix is not.
- Linux: the CI digest guard. macOS: not verified.
- The digest script listed exactly the six patched files and three board
  directories that an earlier build of this platform had left in this
  machine's package.

## Related files

- `builder/frameworks/zephyr/lease.py`, `builder/frameworks/zephyr/main.py`, `builder/frameworks/zephyr/boards.py`,
  `builder/frameworks/zephyr/fixes.py`, `builder/frameworks/zephyr/patch.py`,
  `builder/frameworks/zephyr/override.py`
- `scripts/ci/framework_digest.py`,
  `.github/workflows/build-zephyr-examples.yml`
- `zephyr/README.md`, `zephyr/fixes/`, `zephyr/<family>/boards/seeed/<board>/fixes/`
- `.agents/notes/implemented/2026-10-08-zephyr-family-board-roots.md`
