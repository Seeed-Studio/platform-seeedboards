/**
  ******************************************************************************
  * @file    lv_ui_pages.c
  * @brief   LVGL page manager + single-button (PA0) event-recozition state machine
  *
  * PA0 is active-low (pressed = grounded), pulled up on the board. Sampled by a
  * 50 Hz lv_timer, debounced 40 ms (2 stable samples).
  * Event timing:
  *   - Long press : press held >=600 ms fires (this release no longer emits short)
  *   - Double click: second press within 280 ms after release
  *   - Short press : release with no second press within 280 ms
  * Everything runs in the lv_timer_handler() main-loop context, zero new ISRs.
  *
  * Ported from the Keil HAL version: HAL_GPIO_ReadPin(HAL_GPIOA, PIN_0) -> Zephyr
  * gpio_pin_get; HAL_GetTick() -> k_uptime_get_32(). PA0 falls back to GPIO after
  * app.overlay disables ADC1.
  ******************************************************************************
  */
#include "lv_ui_pages.h"
#include "lv_ui_stats.h"
#include "lv_ui_config.h"
#include "lv_ui_frames.h"
#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

#define BTN_NODE DT_NODELABEL(gpioa)
#define BTN_PIN  0

/* Page index */
#define PAGE_STATS   0u
#define PAGE_CONFIG  1u
#define PAGE_FRAMES  2u
#define PAGE_COUNT   3u

/* Button events */
#define EVT_CLICK    0u
#define EVT_LONG     1u
#define EVT_DOUBLE   2u

/* Button timing */
#define BTN_DEBOUNCE_SAMPLES  2u    /* 20ms x2 = 40ms debounce */
#define BTN_LONG_MS           600u
#define BTN_DOUBLE_MS         280u

static const struct device *s_gpio = DEVICE_DT_GET(BTN_NODE);

static lv_obj_t *s_screens[PAGE_COUNT];
static uint8_t   s_page = PAGE_STATS;

/* ---- Button state machine ---- */
static uint8_t  s_stable     = 0u;   /* debounced level: 1 = pressed */
static uint8_t  s_deb_cnt    = 0u;   /* consecutive same-sample count */
static uint8_t  s_long_fired = 0u;
static uint8_t  s_click_pend = 0u;   /* released, awaiting short/double decision */
static uint8_t  s_suppress   = 0u;   /* double-click second press: swallow its release click */
static uint32_t s_press_ms   = 0u;
static uint32_t s_release_ms = 0u;

static uint8_t read_btn_raw(void)
{
  return (gpio_pin_get(s_gpio, BTN_PIN) == 0) ? 1u : 0u;   /* active-low */
}

static void page_show(uint8_t p)
{
  s_page = p;
  lv_ui_stats_set_active(p == PAGE_STATS);
  lv_ui_config_set_active(p == PAGE_CONFIG);
  lv_ui_frames_set_active(p == PAGE_FRAMES);
  lv_scr_load(s_screens[p]);
}

static void btn_emit(uint8_t evt)
{
  switch (evt)
  {
    case EVT_CLICK:
      /* Short press ignored inside detail (spec only allows long press to back out); otherwise next page */
      if (!((s_page == PAGE_FRAMES) && (lv_ui_frames_is_detail_open() != 0u)))
      {
        page_show((uint8_t)((s_page + 1u) % PAGE_COUNT));
      }
      break;

    case EVT_LONG:
      if (s_page == PAGE_FRAMES)
      {
        if (lv_ui_frames_is_detail_open() != 0u)
        {
          lv_ui_frames_detail_scroll();   /* long press inside detail = scroll down */
        }
        else
        {
          lv_ui_frames_select_next();
        }
      }
      break;

    case EVT_DOUBLE:
      if (s_page == PAGE_FRAMES)
      {
        if (lv_ui_frames_is_detail_open() != 0u)
        {
          lv_ui_frames_close_detail();    /* double click inside detail = back */
        }
        else
        {
          lv_ui_frames_open_detail();
        }
      }
      break;

    default:
      break;
  }
}

static void btn_poll(void)
{
  uint8_t  raw  = read_btn_raw();
  uint32_t now  = k_uptime_get_32();
  uint8_t  edge = 0u;

  /* Debounce: accept a transition only after BTN_DEBOUNCE_SAMPLES consecutive same levels */
  if (raw == s_stable)
  {
    s_deb_cnt = 0u;
  }
  else
  {
    s_deb_cnt++;
    if (s_deb_cnt >= BTN_DEBOUNCE_SAMPLES)
    {
      s_deb_cnt = 0u;
      s_stable  = raw;
      edge      = 1u;
    }
  }

  /* Press edge */
  if ((edge != 0u) && (s_stable == 1u))
  {
    if (s_click_pend != 0u)
    {
      /* Second press within the double-click window -> double click */
      s_click_pend = 0u;
      s_suppress   = 1u;
      btn_emit(EVT_DOUBLE);
    }
    s_press_ms   = now;
    s_long_fired = 0u;
  }

  /* Release edge */
  if ((edge != 0u) && (s_stable == 0u))
  {
    if (s_long_fired != 0u)
    {
      s_long_fired = 0u;   /* long press already fired, this release emits no short */
    }
    else if (s_suppress != 0u)
    {
      s_suppress = 0u;     /* second release of a double click, swallowed */
    }
    else
    {
      s_click_pend = 1u;
      s_release_ms = now;
    }
  }

  /* Long press: held >= BTN_LONG_MS */
  if ((s_stable == 1u) && (s_long_fired == 0u) &&
      ((now - s_press_ms) >= BTN_LONG_MS))
  {
    s_long_fired = 1u;
    s_click_pend = 0u;
    s_suppress   = 0u;
    btn_emit(EVT_LONG);
  }

  /* Short press: no second press within >= BTN_DOUBLE_MS after release */
  if ((s_click_pend != 0u) && ((now - s_release_ms) >= BTN_DOUBLE_MS))
  {
    s_click_pend = 0u;
    btn_emit(EVT_CLICK);
  }
}

static void btn_timer_cb(lv_timer_t *t)
{
  (void)t;
  btn_poll();
}

void lv_ui_pages_init(void)
{
  int rc;

  if (!device_is_ready(s_gpio))
  {
    return;
  }
  rc = gpio_pin_configure(s_gpio, BTN_PIN, GPIO_INPUT | GPIO_PULL_UP);
  if (rc < 0)
  {
    return;
  }

  s_screens[PAGE_STATS]  = lv_ui_stats_create();
  s_screens[PAGE_CONFIG] = lv_ui_config_create();
  s_screens[PAGE_FRAMES] = lv_ui_frames_create();

  page_show(PAGE_STATS);

  (void)lv_timer_create(btn_timer_cb, 20, NULL);   /* button sampling 50 Hz */
}