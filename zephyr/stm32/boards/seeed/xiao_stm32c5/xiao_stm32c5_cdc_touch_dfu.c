/*
 * Copyright (c) 2026 Seeed Technology Co., Ltd.
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Enter the TinyUF2 bootloader on a 1200-bps CDC touch.
 *
 * The board ships with a TinyUF2 bootloader that shows up as the XIAOC5BOOT
 * UF2 drive and is entered with a double-tap of the reset button. A host can
 * do without the button: opening the application's CDC ACM port at 1200 baud
 * makes the application write the bootloader's double-tap magic into SRAM and
 * reset, and TinyUF2 then stays in UF2 mode instead of starting the
 * application.
 *
 * The trigger is board code, like the nRF54LM20 boards' trigger
 * (zephyr/nrf/boards/seeed/common/usb/xiao_usb_cdc_touch_dfu.c): it rides
 * along on the USB device contexts the board brings up (board.c) and owns
 * no USB stack of its own. Each board carries its own trigger against its
 * own bootloader; the families share no code here.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/usb/usbd.h>

#include <cmsis_core.h>

/* TinyUF2 protocol constants (must match the bootloader). It reserves the
 * last word of SRAM1 (_board_dfu_dbl_tap = ORIGIN + LENGTH - 4) and checks
 * it for the magic on boot; a soft reset keeps SRAM, only power-on clears
 * it.
 */
#define DFU_DBL_TAP_ADDR 0x2003fffcUL
#define DFU_DBL_TAP_MAGIC 0xf01669efUL

#define DFU_TRIGGER_BAUDRATE 1200U

static struct k_work trigger_work;

static void trigger_fn(struct k_work *work)
{
	volatile uint32_t *dbl_tap = (volatile uint32_t *)DFU_DBL_TAP_ADDR;

	ARG_UNUSED(work);
	printk("[usb-dfu] 1200-bps touch: entering the UF2 bootloader\n");
	*dbl_tap = DFU_DBL_TAP_MAGIC;
	/* The write is ordered before the reset via DSB. */
	__DSB();
	/* Let the last log line drain over the port the host is about to lose. */
	k_msleep(100);
	NVIC_SystemReset();
}

static void dfu_msg_cb(struct usbd_context *const ctx,
		       const struct usbd_msg *const msg)
{
	uint32_t baud = 0U;

	ARG_UNUSED(ctx);
	if (msg->type != USBD_MSG_CDC_ACM_LINE_CODING) {
		return;
	}

	/* The handler sleeps before it resets, so it cannot run in the
	 * callback: queue it on the system workqueue, where a second touch that
	 * arrives before the reset collapses into the same work item.
	 */
	if (uart_line_ctrl_get(msg->dev, UART_LINE_CTRL_BAUD_RATE, &baud) == 0 &&
	    baud == DFU_TRIGGER_BAUDRATE) {
		k_work_submit(&trigger_work);
	}
}

static int xiao_stm32c5_dfu_trigger_init(void)
{
	unsigned int count = 0U;

	k_work_init(&trigger_work, trigger_fn);

	/* Every context the board (board.c) or a sample created: the trigger
	 * holds no reference to the board's, so a sample that brings its own
	 * CDC ACM device gets it too. A context that already has an owner
	 * callback is left alone (one callback per context, -EALREADY); with
	 * no context at all the trigger stays unarmed and the double-tap
	 * fallback still works.
	 */
	STRUCT_SECTION_FOREACH(usbd_context, ctx) {
		if (usbd_msg_register_cb(ctx, dfu_msg_cb) == 0) {
			count++;
		}
	}

	printk("[usb-dfu] armed on %u USB context(s)\n", count);
	return 0;
}
/* The contexts are static (USBD_DEVICE_DEFINE), so the registration does not
 * depend on usbd_init() having run; APPLICATION level, after board.c's own
 * init at the same priority, keeps the order readable.
 */
SYS_INIT(xiao_stm32c5_dfu_trigger_init, APPLICATION,
	 CONFIG_APPLICATION_INIT_PRIORITY);
