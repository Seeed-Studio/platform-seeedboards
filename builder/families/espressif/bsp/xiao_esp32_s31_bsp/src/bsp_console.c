/*
 * Board console for XIAO ESP32-S31, two backends (Kconfig "XIAO ESP32-S31
 * BSP" menu, CONFIG_BSP_CONSOLE_USE_CDC):
 *
 *  - UART0 backend (default): logs, commands and responses all stay on
 *    UART0 (D6/D7). TinyUSB is not initialised at all, so output can never
 *    migrate to USB. IDF console (CONFIG_ESP_CONSOLE_UART_DEFAULT) provides
 *    the stdio VFS; this backend only fixes terminal line endings.
 *
 *  - CDC backend (product form): the XIAO USB-C sits on the OTG HS
 *    controller with no USB-Serial-JTAG (the preview-target SoC header
 *    claims otherwise; measured reality wins), so the console rides a
 *    CDC-ACM device instead. VID:PID = 2886:8096 (board vendor).
 *    stdout/stderr/stdin are dup2'd onto the CDC VFS after install, so
 *    printf / ESP_LOG / fgets(stdin) all work. The tusb VFS read is
 *    non-blocking (returns 0 when the host sent nothing), so use
 *    bsp_console_gets() instead of fgets(stdin) — it blocks.
 */
#include "bsp/xiao_esp32_s31.h"

#include "sdkconfig.h"

static const char *TAG = "bsp_console";

#if CONFIG_BSP_CONSOLE_USE_CDC

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_private/system_internal.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_vfs_common.h"
#include "tusb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_cdc_acm.h"
#include "vfs_tinyusb.h"

static int s_cdc_fd = -1;
static void (*s_dtr_hook)(void);

/* Host side opens the port -> DTR asserted. Fired in the TinyUSB task. */
static void on_line_state_changed(int itf, cdcacm_event_t *event)
{
    if (itf != 0 || event->type != CDC_EVENT_LINE_STATE_CHANGED) {
        return;
    }
    if (event->line_state_changed_data.dtr && s_dtr_hook) {
        s_dtr_hook();
    }
}

static void on_line_coding_changed(int itf, cdcacm_event_t *event)
{
    if (itf != 0 || event->type != CDC_EVENT_LINE_CODING_CHANGED ||
        event->line_coding_changed_data.p_line_coding->bit_rate != 1200) {
        return;
    }

    /* TinyUF2's ESP-IDF second stage reads this hint on software reset.
     * Detach OTG HS first so the host can enumerate the bootloader drive. */
    (void)esp_reset_reason();
    esp_reset_reason_set_hint((esp_reset_reason_t)0x11F2);
    tud_disconnect();
    esp_rom_delay_us(20000);
    esp_restart();
}

esp_err_t bsp_console_init(void)
{
    /* esp_tinyusb 3.0.1: the TINYUSB_DEFAULT_CONFIG() macro fills the port
     * (HIGH_SPEED on the S31 - single-port HS-only chip), the task settings
     * (from Kconfig) and the default descriptors. VID/PID still come from
     * the Kconfig TINYUSB_DESC_* options set in the sample's
     * sdkconfig.defaults (2886:8096). */
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    esp_err_t err = tinyusb_driver_install(&tusb_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_driver_install: %s", esp_err_to_name(err));
        return err;
    }

    /* Allocate the CDC-ACM interface object first: esp_vfs_tusb_cdc_register
     * hard-checks tinyusb_cdcacm_initialized() and rejects with
     * ESP_ERR_INVALID_STATE when nobody has created the ACM object
     * (tinyusb_driver_install does NOT do it implicitly). */
    const tinyusb_config_cdcacm_t acm_cfg = {
        .cdc_port = TINYUSB_CDC_ACM_0,
        .callback_rx = NULL,
        .callback_rx_wanted_char = NULL,
        .callback_line_state_changed = on_line_state_changed,
        .callback_line_coding_changed = on_line_coding_changed,
    };
    err = tinyusb_cdcacm_init(&acm_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_cdcacm_init: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_vfs_tusb_cdc_register(0, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cdc vfs register: %s", esp_err_to_name(err));
        return err;
    }
    /* Terminal-friendly line endings: CRLF out, CRLF/CR in -> LF. */
    esp_vfs_tusb_cdc_set_tx_line_endings(ESP_LINE_ENDINGS_CRLF);
    esp_vfs_tusb_cdc_set_rx_line_endings(ESP_LINE_ENDINGS_CRLF);

    /* ESP-IDF newlib has no dup2: reclaim the stdio fds 0/1/2 and reopen
     * the CDC on them (lowest-free-fd allocation does the redirect). */
    close(STDIN_FILENO);
    close(STDOUT_FILENO);
    close(STDERR_FILENO);
    int fd0 = open(VFS_TUSB_PATH_DEFAULT, O_RDWR);
    int fd1 = open(VFS_TUSB_PATH_DEFAULT, O_RDWR);
    int fd2 = open(VFS_TUSB_PATH_DEFAULT, O_RDWR);
    if (fd0 != STDIN_FILENO || fd1 != STDOUT_FILENO || fd2 != STDERR_FILENO) {
        ESP_LOGE(TAG, "stdio redirect failed (%d/%d/%d)", fd0, fd1, fd2);
        return ESP_FAIL;
    }
    s_cdc_fd = fd0;
    setvbuf(stdout, NULL, _IOLBF, 0);

    ESP_LOGI(TAG, "console on TinyUSB CDC (" VFS_TUSB_PATH_DEFAULT ")");
    return ESP_OK;
}

char *bsp_console_gets(char *buf, size_t len)
{
    if (s_cdc_fd < 0 || !buf || len < 2) {
        return NULL;
    }
    size_t filled = 0;
    while (filled < len - 1) {
        /* tusb VFS read is non-blocking: 0 = host sent nothing yet */
        ssize_t n = read(s_cdc_fd, buf + filled, 1);
        if (n > 0) {
            /* Terminate on LF or bare CR: terminals configured for CR-only
             * line endings never send LF, and the CR->LF translation above
             * only rewrites a full CRLF pair. */
            if (buf[filled] == '\n' || buf[filled] == '\r') {
                buf[filled] = '\0';
                return buf;
            }
            filled++;
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    buf[len - 1] = '\0';
    return buf;
}

bool bsp_console_connected(void)
{
    return s_cdc_fd >= 0;
}

void bsp_console_set_dtr_hook(void (*fn)(void))
{
    s_dtr_hook = fn;
}

#else /* UART0 backend: logs and console stay on UART0, no TinyUSB */

#include <stdio.h>

#include "esp_err.h"
#include "esp_log.h"
#include "driver/uart_vfs.h"

esp_err_t bsp_console_init(void)
{
    /* stdio on UART0 is provided by the IDF console
     * (CONFIG_ESP_CONSOLE_UART_DEFAULT); only make the line endings
     * terminal-friendly here. */
    uart_vfs_dev_port_set_tx_line_endings(CONFIG_ESP_CONSOLE_UART_NUM, ESP_LINE_ENDINGS_CRLF);
    uart_vfs_dev_port_set_rx_line_endings(CONFIG_ESP_CONSOLE_UART_NUM, ESP_LINE_ENDINGS_CRLF);
    ESP_LOGI(TAG, "console on UART0 (logs and commands)");
    return ESP_OK;
}

char *bsp_console_gets(char *buf, size_t len)
{
    /* The UART driver VFS read blocks, unlike the CDC one. */
    return fgets(buf, (int)len, stdin);
}

bool bsp_console_connected(void)
{
    return true;
}

void bsp_console_set_dtr_hook(void (*fn)(void))
{
    /* DTR is a USB concept; nothing to hook on UART. */
    (void)fn;
}

#endif /* CONFIG_BSP_CONSOLE_USE_CDC */
