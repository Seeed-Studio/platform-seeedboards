/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Transparent CAN driver proxy for the AMOLED console.
 *
 * CANnectivity uses this device exactly like a regular Zephyr CAN controller.
 * The proxy forwards every operation to the real zephyr,canbus controller and
 * records the TX/RX/configuration data needed by the UI. No CANnectivity or
 * STM32 CAN driver sources are changed.
 */

#include "can_console_proxy.h"
#include "ui_data.h"

#include <errno.h>
#include <stdint.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/can.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(can_console_proxy, CONFIG_CANNECTIVITY_LOG_LEVEL);

struct can_console_proxy_data {
	/* Zephyr's can_get_mode() accesses this common structure directly. */
	struct can_driver_data common;
	const struct device *real_can;
	uint32_t nominal_kbps;
	uint32_t data_kbps;
};

static struct can_console_proxy_data proxy_data;

#define CAN_CONSOLE_PROXY_MAX_RX_FILTERS 8U

struct can_console_proxy_rx_filter {
	can_rx_callback_t callback;
	void *user_data;
	int filter_id;
	bool active;
};

static struct can_console_proxy_rx_filter
	proxy_rx_filters[CAN_CONSOLE_PROXY_MAX_RX_FILTERS];

static struct can_console_proxy_data *proxy_data_get(const struct device *dev)
{
	return dev->data;
}

static uint32_t proxy_timing_kbps(const struct device *real_can,
					 const struct can_timing *timing)
{
	uint32_t core_clock;
	uint32_t time_quanta;

	if ((timing == NULL) || (timing->prescaler == 0U)) {
		return 0U;
	}

	time_quanta = 1U + timing->prop_seg + timing->phase_seg1 + timing->phase_seg2;
	if ((time_quanta == 0U) ||
	    (can_get_core_clock(real_can, &core_clock) != 0) || (core_clock == 0U)) {
		return 0U;
	}

	return core_clock / timing->prescaler / time_quanta / 1000U;
}

static int proxy_get_capabilities(const struct device *dev, can_mode_t *cap)
{
	return can_get_capabilities(proxy_data_get(dev)->real_can, cap);
}

static int proxy_start(const struct device *dev)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);
	int err;

	err = can_start(data->real_can);
	if (err == 0) {
		data->common.started = true;
		ui_data_set_config(data->common.mode, data->nominal_kbps, data->data_kbps);
	}

	return err;
}

static int proxy_stop(const struct device *dev)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);
	int err;

	err = can_stop(data->real_can);
	if (err == 0) {
		data->common.started = false;
	}

	return err;
}

static int proxy_set_mode(const struct device *dev, can_mode_t mode)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);
	int err;

	err = can_set_mode(data->real_can, mode);
	if (err == 0) {
		data->common.mode = mode;
	}

	return err;
}

static int proxy_set_timing(const struct device *dev, const struct can_timing *timing)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);
	int err;

	err = can_set_timing(data->real_can, timing);
	if (err == 0) {
		data->nominal_kbps = proxy_timing_kbps(data->real_can, timing);
	}

	return err;
}

#ifdef CONFIG_CAN_FD_MODE
static int proxy_set_timing_data(const struct device *dev, const struct can_timing *timing)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);
	int err;

	err = can_set_timing_data(data->real_can, timing);
	if (err == 0) {
		data->data_kbps = proxy_timing_kbps(data->real_can, timing);
	}

	return err;
}
#endif /* CONFIG_CAN_FD_MODE */

static int proxy_send(const struct device *dev, const struct can_frame *frame,
		      k_timeout_t timeout, can_tx_callback_t callback, void *user_data)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);

	/* Preserve the existing UI semantics: TX means submitted by the USB host. */
	ui_data_record_frame(true, frame);

	/* Keep CANnectivity's completion callback and user data unchanged. */
	return can_send(data->real_can, frame, timeout, callback, user_data);
}

static void proxy_rx_dispatch(const struct device *dev, struct can_frame *frame,
			      void *user_data)
{
	struct can_console_proxy_rx_filter *rx_filter = user_data;

	if ((rx_filter == NULL) || (rx_filter->callback == NULL)) {
		return;
	}

	/* One M_CAN filter invokes one callback. Fan it out to UI and CANnectivity. */
	ui_data_record_frame(false, frame);
	rx_filter->callback(dev, frame, rx_filter->user_data);
}

static int proxy_add_rx_filter(const struct device *dev, can_rx_callback_t callback,
			       void *user_data, const struct can_filter *filter)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);
	struct can_console_proxy_rx_filter *rx_filter = NULL;
	int filter_id;
	size_t i;

	for (i = 0U; i < ARRAY_SIZE(proxy_rx_filters); i++) {
		if (!proxy_rx_filters[i].active) {
			rx_filter = &proxy_rx_filters[i];
			break;
		}
	}

	if (rx_filter == NULL) {
		return -ENOSPC;
	}

	rx_filter->callback = callback;
	rx_filter->user_data = user_data;
	rx_filter->filter_id = -1;
	rx_filter->active = true;

	filter_id = can_add_rx_filter(data->real_can, proxy_rx_dispatch, rx_filter, filter);
	if (filter_id < 0) {
		rx_filter->active = false;
		rx_filter->callback = NULL;
		rx_filter->user_data = NULL;
		return filter_id;
	}

	rx_filter->filter_id = filter_id;
	return filter_id;
}

static void proxy_remove_rx_filter(const struct device *dev, int filter_id)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);
	size_t i;

	for (i = 0U; i < ARRAY_SIZE(proxy_rx_filters); i++) {
		if (proxy_rx_filters[i].active &&
		    (proxy_rx_filters[i].filter_id == filter_id)) {
			can_remove_rx_filter(data->real_can, filter_id);
			proxy_rx_filters[i].active = false;
			proxy_rx_filters[i].callback = NULL;
			proxy_rx_filters[i].user_data = NULL;
			proxy_rx_filters[i].filter_id = -1;
			return;
		}
	}

	LOG_WRN("attempted to remove unknown RX filter %d", filter_id);
}

#ifdef CONFIG_CAN_MANUAL_RECOVERY_MODE
static int proxy_recover(const struct device *dev, k_timeout_t timeout)
{
	return can_recover(proxy_data_get(dev)->real_can, timeout);
}
#endif /* CONFIG_CAN_MANUAL_RECOVERY_MODE */

static int proxy_get_state(const struct device *dev, enum can_state *state,
			   struct can_bus_err_cnt *err_cnt)
{
	return can_get_state(proxy_data_get(dev)->real_can, state, err_cnt);
}

static void proxy_set_state_change_callback(const struct device *dev,
					    can_state_change_callback_t callback,
					    void *user_data)
{
	struct can_console_proxy_data *data = proxy_data_get(dev);

	data->common.state_change_cb = callback;
	data->common.state_change_cb_user_data = user_data;
	can_set_state_change_callback(data->real_can, callback, user_data);
}

static int proxy_get_core_clock(const struct device *dev, uint32_t *rate)
{
	return can_get_core_clock(proxy_data_get(dev)->real_can, rate);
}

static int proxy_get_max_filters(const struct device *dev, bool ide)
{
	return can_get_max_filters(proxy_data_get(dev)->real_can, ide);
}

static struct can_driver_api proxy_api = {
	.get_capabilities = proxy_get_capabilities,
	.start = proxy_start,
	.stop = proxy_stop,
	.set_mode = proxy_set_mode,
	.set_timing = proxy_set_timing,
	.send = proxy_send,
	.add_rx_filter = proxy_add_rx_filter,
	.remove_rx_filter = proxy_remove_rx_filter,
#ifdef CONFIG_CAN_MANUAL_RECOVERY_MODE
	.recover = proxy_recover,
#endif
	.get_state = proxy_get_state,
	.set_state_change_callback = proxy_set_state_change_callback,
	.get_core_clock = proxy_get_core_clock,
	.get_max_filters = proxy_get_max_filters,
#ifdef CONFIG_CAN_FD_MODE
	.set_timing_data = proxy_set_timing_data,
#endif
};

static int can_console_proxy_init(const struct device *dev)
{
	const struct can_driver_api *real_api;
	struct can_console_proxy_data *data = dev->data;
	const struct device *real_can = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));

	if (!device_is_ready(real_can)) {
		LOG_ERR("real CAN controller is not ready");
		return -ENODEV;
	}

	real_api = DEVICE_API_GET(can, real_can);
	data->real_can = real_can;
	data->common.mode = CAN_MODE_NORMAL;
	data->common.started = false;

	/* CAN timing limits are data fields in can_driver_api, not function calls. */
	proxy_api.timing_min = real_api->timing_min;
	proxy_api.timing_max = real_api->timing_max;
#ifdef CONFIG_CAN_FD_MODE
	proxy_api.timing_data_min = real_api->timing_data_min;
	proxy_api.timing_data_max = real_api->timing_data_max;
#endif

	LOG_INF("CAN console proxy attached to %s", real_can->name);
	return 0;
}

DEVICE_DECLARE(can_console_proxy);

const struct device *can_console_proxy_get(void)
{
	return DEVICE_GET(can_console_proxy);
}

/* Run after the real CAN controller (CONFIG_CAN_INIT_PRIORITY). */
DEVICE_DEFINE(can_console_proxy, "can_console_proxy", can_console_proxy_init,
	      NULL, &proxy_data, NULL, POST_KERNEL, 99, &proxy_api);
