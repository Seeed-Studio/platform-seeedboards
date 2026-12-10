@echo off
rem West's misc-flasher runner runs this wrapper with the build directory as
rem the first argument. The uploader itself is the Python file next to it.
rem WEST_PYTHON is the interpreter west runs under wherever the caller sets
rem it (the nRF Connect SDK tooling does); otherwise python from PATH, which
rem the nRF Connect SDK toolchain environment provides.
set "XIAO_DFU_PYTHON=python"
if defined WEST_PYTHON set "XIAO_DFU_PYTHON=%WEST_PYTHON%"
"%XIAO_DFU_PYTHON%" "%~dp0mcumgrupload.py" %*
exit /b %ERRORLEVEL%
