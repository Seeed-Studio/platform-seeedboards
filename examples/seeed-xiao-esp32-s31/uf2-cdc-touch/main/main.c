#include <stdio.h>
#include "bsp/xiao_esp32_s31.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void app_main(void)
{
    ESP_ERROR_CHECK(bsp_led_init());
    ESP_ERROR_CHECK(bsp_console_init());

    unsigned long count = 0;
    for (;;) {
        bsp_led_set(true);
        printf("Heartbeat %lu\n", ++count);
        vTaskDelay(pdMS_TO_TICKS(500));
        bsp_led_set(false);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
