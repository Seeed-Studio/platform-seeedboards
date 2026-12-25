/*
 * Copyright (c) 2026 Seeed Technology Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * USB device message hub for XIAO STM32C5. It owns Zephyr's one callback slot
 * per USB device context and fans messages out to subscribed listeners.
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/usb/usbd.h>

#include <xiao_stm32c5_usb_msg.h>

static xiao_stm32c5_usb_msg_cb_t
	listeners[CONFIG_XIAO_STM32C5_USB_MSG_HUB_LISTENERS];
static size_t listener_count;

int xiao_stm32c5_usb_msg_subscribe(xiao_stm32c5_usb_msg_cb_t cb)
{
	if (cb == NULL) {
		return -EINVAL;
	}

	if (listener_count >= ARRAY_SIZE(listeners)) {
		return -ENOMEM;
	}

	listeners[listener_count++] = cb;

	return 0;
}

static void hub_msg_cb(struct usbd_context *const ctx,
		       const struct usbd_msg *const msg)
{
	for (size_t i = 0U; i < listener_count; i++) {
		listeners[i](ctx, msg);
	}
}

static int xiao_stm32c5_usb_msg_hub_init(void)
{
	unsigned int registered = 0U;

	/* Register before APPLICATION-level board and application USB bring-up. */
	STRUCT_SECTION_FOREACH(usbd_context, ctx) {
		if (usbd_msg_register_cb(ctx, hub_msg_cb) == 0) {
			registered++;
		}
	}

	return registered ? 0 : -ENODEV;
}
SYS_INIT(xiao_stm32c5_usb_msg_hub_init, POST_KERNEL,
	 CONFIG_APPLICATION_INIT_PRIORITY);
