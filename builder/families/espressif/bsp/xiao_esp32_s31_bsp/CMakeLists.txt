idf_component_register(
    SRCS "src/bsp_i2c.c" "src/bsp_led.c" "src/bsp_console.c" "src/bsp_b2b.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_i2c esp_driver_gpio esp_driver_uart esp_hal_ana_conv
)
if(CONFIG_BSP_CONSOLE_USE_CDC)
    idf_component_optional_requires(PRIVATE espressif__esp_tinyusb esp_tinyusb)
endif()
