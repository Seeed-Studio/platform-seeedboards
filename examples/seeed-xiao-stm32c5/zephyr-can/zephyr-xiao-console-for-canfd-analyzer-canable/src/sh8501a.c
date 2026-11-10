/*
 * SH8501A 0.95" 120x240 AMOLED — Zephyr driver implementation.
 * See sh8501a.h for the pin map and SPI settings.
 */
#include "sh8501a.h"
#include "sh8501a_init_seq.h"

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/dt-bindings/spi/spi.h>
#include <zephyr/sys/printk.h>
#include <soc.h>

/* --- hardware mapping ---------------------------------------------------- */
#define SPI_DEV     DEVICE_DT_GET(DT_NODELABEL(spi3))

#define CS_DEV      DEVICE_DT_GET(DT_NODELABEL(gpiob))
#define CS_PIN      0          /* PB0, active low */
#define DC_DEV      DEVICE_DT_GET(DT_NODELABEL(gpioa))
#define DC_PIN      3          /* PA3, 0 = command, 1 = data */
#define RES_DEV     DEVICE_DT_GET(DT_NODELABEL(gpioa))
#define RES_PIN     2          /* PA2, active low */

/* High byte first, Mode 0, full-duplex — exactly like the reference mx_spi3.c
 * (HAL_SPI_DIRECTION_FULL_DUPLEX). The panel is write-only, so the SPI's MISO
 * sees nothing, but matching the reference full-duplex keeps the frame timing
 * identical. CS is handled manually on PB0 (st,soft-nss in app.overlay). */
static const struct spi_config spi_cfg = {
	.frequency = 9000000U,
	.operation = SPI_OP_MODE_MASTER
		   | SPI_WORD_SET(8)
		   | SPI_TRANSFER_MSB,
	.slave = 0,
	/* .cs left zeroed -> the SPI driver does not manage chip select; PB0 is
	 * toggled manually around each transfer (write-only panel). */
};

static const struct device *spi;
static const struct device *cs_dev, *dc_dev, *res_dev;

/* Scratch buffer for the color fill path. Static so it never lands on the
 * main thread stack. Not reentrant, but this is a single-writer display. */
static uint8_t scratch[256];

static int transmit(const uint8_t *buf, size_t len)
{
	struct spi_buf tx = {
		.buf = (void *)buf,
		.len = len,
	};
	const struct spi_buf_set tx_set = {
		.buffers = &tx,
		.count = 1,
	};

	int rc = spi_transceive(spi, &spi_cfg, &tx_set, NULL);
	if (rc != 0) {
		printk("[lcd] spi_transceive %uB rc=%d\n", (unsigned)len, rc);
	}
	return rc;
}

static inline void cs_low(void)  { gpio_pin_set_raw(cs_dev, CS_PIN, 0); }
static inline void cs_high(void) { gpio_pin_set_raw(cs_dev, CS_PIN, 1); }
static inline void dc_cmd(void)  { gpio_pin_set_raw(dc_dev, DC_PIN, 0); }
static inline void dc_data(void) { gpio_pin_set_raw(dc_dev, DC_PIN, 1); }

static void write_cmd(uint8_t cmd)
{
	dc_cmd();
	cs_low();
	(void)transmit(&cmd, 1);
	cs_high();
}

static void write_data8(uint8_t data)
{
	dc_data();
	cs_low();
	(void)transmit(&data, 1);
	cs_high();
}

int sh8501a_init(void)
{
	int rc;

	spi = SPI_DEV;
	cs_dev = CS_DEV;
	dc_dev = DC_DEV;
	res_dev = RES_DEV;

	printk("[lcd] devs spi3=%d gpiob=%d gpioa=%d\n",
	       device_is_ready(spi), device_is_ready(cs_dev),
	       device_is_ready(dc_dev));

	if (!device_is_ready(spi) || !device_is_ready(cs_dev) ||
	    !device_is_ready(dc_dev) || !device_is_ready(res_dev)) {
		printk("[lcd] a device not ready: spi3=%d cs=%d dc=%d res=%d\n",
		       device_is_ready(spi), device_is_ready(cs_dev),
		       device_is_ready(dc_dev), device_is_ready(res_dev));
		return -ENODEV;
	}

	rc = gpio_pin_configure(cs_dev, CS_PIN, GPIO_OUTPUT);
	rc |= gpio_pin_configure(dc_dev, DC_PIN, GPIO_OUTPUT);
	rc |= gpio_pin_configure(res_dev, RES_PIN, GPIO_OUTPUT);
	printk("[lcd] gpio cfg rc=%d\n", rc);
	if (rc != 0) {
		return rc;
	}

	cs_high();
	dc_cmd();

	/* Reset pulse: high 100 ms -> low 250 ms -> high 250 ms. */
	gpio_pin_set_raw(res_dev, RES_PIN, 1);
	k_msleep(100);
	gpio_pin_set_raw(res_dev, RES_PIN, 0);
	k_msleep(250);
	gpio_pin_set_raw(res_dev, RES_PIN, 1);
	k_msleep(250);

	/* Read-back sanity check: cs=1 (inactive), dc=0 (cmd), res=1 (running).
	 * If any of these reads back wrong, the pin is still held by another
	 * peripheral/peripheral clock is off, and the panel will never see data. */
	printk("[lcd] pin read-back cs=%d dc=%d res=%d (want 1 0 1)\n",
	       gpio_pin_get_raw(cs_dev, CS_PIN),
	       gpio_pin_get_raw(dc_dev, DC_PIN),
	       gpio_pin_get_raw(res_dev, RES_PIN));

	/* Raw-register diagnosis: proves whether the SPI peripheral is clocked +
	 * enabled, and whether the pinctrl actually muxed SCK/MOSI to the pins. */
	printk("[lcd] RCC SPI3EN=%u (want 1)  CCIPR1[21:20]=%u (want 0=PCLK1)\n",
	       (unsigned)((RCC->APB1LENR & RCC_APB1LENR_SPI3EN) ? 1U : 0U),
	       (unsigned)((RCC->CCIPR1 >> 20) & 0x3U));
	printk("[lcd] SPI3 CR1=0x%08lx (SPE bit0=%u)\n",
	       (unsigned long)SPI3->CR1,
	       (unsigned)(SPI3->CR1 & 0x1U));
	printk("[lcd] PE2 MODER=%u AF=%u (want 2,5)  PB15 MODER=%u AF=%u (want 2,7)\n",
	       (unsigned)((GPIOE->MODER >> 4) & 0x3U),
	       (unsigned)((GPIOE->AFR[0] >> 8) & 0xFU),
	       (unsigned)((GPIOB->MODER >> 30) & 0x3U),
	       (unsigned)((GPIOB->AFR[1] >> 28) & 0xFU));
	printk("[lcd] PB0 MODER=%u (want 1=out)  PA3=%u PA2=%u (want 1,1)\n",
	       (unsigned)((GPIOB->MODER >> 0) & 0x3U),
	       (unsigned)((GPIOA->MODER >> 6) & 0x3U),
	       (unsigned)((GPIOA->MODER >> 4) & 0x3U));

	/* Replay the vendor init sequence: <reg>,<len>,<data[len]> | 0xFF,<ms> | 0x00,0x00. */
	const uint8_t *p = sh8501a_init_seq;
	const uint8_t *end = sh8501a_init_seq + sizeof(sh8501a_init_seq);
	while (p + 1 < end) {
		if (p[0] == 0x00 && p[1] == 0x00) {
			break;
		}
		if (p[0] == 0xFF) {
			k_msleep(p[1]);
			p += 2;
			continue;
		}
		uint8_t reg = p[0];
		uint8_t len = p[1];
		p += 2;
		write_cmd(reg);
		for (uint8_t i = 0; i < len && p < end; i++) {
			write_data8(*p++);
		}
	}

	printk("[lcd] init seq done (%u bytes)\n",
	       (unsigned)sizeof(sh8501a_init_seq));

	/* Post-transfer register dump: proves what the SPI was ACTUALLY configured
	 * as (the C5 SPI is H7-style: CFG1/CFG2 hold MBr/CPOL/CPHA/MASTER/NSS, CR1
	 * holds SPE). Mode 0 -> CPOL=0 CPHA=0; /16 -> MBr=3; master -> MASTER=1. */
	printk("[lcd] post CR1=0x%08lx CFG1=0x%08lx CFG2=0x%08lx SR=0x%08lx\n",
	       (unsigned long)SPI3->CR1, (unsigned long)SPI3->CFG1,
	       (unsigned long)SPI3->CFG2, (unsigned long)SPI3->SR);
	printk("[lcd] decode SPE=%u CPOL=%u CPHA=%u MASTER=%u MBr=%u SSM=%u SSOE=%u MODF=%u\n",
	       (unsigned)(SPI3->CR1 & 1U),
	       (unsigned)((SPI3->CFG2 >> 25) & 1U),
	       (unsigned)((SPI3->CFG2 >> 24) & 1U),
	       (unsigned)((SPI3->CFG2 >> 22) & 1U),
	       (unsigned)((SPI3->CFG1 >> 28) & 7U),
	       (unsigned)((SPI3->CFG2 >> 26) & 1U),
	       (unsigned)((SPI3->CFG2 >> 29) & 1U),
	       (unsigned)((SPI3->SR >> 9) & 1U));

	return 0;
}

void sh8501a_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
	uint8_t buf[4];

	write_cmd(0x2A);
	buf[0] = (uint8_t)(x0 >> 8);
	buf[1] = (uint8_t)(x0 & 0xFF);
	buf[2] = (uint8_t)(x1 >> 8);
	buf[3] = (uint8_t)(x1 & 0xFF);
	dc_data();
	cs_low();
	(void)transmit(buf, 4);
	cs_high();

	write_cmd(0x2B);
	buf[0] = (uint8_t)(y0 >> 8);
	buf[1] = (uint8_t)(y0 & 0xFF);
	buf[2] = (uint8_t)(y1 >> 8);
	buf[3] = (uint8_t)(y1 & 0xFF);
	dc_data();
	cs_low();
	(void)transmit(buf, 4);
	cs_high();

	/* Reference lcd_init.c LCD_Address_Set() sends RAMWR twice with a 5 ms
	 * settle between: 0x2C, delay 5, 0x2C. The SH8501A only latches the pixel
	 * stream after the second 0x2C; missing it leaves the RAM write unarmed and
	 * the frame is silently dropped -> permanent black screen. */
	write_cmd(0x2C);
	k_msleep(5);
	write_cmd(0x2C);
}

void sh8501a_write_pixels(const uint8_t *bytes, size_t nbytes)
{
	dc_data();
	cs_low();
	(void)transmit(bytes, nbytes);
	cs_high();
}

void sh8501a_fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color)
{
	uint8_t hi = (uint8_t)(color >> 8);
	uint8_t lo = (uint8_t)(color & 0xFF);
	size_t npixels = (size_t)(x1 - x0 + 1) * (size_t)(y1 - y0 + 1);

	for (size_t i = 0; i < sizeof(scratch) / 2; i++) {
		scratch[2 * i]     = hi;
		scratch[2 * i + 1] = lo;
	}

	sh8501a_set_window(x0, y0, x1, y1);
	dc_data();
	cs_low();

	while (npixels) {
		size_t n = MIN(npixels, sizeof(scratch) / 2);
		(void)transmit(scratch, n * 2);
		npixels -= n;
	}

	cs_high();
}