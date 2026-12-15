/*
 * round-display - Seeed Round Display for XIAO (104030087) demo, all three
 * shield peripherals in one firmware:
 *
 *   GC9A01 240x240 round LCD  - analog watchface, scanline-rendered
 *   PCF8563 RTC (I2C 0x51)    - the watchface time source
 *   TF card slot (SPI1, CS=D2) - read-only card identification at boot
 *
 * Hardware: the shield plugs straight onto the XIAO seat. LCD and TF
 * share SPI1 (D8/D9/D10 = PA5/PA6/PA7); LCD_CS = D1 (PA1), D/C = D3
 * (PA3), backlight = D6 (PB10, active HIGH), TF_CS = D2 (PA2); the RTC
 * sits on I2C1 (D4/D5 = PC19/PC18, full remap) at 0x51. Console is USB
 * CDC only - D6/D7 (backlight / touch IRQ) collide with USART1 while
 * the shield is attached, so Serial must stay untouched.
 *
 * Boot sequence: TF card identification (raw-register SPI1 at 375 kHz,
 * the SD-spec identification cap; the LCD stays off the shared bus with
 * CS held HIGH), then the LCD bring-up (backlight pulse, the exact
 * 49-command Seeed TFT_eSPI GC9A01 init sequence at 375 kHz, solid
 * red/green/blue/white diagnostic frames at 12 MHz), then the RTC
 * (probe 0x51, seed the build timestamp once when the VL flag says the
 * time is invalid). The watchface then ticks from the RTC, redrawn when
 * the seconds field changes; with no RTC answer it falls back to an
 * internal millis() clock and logs RTCSRC=INTERNAL.
 *
 * No LVGL, no framebuffer: 20K SRAM / 46K flash cannot hold either.
 * The watchface is scanline-rendered into a 480-byte row buffer and
 * streamed to the panel row by row inside one RAMWR window.
 *
 * TF red line, same policy as the reference bring-up samples: no
 * CMD16/17/24/25, no mount, no FAT, no writes. The protocol sequence
 * proves the card, the shared SPI1 signals and the D2 card-select line;
 * it does not prove a file-system layer. The card must be inserted at
 * boot - it is probed exactly once.
 */
#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "SPI.h"
#include "xiao_round_display.h"

#define FW_NAME       "round-display"

/* SPI taps on this platform: 48 MHz PCLK / 2..256 -> 24/12/6/3/1.5/750k/375k.
 * 375 kHz for LCD bring-up and the SD identification phase (the SD spec
 * caps it at 400 kHz), 12 MHz for pixel data. */
#define LCD_INIT_HZ   375000U
#define LCD_DATA_HZ   12000000U

/* GC9A01 registers used outside the init table (commands, not data). */
#define GC9A01_CASET  0x2A
#define GC9A01_RASET  0x2B
#define GC9A01_RAMWR  0x2C

/* ---------------------------------------------------------------- console */

/* USB CDC (core stack): D6/D7 are backlight/touch-IRQ on the shield, so
 * the hardware USART must not be used while the shield is attached. */
static void print_line(const char *s)
{
    Serial.println(s);
}

/* ------------------------------------------------- TF card (raw SPI1) ---- */

/* TF slot pins as raw GPIOA/B bits (shield mapping, see file header). */

#define TF_CS_BIT     2U    /* PA2, D2, card select, active LOW */
#define LCD_CS_BIT    1U    /* PA1, D1, kept HIGH so the LCD stays off the bus */
#define LCD_DC_BIT    3U    /* PA3, D3, driven LOW */
#define BL_BIT        10U   /* PB10, D6, backlight, driven LOW */

#define ACMD41_TIMEOUT_MS 1000U
#define XFER_TIMEOUT_MS   5U     /* per-flag guard in tf_xfer */

#define TF_CS_HIGH()  (GPIOA->BSHR = (uint32_t)(1U << TF_CS_BIT))
#define TF_CS_LOW()   (GPIOA->BSHR = (uint32_t)(1U << (16U + TF_CS_BIT)))

/* SD command numbers and CRCs that must be valid during identification. */
#define SD_CMD0       0x00       /* GO_IDLE_STATE, CRC 0x95 */
#define SD_CMD8       0x08       /* SEND_IF_COND, CRC 0x87, arg 0x000001AA */
#define SD_CMD55      0x37       /* APP_CMD */
#define SD_ACMD41     0x29       /* SD_SEND_OP_COND, arg HCS (bit30) */
#define SD_CMD58      0x3A       /* READ_OCR */
#define SD_CRC_CMD0   0x95
#define SD_CRC_CMD8   0x87
#define SD_CMD_BYTE(cmd) (uint8_t)(0x40U | (cmd))

/* The TF card is driven by direct register writes only: the core SPI
 * library does not bring the card up on this silicon (bench verdict,
 * same failure class as the Wire I2C case). The LCD in this sketch does
 * go through SPI.transfer() - the slow path, ~690 ms a fill;
 * round-display-touch drives the LCD on the registers as well
 * (~110 ms). Pin mux for the shield's SPI1 slot, no library calls:
 * PA5 SCK / PA7 MOSI = 0xB (AF push-pull 50 MHz), PA6 MISO = 0x4
 * (floating input), PA1/PA2/PA3 = 0x3 (output PP); PB10 backlight
 * = 0x3 in CFGHR. */
static void tf_pins_init_raw(void)
{
    RCC->APB2PCENR |= RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB
                    | RCC_APB2Periph_AFIO;

    uint32_t m = (0xFU << (4U * 1)) | (0xFU << (4U * 2)) | (0xFU << (4U * 3))
               | (0xFU << (4U * 5)) | (0xFU << (4U * 6)) | (0xFU << (4U * 7));
    GPIOA->CFGLR = (GPIOA->CFGLR & ~m)
                 | (0x3U << (4U * 1))    /* PA1 LCD_CS: output PP */
                 | (0x3U << (4U * 2))    /* PA2 TF CS:  output PP */
                 | (0x3U << (4U * 3))    /* PA3 DC:     output PP */
                 | (0xBU << (4U * 5))    /* PA5 SCK:    AF PP 50 MHz */
                 | (0x4U << (4U * 6))    /* PA6 MISO:   floating input */
                 | (0xBU << (4U * 7));   /* PA7 MOSI:   AF PP 50 MHz */

    GPIOB->CFGHR = (GPIOB->CFGHR & ~(0xFU << (4U * 2)))
                 | (0x3U << (4U * 2));   /* PB10 BL: output PP, driven LOW */

    TF_CS_HIGH();
    GPIOA->BSHR = (1U << LCD_CS_BIT) | (1U << (16U + LCD_DC_BIT));
    GPIOB->BSHR = (1U << (16U + BL_BIT));      /* backlight off */
}

/* SPI1 master, mode 0, SSM+SSI (CS by GPIO), BR=110 -> 48 MHz PCLK2/128 =
 * 375 kHz (SD identification cap 400 kHz), 8-bit MSB-first; SPE last. */
static void tf_spi1_init_raw(void)
{
    RCC->APB2PCENR |= RCC_APB2Periph_SPI1;

    SPI1->CTLR1 = 0;                    /* SPE off while reconfiguring */
    SPI1->CTLR1 = SPI_CTLR1_MSTR | SPI_CTLR1_SSM | SPI_CTLR1_SSI
                | SPI_CTLR1_BR_1 | SPI_CTLR1_BR_2;
    SPI1->CTLR1 |= SPI_CTLR1_SPE;
}

/* One full-duplex byte, 5 ms timeout per flag wait. Returns 0xFF on timeout
 * - same value as an idle MISO, so the g_xfer_timeouts counter is what
 * tells a stuck peripheral flag apart from a silent card. */
static uint32_t g_xfer_timeouts;

static uint8_t tf_xfer(uint8_t d)
{
    uint32_t t0 = millis();

    while (!(SPI1->STATR & SPI_STATR_TXE)) {
        if (millis() - t0 > XFER_TIMEOUT_MS) {
            g_xfer_timeouts++;
            return 0xFF;
        }
    }
    SPI1->DATAR = d;
    while (!(SPI1->STATR & SPI_STATR_RXNE)) {
        if (millis() - t0 > XFER_TIMEOUT_MS) {
            g_xfer_timeouts++;
            return 0xFF;
        }
    }
    return (uint8_t)SPI1->DATAR;
}

/* One command frame, returns the R1 byte; the caller reads any trailing
 * bytes separately. arg is big-endian on the wire. */
static uint8_t tf_cmd(uint8_t cmd, uint32_t arg, uint8_t crc)
{
    tf_xfer(SD_CMD_BYTE(cmd));
    tf_xfer((uint8_t)(arg >> 24));
    tf_xfer((uint8_t)(arg >> 16));
    tf_xfer((uint8_t)(arg >> 8));
    tf_xfer((uint8_t)arg);
    tf_xfer(crc);

    /* Ncr: the card may stall up to 8 bytes before R1; keep clocking and
     * look for a start bit (bit7 clear). All-0xFF = nothing drove the
     * bus (no card), a stuck 0x00 = card busy/shorted. */
    for (uint8_t n = 0; n < 16; n++) {
        uint8_t r = tf_xfer(0xFF);
        if (r != 0xFFU) {
            return r;
        }
    }
    return 0xFF;
}

/* Extra clocks between commands (Nec) while CS stays low. */
static void tf_nec(void)
{
    (void)tf_xfer(0xFF);
}

/*
 * Read-only card identification (SD Physical Layer Simplified Spec 6.0 /
 * ChaN's SPI bring-up recipe): CMD0 -> CMD8 -> CMD55+ACMD41 loop ->
 * CMD58, CS low across the whole sequence. Prints one +TF line per
 * step and the OCR decode; never touches a data block.
 */
static void tf_probe(void)
{
    char buf[96];
    char hex[16];
    uint8_t r1;
    uint8_t ocr[4];
    uint32_t t0;
    uint32_t attempts = 0;

    /* card power-up sync: >=74 clocks with CS deasserted (10 bytes) */
    TF_CS_HIGH();
    for (uint8_t i = 0; i < 10; i++) {
        (void)tf_xfer(0xFF);
    }

    /* CS stays LOW through the whole sequence (ChaN's init recipe) */
    TF_CS_LOW();

    /* CMD0 - GO_IDLE_STATE, expect R1 = 0x01 */
    for (uint8_t n = 0; n < 5; n++) {
        r1 = tf_cmd(SD_CMD0, 0U, SD_CRC_CMD0);
        if (r1 == 0x01U) {
            break;
        }
        tf_nec();
        delay(2);
    }
    if (r1 != 0x01U) {
        snprintf(buf, sizeof(buf), "+TF:CMD0_RET=-1,ERR=NO_R1,R1=0x%02X,EXPECT=0x01 (no card / seat)", r1);
        goto fail;
    }
    print_line("+TF:CMD0_RET=0,ERR=OK,R1=0x01,PATH=RAW_REG");
    tf_nec();

    /* CMD8 - voltage check 2.7-3.6V + check pattern, expect R7 echo */
    {
        uint8_t r7[4];
        r1 = tf_cmd(SD_CMD8, 0x000001AAUL, SD_CRC_CMD8);
        if (r1 != 0x01U) {
            snprintf(buf, sizeof(buf), "+TF:CMD8_RET=-2,ERR=BAD_R1,R1=0x%02X,EXPECT=R1_01_R7_000001AA", r1);
            goto fail;
        }
        for (uint8_t i = 0; i < 4; i++) {
            r7[i] = tf_xfer(0xFF);
        }
        snprintf(hex, sizeof(hex), "%02X%02X%02X%02X", r7[0], r7[1], r7[2], r7[3]);
        if (r7[2] != 0x01U || r7[3] != 0xAAU) {
            snprintf(buf, sizeof(buf), "+TF:CMD8_RET=-3,ERR=BAD_R7,R7=%s,EXPECT=R1_01_R7_000001AA", hex);
            goto fail;
        }
        print_line("+TF:CMD8_RET=0,ERR=OK,R1=0x01,R7=000001AA");
    }
    tf_nec();

    /* ACMD41 loop: CMD55 + ACMD41(HCS) until the card clears R1 idle */
    t0 = millis();
    for (;;) {
        r1 = tf_cmd(SD_CMD55, 0U, 0x01U);
        if (r1 != 0x01U) {
            snprintf(buf, sizeof(buf), "+TF:CMD55_RET=-2,ERR=BAD_R1,R1=0x%02X,EXPECT=R1_01", r1);
            goto fail;
        }
        tf_nec();
        r1 = tf_cmd(SD_ACMD41, 0x40000000UL, 0x01U);
        attempts++;
        if (r1 == 0x00U) {
            break;
        }
        if (r1 != 0x01U) {
            snprintf(buf, sizeof(buf), "+TF:ACMD41_RET=-2,ERR=BAD_R1,R1=0x%02X,EXPECT=R1_00", r1);
            goto fail;
        }
        if (millis() - t0 > ACMD41_TIMEOUT_MS) {
            snprintf(buf, sizeof(buf), "+TF:ACMD41_RET=-4,ERR=TIMEOUT,ATTEMPTS=%u,EXPECT=R1_00", (unsigned)attempts);
            goto fail;
        }
        tf_nec();
        delay(10);
    }
    print_line("+TF:CMD55_RET=0,ERR=OK,ACMD41_RET=0,ERR=OK,R1=0x00");
    tf_nec();

    /* CMD58 - OCR: power-up status + card capacity class */
    r1 = tf_cmd(SD_CMD58, 0U, 0x01U);
    if (r1 != 0x00U) {
        snprintf(buf, sizeof(buf), "+TF:CMD58_RET=-5,ERR=BAD_R1,R1=0x%02X,EXPECT=R1_00", r1);
        goto fail;
    }
    for (uint8_t i = 0; i < 4; i++) {
        ocr[i] = tf_xfer(0xFF);
    }
    snprintf(hex, sizeof(hex), "%02X%02X%02X%02X", ocr[0], ocr[1], ocr[2], ocr[3]);
    snprintf(buf, sizeof(buf), "+TF:CMD58_RET=0,ERR=OK,OCR=%s", hex);
    print_line(buf);
    tf_nec();

    /* done: release the bus */
    TF_CS_HIGH();
    (void)tf_xfer(0xFF);

    /* OCR decode: bit31 power-up done, bit30 CCS (1 = SDHC/SDXC block addr) */
    {
        uint8_t powered = (ocr[0] & 0x80U) != 0;
        uint8_t ccs = (ocr[0] & 0x40U) != 0;
        snprintf(buf, sizeof(buf), "+TF:OCR_DECODE:POWERED_UP=%u,CCS=%u,TYPE=%s,ADDR_MODEL=%s",
                 (unsigned)powered, (unsigned)ccs,
                 ccs ? "SDHC/SDXC" : "SDSC",
                 ccs ? "BLOCK" : "BYTE");
        print_line(buf);
    }
    print_line("+TF:RESULT=PASS (shared SPI1 + D2 card-select + card protocol verified)");
    return;

fail:
    TF_CS_HIGH();
    (void)tf_xfer(0xFF);
    print_line(buf);
    print_line("+TF:RESULT=FAIL (card absent or seat/pull-up issue - probed once at boot)");
}

/* ------------------------------------------------------- init command table */

/* Exact command order and payloads from SeeedStudio_TFT_eSPI
 * GC9A01_Init.h, as ported and hardware-verified by the reference sample. */
struct lcd_cmd {
    uint8_t cmd;
    const uint8_t *data;
    uint8_t len;
    uint16_t delay_ms;
};

static const uint8_t d_b6[]  = { 0x00, 0x20 };
static const uint8_t d_90[]  = { 0x08, 0x08, 0x08, 0x08 };
static const uint8_t d_ff3[] = { 0x60, 0x01, 0x04 };
static const uint8_t d_e1[]  = { 0x10, 0x0e };
static const uint8_t d_df[]  = { 0x21, 0x0c, 0x02 };
static const uint8_t d_f0[]  = { 0x45, 0x09, 0x08, 0x08, 0x26, 0x2a };
static const uint8_t d_f1[]  = { 0x43, 0x70, 0x72, 0x36, 0x37, 0x6f };
static const uint8_t d_ed[]  = { 0x1b, 0x0b };
static const uint8_t d_70[]  = { 0x07, 0x07, 0x04, 0x0e, 0x0f, 0x09, 0x07, 0x08, 0x03 };
static const uint8_t d_62[]  = { 0x18, 0x0d, 0x71, 0xed, 0x70, 0x70,
                                 0x18, 0x0f, 0x71, 0xef, 0x70, 0x70 };
static const uint8_t d_63[]  = { 0x18, 0x11, 0x71, 0xf1, 0x70, 0x70,
                                 0x18, 0x13, 0x71, 0xf3, 0x70, 0x70 };
static const uint8_t d_64[]  = { 0x28, 0x29, 0xf1, 0x01, 0xf1, 0x00, 0x07 };
static const uint8_t d_66[]  = { 0x3c, 0x00, 0xcd, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00 };
static const uint8_t d_67[]  = { 0x00, 0x3c, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10, 0x32, 0x98 };
static const uint8_t d_74[]  = { 0x10, 0x85, 0x80, 0x00, 0x00, 0x4e, 0x00 };
static const uint8_t d_98[]  = { 0x3e, 0x07 };
static const uint8_t d_eb[]  = { 0x14 };
static const uint8_t d_84[]  = { 0x40 };
static const uint8_t d_ff1[] = { 0xff };
static const uint8_t d_88[]  = { 0x0a };
static const uint8_t d_89[]  = { 0x21 };
static const uint8_t d_8b[]  = { 0x80 };
static const uint8_t d_8c[]  = { 0x01 };
static const uint8_t d_c3[]  = { 0x13 };
static const uint8_t d_c9[]  = { 0x22 };
static const uint8_t d_be[]  = { 0x11 };
static const uint8_t d_ae[]  = { 0x77 };
static const uint8_t d_cd[]  = { 0x63 };
static const uint8_t d_e8[]  = { 0x34 };
static const uint8_t d_3a[]  = { 0x05 };
static const uint8_t d_06[]  = { 0x06 };
static const uint8_t d_00[]  = { 0x00 };

#define C0(c)        { (c), NULL, 0, 0 }
#define C1(c, p)     { (c), (p), 1, 0 }
#define CN(c, p)     { (c), (p), (uint8_t)sizeof(p), 0 }

static const struct lcd_cmd gc9a01_init[] = {
    C0(0xef), C1(0xeb, d_eb), C0(0xfe),
    C0(0xef), C1(0xeb, d_eb), C1(0x84, d_84),
    C1(0x85, d_ff1), C1(0x86, d_ff1), C1(0x87, d_ff1), C1(0x88, d_88),
    C1(0x89, d_89), C1(0x8a, d_00), C1(0x8b, d_8b),
    C1(0x8c, d_8c), C1(0x8d, d_8c),
    C1(0x8e, d_ff1), C1(0x8f, d_ff1),
    CN(0xb6, d_b6), C1(0x3a, d_3a),
    CN(0x90, d_90), C1(0xbd, d_06),
    C1(0xbc, d_00), CN(0xff, d_ff3),
    C1(0xc3, d_c3), C1(0xc4, d_c3),
    C1(0xc9, d_c9), C1(0xbe, d_be),
    CN(0xe1, d_e1),
    CN(0xdf, d_df),
    CN(0xf0, d_f0),
    CN(0xf1, d_f1),
    CN(0xf2, d_f0),
    CN(0xf3, d_f1),
    CN(0xed, d_ed), C1(0xae, d_ae),
    C1(0xcd, d_cd), CN(0x70, d_70),
    C1(0xe8, d_e8), CN(0x62, d_62),
    CN(0x63, d_63),
    CN(0x64, d_64),
    CN(0x66, d_66),
    CN(0x67, d_67),
    CN(0x74, d_74),
    CN(0x98, d_98), C0(0x35),
    C0(0x21),
    { 0x11, NULL, 0, 120 },    /* sleep out */
    { 0x29, NULL, 0, 20 },     /* display on */
};
#define GC9A01_INIT_LEN ((uint16_t)(sizeof(gc9a01_init) / sizeof(gc9a01_init[0])))

/* ------------------------------------------------------------- LCD plumbing */

static void lcd_select(void)  { digitalWrite(RD_LCD_CS, LOW); }
static void lcd_deselect(void){ digitalWrite(RD_LCD_CS, HIGH); }

/* One command byte (D/C low) optionally followed by data (D/C high),
 * inside a single CS-low window. */
static void lcd_cmd_data(uint8_t cmd, const uint8_t *data, uint16_t len)
{
    lcd_select();
    digitalWrite(RD_LCD_DC, LOW);
    SPI.transfer(cmd);
    if (len) {
        digitalWrite(RD_LCD_DC, HIGH);
        for (uint16_t i = 0; i < len; i++) {
            SPI.transfer(data[i]);
        }
    }
    lcd_deselect();
}

/* Run the full init table at the bring-up tap. */
static void lcd_init_sequence(void)
{
    SPI.beginTransaction(SPISettings(LCD_INIT_HZ, MSBFIRST, SPI_MODE0));
    for (uint16_t i = 0; i < GC9A01_INIT_LEN; i++) {
        lcd_cmd_data(gc9a01_init[i].cmd, gc9a01_init[i].data, gc9a01_init[i].len);
        if (gc9a01_init[i].delay_ms) {
            delay(gc9a01_init[i].delay_ms);
        }
    }
    SPI.endTransaction();
}

/* Full-screen write window, then keep CS low while the caller streams rows. */
static void lcd_begin_full_frame(void)
{
    static const uint8_t win[4] = { 0, 0, (RD_LCD_W - 1) >> 8, (RD_LCD_W - 1) & 0xFF };

    lcd_cmd_data(GC9A01_CASET, win, 4);
    lcd_cmd_data(GC9A01_RASET, win, 4);
    lcd_select();
    digitalWrite(RD_LCD_DC, LOW);
    SPI.transfer(GC9A01_RAMWR);
    digitalWrite(RD_LCD_DC, HIGH);
    /* CS stays LOW: all following row writes go into this RAMWR window. */
}

static void lcd_end_full_frame(void)
{
    lcd_deselect();
}

/* ------------------------------------------------------------- scanline face */

/* RGB565 palette (big-endian on the wire: high byte first). */
#define RGB_BLACK   0x0000
#define RGB_WHITE   0xFFFF
#define RGB_RED     0xF800
#define RGB_GREEN   0x07E0
#define RGB_BLUE    0x001F
#define RGB_CYAN    0x07FF

/* Row scratch: 240 pixels, RGB565, byte pairs MSB first. */
static uint8_t row_bytes[RD_LCD_W * 2];

static inline void row_put(uint16_t x, uint16_t c)
{
    row_bytes[2U * x] = (uint8_t)(c >> 8);
    row_bytes[2U * x + 1U] = (uint8_t)(c & 0xFF);
}

/* Drawable segment: thick line (x0,y0)-(x1,y1), half-width w, color. */
struct seg {
    float x0, y0, x1, y1;
    float w;
    uint16_t color;
};

/* Squared distance from point (px,py) to the segment, projected+clamped. */
static float seg_dist2(const struct seg *s, float px, float py)
{
    float dx = s->x1 - s->x0;
    float dy = s->y1 - s->y0;
    float len2 = dx * dx + dy * dy;
    float t;

    if (len2 < 1e-6f) {                 /* degenerate: a dot */
        dx = px - s->x0;
        dy = py - s->y0;
        return dx * dx + dy * dy;
    }
    t = ((px - s->x0) * dx + (py - s->y0) * dy) / len2;
    if (t < 0.0f) {
        t = 0.0f;
    } else if (t > 1.0f) {
        t = 1.0f;
    }
    dx = px - (s->x0 + t * dx);
    dy = py - (s->y0 + t * dy);
    return dx * dx + dy * dy;
}

#define FACE_CX     119.5f
#define FACE_CY     119.5f
#define FACE_R      119.0f          /* visible panel radius */

/* Angle helper: 12 o'clock = 0, clockwise positive. */
static void hand_endpoint(float angle_rad, float len, float *ex, float *ey)
{
    *ex = FACE_CX + len * sinf(angle_rad);
    *ey = FACE_CY - len * cosf(angle_rad);
}

/* Render one watchface frame from h/m/s and stream it to the panel.
 * Scanline order: background, ticks, hands (hour -> min -> sec), centre
 * dot; later primitives paint over earlier ones. */
static void watchface_draw(uint8_t h, uint8_t m, uint8_t s)
{
    struct seg segs[3 + 12 + 1];
    uint8_t nseg = 0;
    uint16_t segi;
    float hour_a, min_a, sec_a;

    /* hands: angles from the time */
    hour_a = ((h % 12U) + (float)m / 60.0f + (float)s / 3600.0f) * (float)M_PI / 6.0f;
    min_a  = ((float)m + (float)s / 60.0f) * (float)M_PI / 30.0f;
    sec_a  = (float)s * (float)M_PI / 30.0f;

    {
        float ex, ey;
        hand_endpoint(hour_a, 68.0f, &ex, &ey);   /* hour: white, thick */
        segs[nseg++] = (struct seg){ FACE_CX, FACE_CY, ex, ey, 4.0f, RGB_WHITE };
        hand_endpoint(min_a, 98.0f, &ex, &ey);    /* minute: cyan */
        segs[nseg++] = (struct seg){ FACE_CX, FACE_CY, ex, ey, 3.0f, RGB_CYAN };
        hand_endpoint(sec_a, 110.0f, &ex, &ey);   /* second: red, thin */
        segs[nseg++] = (struct seg){ FACE_CX, FACE_CY, ex, ey, 2.0f, RGB_RED };
    }
    for (uint8_t k = 0; k < 12; k++) {            /* tick marks at the rim */
        float a = (float)k * (float)M_PI / 6.0f;
        float w = (k % 3 == 0) ? 3.0f : 2.0f;
        float r0 = (k % 3 == 0) ? 100.0f : 104.0f;
        segs[nseg++] = (struct seg){
            FACE_CX + r0 * sinf(a), FACE_CY - r0 * cosf(a),
            FACE_CX + 117.0f * sinf(a), FACE_CY - 117.0f * cosf(a),
            w, RGB_WHITE };
    }
    segs[nseg++] = (struct seg){ FACE_CX, FACE_CY, FACE_CX, FACE_CY, 6.0f, RGB_RED };

    /* Bounding boxes, one per segment (scanline culling). */
    struct { int16_t x0, x1, y0, y1; } bb[sizeof(segs) / sizeof(segs[0])];
    for (segi = 0; segi < nseg; segi++) {
        float w = segs[segi].w;
        int16_t x0 = (int16_t)(segs[segi].x0 < segs[segi].x1 ? segs[segi].x0 : segs[segi].x1) - (int16_t)w - 1;
        int16_t x1 = (int16_t)(segs[segi].x0 > segs[segi].x1 ? segs[segi].x0 : segs[segi].x1) + (int16_t)w + 1;
        int16_t y0 = (int16_t)(segs[segi].y0 < segs[segi].y1 ? segs[segi].y0 : segs[segi].y1) - (int16_t)w - 1;
        int16_t y1 = (int16_t)(segs[segi].y0 > segs[segi].y1 ? segs[segi].y0 : segs[segi].y1) + (int16_t)w + 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > RD_LCD_W - 1) x1 = RD_LCD_W - 1;
        if (y1 > RD_LCD_H - 1) y1 = RD_LCD_H - 1;
        bb[segi].x0 = x0; bb[segi].x1 = x1; bb[segi].y0 = y0; bb[segi].y1 = y1;
    }

    SPI.beginTransaction(SPISettings(LCD_DATA_HZ, MSBFIRST, SPI_MODE0));
    lcd_begin_full_frame();

    for (int16_t y = 0; y < RD_LCD_H; y++) {
        float fy = (float)y + 0.5f;

        /* background + round mask */
        memset(row_bytes, 0, sizeof(row_bytes));      /* black, MSB-first 0x0000 */
        {
            float dy = fy - FACE_CY;
            float maxdx = FACE_R * FACE_R - dy * dy;
            float rside = sqrtf(maxdx > 0.0f ? maxdx : 0.0f) + 0.5f;
            int16_t x0 = (int16_t)(FACE_CX - rside);
            int16_t x1 = (int16_t)(FACE_CX + rside);
            if (x0 < 0) x0 = 0;
            if (x1 > RD_LCD_W - 1) x1 = RD_LCD_W - 1;
            for (int16_t x = x0; x <= x1; x++) {
                row_put((uint16_t)x, 0x0008U);        /* near-black face bg */
            }
        }

        /* segments whose bounding box touches this row */
        for (segi = 0; segi < nseg; segi++) {
            if (y < bb[segi].y0 || y > bb[segi].y1) {
                continue;
            }
            for (int16_t x = bb[segi].x0; x <= bb[segi].x1; x++) {
                float d2 = seg_dist2(&segs[segi], (float)x + 0.5f, fy);
                if (d2 <= segs[segi].w * segs[segi].w) {
                    row_put((uint16_t)x, segs[segi].color);
                }
            }
        }

        SPI.transfer(row_bytes, sizeof(row_bytes));
    }

    lcd_end_full_frame();
    SPI.endTransaction();
}

/* Solid diagnostic frame: fill the round face with one colour. */
static void solid_frame(uint16_t color)
{
    SPI.beginTransaction(SPISettings(LCD_DATA_HZ, MSBFIRST, SPI_MODE0));
    lcd_begin_full_frame();
    for (int16_t y = 0; y < RD_LCD_H; y++) {
        memset(row_bytes, 0, sizeof(row_bytes));
        {
            float dy = (float)y + 0.5f - FACE_CY;
            float maxdx = FACE_R * FACE_R - dy * dy;
            float rside = sqrtf(maxdx > 0.0f ? maxdx : 0.0f) + 0.5f;
            int16_t x0 = (int16_t)(FACE_CX - rside);
            int16_t x1 = (int16_t)(FACE_CX + rside);
            if (x0 < 0) x0 = 0;
            if (x1 > RD_LCD_W - 1) x1 = RD_LCD_W - 1;
            for (int16_t x = x0; x <= x1; x++) {
                row_put((uint16_t)x, color);
            }
        }
        SPI.transfer(row_bytes, sizeof(row_bytes));
    }
    lcd_end_full_frame();
    SPI.endTransaction();
}

/* --------------------------------------------------------------- time source */

/* Build timestamp decoder (deterministic seed for hardware validation,
 * not a source of real-world time). */
static int month_from_abbrev(const char *m)
{
    static const char *const months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
    };
    for (int i = 0; i < 12; i++) {
        if (strncmp(m, months[i], 3) == 0) {
            return i;
        }
    }
    return -1;
}

static int weekday_of(int y, int m, int d)
{
    static const int off[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 2) {
        y--;
    }
    return (y + y / 4 - y / 100 + y / 400 + off[m] + d) % 7;
}

static int build_time(struct pcf8563_tm *t)
{
    char mon[4] = { 0 };
    int y, d, h, mi, s, m;

    if (sscanf(__DATE__, "%3s %d %d", mon, &d, &y) != 3 ||
        sscanf(__TIME__, "%d:%d:%d", &h, &mi, &s) != 3) {
        return -1;
    }
    m = month_from_abbrev(mon);
    if (m < 0) {
        return -1;
    }
    t->sec = (uint8_t)s;
    t->min = (uint8_t)mi;
    t->hour = (uint8_t)h;
    t->day = (uint8_t)d;
    t->wday = (uint8_t)weekday_of(y, m, d);
    t->month = (uint8_t)(m + 1);
    t->year = (uint16_t)y;
    return 0;
}

static uint8_t rtc_present;       /* PCF8563 answered the probe */
static struct pcf8563_tm t_int;   /* internal fallback clock */
static uint32_t t_int_ms;         /* millis() at the internal-clock second */
static uint32_t g_seq;
static uint8_t last_shown_sec = 0xFF;

/* Get h/m/s for the watchface. */
static void face_time(uint8_t *h, uint8_t *m, uint8_t *s)
{
    if (rtc_present) {
        struct pcf8563_tm t;
        if (rd_pcf8563_read(&t, NULL) == 0) {
            *h = t.hour;
            *m = t.min;
            *s = t.sec;
        }
        return;                     /* bus hiccup: keep the last drawn face */
    }
    uint32_t elapsed = (millis() - t_int_ms) / 1000U;
    uint32_t total = 3600UL * t_int.hour + 60UL * t_int.min + t_int.sec + elapsed;
    *h = (uint8_t)((total / 3600UL) % 24UL);
    *m = (uint8_t)((total / 60UL) % 60UL);
    *s = (uint8_t)(total % 60UL);
}

/* -------------------------------------------------------------------- setup */

void setup()
{
    char buf[96];
    uint32_t t0;

    Serial.begin(115200);          /* USB CDC; USART1 is wired to the shield */
    /* The core CDC writer drops output until the host opens the port
     * (DTR). Wait bounded so the banner is not lost. */
    uint32_t t_serial = millis();
    while (!Serial && millis() - t_serial < 2500) {
        delay(10);
    }
    led_user_init();

    print_line(FW_NAME ": Round Display for XIAO demo - LCD watchface + RTC + TF card");
    print_line("LCD: GC9A01 240x240 RGB565 write-only, SPI1 D8/D9/D10, CS=D1, DC=D3, BL=D6");
    print_line("RTC: PCF8563 @0x51 on D4/D5; TF: card slot on SPI1, CS=D2 (read-only probe)");
    print_line("Console is CDC only - D6/D7 are backlight/touch-IRQ on the shield");

    /* 1. TF card identification: raw-register SPI1, LCD parked off the bus
     * (CS high, backlight low). The card is probed exactly once - the
     * read-only red line, no file-system traffic afterwards. */
    tf_pins_init_raw();
    tf_spi1_init_raw();
    tf_probe();

    /* 2. LCD bring-up. */
    /* backlight physical pulse: off ~1s, then on (reference boot step) */
    pinMode(RD_LCD_BL, OUTPUT);
    digitalWrite(RD_LCD_BL, LOW);
    delay(1000);
    digitalWrite(RD_LCD_BL, HIGH);

    /* park outputs: TF deselected, D/C idle low */
    pinMode(RD_TF_CS, OUTPUT);
    digitalWrite(RD_TF_CS, HIGH);
    pinMode(RD_LCD_DC, OUTPUT);
    digitalWrite(RD_LCD_DC, LOW);
    pinMode(RD_LCD_CS, OUTPUT);
    digitalWrite(RD_LCD_CS, HIGH);

    SPI.begin();
    SPI.beginTransaction(SPISettings(LCD_INIT_HZ, MSBFIRST, SPI_MODE0));
    SPI.endTransaction();

    /* 49-command Seeed init at the bring-up tap */
    t0 = millis();
    lcd_init_sequence();
    /* %u, not %lu: the WCH toolchain's libc_nano emits nothing for the
     * 'l' modifier (hardware finding), and on RV32 int == long width. */
    snprintf(buf, sizeof(buf), "+LCD:INIT=SEEED_TFT_ESPI_GC9A01,RET=0,ERR=OK,COMMANDS=%u,MS=%u",
             (unsigned)GC9A01_INIT_LEN, (unsigned)(millis() - t0));
    print_line(buf);

    /* solid diagnostic frames at the data tap */
    static const struct { const char *name; uint16_t color; } frames[] = {
        { "RED", RGB_RED }, { "GREEN", RGB_GREEN },
        { "BLUE", RGB_BLUE }, { "WHITE", RGB_WHITE },
    };
    for (uint8_t i = 0; i < 4; i++) {
        t0 = millis();
        solid_frame(frames[i].color);
        snprintf(buf, sizeof(buf), "+LCD:FRAME=%s,RET=0,ERR=OK,PHYSICAL=USER_OBSERVE,MS=%u",
                 frames[i].name, (unsigned)(millis() - t0));
        print_line(buf);
        delay(700);              /* each colour stays observable */
    }

    /* 3. time source: PCF8563 when it answers, else internal clock */
    rd_i2c_begin();
    rtc_present = rd_pcf8563_probe();
    if (rtc_present) {
        struct pcf8563_tm t;
        uint8_t vl = 1;
        int ret = rd_pcf8563_read(&t, &vl);
        if (ret == 0 && vl) {
            struct pcf8563_tm seed;
            if (build_time(&seed) == 0) {
                int wret = rd_pcf8563_write(&seed);
                snprintf(buf, sizeof(buf), "+RTC:SET_IF_INVALID=BUILD_TIME,SET_RET=%d,TIME=%s",
                         wret, __DATE__ " " __TIME__);
                print_line(buf);
            }
        }
        print_line("+RTC:PROBE=ACK,RTCSRC=PCF8563");
    } else {
        (void)build_time(&t_int);
        t_int_ms = millis();
        print_line("+RTC:PROBE=NACK,RTCSRC=INTERNAL (face keeps ticking, RTC absent)");
    }

    g_seq = 0;
    last_shown_sec = 0xFF;       /* force the first draw in loop() */
}

void loop()
{
    uint8_t h = 0, m = 0, s = 0;   /* face_time leaves them untouched on a bus hiccup */
    char buf[96];
    uint32_t t0;

    face_time(&h, &m, &s);
    if (s == last_shown_sec) {
        return;                    /* nothing new to draw */
    }

    t0 = millis();
    watchface_draw(h, m, s);
    last_shown_sec = s;
    g_seq++;

    snprintf(buf, sizeof(buf), "+LCD:FACE=ANALOG,TIME=%02u:%02u:%02u,RTCSRC=%s,DRAW_MS=%u,SEQ=%u",
             (unsigned)h, (unsigned)m, (unsigned)s,
             rtc_present ? "PCF8563" : "INTERNAL",
             (unsigned)(millis() - t0), (unsigned)g_seq);
    print_line(buf);

    /* heartbeat: 50ms green blink once per drawn second, app-alive marker */
    digitalWrite(LED_USER, LED_USER_ON);
    delay(50);
    digitalWrite(LED_USER, LED_USER_OFF);
}
