# Round Display (tap switches colour)

Minimal touch app for the [Seeed Round Display for XIAO](https://www.seeedstudio.com/round-display-for-xiao-p-5185.html)
(104030087): **every touch switches the panel to the next colour** of a
fixed palette (red, green, blue, yellow, cyan, magenta, white, dark grey).
One full-screen fill per touch, nothing else in the loop - the response
is the controller's own report latency (one ~13 ms period) plus the fill
(~110 ms at 12 MHz). The shield plugs straight onto the XIAO seat, no
jumper wires.

How it works:

- The touch IRQ (D7, active low) is polled every loop pass; a poll reads
  the 5-byte report twice 1 ms apart and keeps it only if both reads agree.
  The controller updates its report bytes one by one (a single read can
  catch a torn frame) and emits a lift-off frame (`Y = 1`, still "pressed")
  lasting under a millisecond - see `touch-scan` for the bench trace.
- The first confirmed report of a touch fires the fill at once (not on
  release); the touch is then inert until it releases and 150 ms pass, so
  one touch is one colour.
- The fill is a single RAMWR window of 240 rows at 12 MHz, ~110 ms.

Shield pin map (see `src/xiao_round_display.h`): LCD on SPI1 (D8/D9/D10),
LCD_CS = D1, D/C = D3, backlight = D6 (active high); touch on I2C1 (D4/D5)
at 0x2E, touch IRQ = D7. The controller is read through the same
raw-register I2C1 recipe the RTC uses in `round-display` - the openwch Wire
library does not work on this board. Console is USB CDC only - D6/D7
collide with USART1, so `board_build.usb_cdc` must stay enabled.

Log over CDC (115200): `+LCD:INIT=`, `+LCD:FILL=<colour>,MS=` (boot and
every touch), the touch probe (`+TOUCH:ADDR_RET=`, `+TOUCH:READ5:` with
both read forms and the raw report), `+TOUCH:CFG=`, `+TOUCH:PRESS=X=,Y=`,
`+TOUCH:RELEASE=MS=,POLLS=,MAXGAP=`, and one `+HB` line per second with
the loop rate.

The boot-time touch probe is a diagnostic, not a pass criterion: the
controller sleeps when idle and NACKs until first touched (the Seeed
library only reads it with IRQ low). The sample is working when each touch
yields one `+TOUCH:PRESS` followed by one `+LCD:FILL=` and the colour
changes; `MAXGAP` stays in the tens of ms.

## Build and upload

```shell
pio run                # build
pio run -t upload      # UF2 upload via the 1200-bps CDC touch
pio device monitor     # 115200
```
