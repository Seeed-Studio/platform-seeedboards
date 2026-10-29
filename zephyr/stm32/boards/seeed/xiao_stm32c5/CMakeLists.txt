# Copyright (c) 2026 Seeed Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0

# Board USB: the bring-up (device, descriptors, CDC ACM class; VID/PID from
# Kconfig, board.c) and the 1200-bps UF2 trigger that rides on the context it
# creates (xiao_stm32c5_cdc_touch_dfu.c). Both are board code, like the nRF54LM20
# boards' trigger: the bootloader entry lives with the board that owns it, not
# in a module the PlatformIO builder injects.
zephyr_library()
zephyr_library_sources(board.c)
zephyr_library_sources_ifdef(CONFIG_CDC_TOUCH_DFU xiao_stm32c5_cdc_touch_dfu.c)
