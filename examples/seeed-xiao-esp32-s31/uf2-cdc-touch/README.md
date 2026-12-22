# XIAO ESP32-S31 Sense USB upload

Connect the board with a USB-C data cable. The board must already have TinyUF2 installed.

Run `pio run -t upload`. If the running firmware lacks the 1200-baud trigger, press and release RST, then immediately tap BOOT. The uploader waits for `XIAOS31BOOT` and copies the application.

The LED blinks once per second. Run `pio device monitor` to read the heartbeat over USB CDC. Close the monitor before uploading again. The BSP handles the 1200-baud touch automatically while this firmware is running.
