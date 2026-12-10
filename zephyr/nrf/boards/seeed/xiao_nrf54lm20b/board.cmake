# Copyright (c) 2025 Seeed Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0

if(CONFIG_SOC_NRF54LM20B_CPUAPP)
  # J-Link does not expose an nRF54LM20B device name yet; Nordic's official
  # nRF54LM20B boards use the LM20A core identifier for the debug probe.
  board_runner_args(jlink "--device=nRF54LM20A_M33" "--speed=4000")

  # Flash over USB by default, no debug probe needed. The application's CDC
  # ACM port is opened at 1200 baud, which makes the application reboot into
  # the factory MCUboot firmware loader, and the loader takes the image over
  # its USB MCUmgr port. Zephyr's generic misc-flasher runner runs a script
  # with the build directory as its first argument; the script is shared
  # with PlatformIO and lives with the board files because an nRF Connect
  # SDK build reads the board root and nothing else from this repository.
  # The VID:PID values are the CDC_ACM_SERIAL_VID/PID of Kconfig.defconfig
  # and the PID of the factory loader; a debug probe stays one
  # `--runner nrfutil` or `--runner jlink` away.
  get_filename_component(xiao_usb_dfu_dir
    "${CMAKE_CURRENT_LIST_DIR}/../common/usb_dfu" ABSOLUTE)
  if(CMAKE_HOST_WIN32)
    set(xiao_usb_dfu_script mcumgrupload.cmd)
  else()
    set(xiao_usb_dfu_script mcumgrupload.sh)
  endif()
  board_set_flasher_ifnset(misc-flasher)
  board_finalize_runner_args(misc-flasher
    "${xiao_usb_dfu_dir}/${xiao_usb_dfu_script}"
    "--app-vidpid=2886:8013"
    "--loader-vidpid=2886:0013")
elseif(CONFIG_SOC_NRF54LM20B_CPUFLPR)
  board_runner_args(jlink "--device=nRF54LM20A_RV32" "--speed=4000")
endif()

include(${ZEPHYR_BASE}/boards/common/nrfutil.board.cmake)
include(${ZEPHYR_BASE}/boards/common/jlink.board.cmake)
