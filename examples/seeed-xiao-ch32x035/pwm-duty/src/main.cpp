/*
 * 10-pwm-duty-100k: fixed 100kHz PWM duty test on XIAO D9 (F&P item 9)
 *
 * Delivery build derived from pwm-duty v1.2 with the frequency axis
 * removed (cumin 2026-11-19: F&P sheet only requires duty 25/50/75% vs
 * oscilloscope): PWM runs at a fixed 100kHz and AT commands set duty only.
 *
 * Hardware facts (see docs/sample-specs/pwm-duty-spec.md, verified
 * 2026-11-19):
 * - D9 = PA6 = TIM3_CH1 via the stock variant PinMap_TIM (the only XIAO
 *   connector pin with core-reachable hardware PWM).
 * - TIM3 clock = HCLK = 48MHz; at 100kHz ARR+1 = 480, so the duty step is
 *   1/480 = 0.208% and 25/50/75% land on exact counts (CCR 120/240/360).
 * - Response lines read back the live PSC/ARR/CCR registers, so duty
 *   quantization is never silent.
 *
 * Serial RX: the openwch core has no RX interrupt and its available() is a
 * stub returning -1 (dev-guide trap #22); poll Serial.read() directly.
 *
 * This sample accepts commands (family exception, cumin decision), keeping
 * the boot banner and a 5s status line; responses follow the 20b AT shape
 * (data line(s) then exactly one OK/ERROR).
 *
 * Control port: USART1 on D6(TX)/D7(RX), 115200 8N1, CRLF line ending
 * (lone CR or LF also accepted).
 */

#include <Arduino.h>
#include "HardwareTimer.h"
#include "xiao_ch32x035.h"

/* ---------------- PWM configuration ---------------- */

#define PWM_PIN             XIAO_D9      /* PA6, TIM3_CH1 via stock PinMap_TIM */
#define PWM_CHANNEL         1            /* TIM3 channel 1 */
#define PWM_FREQ_HZ         100000UL     /* fixed; ARR+1 = 480, step 0.208% */
#define PWM_DEFAULT_DUTY_PCT 50
#define PWM_DUTY_MIN_PCT    0
#define PWM_DUTY_MAX_PCT    100

/* ---------------- timing / protocol constants ---------------- */

#define STATUS_PERIOD_MS    5000UL       /* periodic status line */
#define HEARTBEAT_PERIOD_MS 1000UL       /* user-LED heartbeat */
#define HEARTBEAT_ON_MS     50
#define CYCLE_STEP_MS       2000UL       /* auto-cycle dwell per level */
#define CMD_BUF_LEN         256          /* AT protocol line limit */

static HardwareTimer g_timer(TIM3);

static uint32_t g_duty_req_pct = PWM_DEFAULT_DUTY_PCT; /* last commanded duty */
static bool     g_pwm_run = false;                     /* true when resumed */

static const uint8_t g_cycle_levels[] = { 25, 50, 75 };
static bool     g_cycle_on = false;
static uint8_t  g_cycle_idx = 0;
static uint32_t g_cycle_last_ms = 0;

static uint32_t g_status_last_ms = 0;
static uint32_t g_hb_last_ms = 0;
static uint32_t g_hb_on_at_ms = 0;
static bool     g_hb_led_on = false;

static char     g_line[CMD_BUF_LEN];
static uint16_t g_line_len = 0;
static bool     g_line_overflow = false;   /* swallow rest of an overlong line */

/* ---------------- helpers ---------------- */

/* Blocking boot blink; only used in setup() (family boot language). */
static void blink_user(uint8_t times, uint32_t on_ms, uint32_t off_ms)
{
    for (uint8_t i = 0; i < times; i++) {
        digitalWrite(LED_USER, LED_USER_ON);
        delay(on_ms);
        digitalWrite(LED_USER, LED_USER_OFF);
        delay(off_ms);
    }
}

/* Print a value in percent with 3 decimals, given milli-percent. */
static void print_milli_pct(uint32_t milli_pct)
{
    Serial.print(milli_pct / 1000);
    Serial.print('.');
    uint32_t frac = milli_pct % 1000;
    if (frac < 100) Serial.print('0');
    if (frac < 10) Serial.print('0');
    Serial.print(frac);
}

/* One +ERR detail line plus the single ERROR terminator (AT error shape). */
static void at_error(const char *code, const char *detail)
{
    Serial.print(F("+ERR:CODE="));
    Serial.print(code);
    Serial.print(F(",MODULE=PWM,DETAIL="));
    Serial.println(detail);
    Serial.println(F("ERROR"));
}

/*
 * Print effective PWM state read back from the timer registers:
 * DUTY = CCR/(ARR+1), STEP = 1/(ARR+1). Used by AT responses ("+PWM:...")
 * and the 5s status line ("PWM: ...").
 */
static void print_pwm_fields(const char *prefix)
{
    uint32_t clk = g_timer.getTimerClkFreq();
    uint32_t psc = g_timer.getPrescaleFactor();            /* PSC+1 */
    uint32_t arr = g_timer.getOverflow(TICK_FORMAT);       /* ARR+1 */
    uint32_t ccr = g_timer.getCaptureCompare(PWM_CHANNEL, TICK_COMPARE_FORMAT);
    uint32_t freq_hz = clk / (psc * arr);
    uint32_t duty_milli_pct = (uint32_t)(((uint64_t)ccr * 100000UL) / arr);

    Serial.print(prefix);
    Serial.print(F("D9=STATE="));
    Serial.print(g_pwm_run ? F("RUN") : F("STOP"));
    Serial.print(F(",FREQ="));
    Serial.print(freq_hz);
    Serial.print(F("Hz,DUTY="));
    print_milli_pct(duty_milli_pct);
    Serial.print(F("%,PSC="));
    Serial.print(psc - 1);
    Serial.print(F(",ARR="));
    Serial.print(arr - 1);
    Serial.print(F(",CCR="));
    Serial.print(ccr);
    Serial.print(F(",STEP=1/"));
    Serial.print(arr);
    if (g_cycle_on) {
        Serial.print(F(",CYCLE=ON"));
    }
    Serial.println();
}

/* Duty-only change on the running timer: preload latches at the next
 * update event, glitch-free (no pause/resume needed). */
static void pwm_apply_duty(uint32_t duty_pct)
{
    g_timer.setCaptureCompare(PWM_CHANNEL, duty_pct, PERCENT_COMPARE_FORMAT);
    g_pwm_run = true;
}

static void pwm_stop(void)
{
    g_timer.pause();
    /* CCR=0 in PWM mode 1 holds the output in the inactive (low) state. */
    g_timer.setCaptureCompare(PWM_CHANNEL, 0, TICK_COMPARE_FORMAT);
    g_pwm_run = false;
}

/* A valid setting command turns the auto-cycle off first. */
static void cycle_override_check(void)
{
    if (g_cycle_on) {
        g_cycle_on = false;
        Serial.println(F("+PWM:CYCLE OFF (overridden by command)"));
    }
}

/* ---------------- AT command handlers ---------------- */

static void cmd_help(void)
{
    Serial.println(F("+HELP:AT                       link check"));
    Serial.println(F("+HELP:AT+HELP                  this help"));
    Serial.println(F("+HELP:AT+PWM:D9=<duty_pct>     set duty 0..100 % (freq fixed 100kHz)"));
    Serial.println(F("+HELP:AT+PWM:D9?               query effective settings"));
    Serial.println(F("+HELP:AT+PWM:D9=STOP           stop PWM, drive D9 low"));
    Serial.println(F("+HELP:AT+PWM:CYCLE=START|STOP  auto-cycle duty 25/50/75% every 2s"));
    Serial.println(F("OK"));
}

/* Strict decimal parser: digits only, no sign, overflow-guarded.
 * 9 digits max (999999999) always fits uint32_t, so no wraparound. */
static bool parse_u32(const char *s, uint32_t len, uint32_t *out)
{
    if (len == 0 || len > 9) {
        return false;
    }
    uint32_t v = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        v = v * 10UL + (uint32_t)(s[i] - '0');
    }
    *out = v;
    return true;
}

static void cmd_pwm_set(const char *args, uint32_t len)
{
    uint32_t duty_pct;
    if (!parse_u32(args, len, &duty_pct)) {
        at_error("FORMAT", "duty must be a decimal integer");
        return;
    }
    if (duty_pct < PWM_DUTY_MIN_PCT || duty_pct > PWM_DUTY_MAX_PCT) {
        at_error("RANGE", "duty must be 0..100 %");
        return;
    }

    /* Valid command only: an invalid one must not change any state. */
    cycle_override_check();
    g_duty_req_pct = duty_pct;
    pwm_apply_duty(duty_pct);
    print_pwm_fields("+PWM:");
    Serial.println(F("OK"));
}

static void cmd_pwm_cycle(const char *args, uint32_t len)
{
    if (len == 5 && strncmp(args, "START", 5) == 0) {
        g_cycle_on = true;
        g_cycle_idx = 0;
        g_cycle_last_ms = millis();       /* anchor now (dev-guide trap #18) */
        pwm_apply_duty(g_cycle_levels[0]);
        g_duty_req_pct = g_cycle_levels[0];
        print_pwm_fields("+PWM:");
        Serial.println(F("OK"));
    } else if (len == 4 && strncmp(args, "STOP", 4) == 0) {
        g_cycle_on = false;
        print_pwm_fields("+PWM:");
        Serial.println(F("OK"));
    } else {
        at_error("FORMAT", "need START or STOP");
    }
}

static void process_line(void)
{
    /* Input was uppercased on receive; commands are uppercase ASCII. */
    if (strcmp(g_line, "AT") == 0) {
        Serial.println(F("OK"));
        return;
    }
    if (strcmp(g_line, "AT+HELP") == 0) {
        cmd_help();
        return;
    }
    if (strncmp(g_line, "AT+PWM:D9=", 10) == 0) {
        char *args = g_line + 10;
        uint32_t len = g_line_len - 10;
        if (len == 1 && args[0] == '?') {
            /* Query is read-only: reports live registers, cycle keeps running. */
            print_pwm_fields("+PWM:");
            Serial.println(F("OK"));
        } else if (len == 4 && strncmp(args, "STOP", 4) == 0) {
            cycle_override_check();
            pwm_stop();
            print_pwm_fields("+PWM:");
            Serial.println(F("OK"));
        } else {
            cmd_pwm_set(args, len);
        }
        return;
    }
    if (strncmp(g_line, "AT+PWM:CYCLE=", 13) == 0) {
        cmd_pwm_cycle(g_line + 13, g_line_len - 13);
        return;
    }
    at_error("UNKNOWN", "command not recognized, try AT+HELP");
}

/*
 * Uppercase and buffer one line; CR, LF or CRLF all terminate it.
 * An overlong line reports FORMAT once and its remainder is swallowed.
 *
 * The openwch core has NO RX interrupt or ring buffer: available() is a
 * stub that always returns -1 (truthy!), and read() maps to a non-blocking
 * uart_getc() that returns the byte, or -1 when RXNE is clear. So poll
 * read() directly and never use available() (dev-guide trap #22).
 */
static void serial_rx_poll(void)
{
    int c;
    while ((c = Serial.read()) >= 0) {
        char ch = (char)c;
        if (ch == '\r' || ch == '\n') {
            if (g_line_overflow) {
                g_line_overflow = false;
                g_line_len = 0;
                continue;
            }
            if (g_line_len > 0) {
                g_line[g_line_len] = '\0';
                process_line();
                g_line_len = 0;
            }
            continue;
        }
        if (g_line_overflow) {
            continue;
        }
        if (g_line_len >= CMD_BUF_LEN - 1) {
            g_line_overflow = true;
            at_error("FORMAT", "line longer than 255 bytes");
            continue;
        }
        g_line[g_line_len++] = (ch >= 'a' && ch <= 'z') ? (ch - 'a' + 'A') : ch;
    }
}

/* ---------------- Arduino entry points ---------------- */

void setup()
{
    led_user_init();
    blink_user(3, 60, 120);               /* family boot language */

    Serial.begin(115200);
    /* The core CDC writer drops output until the host opens the port
     * (DTR). Wait bounded so the banner is not lost. */
    uint32_t t_serial = millis();
    while (!Serial && millis() - t_serial < 2500) {
        delay(10);
    }

    /* PWM live before the banner: scope sees the default waveform at once. */
    g_timer.setPWM(PWM_CHANNEL, PWM_PIN, PWM_FREQ_HZ, PWM_DEFAULT_DUTY_PCT);
    g_pwm_run = true;

    Serial.println(F("10-pwm-duty-100k: D9 (PA6, TIM3_CH1) fixed 100kHz PWM duty test (F&P 9)"));
    Serial.println(F("PWM: F=100000Hz fixed; set duty with AT+PWM:D9=<0..100>"));
    Serial.println(F("PWM: duty step 0.208%; 25/50/75% are exact; AT+HELP for commands"));

    /* Anchor every millis() deadline at the end of setup() (trap #18). */
    g_status_last_ms = millis();
    g_hb_last_ms = millis();
    g_cycle_last_ms = millis();
}

void loop()
{
    uint32_t now = millis();

    serial_rx_poll();

    /* Auto-cycle: step 25 -> 50 -> 75 without pausing the timer. */
    if (g_cycle_on && (now - g_cycle_last_ms >= CYCLE_STEP_MS)) {
        g_cycle_last_ms += CYCLE_STEP_MS;
        g_cycle_idx = (uint8_t)((g_cycle_idx + 1) %
                                (sizeof(g_cycle_levels) / sizeof(g_cycle_levels[0])));
        pwm_apply_duty(g_cycle_levels[g_cycle_idx]);
        g_duty_req_pct = g_cycle_levels[g_cycle_idx];
    }

    /* User-LED heartbeat: 50ms flash every second (visible w/o serial). */
    if (!g_hb_led_on && (now - g_hb_last_ms >= HEARTBEAT_PERIOD_MS)) {
        g_hb_last_ms += HEARTBEAT_PERIOD_MS;
        g_hb_on_at_ms = now;
        g_hb_led_on = true;
        digitalWrite(LED_USER, LED_USER_ON);
    }
    if (g_hb_led_on && (now - g_hb_on_at_ms >= HEARTBEAT_ON_MS)) {
        g_hb_led_on = false;
        digitalWrite(LED_USER, LED_USER_OFF);
    }

    /* Periodic status line. */
    if (now - g_status_last_ms >= STATUS_PERIOD_MS) {
        g_status_last_ms += STATUS_PERIOD_MS;
        print_pwm_fields("PWM: ");
    }
}
