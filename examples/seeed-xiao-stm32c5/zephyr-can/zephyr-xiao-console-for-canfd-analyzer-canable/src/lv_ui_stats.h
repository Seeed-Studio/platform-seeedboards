/**
  ******************************************************************************
  * @file    lv_ui_stats.h
  * @brief   LVGL page 1: CAN STATS (TX/RX/TEC/REC cards + USB mount status header)
  ******************************************************************************
  */
#ifndef LV_UI_STATS_H
#define LV_UI_STATS_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Build the CAN STATS standalone screen and return it (without switching to it).
 *  The 5 Hz data-refresh lv_timer starts paused and is activated by the page
 *  manager via lv_ui_stats_set_active(1) when this page is shown.
 *  Call once after lv_init() + lv_port_disp_init(). The refresh runs only in the
 *  lv_timer_handler() main-loop context (no new ISR context). */
lv_obj_t *lv_ui_stats_create(void);

/** Pause/resume the 5 Hz data-refresh timer (hidden pages do not refresh). */
void lv_ui_stats_set_active(uint8_t active);

#ifdef __cplusplus
}
#endif

#endif /* LV_UI_STATS_H */