/*
 * Copyright (c) 2026 Seeed Technology Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * USB device message hub: owns the one message callback Zephyr allows per
 * USB device context and hands every message to the listeners registered
 * through xiao_usb_msg_subscribe(). The VBUS policy (xiao_usb_follow_vbus.c)
 * and the 1200-bps DFU trigger (xiao_usb_cdc_touch_dfu.c) are the listeners.
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/usb/usbd.h>

#include <xiao_usb_msg.h>

/* Listeners subscribe from POST_KERNEL init entries, ahead of the
 * APPLICATION level where the serial backend initializes the USB device, so
 * they are all in place before the first message is delivered.
 */
static xiao_usb_msg_cb_t listeners[CONFIG_XIAO_USB_MSG_HUB_LISTENERS];
static size_t listener_count;

int xiao_usb_msg_subscribe(xiao_usb_msg_cb_t cb)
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

static int xiao_usb_msg_hub_init(void)
{
	unsigned int registered = 0U;

	/*
	 * usbd_msg_register_cb() keeps one callback per context and fails a
	 * second registration with -EALREADY. Register here, before any
	 * APPLICATION-level init, so the hub is the owner of that slot and the
	 * listeners do not have to race for it.
	 */
	STRUCT_SECTION_FOREACH(usbd_context, ctx) {
		if (usbd_msg_register_cb(ctx, hub_msg_cb) == 0) {
			registered++;
		}
	}

	return registered ? 0 : -ENODEV;
}
SYS_INIT(xiao_usb_msg_hub_init, POST_KERNEL, CONFIG_APPLICATION_INIT_PRIORITY);
