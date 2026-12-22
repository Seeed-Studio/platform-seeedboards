# Arduino as an ESP-IDF component

This example builds Arduino Core 4.0.0 as an ESP-IDF 6.1.1 component on XIAO ESP32-C3 and XIAO ESP32-S3 Sense. It uses the same ESP-IDF release as the standalone ESP-IDF example.

`app_main()` initializes Arduino and prints the runtime ESP-IDF version every second. Both the ESP-IDF and Arduino example CI jobs discover this project by framework selection.
