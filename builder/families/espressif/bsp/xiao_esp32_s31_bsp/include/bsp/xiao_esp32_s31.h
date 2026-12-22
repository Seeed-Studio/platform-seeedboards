/*
 * XIAO ESP32-S31 Sense — Board Support Package
 * Pin assignments follow the XIAO ESP32-S31 Sense schematic.
 *
 * Board overview:
 *   - MCU    : ESP32-S31NRV32 module (in-package PSRAM, external 32MB QSPI
 *              flash GD25Q256EWIGR on VCC_SPI = 3.3 V, see strapping note)
 *   - Onboard: yellow user LED (active-low), BOOT/RESET buttons, battery
 *              charging, U.FL antenna
 *   - Expand : J3 30-pin B2B -> Sense expansion board (camera DVP / IMU /
 *              PDM mic / SD)
 *   - No RGB LED; I2C has no external pull-ups (see Kconfig)
 */
#ifndef XIAO_ESP32_S31_BSP_H
#define XIAO_ESP32_S31_BSP_H

#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "hal/adc_types.h"      /* adc_unit_t: ADC_UNIT_1 = 0, ADC_UNIT_2 = 1 */
#include "sdkconfig.h"
#include "soc/adc_channel.h"    /* ADC1_GPIOxx_CHANNEL / ADC2_GPIOxx_CHANNEL */

#ifdef __cplusplus
extern "C" {
#endif

/* ======================================================================
 * On-board capabilities (for conditional compilation in upper layers)
 * ====================================================================== */
#define BSP_CAPS_LED       1   /* yellow user LED */
#define BSP_CAPS_BUTTON    1   /* BOOT button */
#define BSP_CAPS_BATTERY   1   /* VBAT divider ADC (no gating) */
#define BSP_CAPS_CAN       0   /* chip TWAI ready, but no on-board transceiver; TX/RX = D17/D18 (GPIO39/38) */
#define BSP_CAPS_CAMERA    0   /* on the expansion board, via B2B */
#define BSP_CAPS_IMU       0   /* ditto */
#define BSP_CAPS_MIC       0   /* ditto */
#define BSP_CAPS_SDCARD    0   /* ditto (dedicated GPIO2-5, JTAG stays free) */

/* ======================================================================
 * On-board devices (main board)
 * ====================================================================== */

/* User LED: D3 yellow, GPIO35 through R15 1.5K to 3V3 -> active-low.
 * Same net as B2B pad 16 (drives the expansion-board LED too). */
#define BSP_LED_GPIO           GPIO_NUM_35
#define BSP_LED_ACTIVE_LOW     1

/* BOOT button: GPIO61 (boot-mode strapping pin), K1 to GND, R7 10K external
 * pull-up, C10 10pF. Pressed = grounded = Joint download boot. */
#define BSP_BTN_BOOT_GPIO      GPIO_NUM_61

/* VBAT sense: R6 2M / R14 1M divider (÷3) -> GPIO49 (module pin 62, net
 * VBAT_ADC/A8), always on, no gating. V1 board: 2M/2M (÷2). */
#define BSP_VBAT_ADC_GPIO      GPIO_NUM_49
#define BSP_VBAT_DIVIDER_RATIO 3.0f

/* Edge-pad I2C (D4/D5, no external pull-ups). V1 had this bus on the
 * RTC-domain GPIO7/6; those two pins are now the camera SCCB (see below). */
#define BSP_I2C_SDA_GPIO       GPIO_NUM_52
#define BSP_I2C_SCL_GPIO       GPIO_NUM_53
#define BSP_I2C_NUM            CONFIG_BSP_I2C_NUM

/* UART0 console (edge pads D6/D7; TX has a 499R series resistor, R9) */
#define BSP_UART0_TX_GPIO      GPIO_NUM_58
#define BSP_UART0_RX_GPIO      GPIO_NUM_59

/* CAN (TWAI): no on-board transceiver. CAN runs on pads D17 = TX (GPIO39)
 * and D18 = RX (GPIO38), also routed to TP14 / TP16. Use an external
 * transceiver wired to D17 / D18. */
#define BSP_CAN_TX_GPIO        GPIO_NUM_39
#define BSP_CAN_RX_GPIO        GPIO_NUM_38

/* Crystal */
#define BSP_XTAL_MHZ           40

/* ======================================================================
 * Edge pads: 23-pin connector U2 (footprint XIAO-23P-Add-On-PRO)
 *   D0-D10 | 3V3 / GND / VBUS | D19-D27
 * D11-D16 are unavailable. D17 and D18 are dedicated CAN pads.
 * A-numbering = schematic ADC labels: A1..A10 = GPIO42..51 contiguous
 * (A8 = GPIO49 is the VBAT sense input, not on an edge pad).
 * ====================================================================== */
#define XIAO_D0   GPIO_NUM_42  /* A1 */
#define XIAO_D1   GPIO_NUM_43  /* A2 */
#define XIAO_D2   GPIO_NUM_45  /* A4 */
#define XIAO_D3   GPIO_NUM_47  /* A6 */
#define XIAO_D4   GPIO_NUM_52  /* SDA */
#define XIAO_D5   GPIO_NUM_53  /* SCL */
#define XIAO_D6   GPIO_NUM_58  /* UART0 TX */
#define XIAO_D7   GPIO_NUM_59  /* UART0 RX */
#define XIAO_D8   GPIO_NUM_21  /* SPI SCLK */
#define XIAO_D9   GPIO_NUM_23  /* SPI MISO */
#define XIAO_D10  GPIO_NUM_25  /* SPI MOSI */
#define XIAO_D17  GPIO_NUM_39  /* CAN_TX */
#define XIAO_D18  GPIO_NUM_38  /* CAN_RX */
#define XIAO_D19  GPIO_NUM_40  /* COMP3 */
#define XIAO_D20  GPIO_NUM_44  /* A3 */
#define XIAO_D21  GPIO_NUM_46  /* A5 */
#define XIAO_D22  GPIO_NUM_48  /* A7 */
#define XIAO_D23  GPIO_NUM_50  /* A9 */
#define XIAO_D24  GPIO_NUM_51  /* A10 */
#define XIAO_D25  GPIO_NUM_20
#define XIAO_D26  GPIO_NUM_22
#define XIAO_D27  GPIO_NUM_24

#define XIAO_A1   GPIO_NUM_42
#define XIAO_A2   GPIO_NUM_43
#define XIAO_A3   GPIO_NUM_44
#define XIAO_A4   GPIO_NUM_45
#define XIAO_A5   GPIO_NUM_46
#define XIAO_A6   GPIO_NUM_47
#define XIAO_A7   GPIO_NUM_48
#define XIAO_A9   GPIO_NUM_50
#define XIAO_A10  GPIO_NUM_51

/* ADC routing for the A pins. On the S31 the ADC channels are
 * fixed to pads: ADC1 ch0-7 = GPIO42-49, ADC2 ch0-7 = GPIO50-57 (IDF
 * soc/adc_channel.h). Single-ended use: every analog pad is its own channel;
 * the datasheet's CHx_N/_P pairing only matters in differential mode.
 * ADC_UNIT_1/2 are enum values (0/1), never write them as bare ints.
 * A4/A5 (D4/D5, the I2C pads) and A9/A10 are ADC2 — unverified on silicon.
 *
 * S31 raw-code facts (IDF v6.1 hal/adc_types.h + adc_oneshot.h; nominal
 * mapping from IDF master esp32s31/adc_cali_line_fitting.c — not in v6.1,
 * whose cali scheme is still a TODO):
 *   - the 17-bit field is a weighted sum of the comparator bits, full scale
 *     is BSP_ADC_FS_CODE = 4393, NOT (1<<17)-1
 *   - nominal mapping: mV = code * 4000 / 4393 - 2000, i.e. the whole code
 *     range spans -2000..+2000 mV; a single-ended input therefore uses codes
 *     2197..4393 for 0..+2000 mV and saturates above +2 V (no attenuation)
 *   - pads come in N/P pairs (GPIO42/43 = ch0 N/P, 44/45 = ch1, ...). The
 *     N-side pads are usable single-ended but their raw code is INVERTED
 *     (higher voltage -> lower code): code = 2*zero - raw, clamped at zero.
 *     XIAO_Ax_ADC_NEG is 1 for those pads.
 *   - per-chip eFuse line-fitting coefficients (IDF master) refine this; on
 *     v0.0 silicon they are not burned, so the nominal mapping is all we have. */
#define BSP_ADC_FS_CODE     4393
#define BSP_ADC_SPAN_MV     4000
#define BSP_ADC_OFFSET_MV   (-2000)
#define BSP_ADC_ZERO_CODE   ((-(BSP_ADC_OFFSET_MV) * BSP_ADC_FS_CODE + BSP_ADC_SPAN_MV - 1) / BSP_ADC_SPAN_MV)  /* 2197 = code at 0 V */
#define XIAO_A1_ADC_UNIT    ADC_UNIT_1
#define XIAO_A1_ADC_CHAN    ADC1_GPIO42_CHANNEL
#define XIAO_A1_ADC_NEG     1
#define XIAO_A2_ADC_UNIT    ADC_UNIT_1
#define XIAO_A2_ADC_CHAN    ADC1_GPIO43_CHANNEL
#define XIAO_A2_ADC_NEG     0
#define XIAO_A3_ADC_UNIT    ADC_UNIT_1
#define XIAO_A3_ADC_CHAN    ADC1_GPIO44_CHANNEL
#define XIAO_A3_ADC_NEG     1
#define XIAO_A4_ADC_UNIT    ADC_UNIT_1
#define XIAO_A4_ADC_CHAN    ADC1_GPIO45_CHANNEL
#define XIAO_A4_ADC_NEG     0
#define XIAO_A5_ADC_UNIT    ADC_UNIT_1
#define XIAO_A5_ADC_CHAN    ADC1_GPIO46_CHANNEL
#define XIAO_A5_ADC_NEG     1
#define XIAO_A6_ADC_UNIT    ADC_UNIT_1
#define XIAO_A6_ADC_CHAN    ADC1_GPIO47_CHANNEL
#define XIAO_A6_ADC_NEG     0
#define XIAO_A7_ADC_UNIT    ADC_UNIT_1
#define XIAO_A7_ADC_CHAN    ADC1_GPIO48_CHANNEL
#define XIAO_A7_ADC_NEG     1
#define XIAO_A9_ADC_UNIT    ADC_UNIT_2
#define XIAO_A9_ADC_CHAN    ADC2_GPIO50_CHANNEL
#define XIAO_A9_ADC_NEG     1
#define XIAO_A10_ADC_UNIT   ADC_UNIT_2
#define XIAO_A10_ADC_CHAN   ADC2_GPIO51_CHANNEL
#define XIAO_A10_ADC_NEG    0
#define BSP_VBAT_ADC_UNIT   ADC_UNIT_1
#define BSP_VBAT_ADC_CHAN   ADC1_GPIO49_CHANNEL
#define BSP_VBAT_ADC_NEG    0

/* ======================================================================
 * J3 30-pin B2B expansion (Sense expansion board: camera / IMU / PDM mic / SD)
 * Comments give the J3 pad number; the schematic net names carry the same
 * number (B2Bxx/<signal>/GPIOn). The connector pin-out is unchanged from V1,
 * but the signal on almost every pad was re-assigned, so a V1/S3-pinout
 * expansion board (e.g. the v1.2 wiki board) must NOT be docked on this core
 * board: its pads 1 and 29 are GND and would short IMU_SCL/IMU_SDA to ground.
 * ====================================================================== */

/* Camera DVP. Data lines are labelled Y2..Y9 (camera D[9:2]); the DVP
 * driver's d0..d7 map to Y2..Y9 with d0 (LSB) = Y2. */
#define BSP_CAM_XCLK_GPIO      GPIO_NUM_8   /* pad  6, CAM_XCLK */
#define BSP_CAM_D0_GPIO        GPIO_NUM_17  /* pad 14, CAM_Y2    */
#define BSP_CAM_D1_GPIO        GPIO_NUM_15  /* pad 13, CAM_Y3    */
#define BSP_CAM_D2_GPIO        GPIO_NUM_14  /* pad 12, CAM_Y4    */
#define BSP_CAM_D3_GPIO        GPIO_NUM_16  /* pad 11, CAM_Y5    */
#define BSP_CAM_D4_GPIO        GPIO_NUM_18  /* pad 10, CAM_Y6    */
#define BSP_CAM_D5_GPIO        GPIO_NUM_10  /* pad  8, CAM_Y7    */
#define BSP_CAM_D6_GPIO        GPIO_NUM_9   /* pad  7, CAM_Y8    */
#define BSP_CAM_D7_GPIO        GPIO_NUM_19  /* pad 21, CAM_Y9    */
#define BSP_CAM_PCLK_GPIO      GPIO_NUM_11  /* pad  9, CAM_PCLK  */
#define BSP_CAM_HREF_GPIO      GPIO_NUM_12  /* pad 22, CAM_HREF  */
#define BSP_CAM_VSYNC_GPIO     GPIO_NUM_13  /* pad 23, CAM_VSYNC */

/* Camera SCCB (I2C) — RTC-domain pins 6/7, the V1 board's edge-pad I2C */
#define BSP_CAM_SCL_GPIO       GPIO_NUM_6   /* pad 24, CAM_SCL */
#define BSP_CAM_SDA_GPIO       GPIO_NUM_7   /* pad 25, CAM_SDA */

/* IMU: own two-wire bus on GPIO0/GPIO1 (no longer shared with the camera
 * SCCB) and no reset line (V1 had IMU_RST on pad 29). */
#define BSP_IMU_SCL_GPIO       GPIO_NUM_0   /* pad  1, IMU_SCL (TP10) */
#define BSP_IMU_SDA_GPIO       GPIO_NUM_1   /* pad 29, IMU_SDA (TP12) */
/* GPIO60 is the second boot-mode strapping pin (download mode needs
 * GPIO61=0 AND GPIO60=1; GPIO61=0 + GPIO60=0 is an invalid combination).
 * It is an INPUT here: the IMU INT line must present a defined level at
 * reset — never drive it from the SoC side. */
#define BSP_IMU_INT_GPIO       GPIO_NUM_60  /* pad 20, IMU_INT, input */

/* PDM mic: straight wiring (DATA on pad 26, CLK on pad 27), matching the
 * S3-pinout expansion board (V1 had the pair crossed). CLK has a 10K
 * pull-UP (R12): GPIO36 is the VDD_SPI strapping pin, so this resistor is
 * what selects the 3.3 V flash rail at reset — do not change it. */
#define BSP_MIC_PDM_CLK_GPIO   GPIO_NUM_36  /* pad 27, MIC_PDMCLK (TP11) */
#define BSP_MIC_PDM_DATA_GPIO  GPIO_NUM_37  /* pad 26, MIC_PDMSDA (TP9)  */

/* SD on dedicated GPIO2-5: no longer shares pins with JTAG (V1 used the
 * MTMS/MTCK/MTDO/MTDI pads). */
#define BSP_SD_CS_GPIO         GPIO_NUM_35  /* pad 16, SD_CS; shared with the on-board LED */
#define BSP_SD_CLK_GPIO        GPIO_NUM_2   /* pad 3, SD_CLK  */
#define BSP_SD_MISO_GPIO       GPIO_NUM_5   /* pad 4, SD_MISO */
#define BSP_SD_MOSI_GPIO       GPIO_NUM_4   /* pad 5, SD_MOSI */

/* Other B2B signals */
#define BSP_B2B_USER_LED_GPIO     GPIO_NUM_35   /* pad 16, same pin as the on-board LED */
/* Not on this board (V1 only, macros removed on purpose):
 *   BSP_IMU_RST_GPIO           - no IMU reset line; pad 29 is IMU_SDA now
 *   BSP_B2B_VBAT_SENSE_EN_GPIO - no VBAT gating; GPIO25 is edge pad D10 (SPI MOSI) now */

/* ======================================================================
 * Fixed-function pins (do not repurpose)
 * ======================================================================
 * USB-C: OTG HS D+/D- on module pins 44/45 through R3/R4 22R (no GPIO
 *   numbers), CC pull-downs R1/R2 5.1K
 * USB 1.1 (FS serial/JTAG): GPIO33/34, test points TP13/TP15 only
 * QSPI external flash: module pins 36-42 (CS/Q/WP/HD/CLK/D), VCC_SPI rail
 * JTAG: MTDO/MTCK/MTDI/MTMS = GPIO54-57, test points TP4/TP3/TP2/TP1 only
 * RST = CHIP_PU (K2)
 * Other test points: TP5 BOOT, TP6 RST, TP7 3V3, TP8/TP17 GND, TP18 VBAT
 */

/* ======================================================================
 * API
 * ====================================================================== */

/* Edge-pad I2C bus: board-level shared bus; init once per project, test
 * modules reuse it via bsp_i2c_get_handle() */
esp_err_t bsp_i2c_init(void);
esp_err_t bsp_i2c_deinit(void);
i2c_master_bus_handle_t bsp_i2c_get_handle(void);

/* User LED (active-low handled internally) */
esp_err_t bsp_led_init(void);
void bsp_led_set(bool on);   /* true = on */

/* No-op on this board, kept so samples written for the V1 core board still
 * link (V1 drove IMU_RST/IMU_INT/VBAT_SENSE_EN low to mimic the S3 core
 * board; none of those nets exists here and IMU_INT is an input). Samples
 * that dock the expansion board may keep calling it. */
esp_err_t bsp_b2b_s3_align_init(void);

/* Console: TinyUSB CDC-ACM on the OTG HS port (VID:PID 2886:8096 via
 * sample sdkconfig). Call once at the top of app_main, before any log
 * output. stdout/stderr/stdin are redirected to the CDC VFS. */
esp_err_t bsp_console_init(void);

/* Blocking line read (the CDC VFS read is non-blocking, fgets(stdin)
 * would spin). Returns buf on a complete line, never NULL on a healthy
 * link; CR/LF stripped. */
char *bsp_console_gets(char *buf, size_t len);

/* Optional: fn is called from the TinyUSB task every time the host opens
 * the port (DTR asserted). Lets a sample re-print its banner — anything
 * printed before enumeration was never seen by the host. */
void bsp_console_set_dtr_hook(void (*fn)(void));

#ifdef __cplusplus
}
#endif

#endif /* XIAO_ESP32_S31_BSP_H */
