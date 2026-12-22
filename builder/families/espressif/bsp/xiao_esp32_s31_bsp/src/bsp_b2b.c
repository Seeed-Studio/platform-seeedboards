/*
 * bsp_b2b.c — no-op on the XIAO ESP32-S31 Sense
 *
 * The earlier board revision drove three B2B pads low at boot
 * (IMU_RST / IMU_INT / VBAT_SENSE_EN) to mimic the levels the S3 core board
 * presents to a docked S3-pinout expansion board. None of those nets exists
 * on this board: pad 29 and pad 1 are the IMU I2C, pad 20 is the IMU
 * interrupt INPUT (on strapping pin GPIO60), and the VBAT divider is always
 * on. Driving anything here would fight the IMU or short I2C to ground.
 *
 * The symbol is kept so samples written for V1 still link unchanged.
 */
#include "bsp/xiao_esp32_s31.h"

esp_err_t bsp_b2b_s3_align_init(void)
{
    return ESP_OK;
}
