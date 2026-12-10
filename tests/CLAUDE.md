# Tests

A test in this directory is the exception. The example builds in CI are the
regression coverage; a test is added only for a behavior they can never
exercise. Before adding one, answer all three questions — one "no" means no
test.

1. **CI cannot reach it.** If an example build already exercises the path, it
   is covered. If the behavior matters and CI cannot reach it yet, prefer
   making CI reach it (set up the machine state in the workflow) over
   writing a test.
2. **A design change does not break it.** Depend only on what PlatformIO and
   the user see: the public entry points (`configure_default_packages`,
   `get_boards`, `configure_debug_session`, the families' script mapping),
   files in the format PIO writes them, environment variables. Never
   monkeypatch this repository's own functions. Never assert on design
   choices: generated file contents, error wording, internal directory
   names.
3. **It is a user's behavior, checked from outside.** Set up the machine the
   way a user's can be — what is installed, what is on `$PATH`, which
   directories exist — drive the public entry point, and assert what the
   user can observe: the exit code, what appeared or disappeared in their
   PlatformIO core directory, which executable ran.

Fake only at the system boundary (the network, subprocesses, PlatformIO's
package manager) and keep everything of ours real.

Do not add: tests that only pass while the code is unchanged (change
detectors), snapshot or golden-file comparisons, network-dependent tests,
unit tests of helper functions.

`test_families_registry.py::test_upstream_platform_leaves_a_users_own_install_alone`
is the model: a machine that already has the official `espressif32`, driven
through `configure_default_packages`, asserting that the user's platforms
directory is left alone. Check that a new test is red without the fix it
guards before committing it.
