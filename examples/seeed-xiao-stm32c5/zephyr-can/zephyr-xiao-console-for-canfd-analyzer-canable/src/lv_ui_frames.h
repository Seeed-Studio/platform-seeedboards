/**
  ******************************************************************************
  * @file    lv_ui_frames.h
  * @brief   LVGL page 3: FRAMES (3-row CAN TX/RX history, TX/RX direction tag + FD 64B detail overlay)
  ******************************************************************************
  */
#ifndef LV_UI_FRAMES_H
#define LV_UI_FRAMES_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Build the FRAMES standalone screen and return it (without switching). The
 *  list-refresh lv_timer starts paused. */
lv_obj_t *lv_ui_frames_create(void);

/** Pause/resume this page's refresh. On switch-away (active=0): close detail +
 *  unfreeze + reset selection cursor. */
void lv_ui_frames_set_active(uint8_t active);

/** Whether the detail overlay is currently open. */
uint8_t lv_ui_frames_is_detail_open(void);

/** Long press: freeze the list and move the selection cursor down (wrap; only
 *  when the list is non-empty). */
void lv_ui_frames_select_next(void);

/** Double click: open the selected frame's detail overlay (ignored when there
 *  is no valid frame). */
void lv_ui_frames_open_detail(void);

/** Long press (inside detail): scroll the data grid down one screen (wrap to
 *  top at the end; ignored if the content already fits). */
void lv_ui_frames_detail_scroll(void);

/** Double click (inside detail): close the detail, back to the FRAMES list
 *  (keeps the frozen selection state). */
void lv_ui_frames_close_detail(void);

#ifdef __cplusplus
}
#endif

#endif /* LV_UI_FRAMES_H */