/*
 * Copyright (c) 2026 Seeed Technology Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Keep the USB device in step with VBUS.
 *
 * The nRF54L USBHS controller can only be touched while VBUS is valid, so the
 * CDC ACM serial backend cannot simply bring the device up once at boot: the
 * board bounds that wait (UDC_DWC2_USBHS_VBUS_READY_TIMEOUT,
 * Kconfig.xiao_usb), which leaves the device initialized but disabled after a
 * power-up without VBUS. Follow VBUS instead: enable the device when it
 * arrives, disable it when it goes away.
 *
 * Only VBUS edges are acted on. An application that disables its device for
 * its own reasons is not second-guessed until the next edge.
 *
 * During boot the policy only records the VBUS level. It acts for the first
 * time after the APPLICATION-level initialization has run, because the serial
 * backend enables the device there, on the main thread: an enable issued from
 * the system workqueue while the main thread sits in the backend's enable,
 * waiting for the same context lock, leaves the boot hanging in the USB
 * controller bring-up. Acting afterwards makes that first sync a no-op
 * (-EALREADY) where the backend brought the device up, and still enables the
 * device for an application that opted out of the boot-time enable.
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#include <zephyr/usb/usbd.h>

#include <xiao_usb_msg.h>

static atomic_t vbus_ready = ATOMIC_INIT(0);
static atomic_t boot_done = ATOMIC_INIT(0);
static struct k_work follow_work;

static void follow_fn(struct k_work *work)
{
	const bool ready = atomic_get(&vbus_ready) != 0;

	ARG_UNUSED(work);

	STRUCT_SECTION_FOREACH(usbd_context, ctx) {
		int rc = ready ? usbd_enable(ctx) : usbd_disable(ctx);

		if (rc == 0) {
			printk("[usb-vbus] device %s\n", ready ? "enabled" : "disabled");
		} else if (rc != -EALREADY && rc != -EPERM) {
			printk("[usb-vbus] %s failed (%d)\n",
			       ready ? "enable" : "disable", rc);
		}
	}
}

static void vbus_msg_cb(struct usbd_context *const ctx,
			const struct usbd_msg *const msg)
{
	ARG_UNUSED(ctx);

	switch (msg->type) {
	case USBD_MSG_VBUS_READY:
		atomic_set(&vbus_ready, 1);
		break;
	case USBD_MSG_VBUS_REMOVED:
		atomic_set(&vbus_ready, 0);
		break;
	default:
		return;
	}

	/*
	 * Handle the edge outside the callback, so the callback itself stays
	 * short and edges that queue up collapse into one action on the latest
	 * state. This does not move the blocking elsewhere: usbd_enable() can
	 * wait for VBUS and usbd_disable() can wait for its endpoints, and
	 * follow_fn runs on the system workqueue like the callback itself.
	 */
	if (atomic_get(&boot_done) != 0) {
		k_work_submit(&follow_work);
	}
}

static int xiao_usb_follow_vbus_init(void)
{
	k_work_init(&follow_work, follow_fn);

	return xiao_usb_msg_subscribe(vbus_msg_cb);
}
SYS_INIT(xiao_usb_follow_vbus_init, POST_KERNEL, CONFIG_APPLICATION_INIT_PRIORITY);

/*
 * APPLICATION level, the serial backend's own priority: entries of one
 * priority run by name, and this one sorts after cdc_acm_serial_init_device(),
 * so the backend's enable has returned when the policy acts on the level
 * recorded so far.
 */
static int z_xiao_usb_follow_vbus_boot(void)
{
	atomic_set(&boot_done, 1);
	k_work_submit(&follow_work);

	return 0;
}
SYS_INIT(z_xiao_usb_follow_vbus_boot, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
