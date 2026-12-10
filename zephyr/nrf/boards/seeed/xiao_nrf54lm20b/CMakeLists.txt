# Copyright (c) 2026 Seeed Technology Co., Ltd.
# SPDX-License-Identifier: Apache-2.0

# USB device message hub and VBUS policy shared by the Seeed nRF boards with
# native USB. Zephyr adds this file for every image built for the board
# (boards/CMakeLists.txt).
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common/usb xiao_usb)
