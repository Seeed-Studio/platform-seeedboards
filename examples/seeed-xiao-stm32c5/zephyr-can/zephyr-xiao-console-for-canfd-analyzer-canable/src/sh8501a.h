/*
 * SH8501A 0.95" 120x240 AMOLED — Zephyr driver (write-only 4-wire SPI).
 *
 * Hardware wiring on the XIAO STM32C5 CANable board (from the reference Keil
 * firmware lcd_bus.h / .ioc2):
 *   SPI3:  SCK = PE2 (AF5), MOSI/SDA = PB15 (AF7), MISO unused
 *   CS  = PB0  (GPIO, active low, toggled manually around each transfer)
 *   DC  = PA3  (GPIO, 0 = command, 1 = data)
 *   RES = PA2  (GPIO, active low)
 *   SPI: Mode 0, 8-bit, MSB first, 9 MHz.
 *
 * The panel wants the RGB565 high byte first. LVGL is configured with
 * LV_COLOR_16_SWAP = 1, so the framebuffer LVGL passes to the flush callback is
 * already in that byte order; write_pixels() dumps the buffer verbatim.
 *
 * The generic seeed-xiao-stm32c5 board DTS maps PB0 = SPI3_MISO and PA2/PA3 =
 * ADC1 in2/in3. app.overlay releases those so they can be used as the panel's
 * CS/DC/RES GPIOs.
 */
#ifndef SH8501A_H
#define SH8501A_H

#include <stddef.h>
#include <stdint.h>

/* Initialize GPIO + SPI, run the reset pulse and the full vendor init sequence. */
int sh8501a_init(void);

/* Set the write window (0x2A/0x2B/0x2C). Coordinates are INCLUSIVE. */
void sh8501a_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);

/*
 * Write `nbytes` raw bytes (already in panel byte order) to the framebuffer via
 * a single SPI transfer with CS held low for the whole stream.
 */
void sh8501a_write_pixels(const uint8_t *bytes, size_t nbytes);

/* Fill a rectangular area (inclusive coords) with a 16-bit RGB565 color. */
void sh8501a_fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color);

#endif /* SH8501A_H */