/*
 * round-display-touch - Seeed Round Display for XIAO (104030087) minimal
 * touch app: every touch switches the panel to the next colour of a
 * fixed palette. One full-screen fill per touch, nothing else - the loop
 * is free for the touch poll, so the response is the controller's own
 * report latency (one ~13 ms period) plus the fill (~110 ms at 12 MHz).
 *
 * Hardware: the shield plugs straight onto the XIAO seat. LCD on SPI1
 * (D8/D9/D10 = PA5/PA6/PA7); LCD_CS = D1 (PA1), D/C = D3 (PA3), backlight
 * = D6 (PB10, active HIGH), TF_CS = D2 parked HIGH; the touch controller
 * sits on I2C1 (D4/D5 = PC19/PC18, full remap) at 0x2E with its IRQ on D7
 * (PB11, active LOW). Console is USB CDC only - D6/D7 collide with
 * USART1 while the shield is attached, so Serial must stay untouched and
 * board_build.usb_cdc must stay enabled (disabled = Serial falls back to
 * USART1 and takes PB10/PB11).
 *
 * Boot sequence: backlight pulse, the exact 49-command Seeed TFT_eSPI
 * GC9A01 init sequence at 375 kHz, the first colour fill, the touch probe
 * (address, burst read, bare read, IRQ level - diagnostic only: the
 * controller NACKs while asleep until first touched).
 *
 * Touch model (bench facts from the touch-scan sample): ~75 Hz reports,
 * INT low for the whole touch, a controller that NACKs while asleep. The
 * IRQ line is polled every loop pass; a poll reads the 5-byte report twice
 * 1 ms apart (burst form, Seeed's bare requestFrom as the fallback) and
 * keeps it only if both reads agree - the report bytes update one by one,
 * and the lift-off frame (Y = 1, still "pressed") lasts under a
 * millisecond. The first confirmed report of a touch fires the fill at
 * once (not on release - that is the shortest path from finger to
 * pixel); the touch is then inert until it releases and 150 ms have
 * passed, so one touch is one colour. +TOUCH:PRESS carries the reported
 * coordinates, +HB the loop rate - the responsiveness ledger.
 */
#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include "SPI.h"
#include "xiao_round_display.h"

#define FW_NAME       "round-display-touch"

/* SPI taps on this platform: 48 MHz PCLK / 2..256 -> 24/12/6/3/1.5/750k/375k.
 * 375 kHz for the LCD bring-up (reference sample tap), 12 MHz for pixels. */
#define LCD_INIT_HZ   375000U
#define LCD_DATA_HZ   12000000U

/* GC9A01 registers used outside the init table (commands, not data). */
#define GC9A01_CASET  0x2A
#define GC9A01_RASET  0x2B
#define GC9A01_RAMWR  0x2C

/* A touch re-arms 150 ms after it releases (contact bounce). */
#define REARM_MS      150U

/* ---------------------------------------------------------------- console */

/* USB CDC (core stack): D6/D7 are backlight/touch-IRQ on the shield, so
 * the hardware USART must not be used while the shield is attached. */
static void print_line(const char *s)
{
    Serial.println(s);
}

/* ------------------------------------------------------- init command table */

/* Exact command order and payloads from SeeedStudio_TFT_eSPI
 * GC9A01_Init.h, as ported and hardware-verified by the reference sample. */
struct lcd_cmd {
    uint8_t cmd;
    const uint8_t *data;
    uint8_t len;
    uint16_t delay_ms;
};

static const uint8_t d_b6[]  = { 0x00, 0x20 };
static const uint8_t d_90[]  = { 0x08, 0x08, 0x08, 0x08 };
static const uint8_t d_ff3[] = { 0x60, 0x01, 0x04 };
static const uint8_t d_e1[]  = { 0x10, 0x0e };
static const uint8_t d_df[]  = { 0x21, 0x0c, 0x02 };
static const uint8_t d_f0[]  = { 0x45, 0x09, 0x08, 0x08, 0x26, 0x2a };
static const uint8_t d_f1[]  = { 0x43, 0x70, 0x72, 0x36, 0x37, 0x6f };
static const uint8_t d_ed[]  = { 0x1b, 0x0b };
static const uint8_t d_70[]  = { 0x07, 0x07, 0x04, 0x0e, 0x0f, 0x09, 0x07, 0x08, 0x03 };
static const uint8_t d_62[]  = { 0x18, 0x0d, 0x71, 0xed, 0x70, 0x70,
                                 0x18, 0x0f, 0x71, 0xef, 0x70, 0x70 };
static const uint8_t d_63[]  = { 0x18, 0x11, 0x71, 0xf1, 0x70, 0x70,
                                 0x18, 0x13, 0x71, 0xf3, 0x70, 0x70 };
static const uint8_t d_64[]  = { 0x28, 0x29, 0xf1, 0x01, 0xf1, 0x00, 0x07 };
static const uint8_t d_66[]  = { 0x3c, 0x00, 0xcd, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00 };
static const uint8_t d_67[]  = { 0x00, 0x3c, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10, 0x32, 0x98 };
static const uint8_t d_74[]  = { 0x10, 0x85, 0x80, 0x00, 0x00, 0x4e, 0x00 };
static const uint8_t d_98[]  = { 0x3e, 0x07 };
static const uint8_t d_eb[]  = { 0x14 };
static const uint8_t d_84[]  = { 0x40 };
static const uint8_t d_ff1[] = { 0xff };
static const uint8_t d_88[]  = { 0x0a };
static const uint8_t d_89[]  = { 0x21 };
static const uint8_t d_8b[]  = { 0x80 };
static const uint8_t d_8c[]  = { 0x01 };
static const uint8_t d_c3[]  = { 0x13 };
static const uint8_t d_c9[]  = { 0x22 };
static const uint8_t d_be[]  = { 0x11 };
static const uint8_t d_ae[]  = { 0x77 };
static const uint8_t d_cd[]  = { 0x63 };
static const uint8_t d_e8[]  = { 0x34 };
static const uint8_t d_3a[]  = { 0x05 };
static const uint8_t d_06[]  = { 0x06 };
static const uint8_t d_00[]  = { 0x00 };

#define C0(c)        { (c), NULL, 0, 0 }
#define C1(c, p)     { (c), (p), 1, 0 }
#define CN(c, p)     { (c), (p), (uint8_t)sizeof(p), 0 }

static const struct lcd_cmd gc9a01_init[] = {
    C0(0xef), C1(0xeb, d_eb), C0(0xfe),
    C0(0xef), C1(0xeb, d_eb), C1(0x84, d_84),
    C1(0x85, d_ff1), C1(0x86, d_ff1), C1(0x87, d_ff1), C1(0x88, d_88),
    C1(0x89, d_89), C1(0x8a, d_00), C1(0x8b, d_8b),
    C1(0x8c, d_8c), C1(0x8d, d_8c),
    C1(0x8e, d_ff1), C1(0x8f, d_ff1),
    CN(0xb6, d_b6), C1(0x3a, d_3a),
    CN(0x90, d_90), C1(0xbd, d_06),
    C1(0xbc, d_00), CN(0xff, d_ff3),
    C1(0xc3, d_c3), C1(0xc4, d_c3),
    C1(0xc9, d_c9), C1(0xbe, d_be),
    CN(0xe1, d_e1),
    CN(0xdf, d_df),
    CN(0xf0, d_f0),
    CN(0xf1, d_f1),
    CN(0xf2, d_f0),
    CN(0xf3, d_f1),
    CN(0xed, d_ed), C1(0xae, d_ae),
    C1(0xcd, d_cd), CN(0x70, d_70),
    C1(0xe8, d_e8), CN(0x62, d_62),
    CN(0x63, d_63),
    CN(0x64, d_64),
    CN(0x66, d_66),
    CN(0x67, d_67),
    CN(0x74, d_74),
    CN(0x98, d_98), C0(0x35),
    C0(0x21),
    { 0x11, NULL, 0, 120 },    /* sleep out */
    { 0x29, NULL, 0, 20 },     /* display on */
};
#define GC9A01_INIT_LEN ((uint16_t)(sizeof(gc9a01_init) / sizeof(gc9a01_init[0])))

/* ------------------------------------------------------------- LCD plumbing */

static void lcd_select(void)  { digitalWrite(RD_LCD_CS, LOW); }
static void lcd_deselect(void){ digitalWrite(RD_LCD_CS, HIGH); }

/* Bulk SPI1 write straight on the peripheral. The Arduino SPI library's
 * byte loop costs ~6 us per byte on this core (three 64-bit GetTick()
 * timeout checks per byte), which capped a full fill at ~690 ms on the
 * bench although the bus runs at 12 MHz. This is the library's own
 * one-byte-in-flight sequence (TXE -> DR -> RXNE -> read DR) without that
 * overhead: ~1 us a byte, ~110 ms a fill. The data register is never
 * preloaded with a second byte - a USB ISR landing between two bytes
 * would then overrun the receiver, and the first build of this loop hung
 * the panel fill that way. Every wait is bounded (spin count), so a stuck
 * flag aborts the transfer instead of the firmware.
 * beginTransaction() has configured the peripheral; this only feeds it. */
#define SPI_WAIT_SPINS  200000U   /* ~4M cycles, ~80 ms at 48 MHz */

static int spi_wait_flag(uint32_t mask, uint8_t set)
{
    uint32_t spins = SPI_WAIT_SPINS;

    while (((SPI1->STATR & mask) != 0) != (set != 0)) {
        if (--spins == 0) {
            return -1;
        }
    }
    return 0;
}

/* Returns 0, or -1 when a flag stuck (transfer aborted). */
static int spi_write(const uint8_t *p, uint32_t n)
{
    while (n--) {
        if (spi_wait_flag(SPI_STATR_TXE, 1) != 0) {
            return -1;
        }
        SPI1->DATAR = *p++;
        if (spi_wait_flag(SPI_STATR_RXNE, 1) != 0) {
            return -1;
        }
        (void)SPI1->DATAR;                    /* full duplex: drain what came in */
    }
    return spi_wait_flag(SPI_STATR_BSY, 0);
}

/* One command byte (D/C low) optionally followed by data (D/C high),
 * inside a single CS-low window. */
static void lcd_cmd_data(uint8_t cmd, const uint8_t *data, uint16_t len)
{
    int r;

    lcd_select();
    digitalWrite(RD_LCD_DC, LOW);
    r = spi_write(&cmd, 1);
    if (len && r == 0) {
        digitalWrite(RD_LCD_DC, HIGH);
        r = spi_write(data, len);
    }
    lcd_deselect();
    if (r != 0) {
        print_line("+SPI:TIMEOUT=CMD (flag stuck, transfer aborted)");
    }
}

/* Run the full init table at the bring-up tap. */
static void lcd_init_sequence(void)
{
    SPI.beginTransaction(SPISettings(LCD_INIT_HZ, MSBFIRST, SPI_MODE0));
    for (uint16_t i = 0; i < GC9A01_INIT_LEN; i++) {
        lcd_cmd_data(gc9a01_init[i].cmd, gc9a01_init[i].data, gc9a01_init[i].len);
        if (gc9a01_init[i].delay_ms) {
            delay(gc9a01_init[i].delay_ms);
        }
    }
    SPI.endTransaction();
}

/* ------------------------------------------------------------ colour fills */

/* The palette a touch cycles through (RGB565, big-endian on the wire). */
static const struct { const char *name; uint16_t rgb565; } palette[] = {
    { "RED",     0xF800 }, { "GREEN",   0x07E0 }, { "BLUE",    0x001F },
    { "YELLOW",  0xFFE0 }, { "CYAN",    0x07FF }, { "MAGENTA", 0xF81F },
    { "WHITE",   0xFFFF }, { "DARKGREY", 0x2104 },
};
#define PALETTE_LEN ((uint8_t)(sizeof(palette) / sizeof(palette[0])))
static uint8_t palette_i;

static uint8_t row_fill[RD_LCD_W * 2];   /* one row of the current colour */

/* One full-screen fill through a single RAMWR window (~110 ms at 12 MHz). */
static int lcd_fill(uint16_t rgb565)
{
    uint8_t ramwr = GC9A01_RAMWR;
    int r = 0;

    for (uint16_t i = 0; i < RD_LCD_W; i++) {
        row_fill[2U * i] = (uint8_t)(rgb565 >> 8);
        row_fill[2U * i + 1] = (uint8_t)(rgb565 & 0xFF);
    }
    SPI.beginTransaction(SPISettings(LCD_DATA_HZ, MSBFIRST, SPI_MODE0));
    {
        uint8_t win[4] = { 0, 0, (uint8_t)((RD_LCD_W - 1) >> 8), (uint8_t)(RD_LCD_W - 1) };

        lcd_cmd_data(GC9A01_CASET, win, 4);
        lcd_cmd_data(GC9A01_RASET, win, 4);
    }
    lcd_select();
    digitalWrite(RD_LCD_DC, LOW);
    r = spi_write(&ramwr, 1);
    digitalWrite(RD_LCD_DC, HIGH);
    for (uint16_t y = 0; y < RD_LCD_H && r == 0; y++) {
        r = spi_write(row_fill, sizeof(row_fill));
    }
    lcd_deselect();
    SPI.endTransaction();
    if (r != 0) {
        print_line("+SPI:TIMEOUT=FILL (flag stuck, transfer aborted)");
    }
    return r;
}

/* ---------------------------------------------------------------- touch */

static uint8_t touch_bare;            /* 1 = bare read form (see header) */
static uint8_t touch_down;            /* a touch is in progress (fired) */
static uint32_t rearm_ms;             /* touches before this are ignored */

/* Read the report in the current form; on failure the other form gets
 * one chance and becomes the current form if it answers. */
static int touch_read(uint8_t rep[CHSC6X_REPORT_LEN])
{
    int r = touch_bare ? chsc6x_read_bare(rep) : chsc6x_read(rep);

    if (r != 0) {
        uint8_t alt[CHSC6X_REPORT_LEN];
        int ra = touch_bare ? chsc6x_read(alt) : chsc6x_read_bare(alt);

        if (ra == 0) {
            memcpy(rep, alt, sizeof(alt));
            touch_bare = (uint8_t)!touch_bare;
            return 0;
        }
    }
    return r;
}

/* Read the report twice, 1 ms apart, and keep it only if both reads say
 * "pressed" at the same coordinate. The controller updates its report
 * bytes one by one (a read can catch a torn frame) and emits a lift-off
 * frame (Y = 1, still "pressed") that lasts under one millisecond - the
 * touch-scan bench trace - so neither survives the second read.
 * Returns 0 = confirmed, 1 = pressed but unstable, -1 = not pressed. */
static int touch_read_confirmed(uint8_t rep[CHSC6X_REPORT_LEN])
{
    uint8_t r2[CHSC6X_REPORT_LEN];

    if (touch_read(rep) != 0 || !CHSC6X_PRESSED(rep)) {
        return -1;
    }
    delay(1);
    if (touch_read(r2) != 0 || !CHSC6X_PRESSED(r2)) {
        return -1;                           /* gone within 1 ms: lift-off frame */
    }
    if (CHSC6X_X(r2) != CHSC6X_X(rep) || CHSC6X_Y(r2) != CHSC6X_Y(rep)) {
        return 1;                            /* unstable: wait for a steady frame */
    }
    return 0;
}

/* Poll the touch once. The first confirmed report of a touch fires the
 * next colour at once; the touch is inert until it releases and the
 * re-arm window has passed. POLLS/MAXGAP in the release line show how
 * often the loop got around while the finger was down. */
static void touch_poll(void)
{
    static uint32_t polls;                 /* polls since the press */
    static uint32_t gap_max;               /* longest gap between polls, ms */
    static uint32_t last_poll_ms;
    static uint32_t press_ms;
    uint8_t rep[CHSC6X_REPORT_LEN];
    char buf[112];
    uint32_t now = millis();
    int rc;

    if (!touch_down && digitalRead(RD_TOUCH_IRQ) != LOW) {
        return;                            /* idle: nothing pending */
    }
    rc = touch_read_confirmed(rep);
    if (touch_down) {
        uint32_t gap = now - last_poll_ms;

        polls++;
        if (gap > gap_max) {
            gap_max = gap;
        }
    }
    last_poll_ms = now;

    if (rc < 0) {
        if (!touch_down) {
            return;
        }
        touch_down = 0;
        rearm_ms = now + REARM_MS;
        snprintf(buf, sizeof(buf), "+TOUCH:RELEASE=MS=%u,POLLS=%u,MAXGAP=%u",
                 (unsigned)(now - press_ms), (unsigned)polls, (unsigned)gap_max);
        print_line(buf);
        return;
    }
    if (rc > 0 || touch_down || now < rearm_ms) {
        return;                            /* unstable, or this touch already fired */
    }
    /* confirmed press: fire */

    touch_down = 1;
    press_ms = now;
    polls = 1;
    gap_max = 0;
    palette_i = (uint8_t)((palette_i + 1U) % PALETTE_LEN);
    snprintf(buf, sizeof(buf), "+TOUCH:PRESS=X=%u,Y=%u,T=%u", (unsigned)CHSC6X_X(rep),
             (unsigned)CHSC6X_Y(rep), (unsigned)now);
    print_line(buf);
    now = millis();
    lcd_fill(palette[palette_i].rgb565);
    snprintf(buf, sizeof(buf), "+LCD:FILL=%s,MS=%u", palette[palette_i].name, (unsigned)(millis() - now));
    print_line(buf);
}

/* -------------------------------------------------------------------- setup */

void setup()
{
    char buf[112];
    uint8_t rep[CHSC6X_REPORT_LEN] = { 0 };
    uint8_t rep_alt[CHSC6X_REPORT_LEN] = { 0 };
    const uint8_t *shown;
    const char *mode;
    int addr_ret, burst_ret, bare_ret;
    uint32_t t0;

    Serial.begin(115200);          /* USB CDC; USART1 is wired to the shield */
    /* The core CDC writer drops output until the host opens the port
     * (DTR). Wait bounded so the banner is not lost. */
    uint32_t t_serial = millis();
    while (!Serial && millis() - t_serial < 2500) {
        delay(10);
    }
    led_user_init();

    print_line(FW_NAME ": Round Display for XIAO - tap switches the panel colour");
    print_line("LCD: GC9A01 240x240 RGB565 write-only, SPI1 D8/D9/D10, CS=D1, DC=D3, BL=D6 - one full fill per touch");
    print_line("TOUCH: CHSC6X @0x2E on D4/D5 (I2C1), IRQ D7 polled, 2 reads 1 ms apart per poll, fires on press");
    print_line("Console is CDC only - D6/D7 are backlight/touch-IRQ on the shield");

    /* 1. LCD bring-up. */
    /* park outputs: TF deselected, D/C idle low, backlight off */
    pinMode(RD_TF_CS, OUTPUT);
    digitalWrite(RD_TF_CS, HIGH);
    pinMode(RD_LCD_DC, OUTPUT);
    digitalWrite(RD_LCD_DC, LOW);
    pinMode(RD_LCD_CS, OUTPUT);
    digitalWrite(RD_LCD_CS, HIGH);
    /* backlight physical pulse: off ~1s, then on (reference boot step) */
    pinMode(RD_LCD_BL, OUTPUT);
    digitalWrite(RD_LCD_BL, LOW);
    delay(1000);
    digitalWrite(RD_LCD_BL, HIGH);

    SPI.begin();
    SPI.beginTransaction(SPISettings(LCD_INIT_HZ, MSBFIRST, SPI_MODE0));
    SPI.endTransaction();

    /* 49-command Seeed init at the bring-up tap */
    t0 = millis();
    lcd_init_sequence();
    /* %u, not %lu: the WCH toolchain's libc_nano emits nothing for the
     * 'l' modifier (hardware finding), and on RV32 int == long width. */
    snprintf(buf, sizeof(buf), "+LCD:INIT=SEEED_TFT_ESPI_GC9A01,RET=0,ERR=OK,COMMANDS=%u,MS=%u",
             (unsigned)GC9A01_INIT_LEN, (unsigned)(millis() - t0));
    print_line(buf);

    /* first colour */
    palette_i = 0;
    t0 = millis();
    lcd_fill(palette[palette_i].rgb565);
    snprintf(buf, sizeof(buf), "+LCD:FILL=%s,MS=%u", palette[palette_i].name, (unsigned)(millis() - t0));
    print_line(buf);

    /* 2. touch probe: same I2C1 and raw-register recipe as the RTC on
     * this shield. Diagnostic only - the controller NACKs while asleep
     * until first touched (the Seeed library never reads it with IRQ high). */
    rd_i2c_begin();
    pinMode(RD_TOUCH_IRQ, INPUT_PULLUP);
    addr_ret = chsc6x_probe();
    burst_ret = chsc6x_read(rep);
    bare_ret = chsc6x_read_bare(rep_alt);
    if (burst_ret == 0) {
        touch_bare = 0;
        shown = rep;
        mode = "BURST";
    } else if (bare_ret == 0) {
        touch_bare = 1;
        shown = rep_alt;
        mode = "BARE";
    } else {
        touch_bare = 0;
        shown = rep;
        mode = "NONE";
    }
    snprintf(buf, sizeof(buf), "+TOUCH:ADDR_RET=%d,ERR=%s", addr_ret, addr_ret ? "NACK" : "ACK");
    print_line(buf);
    snprintf(buf, sizeof(buf), "+TOUCH:READ5:MODE=%s,BURST_RET=%d,BARE_RET=%d,DATA=%02X%02X%02X%02X%02X,IRQ=%d",
             mode, burst_ret, bare_ret,
             shown[0], shown[1], shown[2], shown[3], shown[4], digitalRead(RD_TOUCH_IRQ));
    print_line(buf);
    snprintf(buf, sizeof(buf), "+TOUCH:CFG=CONFIRM=2_READS_1MS,FIRE=ON_PRESS,REARM_MS=%u,PALETTE=%u",
             (unsigned)REARM_MS, (unsigned)PALETTE_LEN);
    print_line(buf);
}

void loop()
{
    static uint32_t hb_t0;              /* heartbeat window */
    static uint32_t hb_loops;           /* loop passes in the window */
    static uint32_t hb_gap_max;         /* longest gap between pass starts, ms */
    static uint32_t hb_last_ms;         /* previous pass start */
    static uint32_t hb_led_off;         /* 0 = LED off */
    uint32_t pass_start = millis();     /* before the work: the gap then includes it */
    uint32_t gap = pass_start - hb_last_ms;
    char buf[96];

    /* Touch first, every pass: the only blocking work in this loop is the
     * fill (~110 ms) that a press fires, and the fill is what the user is
     * waiting for anyway. */
    touch_poll();

    /* heartbeat: 10 ms user-LED blink once per second without blocking,
     * one +HB line with the loop rate of the past second. */
    hb_last_ms = pass_start;
    hb_loops++;
    if (hb_led_off && millis() >= hb_led_off) {
        digitalWrite(LED_USER, LED_USER_OFF);
        hb_led_off = 0;
    }
    if (gap > hb_gap_max) {
        hb_gap_max = gap;
    }
    if (millis() - hb_t0 >= 1000U) {
        uint32_t now = millis();

        digitalWrite(LED_USER, LED_USER_ON);
        hb_led_off = now + 10U;
        snprintf(buf, sizeof(buf), "+HB:T=%u,LOOPS=%u,MAXGAP_MS=%u,DOWN=%u",
                 (unsigned)now, (unsigned)hb_loops, (unsigned)hb_gap_max, (unsigned)touch_down);
        print_line(buf);
        hb_t0 = now;
        hb_loops = 0;
        hb_gap_max = 0;
    }
}
