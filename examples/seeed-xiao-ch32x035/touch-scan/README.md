# Touch scan (CHSC6X on the Round Display shield)

Standalone touch demo for the [Seeed Round Display for XIAO](https://www.seeedstudio.com/round-display-for-xiao-p-5185.html)
(104030087): nothing but the shield's **CHSC6X capacitive touch** (I2C
0x2E, IRQ on D7) and the USB CDC console - no LCD, no RTC, no TF card.
The shield plugs straight onto the XIAO seat.

The controller is read through the raw-register I2C1 recipe the
`round-display` sample uses for its RTC (D4/D5): the openwch Wire library
does not work on this board. Report layout: 5 bytes, `[0]` non-zero while
touched, `[2]` = x, `[4]` = y. Both read forms in the wild are tried at
boot - burst (register pointer 0x00 + repeated START, the Zephyr driver)
and bare (`Wire.requestFrom`, the Seeed library) - and the one that answers
is used.

Each press is captured as a trace and printed after the release (nothing
is printed during the press, so CDC writes do not disturb the timing):

```text
+TOUCH:PRESS=X=120,Y=130,IRQ=0,T=4821
+TOUCH:RELEASE=X=60,Y=40,MS=310,SAMPLES=420,POINTS=22,PATH=150,IRQ=1,MAXDT=40
+TOUCH:PT=X=118,Y=128,DT=15,READS=20
+TOUCH:PT=X=112,Y=124,DT=15,READS=21
...
+TOUCH:TRACE=END
```

- `DT` - ms between distinct reports: the controller's own report rate.
- `READS` - polls spent per distinct report (poll rate vs report rate).
- `PATH` - integer path length of the press in px; `MS` its duration.
- `IRQ` after the release - INT level once the reports stop: whether it
  stays low past the last touch.

While idle, the address probe runs every 3 s (`+TOUCH:IDLE_PROBE=`): the
Seeed library never reads an idle controller, so this shows whether it
NACKs while asleep - a boot-time NACK is not a fault by itself.

Console is USB CDC only - D7 is USART1_RX on the shield, so
`board_build.usb_cdc` must stay enabled.

## Build and upload

```shell
pio run                # build
pio run -t upload      # UF2 upload via the 1200-bps CDC touch
pio device monitor     # 115200
```
