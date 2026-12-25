# Seeed Studio PlatformIO development guidelines

This repository delivers PlatformIO support for XIAO boards. Users select a board and framework in `platformio.ini`, then build, upload, and debug their firmware. The Git revision is the source of truth for the platform.

## Before starting

- Identify the requested outcome and what must remain compatible. For platform behavior, identify the board ID, framework, operation, and expected result. Use the relevant example or user project to establish the starting behavior.
- Check the current branch and working tree before editing. Preserve unrelated changes. Keep investigation, design, and review requests read-only unless the user also asks for edits.
- Before modifying board metadata, `platform.json`, `platform.py`, `families/`, `builder/`, `zephyr/`, examples, or CI build scripts, read and follow the `platformio-development` skill.
- Read-only investigation, design discussion, documentation-only work, and code review do not require the fork-validation inputs from that skill unless they also change PlatformIO behavior.
- Before designing or changing behavior across layers, read the relevant development notes. This includes board/profile ownership, Zephyr integration, package caches, upload compatibility, and CI strategy.
- Use example builds for regression coverage where possible. Before adding or changing a test, read and follow [tests/CLAUDE.md](tests/CLAUDE.md).

## Design and implementation

- Preserve existing board IDs, example paths, framework choices, upload/debug behavior, package versions, and firmware formats unless the requested change explicitly alters that contract.
- For a bug, reproduce the failure where possible and trace it to the first step that produces an unexpected result. Fix it where that result is determined. Make the change reproducible from the repository without hand-edited caches, generated firmware, or machine-local paths.
- Keep hardware-specific settings in board metadata, profiles, or board definitions where possible. Pass them to shared tools as explicit inputs. Check existing consumers before changing a shared interface.
- Limit dependencies and side effects to the selected board, framework, and operation. Use documented upstream extension points where available. Keep installed third-party SDKs and unrelated user environments unchanged. Generate build outputs in the project build directory.
- Keep `zephyr/nrf` usable directly as the documented nRF Connect SDK Board Root. Every board visible there must have SoC and driver support in the unmodified target SDK.
- Do not add speculative board, framework, package, or compatibility behavior without a current consumer and representative validation.

## Current code map

| Concern | Where to look |
| --- | --- |
| Platform packages and framework entry points | `platform.json`, `platform.py` |
| PlatformIO board capabilities | `boards/<board-id>.json` |
| Zephyr board definitions | `zephyr/<family>/boards/seeed/<board>/` |
| Chip family selection and build entry points | `families/`, `builder/main.py` |
| Upstream platform integration | `families/upstream.py` |
| Family build, artifact, and upload adaptation | `builder/families/<family>/` |
| Shared build and upload tools | `builder/tools/` |
| Framework integration and version-specific compatibility | `builder/frameworks/`, `zephyr/` |
| User-facing regression coverage | `examples/`, `scripts/ci/`, `.github/workflows/` |

## Development notes

- Use the code map and development notes to locate the implementation and understand prior decisions. Evaluate existing designs and alternatives against the same user requirements and observable behavior.
- When a decision will guide later work, add or update a note with the findings, alternatives, decision, and validation intent. Follow the naming and status rules in the notes README. Skip notes for mechanical edits, build logs, and task checklists.

## Branch and release model

- All in-progress work happens on feature branches (`fix/*`, `feat/*`, `refactor/*`, `docs/*`, `chore/*`). Never commit directly to `dev` or `main`, and never point a feature PR at `main`.
- Every PR targets `dev` and merges only after CI is green and the change is verified.
- Shipping a version is exactly one action: a `dev` -> `main` PR. Merging it *is* the release — `release-on-merge.yml` checks `platform.json`'s `version` on the PR, cuts the `X.Y.Z` tag on the merge commit, and publishes the Release. Never create tags by hand.
- `version` on `dev` always names the *next* release (strict `X.Y.Z`, greater than every existing tag). Right after a release ships, the next change merged into `dev` must bump `version` past the new tag as its own small commit; `check-dev-version.yml` fails every dev push until then.
- A failed release job published nothing (the tag was never cut) — re-run it instead of hand-pushing tags.

## Commit history

- A pull request's history shows the final design only. When a review or a rebase changes the direction mid-way, fold the rework into the commits that carry the final structure (amend or fixup) instead of leaving a revert followed by a redo for the reader to untangle.
- Split a change into sub-commits by function, not by the order it happened to be written in: one commit per intent, ordered so the design reads commit by commit, and every intermediate tree still builds.
- The subject names the intent (conventional prefix plus the outcome). The body says why, records the validation actually run, and states what was not verified; intermediate commits without their own CI carry that evidence in the message.
- Before preparing a PR, keep the current branch checked out, group changes into coherent reviewable commits, and use `--force-with-lease` rather than raw `--force` for an authorized history rewrite.

## Validate the affected behavior

Run the narrowest check that exercises the requested outcome. For a bug fix, repeat the failing operation under the original conditions. A local package-cache build alone does not establish fork-based acceptance.

| Change | What to verify |
| --- | --- |
| Board or framework support | Build a representative example with the intended board ID and framework. Check the resulting firmware format and layout. |
| Package or tool selection | Compare the dependencies selected for the affected operation and an unaffected configuration. Exercise upload selection separately from a plain build. |
| Upload or debug | Check the selected tool, device, and command. For uploads, verify that the command uses the intended firmware. For debugging, verify the target configuration. |
| Shared behavior | Check representative consumers across the affected chip families and frameworks. Include a configuration whose behavior should stay unchanged. |
| CI | Check which environments run and whether collected artifacts match their deployment method. |
| Documentation | Verify the affected instructions, paths, and links against the current checkout. |

## Before finishing

- Review the final diff and working tree against the requested scope. Confirm that the repository contains all required changes and that unrelated work is intact.
- Report the outcome, commands actually run, PlatformIO package path used when applicable, and remaining risks. Distinguish observed results from source-based inferences and unverified behavior.
- For device work, report compilation, upload, and on-device behavior separately. Mark hardware validation as unperformed unless tool output or developer-supplied results establish it.
