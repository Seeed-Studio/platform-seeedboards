/*
 * ui_data.h — CAN/USB data provider for the LVGL 3-page UI.
 *
 * This is the Zephyr-native replacement for the reference firmware's
 * device_usb/device_fdcan/usbd_gs_can HAL glue. The LVGL pages (lv_ui_stats /
 * lv_ui_config / lv_ui_frames) read *snapshots* through the getters below on
 * the LVGL main thread. The example-local CAN proxy supplies frame and
 * configuration updates; CANnectivity's upstream .event callback supplies USB
 * channel state.
 *
 * Frame/configuration writers may run in CAN driver or gs_usb thread context,
 * so they only update counters and protected snapshots, never LVGL objects.
 */

#ifndef UI_DATA_H
#define UI_DATA_H

#include <stdint.h>
#include <stdbool.h>

#include <zephyr/device.h>
#include <zephyr/drivers/can.h>
#include <cannectivity/usb/class/gs_usb.h>

#ifdef __cplusplus
extern "C" {
#endif

/** USB device state shown on the STATS page header. */
typedef enum {
	UI_USB_NO_HOST = 0,
	UI_USB_CONNECTED,
	UI_USB_MOUNTED,
	UI_USB_SUSPENDED,
} ui_usb_state_t;

/** CAN statistics snapshot (STATS page). */
typedef struct {
	uint32_t tx;      /* frames submitted by the USB host (USB -> CAN) */
	uint32_t rx;      /* frames received from the CAN bus (CAN -> USB)   */
	uint8_t  tec;     /* TX error counter                               */
	uint8_t  rec;     /* RX error counter                               */
	uint8_t  bus_off; /* 1 = bus-off                                     */
} ui_stats_t;

/** CAN operating mode (CONFIG page). */
typedef enum {
	UI_MODE_NORMAL = 0,
	UI_MODE_LISTEN,
	UI_MODE_LOOPBK,
} ui_mode_t;

/** CAN configuration snapshot (CONFIG page). */
typedef struct {
	ui_mode_t mode;
	uint32_t  nominal_kbps;
	uint32_t  data_kbps;
	uint8_t   fd_enabled;
} ui_cfg_t;

/** CAN frame direction. */
typedef enum {
	UI_DIR_RX = 0,
	UI_DIR_TX = 1,
} ui_dir_t;

/** CAN frame history entry (FRAMES page). */
typedef struct {
	uint32_t id;
	uint8_t  ext;   /* 1 = 29-bit extended ID */
	uint8_t  fd;    /* 1 = CAN FD frame       */
	ui_dir_t dir;
	uint8_t  len;   /* actual data byte count */
	uint8_t  data[64];
} ui_hist_t;

/** Capture the CAN controller used for bus-state/error-count reads. */
void ui_data_init(const struct device *can_dev);

/** Record one frame submitted to or received from the CAN controller. */
void ui_data_record_frame(bool is_tx, const struct can_frame *frame);

/** Update the configuration displayed after a successful CAN channel start. */
void ui_data_set_config(can_mode_t mode, uint32_t nominal_kbps, uint32_t data_kbps);

/** Upstream gs_usb event callback (assigned to .event in main.c). */
int ui_data_event_cb(const struct device *dev, uint16_t ch, enum gs_usb_event event,
		     void *user_data);

/** Snapshot getters (call from LVGL timers on the main thread). */
void ui_data_get_stats(ui_stats_t *out);
void ui_data_get_cfg(ui_cfg_t *out);
uint8_t ui_data_get_history(ui_hist_t *out, uint8_t max); /* newest-first, <= max */
ui_usb_state_t ui_data_get_usb_state(void);
uint32_t ui_data_get_rx_count(void); /* total RX frame count (FRAMES header) */

#ifdef __cplusplus
}
#endif

#endif /* UI_DATA_H */
