/*
 * XIAO CH32X035 board support package (BSP).
 * Chip: CH32X035G8U6 (QFN28, QingKe V4C RV32IMAC @48MHz, 62K flash / 20K SRAM)
 * Board: Seeed XIAO CH32X035 V1.0a (schematic 261117 review freeze).
 *
 * Usage: sketches #include "xiao_ch32x035.h" (the builder puts this
 * directory on the include path). Depends only on the stock
 * framework-arduino-openwch-ch32 variant CH32X035/CH32X035G8U: this header
 * only maps XIAO signal names to chip pins, it does not modify the core.
 */
#ifndef XIAO_CH32X035_H
#define XIAO_CH32X035_H

#include "Arduino.h"

/* ================= XIAO header (U5, 14P: D0~D10 + 3V3/GND/VBUS) ================= */

#define XIAO_D0   PA0     /* A0, ADC_IN0 / TIM2_CH1 (default map; NOT in stock PinMap_TIM) */
#define XIAO_D1   PA1     /* A1, ADC_IN1 */
#define XIAO_D2   PA2     /* A2, ADC_IN2 */
#define XIAO_D3   PA3     /* A3, ADC_IN3 / TIM2_CH4 (default map; NOT in stock PinMap_TIM) */
#define XIAO_D4   PC19    /* SDA (I2C1 FullRemap) -- also SWCLK (SDI debug port) */
#define XIAO_D5   PC18    /* SCL (I2C1 FullRemap) -- also SWDIO (SDI debug port) */
#define XIAO_D6   PB10    /* TX  (USART1) */
#define XIAO_D7   PB11    /* RX  (USART1) */
#define XIAO_D8   PA5     /* SCK  (SPI1) */
#define XIAO_D9   PA6     /* MISO (SPI1) / TIM3_CH1 (PWM test pin, reachable in stock PinMap_TIM) */
#define XIAO_D10  PA7     /* MOSI (SPI1) */

/* On-board traces that only reach test pads (B side), not the XIAO header.
 * TP-pad pins below use plain variant pin numbers where the variant macro
 * is broken: the G8U6 variant defines PC3 as PIN_A13 (0xCD), which the
 * core resolves through analogInputPin[13] - out of bounds, the array
 * holds only 12 entries while NUM_ANALOG_INPUTS is 14 - so every
 * pinMode/digitalWrite on the PC3 macro acts on a garbage pin, silently.
 * digitalPin[20] == PC_3 is the safe digital alias. */
#define XIAO_D11  20      /* PC3, TP1, schematic net A4, ADC_IN13 */
#define XIAO_D12  PB0     /* TP2, schematic net A5, ADC_IN8 */
#define XIAO_D13  PB3     /* TP3 */
#define XIAO_D14  PB4     /* TP4 */
#define XIAO_D15  PB1     /* TP11 -- PB1==PB5 bonded pair in G8U6, core exposes PB1 only */
#define XIAO_D16  PB6     /* TP10 */
#define XIAO_D17  PB7     /* TP9 */

/* Analog pin naming (follows the schematic net names D11/A4, D12/A5) */
#define XIAO_A0   XIAO_D0
#define XIAO_A1   XIAO_D1
#define XIAO_A2   XIAO_D2
#define XIAO_A3   XIAO_D3
#define XIAO_A4   PIN_A11     /* PC3, TP1 pad - variant analog slot A11 (analogInputPin[11] == 20); the A13 slot is the out-of-bounds one, so analogRead on XIAO_D11 would silently return 0 */
#define XIAO_A5   XIAO_D12    /* PB0, TP2 pad */

/* ================= On-board devices (not XIAO signals) ================= */

/* User LED D7 (green): 3V3 -> R15 1.5K -> LED -> PA4, active low */
#define LED_USER        PA4
#define LED_USER_ON     LOW
#define LED_USER_OFF    HIGH
#define led_user_init() do { pinMode(LED_USER, OUTPUT); digitalWrite(LED_USER, LED_USER_OFF); } while (0)

/* WS2812B-2020-V6: DIN <- PB8 (through R17 0R), VDD=3V3 always on; DO floating */
#define RGB_LED_DIN     PB8

/* Battery monitor: VBAT -> U6 GLF72101 (EN=PB9, R7 100K pulldown, off by
 * default) -> R9/R10 10K+10K /2 -> PC0 (ADC_IN10). Read: drive BAT_EN
 * high, wait ~1ms to settle, convert PC0, multiply by 2, then drive low
 * again to save power.
 *
 * The conversion self-calibrates the ADC reference every round against
 * the internal reference VREFINT (channel 15, 1.16/1.2/1.24V):
 * K[mV] = 1200 * 4095 / raw_vrefint, pin[mV] = raw * K / 4095. The 3V3
 * rail comes from VBUS through the DCDC and drifts with port / load /
 * temperature, so a fixed nominal VREF goes stale. The verified engine
 * (SPL single-shot conversions, fADC 3MHz, dummy conversion + 16x
 * average) is in the bat-voltage example; xiao_bat_mv() below is only the
 * quick estimate from the nominal rail. */
#define BAT_EN          PB9
#define BAT_ADC         PC0
#define BAT_DIV_FACTOR  2       /* divider ratio 1/2, reading * 2 = real voltage */
#define VREF_MV         3300    /* nominal, see above */

static inline uint32_t xiao_bat_mv(uint32_t raw, uint32_t full_scale)
{
    return (uint32_t)((uint64_t)raw * VREF_MV * BAT_DIV_FACTOR / full_scale);
}

/* K1 "reset" button: GND <-> K1 <-> RESET net -> R19 0R -> PB12
 * (R11 10K pullup + C5 100nF hardware debounce). G8U6 has no hardware
 * reset pin (verified against the errata 2026-11-18), so the board
 * resets from this key by default (board manifest build.user_btn_reset,
 * user_btn_reset.c in this directory): a tap restarts the sketch on
 * release, a hold of 2 s reboots into the bootloader with the key still
 * down. board_build.user_btn_reset = false hands the key to the sketch;
 * the software-reset sample then arms EXTI and debounces it with the
 * three macros below. In the bootloader, K1 held at power-up also writes
 * the double-tap magic (manual entry into the UF2 upload window). */
#define K1_SOFT_RST     PB12
#define K1_PRESSED      LOW
#define K1_DEBOUNCE_MS  20

/* K2 BOOT button: R13 4.7K pullup + R16 1K to USB_DP (PC17). Held at
 * power-up (PC17 high) the ROM enters the BOOT-area USB ISP. Firmware
 * can read PC17 to poll K2, but only while USB is off: when USB is
 * enabled the peripheral owns PC17. */
#define K2_BOOT         PC17

/* USB FS Device: PC16=DM, PC17=DP (R3/R4 0R to Type-C) */
#define PIN_USB_DM      PC16
#define PIN_USB_DP      PC17

/* ================= Peripheral defaults and known pitfalls =================
 * - Serial = USART1, default TX=PB10/RX=PB11 = XIAO_D6/D7, ready as is.
 *   With USB CDC on (the builder default), Serial is USB CDC instead.
 * - Wire:  does not work at this core pin (the library path fails to scan
 *          the bus; fix pending in the openwch core), and the stock
 *          PinMap defaults to SDA=PC17 (=USB DP!). Talk to I2C1 through
 *          the raw-register recipe of the round-display examples instead
 *          (SDA=XIAO_D4/PC19, SCL=XIAO_D5/PC18, I2C1 FullRemap); there are
 *          no on-board pullups on PC18/19, rely on the sensor board or
 *          enable the internal pullups; disable the SDI debug port before
 *          I2C.
 * - SPI:   SPI1 default SCK=PA5/MISO=PA6/MOSI=PA7 = XIAO_D8/D9/D10, ready as is.
 * - PWM:   the stock PinMap_TIM only has D9(PA6)=TIM3_CH1 usable directly
 *          with analogWrite/HardwareTimer (no remap); TIM2 default mapping
 *          for D0~D3 (PA0~PA3) is not in PinMap_TIM, analogWrite degrades
 *          to digital output there; PWM test pin = D9.
 * - Debug: 2-wire SDI: SWDIO=PC18 (TP6), SWCLK=PC19 (TP5), GND=TP8/TP12,
 *          WCH-Link(E) only.
 * - Flash: (1) WCH-LinkE (upload_protocol = wch-link)
 *          (2) ROM USB ISP: hold K2 while plugging USB ->
 *              upload_protocol = isp (wchisp)
 *          (3) UF2 (default): 1200-bps touch -> TinyUF2 XIAO035BOOT drive.
 * */

#endif /* XIAO_CH32X035_H */
