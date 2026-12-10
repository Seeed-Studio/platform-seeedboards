# Copyright (c) 2026 Seeed Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0

# USB device message hub, VBUS policy and 1200-bps DFU trigger shared by the
# Seeed nRF boards with native USB, see Kconfig.xiao_usb. Each board's
# CMakeLists.txt adds this directory, for every image built for the board
# (Zephyr's boards/CMakeLists.txt); the symbols stay off in images without the
# USB stack, such as MCUboot.
if(CONFIG_XIAO_USB_MSG_HUB OR CONFIG_XIAO_USB_FOLLOW_VBUS OR CONFIG_CDC_TOUCH_DFU)
	zephyr_library_named(xiao_usb)
	zephyr_include_directories(include)
	zephyr_library_sources_ifdef(CONFIG_XIAO_USB_MSG_HUB xiao_usb_msg_hub.c)
	zephyr_library_sources_ifdef(CONFIG_XIAO_USB_FOLLOW_VBUS xiao_usb_follow_vbus.c)
	zephyr_library_sources_ifdef(CONFIG_CDC_TOUCH_DFU xiao_usb_cdc_touch_dfu.c)
endif()
