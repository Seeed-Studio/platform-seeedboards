/*
 * 04-rst-software-reset - F&P item 3: K1 ("RST" key) soft-reset test
 *
 * Hardware fact (bsp/xiao_ch32x035.h): CH32X035G8U6 has NO external reset
 * pin. The board RST key K1 sits on PB12 (R11 10k pull-up + C5 100nF RC
 * debounce, R19 0R from the RESET net). A key press must therefore be
 * turned into a software reset by firmware: EXTI falling edge -> 20 ms
 * level confirm in the main loop -> NVIC_SystemReset() (PFIC system
 * reset request).
 *
 * Observable evidence that a reset happened (spec §3):
 *  - The boot banner re-prints on USART1 with the decoded reset cause,
 *    read from RCC->RSTSCKR at the very top of setup(): POWER-ON after
 *    a cold plug, SOFTWARE after a K1 press. The raw register value is
 *    printed too. Flags are sticky, so they are cleared (RMVF) after
 *    each read to keep the next boot's cause fresh. Decode priority is
 *    SFTRSTF first: POR/PIN flags from an earlier reset may still be set.
 *  - User LED language: 3 quick blinks at every boot, then a 50 ms
 *    heartbeat flash once per second while running. Both restart from
 *    scratch after every reset, so the test passes without a serial
 *    adapter as well.
 *  - "ALIVE uptime=<s>" lines every 5 s restart from zero after reset.
 *
 * Button path: attachInterrupt() uses the WCH extended signature (the
 * only one this core provides), arming EXTI12 on the falling edge with
 * the internal pull-up on top of the external R11. The ISR only sets a
 * volatile flag; the loop re-checks the level for K1_DEBOUNCE_MS before
 * arming the reset.
 *
 * The reset fires on RELEASE, not on press (v1.1, hardware finding
 * 2026-11-19): the TinyUF2 bootloader samples PB12 right after boot and
 * enters DFU when the key is still held (board_init2() in the
 * ch32x035 port), regardless of the reset cause. v1.0 reset ~20 ms
 * after the press confirm, while the finger was still down, so the
 * board landed in the bootloader DFU instead of the app - the chain
 * reaction seen on the first hardware test. The app now keeps the LED
 * solid while waiting for the release, then adds a 50 ms settle margin
 * before NVIC_SystemReset(), so the bootloader always sees the key
 * released. Known side effect: two quick press/release cycles within
 * the bootloader's 500 ms double-tap window (TINYUF2_DBL_TAP_DELAY)
 * can still enter DFU; unplug/replug returns to the app.
 *
 * TE note: holding K1 while plugging USB enters the TinyUF2 bootloader
 * DFU mode (green LED: double blink + long pause), not this app.
 */
#include <Arduino.h>
#include "xiao_ch32x035.h"      /* BSP: K1_SOFT_RST, K1_PRESSED, ... */

#define HEARTBEAT_BLINK_MS   1000   /* 50 ms LED flash every second  */
#define HEARTBEAT_PRINT_MS   5000   /* uptime line every 5 s         */
#define DEBOUNCE_POLL_MS     5      /* sampling step inside the 20 ms */

static volatile bool g_k1_falling = false;

/* millis() deadlines, anchored at the END of setup() - never initialized
 * to a negative/zero constant while setup() already spent time
 * (dev-guide trap #18). */
static uint32_t g_last_blink;
static uint32_t g_last_print;

static const char *reset_cause_name(uint32_t rstsckr)
{
    /* Priority matters: flags are sticky until RMVF, so more than one
     * may be set; a software reset must report as SOFTWARE. */
    if (rstsckr & RCC_SFTRSTF)  return "SOFTWARE";          /* NVIC_SystemReset */
    if (rstsckr & RCC_WWDGRSTF) return "WINDOW-WATCHDOG";
    if (rstsckr & RCC_IWDGRSTF) return "INDEPENDENT-WATCHDOG";
    if (rstsckr & RCC_LPWRRSTF) return "LOW-POWER";
    if (rstsckr & RCC_PORRSTF)  return "POWER-ON";          /* cold plug */
    if (rstsckr & RCC_PINRSTF)  return "PIN";
    return "UNKNOWN";
}

static void k1_isr(void)
{
    /* Keep the ISR minimal: debounce + reset decision live in loop(). */
    g_k1_falling = true;
}

static void blink_user(uint8_t times, uint16_t on_ms, uint16_t off_ms)
{
    while (times--) {
        digitalWrite(LED_USER, LED_USER_ON);
        delay(on_ms);
        digitalWrite(LED_USER, LED_USER_OFF);
        delay(off_ms);
    }
}

void setup()
{
    /* Read the reset cause first: nothing above may touch RSTSCKR. */
    uint32_t cause_raw = RCC->RSTSCKR;

    led_user_init();             /* PA4 active-low LED, starts OFF */

    /* Boot language: 3 quick blinks = app started (same family as
     * 11-13-led-test). Replays after every reset, serial-less evidence. */
    blink_user(3, 60, 120);

    Serial.begin(115200);        /* USB CDC (build.usb_cdc default on) */
    /* The core CDC writer drops output until the host opens the port
     * (DTR). Wait bounded so the banner is not lost. */
    uint32_t t_serial = millis();
    while (!Serial && millis() - t_serial < 2500) {
        delay(10);
    }
    Serial.println();
    Serial.println("04-rst-software-reset: K1 (PB12) EXTI -> software reset (F&P 3)");
    Serial.print("BOOT: reset cause = ");
    Serial.print(reset_cause_name(cause_raw));
    Serial.print(" (RSTSCKR = 0x");
    Serial.print(cause_raw, HEX);
    Serial.println(")");
    Serial.println("BOOT: press K1 (key labeled RST) to trigger a software reset");

    /* Drop all sticky flags so the next boot reports a fresh cause. */
    RCC->RSTSCKR |= RCC_RMVF;

    /* K1 -> EXTI12 falling edge. External R11 10k pull-up is primary;
     * the internal pull-up is harmless parallel margin. */
    attachInterrupt(K1_SOFT_RST, GPIO_Mode_IPU, k1_isr,
                    EXTI_Mode_Interrupt, EXTI_Trigger_Falling);

    /* Anchor the loop deadlines AFTER all setup work (trap #18). */
    g_last_blink = millis();
    g_last_print = millis();
}

void loop()
{
    uint32_t now = millis();

    /* 1 Hz LED heartbeat: 50 ms flash per second. */
    if (now - g_last_blink >= HEARTBEAT_BLINK_MS) {
        g_last_blink += HEARTBEAT_BLINK_MS;
        digitalWrite(LED_USER, LED_USER_ON);
        delay(50);
        digitalWrite(LED_USER, LED_USER_OFF);
    }

    /* Uptime line: restarts from zero after every reset. */
    if (now - g_last_print >= HEARTBEAT_PRINT_MS) {
        g_last_print += HEARTBEAT_PRINT_MS;
        Serial.print("ALIVE uptime=");
        Serial.print(now / 1000);
        Serial.println("s");
    }

    if (!g_k1_falling)
        return;
    g_k1_falling = false;

    /* Level confirm for K1_DEBOUNCE_MS: a press must stay LOW; the
     * hardware RC already removed the front-edge bounce. */
    bool held = true;
    for (uint16_t t = 0; t < K1_DEBOUNCE_MS; t += DEBOUNCE_POLL_MS) {
        delay(DEBOUNCE_POLL_MS);
        if (digitalRead(K1_SOFT_RST) != K1_PRESSED) {
            held = false;
            break;
        }
    }
    if (!held) {
        Serial.println("K1: glitch (released during debounce), no reset");
        return;
    }

    /* Press confirmed - but do NOT reset yet. The TinyUF2 bootloader
     * samples PB12 right after boot and enters DFU while the key is
     * still held (hardware finding 2026-11-19). Wait for the release;
     * the solid LED marks the "reset armed" state. */
    Serial.println("K1: press confirmed, reset on release...");
    digitalWrite(LED_USER, LED_USER_ON);
    while (digitalRead(K1_SOFT_RST) == K1_PRESSED)
        delay(DEBOUNCE_POLL_MS);
    digitalWrite(LED_USER, LED_USER_OFF);

    /* Release settle: C5/R11 RC tau is ~1 ms, 50 ms is ample margin so
     * the bootloader samples a clean HIGH. */
    delay(50);

    Serial.println("K1: released -> NVIC_SystemReset()");
    Serial.flush();               /* let the line leave the UART first */
    delay(10);
    NVIC_SystemReset();           /* board re-runs from boot: banner +
                                   * 3 blinks + cause = SOFTWARE */
}
