# XIAO ESP32-S31 Sense BSP

The user LED is active-low on GPIO35. UART0 uses D6 (TX, GPIO58) and D7 (RX, GPIO59). Application code uses the macros in `include/bsp/xiao_esp32_s31.h`.

UART0 builds require no TinyUSB component. Enabling `CONFIG_BSP_CONSOLE_USE_CDC` additionally requires the application's `esp_tinyusb` component, compatible with the 3.x API. With the CDC console active, setting the port to 1200 baud requests TinyUF2 over USB-C.
