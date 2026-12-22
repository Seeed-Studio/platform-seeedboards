#include <Arduino.h>
#include <cstdio>
#include "esp_system.h"

extern "C" void app_main(void)
{
    initArduino();
    for (;;) {
        std::printf("Arduino component ready, ESP-IDF %s\n", esp_get_idf_version());
        delay(1000);
    }
}
