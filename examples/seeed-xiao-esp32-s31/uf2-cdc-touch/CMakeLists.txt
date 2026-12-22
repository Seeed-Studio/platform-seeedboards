cmake_minimum_required(VERSION 3.16)
list(APPEND EXTRA_COMPONENT_DIRS
    "$ENV{SEEED_PLATFORM_DIR}/builder/families/espressif/bsp/xiao_esp32_s31_bsp")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(uf2_cdc_touch)
