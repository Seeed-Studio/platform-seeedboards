/*
 * Copyright (c) 2026 Seeed Technology Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_BOARDS_SEEED_COMMON_USB_INCLUDE_XIAO_USB_MSG_H_
#define ZEPHYR_BOARDS_SEEED_COMMON_USB_INCLUDE_XIAO_USB_MSG_H_

#include <zephyr/usb/usbd.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * USB device message hub of the Seeed nRF boards with native USB.
 *
 * Zephyr keeps a single message callback per USB device context and refuses a
 * second registration with -EALREADY. The board owns that slot
 * (XIAO_USB_MSG_HUB, xiao_usb_msg_hub.c) and hands every message to each
 * listener registered here, so board features and modules can both watch the
 * same USB device.
 */

/**
 * @brief USB device message listener, with the shape of Zephyr's own
 * usbd_msg_cb_t.
 */
typedef usbd_msg_cb_t xiao_usb_msg_cb_t;

/**
 * @brief Receive the USB device messages of every context on the board.
 *
 * Call it before the USB device is initialized, from a POST_KERNEL init
 * entry: messages published earlier are not replayed. The listener runs
 * where Zephyr runs its own callback, on the system workqueue by default
 * (CONFIG_USBD_MSG_DEFERRED_MODE) or on the USB device stack thread
 * otherwise, and must not block there.
 *
 * @param cb Listener, called until reboot.
 *
 * @return 0 on success, -ENOMEM once XIAO_USB_MSG_HUB_LISTENERS is used up.
 */
int xiao_usb_msg_subscribe(xiao_usb_msg_cb_t cb);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_BOARDS_SEEED_COMMON_USB_INCLUDE_XIAO_USB_MSG_H_ */
