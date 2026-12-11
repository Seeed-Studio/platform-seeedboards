/*
 * CDC bridge hook for the XIAO CH32X035, riding the single point every
 * terminal passes through.
 *
 * The openwch core's own CDC stack (usbfs_x035) calls UART2_USB_Init()
 * every time the host sends CDC SET_LINE_CODING, after storing the new
 * line coding in Uart.Com_Cfg. That function is a plain global stub in
 * cdc_bridge_stubs.c, so the builder links this file with
 * -Wl,--wrap=UART2_USB_Init: the call is redirected here, the core stays
 * untouched.
 *
 * Role 1 - 1200-bps bootloader touch: a line coding of 1200 baud is the
 * host-side "enter bootloader" signal (PlatformIO's TouchSerialPort),
 * same as every UF2-capable board. Write the double-tap magic to the
 * fixed .noinit address at the top of RAM, then soft reset; the
 * bootloader (tinyuf2-xiao ports/ch32x035) keeps the magic across soft
 * resets and enters its upload window, exposing the XIAO035BOOT drive.
 * Holding K1 (PB12) while powering up writes the same magic as a manual
 * fallback.
 *
 * Role 2 - DTR-less terminal support: the core's USBSerial::write() only
 * sends while USBFS_LineOpen is set, and that flag is only set by
 * SET_CONTROL_LINE_STATE with the DTR bit - pyserial, the Arduino serial
 * monitor and PuTTY all assert it, but plenty of serial tools never do,
 * and would see a permanently silent port. A terminal that opens the
 * port always sends SET_LINE_CODING (the driver programs its baud), so
 * this hook also forces the gate open once the device is enumerated:
 * with nobody listening the flag stays 0 and boot-time prints keep
 * being dropped instantly, exactly as before.
 */
#if defined(CH32X035) && defined(CH32X035_USB_CDC)

#include <stdint.h>

#include "ch32x035.h"
#include "usbfs_x035/wch_cdc_uart.h"
#include "usbfs_x035/ch32x035_usbfs_device.h"

/* Same value as the bootloader's DBL_TAP_MAGIC (board_api.h). */
#define DBL_TAP_MAGIC 0xF01669EF

/* 0x20000000 + 20K RAM - 4: matches _board_dfu_dbl_tap in the bootloader
 * and app linker scripts. */
#define DBL_TAP_REG (*(volatile uint32_t *)0x20004FFCUL)

extern void __real_UART2_USB_Init(void);

void __wrap_UART2_USB_Init(void)
{
    __real_UART2_USB_Init();

    uint32_t baud = Uart.Com_Cfg[0]
                  | ((uint32_t)Uart.Com_Cfg[1] << 8)
                  | ((uint32_t)Uart.Com_Cfg[2] << 16)
                  | ((uint32_t)Uart.Com_Cfg[3] << 24);
    if (baud == 1200) {
        DBL_TAP_REG = DBL_TAP_MAGIC;
        NVIC_SystemReset();
    }

    /* Any terminal that opens the port lands here (SET_LINE_CODING), so
     * this is where DTR-less tools get the gate opened for them. */
    if (USBFS_DevEnumStatus)
        USBFS_LineOpen = 1;
}

#endif /* CH32X035 && CH32X035_USB_CDC */
