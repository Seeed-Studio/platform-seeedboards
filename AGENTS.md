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

## Commit history

- A pull request's history shows the final design only. When a review or a rebase changes the direction mid-way, fold the rework into the commits that carry the final structure (amend or fixup) instead of leaving a revert followed by a redo for the reader to untangle.
- Split a change into sub-commits by function, not by the order it happened to be written in: one commit per intent, ordered so the design reads commit by commit, and every intermediate tree still builds.
- The subject names the intent (conventional prefix plus the outcome). The body says why, records the validation actually run, and states what was not verified; intermediate commits without their own CI carry that evidence in the message.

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
- Each `zephyr/<family>` is a standalone Zephyr board root, and `zephyr/nrf` is the Board Root the wiki tells nRF Connect users to add. It may only contain boards whose SoC and drivers exist unpatched in the target SDK; a board that needs framework fixes to work in the target SDK belongs in its own family root (e.g. `zephyr/stm32`) and reaches the framework only via the builder copy step. See [`.agents/notes/implemented/2026-10-08-zephyr-family-board-roots.md`](.agents/notes/implemented/2026-10-08-zephyr-family-board-roots.md).
- Preserve existing board IDs, example paths, framework choices, upload/debug behavior, package versions, and firmware formats unless the requested change explicitly alters that contract.
- Do not add speculative board, framework, package, or compatibility behavior without a current consumer and representative validation.

## Evidence and completion claims

- Run the narrowest meaningful validation for the changed behavior. A successful local package-cache build is not fork-based acceptance evidence.
- Report only commands actually run, the PlatformIO package path used, and remaining risk. State hardware validation as not performed unless tool output or developer-supplied results establish it.
- Before preparing a PR, keep the current branch checked out, group changes into coherent reviewable commits, and use `--force-with-lease` rather than raw `--force` for an authorized history rewrite.

## Development notes

- [`.agents/notes/`](.agents/notes/README.md) records durable investigation results, design proposals, decisions, alternatives, and validation intent. It is not a build log or a task checklist.
- Before designing or changing a cross-layer concern, search this directory for the owning or related note. This is required for board/profile ownership, Zephyr/package-cache behavior, upload compatibility, and CI strategy.
- Add or update a note when the decision will guide later work. Do not create one for a local mechanical edit. Follow the naming and status rules in the notes README.
