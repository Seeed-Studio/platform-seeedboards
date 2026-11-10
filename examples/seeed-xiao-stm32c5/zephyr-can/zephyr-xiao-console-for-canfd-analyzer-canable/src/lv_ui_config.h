/**
  ******************************************************************************
  * @file    lv_ui_config.h
  * @brief   LVGL page 2: CONFIG (MODE / BITRATE / FD / FD DATA cards)
  ******************************************************************************
  */
#ifndef LV_UI_CONFIG_H
#define LV_UI_CONFIG_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Build the CONFIG standalone screen and return it (without switching to it).
 *  The data-refresh lv_timer starts paused and is activated by the page
 *  manager via lv_ui_config_set_active(1) when this page is shown. */
lv_obj_t *lv_ui_config_create(void);

/** Pause/resume the data-refresh timer. */
void lv_ui_config_set_active(uint8_t active);

#ifdef __cplusplus
}
#endif

#endif /* LV_UI_CONFIG_H */