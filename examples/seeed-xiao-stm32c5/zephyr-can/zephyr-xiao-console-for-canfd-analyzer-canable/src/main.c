/*
 * Copyright (c) 2024 Henrik Brix Andersen <henrik@brixandersen.dk>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/sys/printk.h>

#include <lvgl.h>

#include <cannectivity/usb/class/gs_usb.h>

#include "cannectivity.h"
#include "zephyr/app_version.h"
#include "sh8501a.h"
#include "lv_port_disp.h"
#include "ui_data.h"
#include "lv_ui_pages.h"

LOG_MODULE_REGISTER(main, CONFIG_CANNECTIVITY_LOG_LEVEL);

#ifdef CONFIG_CANNECTIVITY_BOOT_BANNER
#if defined(APP_BUILD_VERSION) && !IS_EMPTY(APP_BUILD_VERSION)
#define CANNECTIVITY_BANNER_VERSION STRINGIFY(APP_BUILD_VERSION)
#else
#define CANNECTIVITY_BANNER_VERSION APP_VERSION_STRING
#endif
#endif /* CONFIG_CANNECTIVITY_BOOT_BANNER */

#define CHANNEL_CAN_CONTROLLER_DT_GET(node_id) DEVICE_DT_GET(DT_PHANDLE(node_id, can_controller))

/* Combined event callback: feed the UI state machine on every gs_usb event,
 * and keep the LED hook (when enabled). The CANnectivity module calls only one
 * .event entry point, so route both through here.
 */
static int cannectivity_ui_event(const struct device *dev, uint16_t ch,
				 enum gs_usb_event event, void *user_data)
{
#ifdef CONFIG_CANNECTIVITY_LED
	cannectivity_led_event(dev, ch, event, user_data);
#endif
	return ui_data_event_cb(dev, ch, event, user_data);
}

static const struct gs_usb_ops gs_usb_ops = {
	.frame  = ui_data_frame_cb,
	.config = ui_data_config_cb,
	.event  = cannectivity_ui_event,
#ifdef CONFIG_CANNECTIVITY_TIMESTAMP
	.timestamp = cannectivity_timestamp_get,
#endif
#ifdef CONFIG_CANNECTIVITY_TERMINATION_GPIO
	.set_termination = cannectivity_set_termination,
	.get_termination = cannectivity_get_termination,
#endif
};

int main(void)
{
	const struct device *gs_usb = DEVICE_DT_GET(DT_NODELABEL(gs_usb0));
	const struct device *channels[] = {
#if CANNECTIVITY_DT_HAS_CHANNEL
		CANNECTIVITY_DT_FOREACH_CHANNEL_SEP(CHANNEL_CAN_CONTROLLER_DT_GET, (,))
#else /* CANNECTIVITY_DT_HAS_CHANNEL */
		DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus))
#endif /* !CANNECTIVITY_DT_HAS_CHANNEL */
	};
	int err;

#ifdef CONFIG_CANNECTIVITY_BOOT_BANNER
	printk("*** CANnectivity firmware " CANNECTIVITY_BANNER_VERSION " ***\n");
#endif /* CONFIG_CANNECTIVITY_BOOT_BANNER */

	if (!device_is_ready(gs_usb)) {
		LOG_ERR("gs_usb USB device not ready");
		return 0;
	}

	if (IS_ENABLED(CONFIG_CANNECTIVITY_LED)) {
		err = cannectivity_led_init();
		if (err != 0) {
			return 0;
		}
	}

	if (IS_ENABLED(CONFIG_CANNECTIVITY_TERMINATION_GPIO)) {
		err = cannectivity_termination_init();
		if (err != 0) {
			return 0;
		}
	}

	if (IS_ENABLED(CONFIG_CANNECTIVITY_TIMESTAMP)) {
		err = cannectivity_timestamp_init();
		if (err != 0) {
			return 0;
		}
	}

	err = gs_usb_register(gs_usb, channels, ARRAY_SIZE(channels), &gs_usb_ops, NULL);
	if (err != 0U) {
		LOG_ERR("failed to register gs_usb (err %d)", err);
		return 0;
	}

	/* Feed the LVGL UI from the first CAN channel (single-channel board). */
	ui_data_init(channels[0]);

	err = cannectivity_usb_init();
	if (err) {
		LOG_ERR("failed to enable USB device");
		return err;
	}

	if (IS_ENABLED(CONFIG_CANNECTIVITY_DFU_SUPPORT)) {
		err = cannectivity_dfu_init();
		if (err) {
			LOG_ERR("failed to initialize DFU");
			return err;
		}
	}

	LOG_INF("CANnectivity firmware initialized with %u channel%s", ARRAY_SIZE(channels),
		ARRAY_SIZE(channels) > 1 ? "s" : "");

	/*
	 * SH8501A 0.95" 120x240 AMOLED + LVGL 3-page UI (STATS/CONFIG/FRAMES),
	 * driven by the PA0 button. The panel and LVGL live on the main thread;
	 * the gs_usb USB/CAN path runs on its own device_next workqueue, so the
	 * busy loop here does not stall the bridge. The UI reads its data from the
	 * gs_usb .frame/.config/.event callbacks wired into gs_usb_ops above.
	 */
	int lcd_rc = sh8501a_init();
	printk("[lcd] sh8501a_init rc=%d\n", lcd_rc);
	if (lcd_rc == 0) {
		lv_init();
		lv_port_disp_init();
		lv_ui_pages_init();
	} else {
		LOG_ERR("SH8501A init failed");
	}

	while (1) {
		lv_tick_inc(5);
		lv_timer_handler();
		k_msleep(5);
	}
}
