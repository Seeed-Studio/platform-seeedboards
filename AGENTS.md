# PlatformIO Platform Rules

## Repository role

This repository is the source of the Seeed Studio PlatformIO platform. The Git revision is the source of truth; a PlatformIO package cache, `.pio/` directory, generated firmware, or machine-local path is never a completed repository change.

## Task entry points

- Before modifying board metadata, `platform.json`, `platform.py`, `families/`, `builder/`, `zephyr/`, examples, or CI build scripts, read and follow [platformio-development](.agents/skills/platformio-development/SKILL.md).
- Read-only investigation, design discussion, documentation-only work, and code review do not require the fork-validation inputs from that skill unless they also change PlatformIO behavior.
- Read the relevant note in [`.agents/notes/`](.agents/notes/README.md) before changing board/profile ownership, Zephyr architecture, package-cache behavior, or compatibility fixes.
- Before adding or changing a test, read and follow [tests/CLAUDE.md](tests/CLAUDE.md): a test is the exception, not the norm.

## Branch and release model

- All in-progress work happens on feature branches (`fix/*`, `feat/*`, `refactor/*`, `docs/*`, `chore/*`). Never commit directly to `dev` or `main`, and never point a feature PR at `main`.
- Every PR targets `dev` and merges only after CI is green and the change is verified.
- Shipping a version is exactly one action: a `dev` -> `main` PR. Merging it *is* the release — `release-on-merge.yml` checks `platform.json`'s `version` on the PR, cuts the `X.Y.Z` tag on the merge commit, and publishes the Release. Never create tags by hand.
- `version` on `dev` always names the *next* release (strict `X.Y.Z`, greater than every existing tag). Right after a release ships, the next change merged into `dev` must bump `version` past the new tag as its own small commit; `check-dev-version.yml` fails every dev push until then.
- A failed release job published nothing (the tag was never cut) — re-run it instead of hand-pushing tags. See [`.agents/notes/implemented/2026-10-09-branch-and-release-model.md`](.agents/notes/implemented/2026-10-09-branch-and-release-model.md).

## Ownership and compatibility

| Concern | Owning location |
| --- | --- |
| Platform packages and framework entry points | `platform.json`, `platform.py` |
| PlatformIO board capabilities | `boards/<board-id>.json` |
| Zephyr board definitions | `zephyr/<family>/boards/seeed/<board>/` |
| Family registry, package/debug defaults, and script routing | `families/` |
| Upstream platform pool and SCons proxy | `families/upstream.py` |
| Family build, artifact, and upload adaptation | `builder/families/<family>/` |
| Generic tool code with no chip-family knowledge | `builder/tools/` |
| Framework integration and version-specific compatibility | `builder/frameworks/`, `zephyr/` |
| User-facing regression coverage | `examples/`, `scripts/ci/`, `.github/workflows/` |

- Tracing one board end-to-end: `boards/<board-id>.json` (`build.chip_family`) -> `families/<family>.py` (packages, debug tools, script selection) -> `builder/families/<family>/` (or upstream platform via `families/upstream.py`) -> `builder/frameworks/` / `zephyr/<family>/`.

- Keep a change in its owning layer. Do not solve a board-specific problem by adding a board-name special case to a generic builder when board metadata, a profile, or a Zephyr board definition owns the value.
- `builder/tools/` admits only utilities that know nothing about a chip family, vendor, or board (today: the generic UF2 helpers `uf2conv.py`/`uf2upload.py` and `uf2_targets.py`, the SCons wiring that turns a board manifest into their command lines). Code bound to a family — VID:PID tables, upload semantics, manifest schema — belongs in `builder/families/<family>/` beside the family builder that invokes it.
- Each `zephyr/<family>` is a standalone Zephyr board root, and `zephyr/nrf` is the Board Root the wiki tells nRF Connect users to add. It may only contain boards whose SoC and drivers exist unpatched in the target SDK; a board that needs `zephyr/fixes.yml` fixes belongs in its own family root (e.g. `zephyr/stm32`) and reaches the framework only via the builder copy step. See [`.agents/notes/implemented/2026-10-08-zephyr-family-board-roots.md`](.agents/notes/implemented/2026-10-08-zephyr-family-board-roots.md).
- Preserve existing board IDs, example paths, framework choices, upload/debug behavior, package versions, and firmware formats unless the requested change explicitly alters that contract.
- Do not add speculative board, framework, package, or compatibility behavior without a current consumer and representative validation.

## UF2 tool reuse

- All UF2 work must reuse the shared tools in `builder/tools/`. Use `uf2_targets.py` for SCons targets and upload commands, `uf2conv.py` for image conversion, and `uf2upload.py` for bootloader triggering, drive discovery, waiting, and file transfer.
- Never copy or reimplement shared UF2 logic in a board, family, or example. If a reusable capability is missing, extend the shared tool and preserve existing callers.
- Put board values in `boards/<board-id>.json`. Keep only hardware-specific behavior, such as partition checks, in the family adapter. Follow the CH32 and STM32C5 builders for integration examples.

## Evidence and completion claims

- Run the narrowest meaningful validation for the changed behavior. A successful local package-cache build is not fork-based acceptance evidence.
- Report only commands actually run, the PlatformIO package path used, and remaining risk. State hardware validation as not performed unless tool output or developer-supplied results establish it.

## Commit history

- Keep the current feature branch checked out. Give each commit one independently reviewable purpose and a clear subject that describes its effect. Keep each intermediate revision buildable.
- Before sharing the branch, review the full commit range against its base. Fold fixes, reversals and review iterations into the commits they belong to. Split unrelated changes and reword ambiguous subjects.
- When authorized to rewrite a published feature branch, verify its remote tip first and push the cleaned history with `--force-with-lease` against that exact commit. Stop if the remote tip changes. Never use raw `--force`.

## Development notes

- [`.agents/notes/`](.agents/notes/README.md) records durable investigation results, design proposals, decisions, alternatives, and validation intent. It is not a build log or a task checklist.
- Before designing or changing a cross-layer concern, search this directory for the owning or related note. This is required for board/profile ownership, Zephyr/package-cache behavior, upload compatibility, and CI strategy.
- Add or update a note when the decision will guide later work. Do not create one for a local mechanical edit. Follow the naming and status rules in the notes README.
