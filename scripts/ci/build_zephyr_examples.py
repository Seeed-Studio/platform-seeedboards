#!/usr/bin/env python3

from __future__ import annotations

import sys
from pathlib import Path

from _examples_build_lib import (
    build_projects,
    extract_env_names,
    filter_by_framework,
    find_platformio_projects,
    make_argparser,
    repo_root,
)

Unit = tuple[Path, str | None]


def zephyr_units(projects: list[Path]) -> list[Unit]:
    """One unit per `pio run` the CI makes: every [env:] of every project
    (a project without sections is one unit, env None), in project order."""
    units: list[Unit] = []
    for project_dir in projects:
        ini_text = (project_dir / "platformio.ini").read_text(encoding="utf-8", errors="replace")
        units.extend((project_dir, env) for env in (extract_env_names(ini_text) or [None]))
    return units


def pick_shard(units: list[Unit], index: int, count: int) -> list[Unit]:
    """Shard `index` (1-based) of `count`: the units dealt round-robin.

    An env costs about the same as the next (~1 min on the runner: configure
    plus the Zephyr kernel), and the runner-to-runner spread is wider than
    the env-to-env one, so an even count is all the balance there is.
    Project order keeps a board's envs apart (consecutive projects land on
    different shards) and makes the split the same on every runner."""
    return units[index - 1::count]


def main(argv: list[str]) -> int:
    parser = make_argparser(
        "Build Zephyr PlatformIO example projects under examples/ (all envs, or one shard of them)."
    )
    parser.add_argument(
        "--shard",
        metavar="I/N",
        default=None,
        help="Build only shard I of N: the envs are dealt round-robin over N shards",
    )
    args = parser.parse_args(argv)

    examples_dir = (repo_root() / args.examples_dir).resolve()
    if not examples_dir.exists():
        print(f"Examples dir not found: {examples_dir}", file=sys.stderr)
        return 2

    projects = find_platformio_projects(examples_dir)
    projects = filter_by_framework(projects, framework="zephyr")
    if not projects:
        print(f"No Zephyr projects found under: {examples_dir}", file=sys.stderr)
        return 2

    units = zephyr_units(projects)

    envs_by_project: dict[Path, list[str | None]] | None = None
    if args.shard:
        try:
            index_text, count_text = args.shard.split("/")
            index, count = int(index_text), int(count_text)
            if not 1 <= index <= count:
                raise ValueError
        except ValueError:
            print(f"--shard expects I/N with 1 <= I <= N, got {args.shard!r}", file=sys.stderr)
            return 2
        selected = pick_shard(units, index, count)
        print(f"shard {index}/{count}: {len(selected)} of {len(units)} envs", flush=True)
        envs_by_project = {}
        for project_dir, env in selected:
            envs_by_project.setdefault(project_dir, []).append(env)
        projects = [p for p in projects if p in envs_by_project]

    if args.list:
        for project_dir in projects:
            rel = project_dir.relative_to(repo_root())
            if envs_by_project is None:
                print(rel)
                continue
            for env in envs_by_project[project_dir]:
                print(f"{rel} :: {env or '(default)'}")
        return 0

    return build_projects(
        projects,
        verbose=args.verbose,
        log_dir=args.log_dir,
        tail_lines=args.tail,
        quiet=args.quiet,
        firmware_out=args.firmware_out,
        envs_by_project=envs_by_project,
    )


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
