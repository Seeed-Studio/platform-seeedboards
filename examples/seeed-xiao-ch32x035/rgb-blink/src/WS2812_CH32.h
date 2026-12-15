/*
 * WS2812_CH32 - hardware-timed WS2812 driver for the CH32X035 (Arduino).
 *
 * Route: a timer's update event triggers a DMA channel that streams one
 * 32-bit word per tick into GPIOx->BSHR (set / clear / 0 = no-op). The pulse
 * widths are integer multiples of the timer period and nothing in software
 * touches the pin while the frame goes out: no bit-banging, no calibration
 * of software loops, no interrupt masking (SysTick, USB CDC and the rest
 * keep running), any GPIO pin. Trigger map from the CH32X035 RM V2.0
 * Fig. 9-1: TIM1_UP -> DMA1 channel 5, TIM2_UP -> DMA1 channel 2 (TIM3 has
 * no DMA request at all).
 *
 * Timing: the tick is chosen at begin() from two measurements, not assumed:
 *  1. the timer's real clock (its counter over one SysTick period);
 *  2. the DMA's real cost per word, timed with SysTick while the timer
 *     drives 512 words into the pin's BSHR through the real channel.
 * The tick is the slower of "8 ticks per 1.25 us bit" and "DMA cost + 2
 * cycles", so a DMA that cannot sustain the fast rate still yields exact
 * pulses. T0H/T1H ticks are then solved for 300/750 ns targets. A DMA slower
 * than one word per 380 ns cannot produce a valid T0H and begin() fails.
 * At 48 MHz with a fast DMA: 8-cycle tick (6 MHz), bit 1.333 us, T0H 333 ns,
 * T1H 833 ns - all centred in the WS2812B-2020 windows (T0H 220-380, T1H
 * 580-1000, bit 650-1850 ns). RAM: numPixels * 24 * ticks words.
 *
 * What the app must know:
 *  - the chosen timer and its DMA channel belong to the driver for the
 *    object's lifetime (TIM1 by default; TIM2 selectable);
 *  - show() blocks for the frame (~32 us per pixel at 8 ticks) plus the
 *    300 us reset latch, and is not re-entrant;
 *  - one DMA transfer carries the whole frame: numPixels * 24 * ticks (+2
 *    leading no-op words) must not exceed 65535 words (341 pixels at 8 ticks).
 */
#ifndef WS2812_CH32_H
#define WS2812_CH32_H

#include <Arduino.h>

/* Ticks per bit aimed for when the DMA keeps up; a slower DMA gets fewer. */
#ifndef WS2812_CH32_TICKS_PER_BIT
#define WS2812_CH32_TICKS_PER_BIT 8
#endif

class WS2812_CH32 {
public:
    enum Timer { TIM_1, TIM_2 };

    WS2812_CH32(uint32_t pin, uint16_t numPixels, Timer timer = TIM_1);
    ~WS2812_CH32();

    /* Measures the timer clock and the DMA cost, picks the tick, configures
     * the pin, timer and DMA channel and allocates the frame buffer. false =
     * nothing was started (bad pixel count, no RAM, a timer clock with no
     * integer tick, or a DMA too slow for a valid T0H); the object stays
     * inert and the measurements are still readable for diagnostics. */
    bool begin();
    void end();

    /* Pixel data is GRB on the wire; index out of range is ignored. */
    void setPixel(uint16_t index, uint8_t r, uint8_t g, uint8_t b);
    void clear();

    /* Streams the frame, then waits out the reset latch with interrupts
     * enabled. false = the DMA did not finish in time; the hardware is
     * stopped and the frame abandoned (the LED keeps its last colour). */
    bool show();

    uint16_t numPixels() const { return _numPixels; }

    /* What begin() measured and what the wire carries (diagnostics). */
    uint32_t timClkHz() const { return _timClk; }
    uint32_t dmaCyclesPerWord() const { return _dmaCyc; }
    uint8_t ticksPerBit() const { return _ticksPerBit; }
    uint32_t tickHz() const { return _tickHz; }
    uint32_t bitNs() const { return _bitNs; }
    uint32_t t0hNs() const { return _t0hNs; }
    uint32_t t1hNs() const { return _t1hNs; }

private:
    uint32_t _pin;
    uint16_t _numPixels;
    Timer _timer;

    GPIO_TypeDef *_port;
    uint32_t _setMask;   /* BSHR bits [15:0]  */
    uint32_t _clrMask;   /* BSHR bits [31:16] */
    TIM_TypeDef *_tim;
    DMA_Channel_TypeDef *_ch;
    uint32_t _flagTc;
    uint32_t _flagAll;

    uint32_t _timClk;      /* measured timer clock, Hz                  */
    uint32_t _dmaCyc;      /* measured DMA cost, timer cycles per word   */
    uint32_t _cyclesPerTick;
    uint8_t _ticksPerBit;
    uint8_t _t0hTicks;
    uint8_t _t1hTicks;
    uint32_t _tickHz;
    uint32_t _bitNs;
    uint32_t _t0hNs;
    uint32_t _t1hNs;
    uint32_t _frameUs;
    uint32_t _total;       /* words per frame                        */
    uint32_t *_buf;        /* 24 * ticks words per pixel             */
    uint8_t *_pixels;      /* r, g, b per pixel, encoded in show()   */

    bool probeTimerClock();
    bool probeDma();
};

#endif /* WS2812_CH32_H */
