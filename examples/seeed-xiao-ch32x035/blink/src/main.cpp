/*
 * Blink the user LED on the Seeed Studio XIAO CH32X035.
 *
 * Wiring-level facts live in the BSP header (the builder puts
 * bsp/seeed-xiao-ch32x035 on the include path): the green user LED D7 is
 * on PA4 and active LOW. Serial is USB CDC by default (board manifest
 * build.usb_cdc = true), which also carries the 1200-bps touch that puts
 * the board into the TinyUF2 bootloader for UF2 uploads.
 *
 * The core CDC writer drops everything until the host opens the port
 * (DTR), so this sample does not wait for the host at boot. Instead the
 * LED tells the story without any tool:
 *   - plain 1 Hz square wave: running, host has not opened the port yet
 *   - double flash per second: the host opened the port (DTR seen)
 * and the loop prints one "CDC connected after N ms" line at the exact
 * moment the port opens, then one line per second. Output written while
 * the port is closed is dropped by the core - nothing is buffered.
 */

#include <Arduino.h>
#include "xiao_ch32x035.h"

static uint32_t g_boot_ms;         /* for the "after N ms" report      */
static bool g_cdc_reported = false;

/*
 * LED heartbeat, non-blocking so the serial lines keep flowing.
 * 1 Hz square wave while the CDC port is closed; once the host opens it
 * (DTR) a double flash per second. The pattern restarts cleanly on the
 * switch so the change is easy to see.
 */
static void led_task(bool opened, uint32_t now)
{
    static uint32_t anchor = 0;
    static bool was_opened = false;

    if (opened != was_opened) {
        anchor = now;
        was_opened = opened;
    }
    uint32_t phase = (now - anchor) % 1000;
    bool on = opened
        ? (phase < 120 || (phase >= 240 && phase < 360))  /* double flash */
        : (phase < 500);                                  /* square wave  */
    digitalWrite(LED_USER, on ? LED_USER_ON : LED_USER_OFF);
}

void setup()
{
    led_user_init();
    Serial.begin(115200);
    /* No host wait here: lines printed before the port opens are gone
     * (the core drops them), the loop reports the open moment instead. */
    g_boot_ms = millis();
}

void loop()
{
    static uint32_t count = 0;
    static uint32_t last_line = 0;
    uint32_t now = millis();
    bool opened = Serial;   /* started && enumerated && host DTR */

    if (opened && !g_cdc_reported) {
        g_cdc_reported = true;
        last_line = now;
        Serial.println("XIAO CH32X035 blink - CDC connected after "
                       + String(now - g_boot_ms) + " ms");
    }
    if (now - last_line >= 1000) {
        last_line = now;
        Serial.println("XIAO CH32X035 blink #" + String(++count));
    }

    led_task(opened, now);
    delay(10);
}
