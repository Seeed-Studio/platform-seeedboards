/*
 * Copyright (c) 2026 Seeed Technology Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Enter the MCUboot firmware loader on a 1200-bps CDC touch.
 *
 * The board ships with an MCUboot firmware loader that writes the
 * application slot over USB MCUmgr and is entered with Button 0. A host can
 * do without the button: opening the application's CDC ACM port at 1200 baud
 * makes the application record the bootloader boot mode in the retained
 * memory and cold-reboot, and MCUboot then starts the loader instead of the
 * application. The loader writes the application slot only; the bootloader
 * itself is never replaced.
 *
 * Line coding arrives as a USB device message, so this is a listener of the
 * board hub (xiao_usb_msg.h) like the VBUS policy.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/retention/bootmode.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/usb/usbd.h>

#include <xiao_usb_msg.h>

#define DFU_TRIGGER_BAUDRATE 1200U

static struct k_work trigger_work;

static void trigger_fn(struct k_work *work)
{
	int rc = bootmode_set(BOOT_MODE_TYPE_BOOTLOADER);

	ARG_UNUSED(work);
	printk("[usb-dfu] 1200-bps touch: bootmode_set=%d\n", rc);
	if (rc != 0) {
		printk("[usb-dfu] DFU reboot cancelled: boot mode was not retained\n");
		return;
	}

	printk("[usb-dfu] rebooting into the DFU loader\n");
	/* Let the last log line drain over the port the host is about to lose. */
	k_msleep(100);
	sys_reboot(SYS_REBOOT_COLD);
}

static void dfu_msg_cb(struct usbd_context *const ctx,
		       const struct usbd_msg *const msg)
{
	uint32_t baud = 0U;

	ARG_UNUSED(ctx);
	if (msg->type != USBD_MSG_CDC_ACM_LINE_CODING) {
		return;
	}

	/* The handler sleeps before it reboots, so it cannot run in the
	 * callback: queue it on the system workqueue, where a second touch that
	 * arrives before the reboot collapses into the same work item.
	 */
	if (uart_line_ctrl_get(msg->dev, UART_LINE_CTRL_BAUD_RATE, &baud) == 0 &&
	    baud == DFU_TRIGGER_BAUDRATE) {
		k_work_submit(&trigger_work);
	}
}

static int xiao_usb_dfu_trigger_init(void)
{
	k_work_init(&trigger_work, trigger_fn);

	return xiao_usb_msg_subscribe(dfu_msg_cb);
}
SYS_INIT(xiao_usb_dfu_trigger_init, POST_KERNEL, CONFIG_APPLICATION_INIT_PRIORITY);
