/*
 * Copyright (c) 2026 Seeed Technology Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_BOARDS_SEEED_XIAO_STM32C5_INCLUDE_XIAO_STM32C5_USB_MSG_H_
#define ZEPHYR_BOARDS_SEEED_XIAO_STM32C5_INCLUDE_XIAO_STM32C5_USB_MSG_H_

#include <zephyr/usb/usbd.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * USB device message hub for XIAO STM32C5.
 *
 * Zephyr keeps a single message callback per USB device context and rejects a
 * second registration with -EALREADY. The board owns that slot and dispatches
 * messages to listeners registered here, so the board DFU trigger can coexist
 * with other board or application features.
 */

typedef usbd_msg_cb_t xiao_stm32c5_usb_msg_cb_t;

/**
 * @brief Subscribe to USB device messages from every context on the board.
 *
 * Call this before the USB device is initialized. Messages are not replayed.
 * The listener runs in the same context as Zephyr's USB callback and must not
 * block there.
 *
 * @param cb Listener callback.
 * @return 0 on success, -EINVAL for a null callback, or -ENOMEM when the
 *         listener table is full.
 */
int xiao_stm32c5_usb_msg_subscribe(xiao_stm32c5_usb_msg_cb_t cb);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_BOARDS_SEEED_XIAO_STM32C5_INCLUDE_XIAO_STM32C5_USB_MSG_H_ */
