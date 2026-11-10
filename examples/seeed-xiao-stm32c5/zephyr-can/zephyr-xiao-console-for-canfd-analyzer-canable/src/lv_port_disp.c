/*
 * LVGL v8.4 display port for the SH8501A 120x240 AMOLED.
 *
 * Mirrors the reference Keil firmware's project/lv_port_disp.c: a single
 * full-screen RGB565 framebuffer (57.6 KB) with full_refresh = 1, so every
 * flush covers (0,0)..(119,239) and the panel gets one contiguous pixel
 * stream. LV_COLOR_16_SWAP is 1 (see lv_conf.h), so the framebuffer is already
 * in the panel's high-byte-first byte order and gets dumped verbatim.
 */
#include "lvgl.h"

#include "sh8501a.h"
#include "lv_port_disp.h"

#define DISP_HOR_RES 120
#define DISP_VER_RES 240

static lv_color_t s_fb[DISP_HOR_RES * DISP_VER_RES];

static void disp_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
	uint32_t npixels = (uint32_t)(area->x2 - area->x1 + 1) *
			   (uint32_t)(area->y2 - area->y1 + 1);

	sh8501a_set_window(area->x1, area->y1, area->x2, area->y2);
	sh8501a_write_pixels((const uint8_t *)color_p, npixels * 2);

	lv_disp_flush_ready(drv);
}

void lv_port_disp_init(void)
{
	static lv_disp_draw_buf_t draw_buf;
	static lv_disp_drv_t disp_drv;

	lv_disp_draw_buf_init(&draw_buf, s_fb, NULL, DISP_HOR_RES * DISP_VER_RES);

	lv_disp_drv_init(&disp_drv);
	disp_drv.hor_res = DISP_HOR_RES;
	disp_drv.ver_res = DISP_VER_RES;
	disp_drv.flush_cb = disp_flush;
	disp_drv.draw_buf = &draw_buf;
	disp_drv.full_refresh = 1;

	lv_disp_drv_register(&disp_drv);
}