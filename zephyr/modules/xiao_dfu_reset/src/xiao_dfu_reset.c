/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * XIAO nRF54LM20B USB CDC 1200-bps DFU trigger, plus the deferred USB device
 * enable for boots that started without VBUS.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/retention/bootmode.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/usb/usbd.h>

#define DFU_TRIGGER_BAUDRATE 1200U

static struct k_work xiao_dfu_init_work;
static struct k_work xiao_dfu_debug_work;
static struct k_work xiao_dfu_trigger_work;
static struct k_work xiao_dfu_enable_work;
static volatile unsigned int xiao_dfu_ctx_count;
static volatile uint32_t xiao_dfu_last_type;
static volatile uint32_t xiao_dfu_last_baud;
static volatile int xiao_dfu_last_baud_rc;

static void xiao_dfu_init_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	printk("[xiao_dfu] armed on %u USB context(s)\n", xiao_dfu_ctx_count);
}

/*
 * The serial backend enables the USB device from SYS_INIT. On nRF54L the
 * USBHS UDC can only be enabled once VBUS is valid and the board bounds that
 * wait (UDC_DWC2_USBHS_VBUS_READY_TIMEOUT), so after a battery-only boot the
 * device is left initialized but not enabled. Finish the enable when VBUS
 * arrives, otherwise the console (and the 1200-bps trigger below) would stay
 * off until a reset with the cable attached. Builds that opted out of
 * CDC_ACM_SERIAL_ENABLE_AT_BOOT keep full control of their USB device.
 */
static void xiao_dfu_enable_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	if (!IS_ENABLED(CONFIG_CDC_ACM_SERIAL_ENABLE_AT_BOOT)) {
		return;
	}

	STRUCT_SECTION_FOREACH(usbd_context, ctx) {
		int rc = usbd_enable(ctx);

		if (rc == 0) {
			printk("[xiao_dfu] USB device enabled on VBUS\n");
		} else if (rc != -EALREADY && rc != -EPERM) {
			printk("[xiao_dfu] usbd_enable on VBUS failed (%d)\n", rc);
		}
	}
}

static void xiao_dfu_debug_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	printk("[xiao_dfu] CDC line coding: type=%u baud=%u rc=%d\n",
	       xiao_dfu_last_type, xiao_dfu_last_baud,
	       xiao_dfu_last_baud_rc);
}

static void xiao_dfu_trigger_fn(struct k_work *work)
{
	int rc;

	ARG_UNUSED(work);
	rc = bootmode_set(BOOT_MODE_TYPE_BOOTLOADER);
	printk("[xiao_dfu] 1200-bps touch: bootmode_set=%d\n", rc);
	if (rc != 0) {
		printk("[xiao_dfu] DFU reboot cancelled: boot mode was not retained\n");
		return;
	}

	printk("[xiao_dfu] rebooting into DFU loader\n");
	k_msleep(100);
	sys_reboot(SYS_REBOOT_COLD);
}

static void xiao_dfu_msg_cb(struct usbd_context *const ctx,
			    const struct usbd_msg *msg)
{
	uint32_t baud = 0U;
	int baud_rc = -ENOTSUP;

	ARG_UNUSED(ctx);
	if (msg->type == USBD_MSG_VBUS_READY) {
		k_work_submit(&xiao_dfu_enable_work);
		return;
	}

	if (msg->type != USBD_MSG_CDC_ACM_LINE_CODING) {
		return;
	}

	baud_rc = uart_line_ctrl_get(msg->dev, UART_LINE_CTRL_BAUD_RATE, &baud);
	xiao_dfu_last_type = (uint32_t)msg->type;
	xiao_dfu_last_baud = baud;
	xiao_dfu_last_baud_rc = baud_rc;
	k_work_submit(&xiao_dfu_debug_work);

	if (baud_rc == 0 && baud == DFU_TRIGGER_BAUDRATE) {
		k_work_submit(&xiao_dfu_trigger_work);
	}
}

static int xiao_dfu_init(void)
{
	unsigned int count = 0U;

	k_work_init(&xiao_dfu_init_work, xiao_dfu_init_fn);
	k_work_init(&xiao_dfu_debug_work, xiao_dfu_debug_fn);
	k_work_init(&xiao_dfu_trigger_work, xiao_dfu_trigger_fn);
	k_work_init(&xiao_dfu_enable_work, xiao_dfu_enable_fn);

	STRUCT_SECTION_FOREACH(usbd_context, ctx) {
		if (usbd_msg_register_cb(ctx, xiao_dfu_msg_cb) == 0) {
			count++;
		}
	}

	xiao_dfu_ctx_count = count;
	k_work_submit(&xiao_dfu_init_work);
	return 0;
}
SYS_INIT(xiao_dfu_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
