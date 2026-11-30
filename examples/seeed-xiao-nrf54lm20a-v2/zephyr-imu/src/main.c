/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * XIAO nRF54LM20A V2.0 onboard IMU (LSM6DSV16X) polling sample.
 *
 * The V2.0 board swaps the V1.0 LSM6DS3TR-C for the LSM6DSV16X on the same
 * I2C bus/address (0x6A) and INT1 pad; the st,lsm6dsv16x driver replaces the
 * register-level lsm6dsl one. The driver prints the chip id at probe time
 * ("chip id 0x70" for the LSM6DSV16X), which doubles as the hardware sanity
 * gate for the BOM change.
 */
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/sys/printk.h>

#define IMU_NODE DT_ALIAS(imu0)

/* 15 Hz is on the LSM6DSV16X ODR ladder (1.875/3.75/7.5/15/30/60/120/...).
 * The driver rounds a SAMPLING_FREQUENCY request up to the nearest ladder
 * value anyway; request an exact one so the log line matches reality.
 */
static int set_sampling_freq(const struct device *dev)
{
	struct sensor_value odr = { .val1 = 15, .val2 = 0 };

	if (sensor_attr_set(dev, SENSOR_CHAN_ACCEL_XYZ,
			    SENSOR_ATTR_SAMPLING_FREQUENCY, &odr) != 0) {
		printk("ERROR: failed to set accelerometer ODR\r\n");
		return -EIO;
	}
	if (sensor_attr_set(dev, SENSOR_CHAN_GYRO_XYZ,
			    SENSOR_ATTR_SAMPLING_FREQUENCY, &odr) != 0) {
		printk("ERROR: failed to set gyro ODR\r\n");
		return -EIO;
	}
	return 0;
}

/* A plain "%d.%06d" with an absolute micro part drops the sign of values
 * in (-1, 0): carry it when the integer part is zero.
 */
static void print_axis(const struct sensor_value *v)
{
	if (v->val1 < 0) {
		/* "%d" already prints the minus sign. */
		printk("%d.%06d", v->val1, v->val2 < 0 ? -v->val2 : v->val2);
	} else if (v->val2 < 0) {
		printk("-%d.%06d", v->val1, -v->val2);
	} else {
		printk("%d.%06d", v->val1, v->val2);
	}
}

static void print_xyz(const char *label, const char *unit,
		      const struct sensor_value *v)
{
	printk("%s x:", label);
	print_axis(&v[0]);
	printk(" y:");
	print_axis(&v[1]);
	printk(" z:");
	print_axis(&v[2]);
	printk(" %s\r\n", unit);
}

int main(void)
{
	const struct device *const imu = DEVICE_DT_GET(IMU_NODE);
	struct sensor_value accel[3], gyro[3];

	/* The IMU is deferred-init (see the board overlay); probe it now,
	 * after the nPM13xx regulators have come up.
	 */
	if (!device_is_ready(imu)) {
		int ret = device_init(imu);

		if (ret < 0 && ret != -EALREADY) {
			printk("ERROR: IMU init failed: %d "
			       "(chip id mismatch? expect 0x70)\r\n", ret);
			return 0;
		}
	}
	if (!device_is_ready(imu)) {
		printk("ERROR: IMU not ready\r\n");
		return 0;
	}

	if (set_sampling_freq(imu) != 0) {
		return 0;
	}

	printk("IMU up, polling at 1 Hz\r\n");
	for (;;) {
		if (sensor_sample_fetch(imu) != 0 ||
		    sensor_channel_get(imu, SENSOR_CHAN_ACCEL_XYZ, accel) != 0 ||
		    sensor_channel_get(imu, SENSOR_CHAN_GYRO_XYZ, gyro) != 0) {
			printk("ERROR: sample fetch failed\r\n");
			return 0;
		}
		print_xyz("accel", "m/s^2", accel);
		print_xyz("gyro ", "rad/s", gyro);
		k_sleep(K_SECONDS(1));
	}
	return 0;
}
