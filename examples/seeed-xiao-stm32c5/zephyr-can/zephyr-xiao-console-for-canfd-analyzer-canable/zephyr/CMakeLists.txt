# SPDX-License-Identifier: Apache-2.0
# Adapted from CANnectivity app/CMakeLists.txt (Apache-2.0, H.B. Andersen).
# Optional LED / DFU / timestamp / termination app sources are NOT included
# here (those features are left off in prj.conf); copy the matching files from
# the vendored CANnectivity app/src/ and enable the Kconfig to use them.

cmake_minimum_required(VERSION 3.13.1)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(cannectivity LANGUAGES C)

if(CONFIG_CANNECTIVITY_USB_VID EQUAL 0x1209)
  if(CONFIG_CANNECTIVITY_USB_PID LESS_EQUAL 0x0010)
    message(WARNING
      "CONFIG_CANNECTIVITY_USB_PID is a generic pid.codes Test PID (${CONFIG_CANNECTIVITY_USB_PID})."
      )
  endif()
endif()

target_sources(app PRIVATE
  ../src/main.c
  ../src/usb.c
  ../src/sh8501a.c
  ../src/lv_port_disp.c
  ../src/can_console_proxy.c
  ../src/ui_data.c
  ../src/lv_ui_pages.c
  ../src/lv_ui_stats.c
  ../src/lv_ui_config.c
  ../src/lv_ui_frames.c
)

# LVGL custom fonts (converted from the reference project/lvgl_fonts/; LVGL v8
# binary format, declared with LV_FONT_DECLARE in the UI sources).
file(GLOB FONT_SOURCES CONFIGURE_DEPENDS
  ../src/lv_fonts/*.c
)
target_sources(app PRIVATE ${FONT_SOURCES})

# Vendored LVGL v8.4 (copied from the reference Keil firmware; this is NOT the
# platform's Zephyr lvgl v9 module, so CONFIG_LVGL stays off and the west lvgl
# module remains fake-seeded/unused). lv_conf.h lives at ../src/lv_conf.h and is
# picked up by lv_conf_internal.h's default #include "../../lv_conf.h".
file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS
  ../src/lvgl/src/*.c
)
target_sources(app PRIVATE ${LVGL_SOURCES})

# Static fallback for zephyr/app_version.h (the PlatformIO Zephyr build does
# not run Zephyr's app_version.h generation step). See ../include/zephyr/.
target_include_directories(app PRIVATE
  ../include
  ../src/lvgl
  ../src/lvgl/src
)
