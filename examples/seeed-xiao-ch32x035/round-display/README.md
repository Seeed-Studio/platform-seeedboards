# Round Display (watchface + RTC + TF card)

Demo for the [Seeed Round Display for XIAO](https://www.seeedstudio.com/round-display-for-xiao-p-5185.html)
(104030087): the shield plugs straight onto the XIAO seat, no jumper
wires. All three shield peripherals in one firmware:

- **GC9A01 240x240 round LCD** — an analog watchface (ticks, hour/minute/
  second hands), scanline-rendered into a 480-byte row buffer and streamed
  over SPI1. No LVGL, no framebuffer: the CH32X035's 46K app flash and 20K
  SRAM cannot hold either.
- **PCF8563 RTC** (I2C 0x51) — the watchface time source. When the VL flag
  says the time is invalid the firmware seeds the build timestamp once;
  with no RTC answer the face falls back to an internal `millis()` clock.
- **TF card slot** — read-only card identification at boot (CMD0/CMD8/
  ACMD41/CMD58, OCR decode). No mount, no FAT, no writes: the probe proves
  the card, the shared SPI1 bus and the D2 card-select line. Insert the
  card before power-up — it is probed exactly once.

Shield pin map (see `src/xiao_round_display.h`): LCD on SPI1
(D8/D9/D10), LCD_CS = D1, D/C = D3, backlight = D6 (active high);
TF shares SPI1 with CS = D2; RTC on I2C1 (D4/D5). Console is USB CDC
only — D6/D7 are backlight/touch-IRQ on the shield and collide with
USART1.

Boot sequence over CDC (115200): `+TF:` probe lines, the 49-command
GC9A01 init report, four solid diagnostic frames (red/green/blue/white),
then `+LCD:FACE=ANALOG,TIME=hh:mm:ss,...` once per second while the
face ticks.

## Build and upload

```shell
pio run                # build
pio run -t upload      # UF2 upload via the 1200-bps CDC touch
pio device monitor     # 115200
```
