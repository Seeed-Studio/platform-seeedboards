#!/bin/sh
# West's misc-flasher runner runs this wrapper with the build directory as
# the first argument. The uploader itself is the Python file next to it.
# WEST_PYTHON is the interpreter west runs under wherever the caller sets it
# (the nRF Connect SDK tooling does); otherwise python3 from PATH, which the
# nRF Connect SDK toolchain environment provides.
exec "${WEST_PYTHON:-python3}" "$(dirname "$0")/mcumgrupload.py" "$@"
