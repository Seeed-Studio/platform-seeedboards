How to build PlatformIO based project
=====================================

1. [Install PlatformIO Core](https://docs.platformio.org/page/core.html)
2. Download [development platform with examples](https://github.com/Seeed-Studio/platform-seeedboards/archive/refs/heads/main.zip)
3. Extract ZIP archive
4. Run these commands:

```shell
# Change directory to example
$ cd platform-seeedboards/examples/seeed-xiao-nrf54lm20a/zephyr-adc

# Build project
$ pio run

# Upload firmware
$ pio run --target upload

# Build specific environment
$ pio run -e seeed-xiao-nrf54lm20a

# Upload firmware for the specific environment
$ pio run -e seeed-xiao-nrf54lm20a --target upload

# Clean build files
$ pio run --target clean
```

Pinout
------

This example uses the `ADC1` input, which corresponds to pin `D1` on the Seeed XIAO board. Connect your analog sensor or potentiometer to this pin.
