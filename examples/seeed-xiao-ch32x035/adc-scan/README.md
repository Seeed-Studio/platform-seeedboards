# ADC scan (A0-A3)

Streams the four XIAO analog inputs A0..A3 (PA0..PA3 = ADC1_IN0..IN3) as
millivolt readings every 500 ms.

The core `analogRead()` path is not used: on the X035 the core never
programs the ADC clock divider, so the conversions run with SPL
single-shot software triggers at fADC = 3 MHz (48 MHz/16, the condition
the datasheet error specs are quoted at). WCH-recommended crosstalk
mitigations are applied: a discarded dummy conversion after each channel
switch (sample capacitor precharge) and a discarded VREFINT conversion
between channels.

The full-scale reference is self-calibrated every round against the
internal ~1.2 V reference (VREFINT): `K = 1200 * 4095 / raw_vrefint`.
The 3V3 rail (VBUS via DCDC) drifts with port, load and temperature, so
a fixed per-board constant goes stale while K tracks it. Each line
prints VDD so a DMM can cross-check at any time.

Expected output (USB CDC, 115200):

```text
ADC: VDD=3338mV A0=930mV(1142) A1=0mV(0) A2=1650mV(2048) A3=0mV(0)
```

Drive every pin under test; tie unused analog inputs to GND — floating
pins read charge-sharing ghosts.

## Build and upload

```shell
pio run                # build
pio run -t upload      # UF2 upload via the 1200-bps CDC touch
pio device monitor     # 115200
```
