# XIAO ESP32-S31 Sense blink

This example blinks the onboard LED and prints a heartbeat over USB CDC.

Build and upload it with PlatformIO:

```text
pio run -t upload
```

The S31 BSP provides the USB CDC console and the platform provides the board's default upload behavior. Open the monitor at 115200 baud with `pio device monitor`.
