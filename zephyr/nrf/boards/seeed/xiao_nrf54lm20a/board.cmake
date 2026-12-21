# Copyright (c) 2025 Seeed Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0

if(CONFIG_SOC_NRF54LM20A_CPUAPP)
  board_runner_args(openocd "--cmd-load=nrf54lm20a-load" -c "targets nrf54lm20a.cpu")
  board_runner_args(jlink "--device=cortex-m33" "--speed=4000")

  # XIAO nRF54LM20A V2.0 reuses the XIAO nRF54LM20B native USB circuitry and
  # ships the same factory MCUboot firmware loader, so it flashes over USB
  # the same way (see xiao_nrf54lm20b/board.cmake). The V1.0 board has no
  # USB device controller and keeps the debug-probe runners below.
  if(BOARD_REVISION MATCHES "^2([.]|$)")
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
      "--app-vidpid=2886:8068"
      "--loader-vidpid=2886:0068")
  endif()
elseif(CONFIG_SOC_NRF54LM20A_CPUFLPR)
  board_runner_args(openocd "--cmd-load=nrf54lm20a-load" -c "targets nrf54lm20a.aux")
  board_runner_args(jlink "--speed=4000")
endif()

include(${ZEPHYR_BASE}/boards/common/openocd.board.cmake)
include(${ZEPHYR_BASE}/boards/common/nrfutil.board.cmake)
include(${ZEPHYR_BASE}/boards/common/jlink.board.cmake)
