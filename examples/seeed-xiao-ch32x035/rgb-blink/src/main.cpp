/*
 * rgb-blink - user LED / WS2812 RGB alternating blink
 *
 *  - User LED (green, PA4, active LOW) and the WS2812B-2020 on PB8 take
 *    turns, one second each: green LED on + RGB off  ->  green LED off +
 *    RGB on, the RGB stepping dim red -> green -> blue. Forever, visible
 *    by just plugging USB.
 *
 *  Console is the core USB CDC (115200): the WS2812 timing line at boot,
 *  then one line per step.
 *
 *  The RGB goes through WS2812_CH32 (src/, timer-triggered DMA into GPIO
 *  BSHR): pulse widths are hardware-exact, nothing is masked while the
 *  frame goes out, so the USB CDC and SysTick keep running. No bit-banging
 *  and no calibration here.
 */
#include <Arduino.h>
#include "xiao_ch32x035.h"      /* BSP: LED_USER, RGB_LED_DIN, ... */
#include "WS2812_CH32.h"

#define PHASE_MS       1000     /* each half of the alternation     */
#define RGB_MAX          40     /* dim: 255 on a 2020 is blinding   */

/* RGB on-steps: dim red -> green -> blue, one per RGB half-phase */
static const uint8_t rgb_wheel[3][3] = {
    { RGB_MAX, 0, 0 }, { 0, RGB_MAX, 0 }, { 0, 0, RGB_MAX },
};
static const char *const rgb_names[3] = { "RED", "GREEN", "BLUE" };

static WS2812_CH32 g_strip(RGB_LED_DIN, 1);   /* PB8, one WS2812B-2020 */

static uint8_t g_rgb_on;       /* which of the two LEDs is lit now  */
static uint8_t g_rgb_idx;
static uint32_t g_phase_tick;  /* anchored in setup(), after millis() is live */

/* One step: swap which LED is lit, the RGB side advances through the wheel. */
static void led_phase_tick(void)
{
    g_rgb_on ^= 1;
    if (g_rgb_on) {
        digitalWrite(LED_USER, LED_USER_OFF);
        g_strip.setPixel(0, rgb_wheel[g_rgb_idx][0], rgb_wheel[g_rgb_idx][1],
                         rgb_wheel[g_rgb_idx][2]);
        Serial.print("RGB: ");
        Serial.println(rgb_names[g_rgb_idx]);
        g_rgb_idx = (uint8_t)((g_rgb_idx + 1) % 3);
    } else {
        digitalWrite(LED_USER, LED_USER_ON);
        g_strip.clear();
        Serial.println("RGB: off (user LED)");
    }
    if (!g_strip.show()) {
        Serial.println("WS2812: frame did not complete");
    }
}

void setup()
{
    led_user_init();             /* PA4 active-low LED, starts OFF */
    bool rgb_ok = g_strip.begin();

    Serial.begin(115200);
    /* The core CDC writer drops output until the host opens the port
     * (DTR). Wait bounded so the banner is not lost. */
    uint32_t t_serial = millis();
    while (!Serial && millis() - t_serial < 2500) {
        delay(10);
    }
    Serial.println();
    Serial.println("rgb-blink: user LED / RGB alternating blink");
    /* What the driver measured and what the LED sees (WS2812B-2020-V6 wants
     * T0H 220-380, T1H 580-1000, bit 650-1850 ns): timer-triggered DMA, the
     * tick picked from the measured timer clock and DMA cost. */
    Serial.print("WS2812: TIM1 clk ");
    Serial.print(g_strip.timClkHz());
    Serial.print(" Hz, DMA ");
    Serial.print(g_strip.dmaCyclesPerWord());
    Serial.print(" cyc/word, ");
    Serial.print(g_strip.ticksPerBit());
    Serial.print(" ticks/bit");
    if (rgb_ok) {
        Serial.print(", tick ");
        Serial.print(g_strip.tickHz());
        Serial.print(" Hz, T0H ");
        Serial.print(g_strip.t0hNs());
        Serial.print(" ns, T1H ");
        Serial.print(g_strip.t1hNs());
        Serial.print(" ns, bit ");
        Serial.print(g_strip.bitNs());
        Serial.println(" ns");
    } else {
        Serial.println(" - begin() failed, no RGB");
    }

    g_rgb_on = 0;
    g_rgb_idx = 0;
    digitalWrite(LED_USER, LED_USER_ON);
    g_phase_tick = millis();
}

void loop()
{
    uint32_t now = millis();

    if (now - g_phase_tick < PHASE_MS) {
        return;
    }
    g_phase_tick = now;          /* not +=: never catch up with a frame burst */
    led_phase_tick();
}
