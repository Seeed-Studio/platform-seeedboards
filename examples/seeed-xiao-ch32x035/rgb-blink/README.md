# RGB blink (user LED / RGB alternating blink)

The two on-board LEDs take turns, pluggable and observable with no wiring:

- **User LED** (green, PA4, active LOW): on for 1 s with the RGB off, then
- **WS2812 RGB** (WS2812B-2020 on PB8): on for 1 s with the user LED off,
  stepping dim red -> green -> blue (each channel <= 40/255), and around.

The RGB goes through `src/WS2812_CH32`, a hardware-timed driver: TIM1's
update event triggers DMA1 channel 5, which streams one GPIO BSHR word per
tick (set / clear / 0 = no-op), so the pulse widths are exact multiples of
the timer period and nothing is masked while the frame goes out - USB CDC
and SysTick keep running. No bit-banging, no calibration. `begin()` measures
the timer clock and the DMA's real cost per word (14 cycles on this board)
and picks the tick from them: 16 cycles, 4 ticks per bit, so the wire
carries T0H 333 / T1H 667 / bit 1332 ns, centred in the WS2812B-2020
windows (T0H 220-380, T1H 580-1000, bit 650-1850 ns). The driver owns TIM1
and DMA1 channel 5 while it exists; `show()` blocks for the frame plus the
300 µs reset latch.

Expected output (USB CDC, 115200): the measurements and the wire timing at
boot, `WS2812: TIM1 clk 48000000 Hz, DMA 14 cyc/word, 4 ticks/bit, tick
3000000 Hz, T0H 333 ns, T1H 666 ns, bit 1332 ns`, then one line per step,
`RGB: <COLOR>` or `RGB: off (user LED)`.

## Build and upload

```shell
pio run                # build
pio run -t upload      # UF2 upload via the 1200-bps CDC touch
pio device monitor     # 115200
```
