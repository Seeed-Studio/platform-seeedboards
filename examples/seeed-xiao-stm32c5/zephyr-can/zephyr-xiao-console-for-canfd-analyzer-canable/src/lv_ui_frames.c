/**
  ******************************************************************************
  * @file    lv_ui_frames.c
  * @brief   LVGL page 3: FRAMES -- CAN TX/RX history list + FD 64B detail overlay
  *
  * Design: docs/ui_design/can_config_page2.html (frames C/D, v2)
  *   - Header "FRAMES" + cumulative frame count on the right ("i/N" in frozen select state)
  *   - 3 history rows, h68 @y28,100,172; older is dimmer (opa 100/60/40), red/orange/green base
  *   - Row line 1 = ID + DLC; line 2 = bytes 0-3 + "FD" flag; line 3 = bytes 4-7 + TX/RX direction tag
  *   - Detail overlay (double click): large single-frame detail, 4 bytes per line; 64B scrollable (long press)
  *   - Interaction driven by lv_ui_pages: list long press = select frame, double click = enter detail;
  *     detail long press = scroll down, double click = back
  *
  * Data source: ui_data_get_history() -- read-only snapshot of the ring buffer filled
  *   by the example-local CAN proxy (depth 16); cumulative count ui_data_get_rx_count().
  ******************************************************************************
  */
#include "lv_ui_frames.h"
#include "ui_data.h"
#include <stdio.h>
#include <string.h>

/* Converted fonts */
LV_FONT_DECLARE(lv_font_msb_14);
LV_FONT_DECLARE(lv_font_mb_16);
LV_FONT_DECLARE(lv_font_sb_11);
LV_FONT_DECLARE(lv_font_sb_10);

/* ---- Design tokens (colored cards + white text) ---- */
#define C_BORDER    lv_color_hex(0xFFFFFF)   /* card border: white */
#define C_INK_PRI   lv_color_hex(0x1F1E1B)   /* header primary ink */
#define C_INK_SEC   lv_color_hex(0x5F5B52)   /* header secondary ink */
#define C_INK_MUT   lv_color_hex(0xA09A8D)   /* header muted ink */
#define C_ON        lv_color_hex(0xFFFFFF)   /* card text white */
#define C_ACC_NEW   lv_color_hex(0xDC2626)   /* newest frame red base */
#define C_ACC_MID   lv_color_hex(0xF57C00)   /* next-newest frame orange base */
#define C_ACC_OLD   lv_color_hex(0x16A34A)   /* older frame green base */

/* Detail long-press scroll step (px): about one screen per press, wraps to top at the end */
#define DETAIL_SCROLL_STEP  120

/* Row age fade-out */
static const lv_opa_t s_age_opa[3] = { LV_OPA_COVER, LV_OPA_60, LV_OPA_40 };

typedef struct
{
  lv_obj_t *card;
  lv_obj_t *bar;
  lv_obj_t *id;
  lv_obj_t *dlc;
  lv_obj_t *d1;
  lv_obj_t *d2;
  lv_obj_t *flag;
  lv_obj_t *dir;      /* TX/RX direction tag (line 3 right, white text) */
  char      id_last[12];
  char      dlc_last[4];
  char      d1_last[24];
  char      d2_last[24];
  char      flag_last[4];
  char      dir_last[4];
  uint8_t   id_small;   /* whether ID currently uses the narrow font (>=8 digit extended ID) */
} frow_t;

static frow_t     s_fr[3];
static lv_obj_t  *s_scr    = NULL;
static lv_obj_t  *s_tot    = NULL;   /* header right: cumulative count / selected "i/N" */
static char       s_tot_last[12];

/* Detail overlay */
static lv_obj_t  *s_detail = NULL;
static lv_obj_t  *s_d_id   = NULL;
static lv_obj_t  *s_d_dir  = NULL;   /* TX/RX direction tag (white text) */
static lv_obj_t  *s_d_meta = NULL;
static lv_obj_t  *s_d_scroll = NULL;  /* data scroll container (with scrollbar) */
static lv_obj_t  *s_d_grid = NULL;

static uint8_t    s_frozen       = 0u;   /* 1 = list frozen (select/detail state) */
static uint8_t    s_sel          = 0u;   /* selection cursor 0..2 */
static uint8_t    s_valid_cnt    = 0u;   /* valid frame count in the current list */
static uint8_t    s_detail_open  = 0u;
static lv_timer_t *s_timer       = NULL;

/* ------------------------------------------------------------------ */
/* Text construction                                                    */
/* ------------------------------------------------------------------ */

/** Value compaction (same as page-1 fmt_count): <10000 as-is / 10k..999.9k / M / G */
static void fmt_count(char *out, size_t cap, uint32_t v)
{
  if (v >= 1000000000u)
  {
    (void)snprintf(out, cap, "%lu.%02luG", (unsigned long)(v / 1000000000u),
                   (unsigned long)((v % 1000000000u) / 10000000u));
  }
  else if (v >= 100000000u)
  {
    (void)snprintf(out, cap, "%luM", (unsigned long)(v / 1000000u));
  }
  else if (v >= 1000000u)
  {
    (void)snprintf(out, cap, "%lu.%luM", (unsigned long)(v / 1000000u),
                   (unsigned long)((v % 1000000u) / 100000u));
  }
  else if (v >= 10000u)
  {
    (void)snprintf(out, cap, "%lu.%luk", (unsigned long)(v / 1000u),
                   (unsigned long)((v % 1000u) / 100u));
  }
  else
  {
    (void)snprintf(out, cap, "%lu", (unsigned long)v);
  }
}

/** Write <=4 bytes as "XX XX XX XX" (no trailing spaces, empty string when empty) */
static void fmt_4bytes(char *out, const uint8_t *d, uint8_t n)
{
  uint8_t i;
  char *p = out;

  for (i = 0u; i < n; i++)
  {
    if (i != 0u)
    {
      *p++ = ' ';
    }
    p += sprintf(p, "%02X", d[i]);
  }
  *p = '\0';
}

/** ID text: EXT %07lX (29-bit fills 8 digits), STD %03lX */
static void fmt_id(char *out, size_t cap, uint32_t id, uint8_t is_ext)
{
  if (is_ext != 0u)
  {
    (void)snprintf(out, cap, "%07lX", (unsigned long)id);
  }
  else
  {
    (void)snprintf(out, cap, "%03lX", (unsigned long)id);
  }
}

/* ------------------------------------------------------------------ */
/* Row content application (write only on change)                       */
/* ------------------------------------------------------------------ */

static void apply_row(uint8_t i, const ui_hist_t *h)
{
  frow_t *r = &s_fr[i];
  char buf[32];
  uint8_t small;
  uint8_t n;

  /* ID (>=8 digit extended ID uses the narrow font to avoid overlapping the DLC area) */
  fmt_id(buf, sizeof(buf), h->id, h->ext ? 1u : 0u);
  small = (strlen(buf) >= 8u) ? 1u : 0u;
  if ((strcmp(r->id_last, buf) != 0) || (r->id_small != small))
  {
    (void)strcpy(r->id_last, buf);
    r->id_small = small;
    lv_label_set_text(r->id, buf);
    lv_obj_set_style_text_font(r->id,
                               (small != 0u) ? &lv_font_sb_11 : &lv_font_msb_14,
                               LV_PART_MAIN);
  }

  /* DLC */
  (void)snprintf(buf, sizeof(buf), "%u", (unsigned)h->len);
  if (strcmp(r->dlc_last, buf) != 0)
  {
    (void)strcpy(r->dlc_last, buf);
    lv_label_set_text(r->dlc, buf);
  }

  /* Bytes 0-3 */
  n = (h->len > 4u) ? 4u : h->len;
  fmt_4bytes(buf, h->data, n);
  if (strcmp(r->d1_last, buf) != 0)
  {
    (void)strcpy(r->d1_last, buf);
    lv_label_set_text(r->d1, buf);
  }

  /* Bytes 4-7 */
  if (h->len > 4u)
  {
    n = (h->len - 4u > 4u) ? 4u : (h->len - 4u);
    fmt_4bytes(buf, h->data + 4u, n);
  }
  else
  {
    buf[0] = '\0';
  }
  if (strcmp(r->d2_last, buf) != 0)
  {
    (void)strcpy(r->d2_last, buf);
    lv_label_set_text(r->d2, buf);
  }

  /* FD flag */
  {
    const char *f = (h->fd != 0u) ? "FD" : "";
    if (strcmp(r->flag_last, f) != 0)
    {
      (void)strcpy(r->flag_last, f);
      lv_label_set_text(r->flag, f);
    }
  }

  /* TX/RX direction tag (white text, marked by text only) */
  {
    const char *d = (h->dir == UI_DIR_TX) ? "TX" : "RX";

    if (strcmp(r->dir_last, d) != 0)
    {
      (void)strcpy(r->dir_last, d);
      lv_label_set_text(r->dir, d);
    }
  }
}

static void clear_row(uint8_t i)
{
  frow_t *r = &s_fr[i];

  if (r->id_last[0] != '\0')
  {
    r->id_last[0] = '\0';
    lv_label_set_text(r->id, "");
  }
  if (r->dlc_last[0] != '\0')
  {
    r->dlc_last[0] = '\0';
    lv_label_set_text(r->dlc, "");
  }
  if (r->d1_last[0] != '\0')
  {
    r->d1_last[0] = '\0';
    lv_label_set_text(r->d1, "");
  }
  if (r->d2_last[0] != '\0')
  {
    r->d2_last[0] = '\0';
    lv_label_set_text(r->d2, "");
  }
  if (r->flag_last[0] != '\0')
  {
    r->flag_last[0] = '\0';
    lv_label_set_text(r->flag, "");
  }
  if (r->dir_last[0] != '\0')
  {
    r->dir_last[0] = '\0';
    lv_label_set_text(r->dir, "");
  }
}

/** Row visual: age fade-out + frozen-state selection highlight (selected row not dimmed, border white 30%) */
static void apply_rows_visual(void)
{
  uint8_t i;

  for (i = 0u; i < 3u; i++)
  {
    uint8_t selected = (s_frozen != 0u) && (i == s_sel);

    lv_obj_set_style_opa(s_fr[i].card,
                         selected ? LV_OPA_COVER : s_age_opa[i], LV_PART_MAIN);
    lv_obj_set_style_border_opa(s_fr[i].card,
                                selected ? LV_OPA_30 : LV_OPA_10, LV_PART_MAIN);
  }
}

static void hdr_apply(const char *txt)
{
  if (strcmp(s_tot_last, txt) != 0)
  {
    (void)strcpy(s_tot_last, txt);
    lv_label_set_text(s_tot, txt);
  }
}

/** Select-state header: shows the selection cursor "i/N" (replaces the "HOLD" hint) */
static void hdr_sel(void)
{
  char buf[8];

  (void)snprintf(buf, sizeof(buf), "%u/%u",
                 (unsigned)(s_sel + 1u), (unsigned)s_valid_cnt);
  hdr_apply(buf);
}

/* ------------------------------------------------------------------ */
/* List refresh (5 Hz, skipped in frozen state)                         */
/* ------------------------------------------------------------------ */

static void frames_update(void)
{
  ui_hist_t hist[3];
  uint8_t n;
  uint8_t i;
  char buf[12];

  if (s_frozen != 0u)
  {
    return;
  }

  n = ui_data_get_history(hist, 3u);
  s_valid_cnt = n;

  for (i = 0u; i < 3u; i++)
  {
    if (i < n)
    {
      apply_row(i, &hist[i]);
    }
    else
    {
      clear_row(i);
    }
  }

  fmt_count(buf, sizeof(buf), ui_data_get_rx_count());
  hdr_apply(buf);
}

static void frames_timer_cb(lv_timer_t *t)
{
  (void)t;
  frames_update();
}

/* ------------------------------------------------------------------ */
/* Detail overlay                                                       */
/* ------------------------------------------------------------------ */

static void detail_fill(const ui_hist_t *h)
{
  char id[12];
  char meta[32];
  char grid[256];
  uint8_t small;
  uint8_t nrows;
  uint8_t r;
  uint8_t i;
  int   len;
  char *p = grid;
  uint8_t is_ext = h->ext;
  uint8_t is_tx  = (h->dir == UI_DIR_TX) ? 1u : 0u;

  /* ID: standard frame Bold16, extended frame (8 digits) shrunk to SemiBold14 to avoid the direction tag */
  fmt_id(id, sizeof(id), h->id, is_ext);
  small = (strlen(id) >= 8u) ? 1u : 0u;
  lv_label_set_text(s_d_id, id);
  lv_obj_set_style_text_font(s_d_id,
                             (small != 0u) ? &lv_font_msb_14 : &lv_font_mb_16,
                             LV_PART_MAIN);

  /* TX/RX direction tag (white text) */
  lv_label_set_text(s_d_dir, is_tx ? "TX" : "RX");

  /* Meta info: "%uB" + " FD" + " EXT" */
  len = sprintf(meta, "%uB", (unsigned)h->len);
  if (h->fd != 0u)
  {
    len += sprintf(meta + len, " FD");
  }
  if (is_ext != 0u)
  {
    len += sprintf(meta + len, " EXT");
  }
  (void)len;
  lv_label_set_text(s_d_meta, meta);

  /* Data grid: 4 bytes per line (large font for readability), \n line breaks; 8B two lines, 64B sixteen lines */
  grid[0] = '\0';
  p = grid;
  nrows = (uint8_t)((h->len + 3u) / 4u);
  for (r = 0u; r < nrows; r++)
  {
    if (r != 0u)
    {
      *p++ = '\n';
    }
    for (i = 0u; i < 4u; i++)
    {
      uint8_t bi = (uint8_t)(r * 4u + i);
      if (bi >= h->len)
      {
        break;
      }
      if (i != 0u)
      {
        *p++ = ' ';
      }
      p += sprintf(p, "%02X", h->data[bi]);
    }
  }
  *p = '\0';
  lv_label_set_text(s_d_grid, grid);

  /* Scroll back to top each time it opens (new frame read from the beginning) */
  lv_obj_scroll_to_y(s_d_scroll, 0, LV_ANIM_OFF);
}

/* ------------------------------------------------------------------ */
/* External interaction (driven by lv_ui_pages)                         */
/* ------------------------------------------------------------------ */

void lv_ui_frames_select_next(void)
{
  uint8_t n = s_valid_cnt;

  if (n == 0u)
  {
    return;
  }
  s_frozen = 1u;
  s_sel = (uint8_t)((s_sel + 1u) % n);
  apply_rows_visual();
  hdr_sel();
}

void lv_ui_frames_open_detail(void)
{
  ui_hist_t hist[3];
  uint8_t n;

  if (s_detail_open != 0u)
  {
    return;
  }
  n = ui_data_get_history(hist, 3u);
  if (s_sel >= n)
  {
    return;   /* no valid frame */
  }

  s_frozen       = 1u;
  s_detail_open  = 1u;
  detail_fill(&hist[s_sel]);
  lv_obj_clear_flag(s_detail, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(s_detail);
}

void lv_ui_frames_close_detail(void)
{
  if (s_detail_open == 0u)
  {
    return;
  }
  s_detail_open = 0u;
  lv_obj_add_flag(s_detail, LV_OBJ_FLAG_HIDDEN);
  hdr_sel();   /* back to the list still in frozen select state (header shows i/N) */
}

/** Detail long press: scroll the data grid down one screen, wrap to top at the end (ignored if content fits) */
void lv_ui_frames_detail_scroll(void)
{
  int32_t max;
  int32_t cur;

  if (s_detail_open == 0u)
  {
    return;
  }
  max = lv_obj_get_scroll_bottom(s_d_scroll);
  if (max <= 0)
  {
    return;   /* fits on one screen, no scrolling needed (scrollbar also hidden) */
  }
  cur = lv_obj_get_scroll_y(s_d_scroll);
  if (cur >= max)
  {
    lv_obj_scroll_to_y(s_d_scroll, 0, LV_ANIM_ON);
  }
  else
  {
    int32_t next = cur + DETAIL_SCROLL_STEP;
    lv_obj_scroll_to_y(s_d_scroll, (next > max) ? max : next, LV_ANIM_ON);
  }
}

uint8_t lv_ui_frames_is_detail_open(void)
{
  return s_detail_open;
}

/* ------------------------------------------------------------------ */
/* Page construction                                                    */
/* ------------------------------------------------------------------ */

/** One frame row: 116x68 r10 @ (2, top); newest row red base, others gray base; white text */
static void row_create(int16_t top, uint8_t idx)
{
  frow_t  *r = &s_fr[idx];
  lv_obj_t *card = lv_obj_create(s_scr);

  r->card = card;
  lv_obj_remove_style_all(card);
  lv_obj_set_size(card, 116, 68);
  lv_obj_set_pos(card, 2, top);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_radius(card, 10, LV_PART_MAIN);
  lv_obj_set_style_bg_color(card,
                            (idx == 0u) ? C_ACC_NEW : (idx == 1u) ? C_ACC_MID : C_ACC_OLD,
                            LV_PART_MAIN);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
  lv_obj_set_style_border_color(card, C_BORDER, LV_PART_MAIN);
  lv_obj_set_style_border_opa(card, LV_OPA_20, LV_PART_MAIN);
  lv_obj_set_style_pad_all(card, 0, LV_PART_MAIN);

  /* White accent bar 6x40 r2 @ (8,14) */
  r->bar = lv_obj_create(card);
  lv_obj_remove_style_all(r->bar);
  lv_obj_set_size(r->bar, 6, 40);
  lv_obj_set_pos(r->bar, 8, 14);
  lv_obj_clear_flag(r->bar, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_radius(r->bar, 2, LV_PART_MAIN);
  lv_obj_set_style_bg_color(r->bar, C_ON, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(r->bar, LV_OPA_40, LV_PART_MAIN);

  /* ID (SemiBold14 white, dynamically switched to narrow font at >=8 digits) @ (14,6) */
  r->id = lv_label_create(card);
  lv_obj_set_style_text_font(r->id, &lv_font_msb_14, LV_PART_MAIN);
  lv_obj_set_style_text_color(r->id, C_ON, LV_PART_MAIN);
  lv_label_set_text(r->id, "");
  lv_obj_set_pos(r->id, 14, 6);

  /* DLC (SemiBold11 white) top right */
  r->dlc = lv_label_create(card);
  lv_obj_set_style_text_font(r->dlc, &lv_font_sb_11, LV_PART_MAIN);
  lv_obj_set_style_text_color(r->dlc, C_ON, LV_PART_MAIN);
  lv_label_set_text(r->dlc, "");
  lv_obj_align(r->dlc, LV_ALIGN_TOP_RIGHT, -9, 7);

  /* Bytes 0-3 (SemiBold11 white) @ (14,28) */
  r->d1 = lv_label_create(card);
  lv_obj_set_style_text_font(r->d1, &lv_font_sb_11, LV_PART_MAIN);
  lv_obj_set_style_text_color(r->d1, C_ON, LV_PART_MAIN);
  lv_label_set_text(r->d1, "");
  lv_obj_set_pos(r->d1, 14, 28);

  /* Bytes 4-7 @ (14,45) */
  r->d2 = lv_label_create(card);
  lv_obj_set_style_text_font(r->d2, &lv_font_sb_11, LV_PART_MAIN);
  lv_obj_set_style_text_color(r->d2, C_ON, LV_PART_MAIN);
  lv_label_set_text(r->d2, "");
  lv_obj_set_pos(r->d2, 14, 45);

  /* FD flag (SemiBold10 white) line 2 right */
  r->flag = lv_label_create(card);
  lv_obj_set_style_text_font(r->flag, &lv_font_sb_10, LV_PART_MAIN);
  lv_obj_set_style_text_color(r->flag, C_ON, LV_PART_MAIN);
  lv_label_set_text(r->flag, "");
  lv_obj_align(r->flag, LV_ALIGN_TOP_RIGHT, -9, 28);

  /* TX/RX direction tag (SemiBold10 white) line 3 right */
  r->dir = lv_label_create(card);
  lv_obj_set_style_text_font(r->dir, &lv_font_sb_10, LV_PART_MAIN);
  lv_obj_set_style_text_color(r->dir, C_ON, LV_PART_MAIN);
  lv_label_set_text(r->dir, "");
  lv_obj_align(r->dir, LV_ALIGN_TOP_RIGHT, -9, 45);

  r->id_last[0]   = '\0';
  r->dlc_last[0]  = '\0';
  r->d1_last[0]   = '\0';
  r->d2_last[0]   = '\0';
  r->flag_last[0] = '\0';
  r->dir_last[0]  = '\0';
  r->id_small     = 0u;
}

static void detail_create(void)
{
  lv_obj_t *sep;

  s_detail = lv_obj_create(s_scr);
  lv_obj_remove_style_all(s_detail);
  lv_obj_set_size(s_detail, 116, 232);
  lv_obj_set_pos(s_detail, 2, 4);
  lv_obj_clear_flag(s_detail, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_radius(s_detail, 10, LV_PART_MAIN);
  lv_obj_set_style_bg_color(s_detail, C_ACC_NEW, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_detail, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(s_detail, 1, LV_PART_MAIN);
  lv_obj_set_style_border_color(s_detail, C_BORDER, LV_PART_MAIN);
  lv_obj_set_style_border_opa(s_detail, LV_OPA_10, LV_PART_MAIN);
  lv_obj_set_style_pad_all(s_detail, 0, LV_PART_MAIN);

  /* ID left (standard Bold16 / extended SemiBold14, switched dynamically in fill) */
  s_d_id = lv_label_create(s_detail);
  lv_obj_set_style_text_font(s_d_id, &lv_font_mb_16, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_d_id, C_ON, LV_PART_MAIN);
  lv_label_set_text(s_d_id, "");
  lv_obj_set_pos(s_d_id, 9, 7);

  /* TX/RX direction tag (msb_14 white) top right */
  s_d_dir = lv_label_create(s_detail);
  lv_obj_set_style_text_font(s_d_dir, &lv_font_msb_14, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_d_dir, C_ON, LV_PART_MAIN);
  lv_label_set_text(s_d_dir, "");
  lv_obj_align(s_d_dir, LV_ALIGN_TOP_RIGHT, -9, 9);

  /* Meta info (sb_11 white): "%uB / FD / EXT" */
  s_d_meta = lv_label_create(s_detail);
  lv_obj_set_style_text_font(s_d_meta, &lv_font_sb_11, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_d_meta, C_ON, LV_PART_MAIN);
  lv_label_set_text(s_d_meta, "");
  lv_obj_set_pos(s_d_meta, 9, 31);

  /* Separator line 92x1 white 30% */
  sep = lv_obj_create(s_detail);
  lv_obj_remove_style_all(sep);
  lv_obj_set_size(sep, 92, 1);
  lv_obj_set_pos(sep, 9, 47);
  lv_obj_clear_flag(sep, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(sep, C_BORDER, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(sep, LV_OPA_30, LV_PART_MAIN);

  /* Data scroll container (vertical scroll + thin right scrollbar; scrollbar auto-hides when content fits) */
  s_d_scroll = lv_obj_create(s_detail);
  lv_obj_remove_style_all(s_d_scroll);
  lv_obj_set_size(s_d_scroll, 102, 174);
  lv_obj_set_pos(s_d_scroll, 4, 52);
  lv_obj_set_scroll_dir(s_d_scroll, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(s_d_scroll, LV_SCROLLBAR_MODE_ON);
  lv_obj_set_style_bg_opa(s_d_scroll, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_border_width(s_d_scroll, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(s_d_scroll, 0, LV_PART_MAIN);
  /* Scrollbar style: 3px round white */
  lv_obj_set_style_bg_color(s_d_scroll, C_ON, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(s_d_scroll, LV_OPA_40, LV_PART_SCROLLBAR);
  lv_obj_set_style_width(s_d_scroll, 3, LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(s_d_scroll, LV_RADIUS_CIRCLE, LV_PART_SCROLLBAR);
  lv_obj_set_style_pad_right(s_d_scroll, 1, LV_PART_SCROLLBAR);

  /* Data grid (msb_14 white, 4 bytes per line) */
  s_d_grid = lv_label_create(s_d_scroll);
  lv_obj_set_style_text_font(s_d_grid, &lv_font_msb_14, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_d_grid, C_ON, LV_PART_MAIN);
  lv_obj_set_style_text_line_space(s_d_grid, 5, LV_PART_MAIN);
  lv_label_set_text(s_d_grid, "");
  lv_obj_align(s_d_grid, LV_ALIGN_TOP_LEFT, 2, 0);

  lv_obj_add_flag(s_detail, LV_OBJ_FLAG_HIDDEN);   /* hidden by default */
}

lv_obj_t *lv_ui_frames_create(void)
{
  static const int16_t tops[3] = { 28, 100, 172 };
  lv_obj_t *txt;
  uint8_t i;

  s_scr = lv_obj_create(NULL);
  lv_obj_set_style_bg_color(s_scr, lv_color_hex(0xEBE9E2), LV_PART_MAIN);
  lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);

  /* Header "FRAMES" + cumulative frame count on the right */
  txt = lv_label_create(s_scr);
  lv_obj_set_style_text_font(txt, &lv_font_msb_14, LV_PART_MAIN);
  lv_obj_set_style_text_color(txt, C_INK_PRI, LV_PART_MAIN);
  lv_label_set_text(txt, "FRAMES");
  lv_obj_set_pos(txt, 8, 5);

  s_tot = lv_label_create(s_scr);
  lv_obj_set_style_text_font(s_tot, &lv_font_msb_14, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_tot, C_INK_MUT, LV_PART_MAIN);
  lv_label_set_text(s_tot, "0");
  lv_obj_align(s_tot, LV_ALIGN_TOP_RIGHT, -8, 5);
  s_tot_last[0] = '\0';

  for (i = 0u; i < 3u; i++)
  {
    row_create(tops[i], i);
  }
  apply_rows_visual();

  detail_create();

  s_timer = lv_timer_create(frames_timer_cb, 200, NULL);   /* 5 Hz */
  lv_timer_pause(s_timer);

  return s_scr;
}

void lv_ui_frames_set_active(uint8_t active)
{
  if (active != 0u)
  {
    if (s_timer != NULL)
    {
      lv_timer_resume(s_timer);
    }
  }
  else
  {
    if (s_timer != NULL)
    {
      lv_timer_pause(s_timer);
    }
    /* Switched away: restore initial state (unfreeze/close detail/reset cursor/reset list fade-out) */
    s_frozen      = 0u;
    s_sel         = 0u;
    s_detail_open = 0u;
    lv_obj_add_flag(s_detail, LV_OBJ_FLAG_HIDDEN);
    apply_rows_visual();
  }
}