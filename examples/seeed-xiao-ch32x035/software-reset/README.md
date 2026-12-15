# K1 software reset

The XIAO CH32X035 has no hardware reset pin: the K1 key (silkscreen
"RST") sits on PB12 and firmware has to turn a press into a reset. The
platform does that out of the box - a tap restarts the sketch, a 2 s hold
reboots into the bootloader - so a sketch that wants the key for itself
turns the board default off first (`board_build.user_btn_reset = false`,
as this sample's `platformio.ini` does). The sample then shows the
mechanism from the sketch side: it arms EXTI12 on the falling edge,
debounces the level in the loop and calls `NVIC_SystemReset()`.

The reset fires on key **release**, not press: the TinyUF2 bootloader
samples PB12 right after boot and enters DFU while the key is still held.
Waiting for the release keeps the board returning to the app.

Evidence of the reset without a serial adapter: 3 quick LED blinks at
every boot, then a 50 ms heartbeat flash once per second — both restart
after every reset. Over USB CDC the boot banner prints the decoded reset
cause (POWER-ON after a cold plug, SOFTWARE after a K1 press) and an
`ALIVE uptime=<s>` line every 5 s restarts from zero.

Notes:

- Holding K1 while plugging USB enters the TinyUF2 bootloader DFU mode
  (double blink + long pause), not this app.
- Two quick press/release cycles within ~500 ms can hit the bootloader's
  double-tap window; unplug/replug to return to the app.

## Build and upload

```shell
pio run                # build (blink + .uf2 image)
pio run -t upload      # UF2 upload via the 1200-bps CDC touch
pio device monitor     # 115200
```
