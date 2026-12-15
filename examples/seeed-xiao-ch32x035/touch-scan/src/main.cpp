/*
 * touch-scan - CHSC6X capacitive touch on the Seeed Round Display for XIAO
 * (104030087), standalone: no LCD, no RTC, no TF card - nothing but the
 * touch controller and the USB CDC console. The shield plugs straight onto
 * the XIAO seat; the controller sits on I2C1 (D4/D5 = PC19/PC18, full
 * remap) at 0x2E with its IRQ on D7 (PB11, active LOW), read through the
 * same raw-register I2C1 recipe the round-display samples use for the RTC
 * (the openwch Wire library does not work on this board).
 *
 * Report layout (Zephyr drivers/input/input_chsc6x.c and Seeed's
 * lv_xiao_round_screen.h agree): 5 bytes, [0] = points pressed (non-zero
 * while touched), [2] = x, [4] = y. Two read forms exist: burst (pointer
 * 0x00, repeated START - Zephyr) and bare (Wire requestFrom - Seeed); both
 * are tried at boot, the one that answers is used, the other is the
 * runtime fallback.
 *
 * Bench facts this sample established on the first board (2026-12-02):
 *   - ~75 Hz report rate (DT = 12-14 ms), ~1.2 kHz poll rate (READS ~16)
 *   - INT is a level: low for the whole touch, high after the last report
 *   - the controller sleeps when idle and NACKs the address probe until
 *     touched - a boot-time NACK is not a fault
 *   - its report bytes update one by one, so a poll can read a torn frame
 *     (new x, old y); and on lift-off it emits a single frame with Y = 1
 *     that still says "pressed". Both last exactly one poll.
 *   Hence: a coordinate counts only once two consecutive polls agree it.
 *   Single-read coordinates are counted (REJECTS) and the last one is
 *   printed with its raw frame.
 *
 * What it prints, per press - the numbers the round-display-touch trail
 * renderer is tuned on:
 *   DT      ms between confirmed reports: the controller's report rate
 *   READS   polls spent per confirmed report (poll rate vs report rate)
 *   R       the raw 5-byte frame of that report
 *   POINTS  confirmed reports in the press; PATH integer path length, px
 *   MS      press duration; IRQ = INT level right after the first
 *           non-pressed report
 *
 * Nothing is printed during a press: the trace is captured in RAM (up to
 * 256 confirmed reports) and printed after the release, so CDC writes do
 * not distort the timing. A press that starts while the previous trace is
 * still printing is not captured.
 *
 * Console is USB CDC only - D7 is USART1_RX: board_build.usb_cdc must stay
 * enabled, or Serial falls back to USART1 and takes the pin.
 */
#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include "xiao_round_display.h"

#define FW_NAME         "touch-scan"

#define TRACE_MAX       256U    /* confirmed reports captured per press */
#define TRACE_PRINT_MAX 64U     /* +TOUCH:PT lines printed per trace */
#define IDLE_PROBE_MS   3000U

/* One confirmed report: where, how long after the previous one, how many
 * polls were spent waiting for it, and the raw frame. */
struct trace_pt {
    uint8_t x, y;
    uint16_t dt;
    uint16_t reads;
    uint8_t raw[CHSC6X_REPORT_LEN];
};

static struct trace_pt trace[TRACE_MAX];
static uint16_t trace_n;              /* confirmed reports captured */
static uint32_t trace_reads;         /* polls this press */
static uint32_t trace_rejects;       /* single-read coordinates this press */
static uint32_t trace_path;          /* integer path length, px */
static uint32_t trace_t0;            /* press time */
static uint32_t trace_pt_ms;         /* time of the last confirmed report */
static uint16_t trace_pt_reads;      /* polls since the last confirmed report */
static uint16_t trace_dt_max;
static uint8_t trace_px, trace_py;   /* previous confirmed report */
static uint8_t rej_x, rej_y;         /* last single-read coordinate */
static uint8_t rej_raw[CHSC6X_REPORT_LEN];
static uint8_t touch_down;
static uint8_t touch_bare;           /* 1 = bare read form */

/* ---------------------------------------------------------------- console */

/* USB CDC (core stack): D7 is the touch IRQ on the shield, so the hardware
 * USART must not be used while the shield is attached. */
static void print_line(const char *s)
{
    Serial.println(s);
}

/* ---------------------------------------------------------------- touch */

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

/* Clamp into the 240x240 panel (the controller reports 0..239 at rotation
 * 0; anything else is out of range, not a coordinate). */
static uint8_t clamp240(uint8_t v)
{
    return v < RD_LCD_W ? v : (uint8_t)(RD_LCD_W - 1);
}

/* ---------------------------------------------------------------- trace */

/* The confirming read is the second poll that saw the press point. */
static void trace_begin(uint8_t x, uint8_t y)
{
    trace_n = 0;
    trace_reads = 2;
    trace_rejects = 0;
    trace_path = 0;
    trace_t0 = millis();
    trace_pt_ms = trace_t0;
    trace_pt_reads = 0;
    trace_dt_max = 0;
    trace_px = x;
    trace_py = y;
    touch_down = 1;
}

static void trace_point(uint8_t x, uint8_t y, const uint8_t rep[CHSC6X_REPORT_LEN])
{
    uint32_t now = millis();
    uint16_t dt = (uint16_t)(now - trace_pt_ms);
    int16_t dx = (int16_t)x - (int16_t)trace_px;
    int16_t dy = (int16_t)y - (int16_t)trace_py;
    uint16_t adx = (uint16_t)(dx < 0 ? -dx : dx);
    uint16_t ady = (uint16_t)(dy < 0 ? -dy : dy);

    trace_path += (adx > ady) ? adx : ady;      /* Chebyshev, integer */
    if (trace_n < TRACE_MAX) {
        trace[trace_n].x = x;
        trace[trace_n].y = y;
        trace[trace_n].dt = dt;
        trace[trace_n].reads = trace_pt_reads;
        memcpy(trace[trace_n].raw, rep, CHSC6X_REPORT_LEN);
        trace_n++;
    }
    if (dt > trace_dt_max) {
        trace_dt_max = dt;
    }
    trace_px = x;
    trace_py = y;
    trace_pt_ms = now;
    trace_pt_reads = 0;
}

/* A coordinate that did not survive a second poll: count it, remember
 * the last one with its raw frame. */
static void trace_reject(uint8_t x, uint8_t y, const uint8_t rep[CHSC6X_REPORT_LEN])
{
    trace_rejects++;
    rej_x = x;
    rej_y = y;
    memcpy(rej_raw, rep, CHSC6X_REPORT_LEN);
}

/* Print the finished trace: summary, then one line per confirmed report. */
static void trace_end(int irq_level)
{
    char buf[128];
    uint16_t shown = trace_n < TRACE_PRINT_MAX ? trace_n : TRACE_PRINT_MAX;

    /* %u, not %lu: the WCH toolchain's libc_nano emits nothing for the
     * 'l' modifier (hardware finding), and on RV32 int == long width. */
    snprintf(buf, sizeof(buf),
             "+TOUCH:RELEASE=X=%u,Y=%u,MS=%u,SAMPLES=%u,POINTS=%u,PATH=%u,IRQ=%d,MAXDT=%u,REJECTS=%u",
             (unsigned)trace_px, (unsigned)trace_py, (unsigned)(millis() - trace_t0),
             (unsigned)trace_reads, (unsigned)trace_n, (unsigned)trace_path,
             irq_level, (unsigned)trace_dt_max, (unsigned)trace_rejects);
    print_line(buf);
    if (trace_rejects) {
        snprintf(buf, sizeof(buf), "+TOUCH:LAST_REJ=X=%u,Y=%u,R=%02X%02X%02X%02X%02X",
                 (unsigned)rej_x, (unsigned)rej_y,
                 rej_raw[0], rej_raw[1], rej_raw[2], rej_raw[3], rej_raw[4]);
        print_line(buf);
    }

    for (uint16_t i = 0; i < shown; i++) {
        snprintf(buf, sizeof(buf), "+TOUCH:PT=X=%u,Y=%u,DT=%u,READS=%u,R=%02X%02X%02X%02X%02X",
                 (unsigned)trace[i].x, (unsigned)trace[i].y,
                 (unsigned)trace[i].dt, (unsigned)trace[i].reads,
                 trace[i].raw[0], trace[i].raw[1], trace[i].raw[2],
                 trace[i].raw[3], trace[i].raw[4]);
        print_line(buf);
    }
    if (trace_n > shown) {
        snprintf(buf, sizeof(buf), "+TOUCH:TRACE=TRUNCATED,POINTS=%u,SHOWN=%u",
                 (unsigned)trace_n, (unsigned)shown);
        print_line(buf);
    }
    print_line("+TOUCH:TRACE=END");
}

/* -------------------------------------------------------------------- setup */

void setup()
{
    char buf[96];
    uint8_t rep[CHSC6X_REPORT_LEN] = { 0 };
    uint8_t rep_alt[CHSC6X_REPORT_LEN] = { 0 };
    const uint8_t *shown;
    const char *mode;
    int addr_ret, burst_ret, bare_ret;

    Serial.begin(115200);          /* USB CDC; USART1 is wired to the shield */
    /* The core CDC writer drops output until the host opens the port
     * (DTR). Wait bounded so the banner is not lost. */
    uint32_t t_serial = millis();
    while (!Serial && millis() - t_serial < 2500) {
        delay(10);
    }
    led_user_init();

    print_line(FW_NAME ": CHSC6X touch scan - Round Display shield, I2C1 0x2E on D4/D5, IRQ D7 polled");
    print_line("No LCD, no RTC, no TF: touch only. Swipe, tap or hold still - the trace prints after each release");
    print_line("A coordinate counts once two consecutive polls agree it; single-read frames are counted as REJECTS");
    print_line("Console is CDC only - D7 is the touch IRQ on the shield (USART1_RX)");

    rd_i2c_begin();
    pinMode(RD_TOUCH_IRQ, INPUT_PULLUP);

    /* probe: both read forms and the raw report - diagnostic only, the
     * controller NACKs while asleep (until first touched) */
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
    print_line("+TOUCH:SCAN=READY");
}

void loop()
{
    static uint32_t idle_t0;
    static uint8_t pend_x, pend_y;       /* previous read, awaiting confirmation */
    static uint8_t pend_valid;
    uint8_t rep[CHSC6X_REPORT_LEN];
    uint8_t x, y;
    char buf[96];
    int r;

    if (!touch_down && digitalRead(RD_TOUCH_IRQ) != LOW) {
        pend_valid = 0;
        /* idle: address probe every 3 s, logged every time */
        if (millis() - idle_t0 >= IDLE_PROBE_MS) {
            idle_t0 = millis();
            r = chsc6x_probe();
            snprintf(buf, sizeof(buf), "+TOUCH:IDLE_PROBE=%s,IRQ=%d,T=%u",
                     r ? "NACK" : "ACK", digitalRead(RD_TOUCH_IRQ), (unsigned)idle_t0);
            print_line(buf);
        }
        return;
    }
    if (touch_read(rep) != 0 || !CHSC6X_PRESSED(rep)) {
        pend_valid = 0;
        if (touch_down) {
            touch_down = 0;
            trace_end(digitalRead(RD_TOUCH_IRQ));
            idle_t0 = millis() - IDLE_PROBE_MS;   /* probe right after a release */
        }
        return;
    }

    x = clamp240(CHSC6X_X(rep));
    y = clamp240(CHSC6X_Y(rep));
    trace_reads++;
    trace_pt_reads++;

    if (!pend_valid) {
        pend_x = x;                      /* first sighting: unconfirmed */
        pend_y = y;
        pend_valid = 1;
        return;
    }
    if (x != pend_x || y != pend_y) {
        trace_reject(x, y, rep);         /* lasted one poll: torn or lift-off frame */
        pend_x = x;
        pend_y = y;
        return;
    }
    /* confirmed: two consecutive polls agree */

    if (!touch_down) {
        trace_begin(x, y);
        snprintf(buf, sizeof(buf), "+TOUCH:PRESS=X=%u,Y=%u,IRQ=%d,T=%u",
                 (unsigned)x, (unsigned)y, digitalRead(RD_TOUCH_IRQ), (unsigned)trace_t0);
        print_line(buf);
        return;
    }
    if (x != trace_px || y != trace_py) {
        trace_point(x, y, rep);
    }
}
