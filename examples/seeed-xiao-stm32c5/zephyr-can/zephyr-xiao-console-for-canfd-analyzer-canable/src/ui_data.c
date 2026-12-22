/*
 * ui_data.c — Zephyr-native CAN/USB data provider for the LVGL 3-page UI.
 *
 * Backing state is filled by the example-local CAN proxy and CANnectivity's
 * upstream event callback, then read by the LVGL timers on the main thread.
 * Counters are atomic; the frame-history ring, config snapshot and USB state
 * are guarded by a spinlock so CAN driver callbacks and gs_usb threads can
 * update them safely.
 */

#include "ui_data.h"

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#define UI_HIST_DEPTH 16

static ui_hist_t s_hist[UI_HIST_DEPTH];
static uint32_t s_hidx;                     /* frames ever written (monotonic) */
static struct k_spinlock s_lock;

static atomic_t s_tx_cnt;
static atomic_t s_rx_cnt;

static ui_usb_state_t s_usb = UI_USB_NO_HOST;
static ui_cfg_t s_cfg = { UI_MODE_NORMAL, 0U, 0U, 0U };

static const struct device *s_can_dev;

void ui_data_init(const struct device *can_dev)
{
	s_can_dev = can_dev;
	atomic_set(&s_tx_cnt, 0);
	atomic_set(&s_rx_cnt, 0);
	s_hidx = 0U;
	s_usb = UI_USB_NO_HOST;
}

void ui_data_record_frame(bool is_tx, const struct can_frame *frame)
{
	ui_hist_t e;
	k_spinlock_key_t key;
	uint8_t n;

	if (is_tx) {
		atomic_inc(&s_tx_cnt);
	} else {
		atomic_inc(&s_rx_cnt);
	}

	memset(&e, 0, sizeof(e));
	e.id = frame->id;
	e.ext = ((frame->flags & CAN_FRAME_IDE) != 0U) ? 1U : 0U;
	e.fd  = ((frame->flags & CAN_FRAME_FDF) != 0U) ? 1U : 0U;
	e.dir = is_tx ? UI_DIR_TX : UI_DIR_RX;

	n = can_dlc_to_bytes(frame->dlc);
	if (n > sizeof(e.data)) {
		n = (uint8_t)sizeof(e.data);
	}
	e.len = n;
	memcpy(e.data, frame->data, n);

	key = k_spin_lock(&s_lock);
	s_hist[s_hidx % UI_HIST_DEPTH] = e;
	s_hidx++;
	k_spin_unlock(&s_lock, key);
}

void ui_data_set_config(can_mode_t mode, uint32_t nominal_kbps, uint32_t data_kbps)
{
	k_spinlock_key_t key;

	key = k_spin_lock(&s_lock);

	if ((mode & CAN_MODE_LISTENONLY) != 0U) {
		s_cfg.mode = UI_MODE_LISTEN;
	} else if ((mode & CAN_MODE_LOOPBACK) != 0U) {
		s_cfg.mode = UI_MODE_LOOPBK;
	} else {
		s_cfg.mode = UI_MODE_NORMAL;
	}
	s_cfg.nominal_kbps = nominal_kbps;
	s_cfg.data_kbps = data_kbps;
	s_cfg.fd_enabled = ((mode & CAN_MODE_FD) != 0U) ? 1U : 0U;

	k_spin_unlock(&s_lock, key);
}

int ui_data_event_cb(const struct device *dev, uint16_t ch, enum gs_usb_event event,
			     void *user_data)
{
	k_spinlock_key_t key;

	ARG_UNUSED(dev);
	ARG_UNUSED(ch);
	ARG_UNUSED(user_data);

	key = k_spin_lock(&s_lock);
	switch (event) {
	case GS_USB_EVENT_CHANNEL_STARTED:
		/* The host has enumerated, configured and started the channel. */
		s_usb = UI_USB_MOUNTED;
		break;
	case GS_USB_EVENT_CHANNEL_STOPPED:
		s_usb = UI_USB_NO_HOST;
		break;
	default:
		break;
	}
	k_spin_unlock(&s_lock, key);

	return 0;
}

void ui_data_get_stats(ui_stats_t *out)
{
	struct can_bus_err_cnt ec;
	enum can_state st;

	memset(out, 0, sizeof(*out));
	out->tx = atomic_get(&s_tx_cnt);
	out->rx = atomic_get(&s_rx_cnt);

	if (s_can_dev != NULL && can_get_state(s_can_dev, &st, &ec) == 0) {
		out->tec = ec.tx_err_cnt;
		out->rec = ec.rx_err_cnt;
		out->bus_off = (st == CAN_STATE_BUS_OFF) ? 1U : 0U;
	}
}

void ui_data_get_cfg(ui_cfg_t *out)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	*out = s_cfg;
	k_spin_unlock(&s_lock, key);
}

uint8_t ui_data_get_history(ui_hist_t *out, uint8_t max)
{
	k_spinlock_key_t key;
	uint32_t n;
	uint32_t avail;
	uint8_t cnt;
	uint8_t i;

	key = k_spin_lock(&s_lock);
	n = s_hidx;
	avail = (n > UI_HIST_DEPTH) ? UI_HIST_DEPTH : n;
	cnt = (uint8_t)((avail < max) ? avail : max);
	for (i = 0; i < cnt; i++) {
		out[i] = s_hist[(n - 1U - i) % UI_HIST_DEPTH];
	}
	k_spin_unlock(&s_lock, key);

	return cnt;
}

ui_usb_state_t ui_data_get_usb_state(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	ui_usb_state_t st = s_usb;

	k_spin_unlock(&s_lock, key);
	return st;
}

uint32_t ui_data_get_rx_count(void)
{
	return atomic_get(&s_rx_cnt);
}
