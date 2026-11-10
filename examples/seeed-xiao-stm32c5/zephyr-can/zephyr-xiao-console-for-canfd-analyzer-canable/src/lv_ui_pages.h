/**
  ******************************************************************************
  * @file    lv_ui_pages.h
  * @brief   LVGL page manager: three pages (STATS/CONFIG/FRAMES) + single-button (PA0) event routing
  *
  * Interaction spec (user finalized 2026-10-20):
  *   - Short press    = next page (STATS -> CONFIG -> FRAMES -> STATS; ignored in detail)
  *   - Long press     = FRAMES page select frame (freeze list, cursor wraps); in detail = back to list
  *   - Double click   = FRAMES page open selected frame detail overlay
  ******************************************************************************
  */
#ifndef LV_UI_PAGES_H
#define LV_UI_PAGES_H

#ifdef __cplusplus
extern "C" {
#endif

/** Build the three pages + start the PA0 button sampling timer (50 Hz), show the
 *  STATS page. Call once after lv_init() + lv_port_disp_init(). */
void lv_ui_pages_init(void);

#ifdef __cplusplus
}
#endif

#endif /* LV_UI_PAGES_H */