/*
 * XIAO CH32X035 + Seeed Round Display for XIAO (104030087) board glue
 *
 * Pin facts come from the reference bring-up sample
 * (xiao-stm32c5-test-plan/stm32c5/zephyr-round-display-watchface, hardware
 * verified) and match the Seeed wiki wiring: the shield plugs straight onto
 * the XIAO expansion connector, no jumper wires.
 *
 *   LCD SPI SCK      D8  = PA5  (SPI1_SCK, core default)
 *   LCD SPI MISO     D9  = PA6  (SPI1_MISO, shared with TF MISO; LCD is
 *                                    write-only and never drives it)
 *   LCD SPI MOSI     D10 = PA7  (SPI1_MOSI)
 *   LCD chip select  D1  = PA1  (manual CS)
 *   TF chip select   D2  = PA2  (manual CS, same SPI1 bus as the LCD)
 *   LCD data/command D3  = PA3  (manual D/C)
 *   I2C SDA          D4  = PC19 (I2C1 full remap)
 *   I2C SCL          D5  = PC18 (I2C1 full remap)
 *   LCD backlight    D6  = PB10 (active HIGH - and USART1_TX: samples must
 *                                    not touch Serial while the shield is
 *                                    attached, USB CDC is the console)
 *   Touch IRQ        D7  = PB11 (USART1_RX; active LOW while a touch is
 *                                    pending - see the CHSC6X section below)
 *
 * This header ships with the round-display example; the board pin
 * aliases it builds on (xiao_ch32x035.h) come from the platform BSP,
 * which the builder already puts on the include path.
 *
 * I2C note (2026-11-23): the PCF8563 driver talks to I2C1 through DIRECT
 * REGISTER WRITES, not the openwch Wire library. Bench verdict on this
 * board: the Wire-library path fails to scan the bus while raw register
 * access works (see the 32-i2c-scan-wire / 33-i2c-scan-reg pair and
 * 15-all-feat v1.4, which took the same way out). The init and timing
 * sequence below is lifted from the hardware-verified 33 scanner. The
 * CHSC6X touch controller sits on the same bus and goes through the
 * same raw-register path (round-display-touch uses it).
 */
#ifndef XIAO_ROUND_DISPLAY_H
#define XIAO_ROUND_DISPLAY_H

#include "Arduino.h"
#include "xiao_ch32x035.h"

/* ---- shield pin aliases (XIAO seat -> this board) ---- */

#define RD_LCD_CS   XIAO_D1     /* PA1, GC9A01 chip select, active LOW */
#define RD_TF_CS    XIAO_D2     /* PA2, TF card chip select, active LOW */
#define RD_LCD_DC   XIAO_D3     /* PA3, GC9A01 data(1)/command(0) */
#define RD_SDA      XIAO_D4     /* PC19, I2C1 SDA (full remap) */
#define RD_SCL      XIAO_D5     /* PC18, I2C1 SCL (full remap) */
#define RD_LCD_BL   XIAO_D6     /* PB10, backlight enable, active HIGH */
#define RD_TOUCH_IRQ XIAO_D7    /* PB11, CHSC6X touch interrupt, active LOW */

/* LCD geometry: GC9A01 round panel, RGB565, write-only over SPI. */
#define RD_LCD_W    240
#define RD_LCD_H    240

/* ================= raw-register I2C1 master (33-i2c-scan-reg recipe) ==== */

/* I2C1 CTLR1 bits */
#define RD_I2C_PE     (1U << 0)
#define RD_I2C_START  (1U << 8)
#define RD_I2C_STOP   (1U << 9)
#define RD_I2C_ACK    (1U << 10)
/* I2C1 STAR1 bits */
#define RD_I2C_SB     (1U << 0)
#define RD_I2C_ADDR   (1U << 1)
#define RD_I2C_TXE    (1U << 7)
#define RD_I2C_RXNE   (1U << 6)
#define RD_I2C_AF     (1U << 10)
/* I2C1 STAR2 bits */
#define RD_I2C_BUSY   (1U << 1)

#define RD_I2C_HZ         100000U  /* conservative standard mode; RTC is 7 B/s */
#define RD_I2C_TIMEOUT_MS 5

/* Wait for a STARx flag, 5 ms timeout (millis() is the time base). */
static inline bool rd_i2c_wait(volatile uint16_t *reg, uint16_t mask, bool want_set)
{
    uint32_t t0 = millis();
    while (((*reg & mask) != 0) != want_set) {
        if (millis() - t0 > RD_I2C_TIMEOUT_MS) {
            return false;
        }
    }
    return true;
}

/* PCLK1 from SystemCoreClock and the RCC CFGR0 PPRE1 divider. */
static inline uint32_t rd_pclk1_hz(void)
{
    static const uint8_t div[8] = { 1, 1, 1, 1, 2, 4, 8, 16 };
    uint8_t ppre1 = (uint8_t)((RCC->CFGR0 >> 8) & 0x7U);
    return SystemCoreClock / div[ppre1];
}

/*
 * Bus bring-up shared by samples 29/30, direct registers only:
 * clocks (APB2 AFIO+GPIOC, APB1 I2C1), PCFR1 SW_CFG=100 (close the
 * default-on SDI debug port, RM 8.3.2.1) + I2C1_RM=101 (SCL/PC18 +
 * SDA/PC19), PC18/PC19 CFGXR nibbles = AF open-drain 50 MHz, then the
 * SPL I2C_Init order: FREQ -> PE=0 -> CCR -> PE=1.
 */
static inline void rd_i2c_begin(void)
{
    uint32_t pclk = rd_pclk1_hz();

    RCC->APB2PCENR |= RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOC;
    RCC->APB1PCENR |= RCC_APB1Periph_I2C1;

    AFIO->PCFR1 = (AFIO->PCFR1 & ~((0x7UL << 24) | (0x7UL << 2)))
                | (0x4UL << 24) | (0x5UL << 2);

    GPIOC->CFGXR = (GPIOC->CFGXR & ~((0xFUL << 8) | (0xFUL << 12)))
                 | (0xFUL << 8) | (0xFUL << 12);

    I2C1->CTLR2 = (uint16_t)(pclk / 1000000U);
    I2C1->CTLR1 = 0;
    I2C1->CKCFGR = (uint16_t)(pclk / (2U * RD_I2C_HZ));
    I2C1->CTLR1 = RD_I2C_PE;
}

/*
 * START + address byte. The caller must own the bus (fresh START after a
 * BUSY wait, or a repeated START mid-transaction). ACK of the address
 * leaves ADDR pending; the CALLER clears it via STAR2 after arming the
 * right ACK/STOP state for the transfer that follows.
 * Returns 0 (ACK), -1 (NACK), -2 (timeout).
 */
static inline int rd_i2c_start_rw(uint8_t addr, uint8_t rw)
{
    uint32_t t0;

    I2C1->CTLR1 |= RD_I2C_START;
    if (!rd_i2c_wait((volatile uint16_t *)&I2C1->STAR1, RD_I2C_SB, true)) {
        I2C1->CTLR1 |= RD_I2C_STOP;
        return -2;
    }
    I2C1->DATAR = (uint16_t)((addr << 1) | rw);
    t0 = millis();
    for (;;) {
        uint16_t sr1 = I2C1->STAR1;
        if (sr1 & RD_I2C_ADDR) {
            return 0;         /* STAR1 read above + caller's STAR2 read clear ADDR */
        }
        if (sr1 & RD_I2C_AF) {
            I2C1->CTLR1 |= RD_I2C_STOP;
            I2C1->STAR1 &= (uint16_t)~RD_I2C_AF;
            return -1;
        }
        if (millis() - t0 > RD_I2C_TIMEOUT_MS) {
            I2C1->CTLR1 |= RD_I2C_STOP;
            return -2;
        }
    }
}

/*
 * Write n bytes (n = 0 is a bare address probe). Waits for an idle bus
 * first. Returns 0, or the start_rw code / -3 (data NACK) / -4 (tx
 * timeout).
 */
static inline int rd_i2c_write_bytes(uint8_t addr, const uint8_t *buf, uint8_t n)
{
    int r;

    if (!rd_i2c_wait((volatile uint16_t *)&I2C1->STAR2, RD_I2C_BUSY, false)) {
        return -5;            /* bus stuck: slave holding or short */
    }
    r = rd_i2c_start_rw(addr, 0);
    if (r != 0) {
        return r;
    }
    (void)I2C1->STAR2;        /* clear ADDR, master transmitter now */

    for (uint8_t i = 0; i < n; i++) {
        uint32_t t0 = millis();
        for (;;) {
            uint16_t sr1 = I2C1->STAR1;
            if (sr1 & RD_I2C_AF) {
                I2C1->CTLR1 |= RD_I2C_STOP;
                I2C1->STAR1 &= (uint16_t)~RD_I2C_AF;
                return -3;
            }
            if (sr1 & RD_I2C_TXE) {
                break;
            }
            if (millis() - t0 > RD_I2C_TIMEOUT_MS) {
                I2C1->CTLR1 |= RD_I2C_STOP;
                return -4;
            }
        }
        I2C1->DATAR = buf[i];
    }

    /* drain the shift register, then release the bus */
    if (!rd_i2c_wait((volatile uint16_t *)&I2C1->STAR1, RD_I2C_TXE, true)) {
        I2C1->CTLR1 |= RD_I2C_STOP;
        return -4;
    }
    I2C1->CTLR1 |= RD_I2C_STOP;
    return 0;
}

/*
 * Receive n bytes after a START in the read direction (ADDR pending from
 * rd_i2c_start_rw(addr, 1)): ACK all but the last byte, NAK + STOP on the
 * last. Returns 0 or -6 (rx timeout).
 */
static inline int rd_i2c_receive(uint8_t *buf, uint8_t n)
{
    if (n == 1) {
        /* ACK must be off and STOP armed BEFORE ADDR is cleared, else the
         * slave sees an ACK and keeps driving after the single byte */
        I2C1->CTLR1 = (I2C1->CTLR1 & ~RD_I2C_ACK) | RD_I2C_STOP;
        (void)I2C1->STAR2;
        if (!rd_i2c_wait((volatile uint16_t *)&I2C1->STAR1, RD_I2C_RXNE, true)) {
            return -6;
        }
        buf[0] = (uint8_t)I2C1->DATAR;
        return 0;
    }

    I2C1->CTLR1 |= RD_I2C_ACK;    /* ACK all but the last byte */
    (void)I2C1->STAR2;            /* clear ADDR, master receiver now */
    for (uint8_t i = 0; i < (uint8_t)(n - 1); i++) {
        if (!rd_i2c_wait((volatile uint16_t *)&I2C1->STAR1, RD_I2C_RXNE, true)) {
            I2C1->CTLR1 |= RD_I2C_STOP;
            return -6;
        }
        buf[i] = (uint8_t)I2C1->DATAR;
    }
    I2C1->CTLR1 = (I2C1->CTLR1 & ~RD_I2C_ACK) | RD_I2C_STOP;
    if (!rd_i2c_wait((volatile uint16_t *)&I2C1->STAR1, RD_I2C_RXNE, true)) {
        return -6;
    }
    buf[n - 1] = (uint8_t)I2C1->DATAR;
    return 0;
}

/*
 * Set the register pointer (single write byte, NO STOP), then repeated
 * START and read n bytes. One transaction, pointer cannot move between
 * the two phases. Returns 0 or negative codes as in write_bytes / -6
 * (rx timeout).
 */
static inline int rd_i2c_write_read(uint8_t addr, uint8_t reg,
                                    uint8_t *buf, uint8_t n)
{
    int r;
    uint32_t t0;

    if (!rd_i2c_wait((volatile uint16_t *)&I2C1->STAR2, RD_I2C_BUSY, false)) {
        return -5;
    }
    r = rd_i2c_start_rw(addr, 0);
    if (r != 0) {
        return r;
    }
    (void)I2C1->STAR2;        /* clear ADDR */

    t0 = millis();
    for (;;) {
        uint16_t sr1 = I2C1->STAR1;
        if (sr1 & RD_I2C_AF) {
            I2C1->CTLR1 |= RD_I2C_STOP;
            I2C1->STAR1 &= (uint16_t)~RD_I2C_AF;
            return -3;
        }
        if (sr1 & RD_I2C_TXE) {
            break;
        }
        if (millis() - t0 > RD_I2C_TIMEOUT_MS) {
            I2C1->CTLR1 |= RD_I2C_STOP;
            return -4;
        }
    }
    I2C1->DATAR = reg;

    /* repeated START: switch to master receiver without releasing the bus */
    r = rd_i2c_start_rw(addr, 1);
    if (r != 0) {
        return r;
    }
    return rd_i2c_receive(buf, n);
}

/*
 * Read n bytes with no register pointer - the Arduino Wire requestFrom()
 * form the Seeed CHSC6X driver relies on. Returns 0, or the start_rw code
 * / -5 / -6 as in write_read.
 */
static inline int rd_i2c_read_bytes(uint8_t addr, uint8_t *buf, uint8_t n)
{
    int r;

    if (!rd_i2c_wait((volatile uint16_t *)&I2C1->STAR2, RD_I2C_BUSY, false)) {
        return -5;
    }
    r = rd_i2c_start_rw(addr, 1);
    if (r != 0) {
        return r;
    }
    return rd_i2c_receive(buf, n);
}

/* ================= PCF8563 RTC on the shield (I2C 0x51) ================ */

/* PCF8563 register map (NXP PCF8563 datasheet, Rev. 6): time registers are
 * BCD; writing the seconds register also clears the VL flag. */
#define PCF8563_ADDR        0x51

#define PCF8563_REG_CTRL1   0x00    /* bit5 STOP: freeze the clock for setting */
#define PCF8563_REG_CTRL2   0x01
#define PCF8563_REG_VL_SEC  0x02    /* bit7 VL (voltage low / invalid time) */
#define PCF8563_REG_MIN     0x03
#define PCF8563_REG_HOUR    0x04
#define PCF8563_REG_DAY     0x05
#define PCF8563_REG_WDAY    0x06
#define PCF8563_REG_MON     0x07    /* bit7 century: 0=19xx 1=20xx */
#define PCF8563_REG_YEAR    0x08

#define PCF8563_VL_FLAG     0x80
#define PCF8563_STOP_BIT    0x20

/* Decoded RTC time (binary, not BCD). Weekday: 0 = Sunday. */
struct pcf8563_tm {
    uint8_t sec;
    uint8_t min;
    uint8_t hour;
    uint8_t day;
    uint8_t wday;
    uint8_t month;      /* 1..12 */
    uint16_t year;      /* full year, e.g. 2026 */
};

/* Zero-length write transaction: ACK means a device sits at 0x51. */
static inline bool rd_pcf8563_probe(void)
{
    return rd_i2c_write_bytes(PCF8563_ADDR, NULL, 0) == 0;
}

static inline uint8_t rd_bcd_enc(uint8_t v)
{
    return (uint8_t)(((v / 10U) << 4) | (v % 10U));
}

static inline uint8_t rd_bcd_dec(uint8_t v)
{
    return (uint8_t)((v >> 4) * 10U + (v & 0x0FU));
}

/* Read the 7 time registers. Returns 0 on success; *vl gets the VL flag. */
static inline int rd_pcf8563_read(struct pcf8563_tm *t, uint8_t *vl)
{
    uint8_t buf[7];

    if (rd_i2c_write_read(PCF8563_ADDR, PCF8563_REG_VL_SEC, buf, 7) != 0) {
        return -1;
    }

    if (vl) {
        *vl = buf[0] & PCF8563_VL_FLAG;
    }
    t->sec  = rd_bcd_dec(buf[0] & 0x7FU);
    t->min  = rd_bcd_dec(buf[1] & 0x7FU);
    t->hour = rd_bcd_dec(buf[2] & 0x3FU);
    t->day  = rd_bcd_dec(buf[3] & 0x3FU);
    t->wday = buf[4] & 0x07U;
    t->month = rd_bcd_dec(buf[5] & 0x1FU);
    t->year = (uint16_t)(2000U + rd_bcd_dec(buf[6]));
    if (buf[5] & 0x80U) {       /* century bit: 1 = 21xx */
        t->year = (uint16_t)(2100U + rd_bcd_dec(buf[6]));
    }
    return 0;
}

/* Write the 7 time registers: STOP the clock, write, release. Writing
 * seconds also clears VL. Fields are validated, out-of-range -> -1. */
static inline int rd_pcf8563_write(const struct pcf8563_tm *t)
{
    uint8_t ctrl;
    uint8_t regs[8];
    int r;

    if (t->sec > 59 || t->min > 59 || t->hour > 23 ||
        t->day < 1 || t->day > 31 || t->wday > 6 ||
        t->month < 1 || t->month > 12 || (t->year / 100U) != 20U) {
        return -1;
    }

    /* current CTRL1, to restore its non-STOP bits afterwards */
    if (rd_i2c_write_read(PCF8563_ADDR, PCF8563_REG_CTRL1, &ctrl, 1) != 0) {
        return -2;
    }

    /* freeze the counters so a rollover cannot land mid-write */
    regs[0] = PCF8563_REG_CTRL1;
    regs[1] = (uint8_t)(ctrl | PCF8563_STOP_BIT);
    r = rd_i2c_write_bytes(PCF8563_ADDR, regs, 2);
    if (r != 0) {
        return -3;
    }

    regs[0] = PCF8563_REG_VL_SEC;
    regs[1] = rd_bcd_enc(t->sec);    /* writing seconds clears VL */
    regs[2] = rd_bcd_enc(t->min);
    regs[3] = rd_bcd_enc(t->hour);
    regs[4] = rd_bcd_enc(t->day);
    regs[5] = t->wday;
    regs[6] = rd_bcd_enc(t->month);
    regs[7] = rd_bcd_enc((uint8_t)(t->year % 100U));
    r = rd_i2c_write_bytes(PCF8563_ADDR, regs, 8);
    if (r != 0) {
        return -4;
    }

    /* release the clock */
    regs[0] = PCF8563_REG_CTRL1;
    regs[1] = (uint8_t)(ctrl & (uint8_t)~PCF8563_STOP_BIT);
    r = rd_i2c_write_bytes(PCF8563_ADDR, regs, 2);
    if (r != 0) {
        return -5;
    }
    return 0;
}

/* ================= CHSC6X touch on the shield (I2C 0x2E) ================ */

/*
 * Report layout (Zephyr drivers/input/input_chsc6x.c and Seeed's
 * lv_xiao_round_screen.h agree): 5 bytes, [0] = points pressed (non-zero
 * while touched), [2] = x, [4] = y, 0..239 at rotation 0. The IRQ line is
 * low while a touch is pending. The Seeed library only reads the bus
 * while IRQ is low - an idle address probe may NACK on a healthy shield,
 * so the boot-time probe is a diagnostic, never a pass criterion.
 *
 * Two read forms exist: the burst read (pointer 0x00, repeated START -
 * Zephyr) and the bare read (no pointer, Wire requestFrom - Seeed). The
 * round-display-touch sample tries both and keeps the one that answers.
 */
#define CHSC6X_ADDR        0x2E
#define CHSC6X_REG_REPORT  0x00
#define CHSC6X_REPORT_LEN  5

#define CHSC6X_PRESSED(r)  ((r)[0] != 0)
#define CHSC6X_X(r)        ((r)[2])
#define CHSC6X_Y(r)        ((r)[4])

/* Zero-length write: 0 = a device sits at 0x2E. */
static inline int chsc6x_probe(void)
{
    return rd_i2c_write_bytes(CHSC6X_ADDR, NULL, 0);
}

/* Burst read: register pointer 0x00, repeated START, 5 bytes. */
static inline int chsc6x_read(uint8_t rep[CHSC6X_REPORT_LEN])
{
    return rd_i2c_write_read(CHSC6X_ADDR, CHSC6X_REG_REPORT, rep, CHSC6X_REPORT_LEN);
}

/* Bare read: START + address, 5 bytes, no pointer phase. */
static inline int chsc6x_read_bare(uint8_t rep[CHSC6X_REPORT_LEN])
{
    return rd_i2c_read_bytes(CHSC6X_ADDR, rep, CHSC6X_REPORT_LEN);
}

#endif /* XIAO_ROUND_DISPLAY_H */
