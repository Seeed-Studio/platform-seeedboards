#include <stdio.h>
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void app_main(void)
{
    for (;;) {
        printf("ESP-IDF %s is running\n", esp_get_idf_version());
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
