#include "bsp/xiao_esp32_s31.h"

esp_err_t bsp_led_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BSP_LED_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        return err;
    }
    gpio_set_level(BSP_LED_GPIO, 1); /* Active-low: default to off at power-up */
    return ESP_OK;
}

void bsp_led_set(bool on)
{
    /* Through 1.5K to 3V3; a low level lights the LED */
    gpio_set_level(BSP_LED_GPIO, on ? 0 : 1);
}
