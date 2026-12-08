# Battery voltage

Reads the battery voltage through the on-board measurement chain once
per second:

```text
VBAT -> GLF72101 load switch (EN = PB9) -> R9/R10 10K+10K divider -> PC0 (ADC1_IN10)
```

Battery voltage = PC0 voltage x 2. Each cycle opens the divider switch
for only ~2 ms (enable -> 1 ms settle -> dummy + 16 averaged conversions
-> disable) so its ~210 µA @ 4.2 V leakage stays off the battery between
measurements.

The ADC path is the SPL single-shot engine from the adc-scan sample
(fADC 3 MHz, dummy conversion per channel switch, VREFINT flush) with
per-round reference self-calibration: `K = 1200 * 4095 / raw_vrefint`.
Every line prints VDD for a DMM cross-check.

The board has no battery connector — inject or measure the battery
source at TP7 (VBAT) against GND (TP8/TP12). Expected accuracy vs a
DMM at TP7 is within ±50 mV.

## Console: UART, not USB

The measurement is meant to run on battery power, and on VBUS power the
board does not run from VBAT - so the demo ships with the USB CDC stack
out of the build (`board_build.usb_cdc = false`) and logs on **USART1,
TX = D6 (PB10)**, 115200 8N1. Read it with a USB-serial adapter (adapter
RX -> D6, GND -> board GND); with the board on USB power the adapter's
RX line is all that is needed, on battery power the adapter still
grounds and listens. Nothing enumerates on USB.

Expected output (USART1, 115200):

```text
14-bat-voltage v2.1: battery voltage via divider (F&P 13) - console USART1 D6
BAT: 3854mV(raw=2389,div=2,VDD=3338mV)
```

## Build and upload

```shell
pio run                # build
pio device monitor -d <adapter port>   # 115200, the USB-serial adapter
```

With USB CDC off there is no 1200-bps touch, so `pio run -t upload`
cannot auto-enter the bootloader: put the board into the `XIAO035BOOT`
mode manually (hold K1 for 2 s while the sketch runs, or hold K1 while
plugging USB) and drop
`.pio/build/seeed-xiao-ch32x035/firmware.uf2` onto it, or flash with
WCH-LinkE. To go back to a CDC-enabled build, remove the
`board_build.usb_cdc = false` line and rebuild.
