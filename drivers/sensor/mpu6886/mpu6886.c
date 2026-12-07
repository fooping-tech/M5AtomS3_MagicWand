/*
 * TDK InvenSense MPU-6886 6-axis IMU, minimal Zephyr Sensor API driver.
 *
 * Register addresses and bit fields: MPU-6886 datasheet DS-000193 rev 1.1
 *   0x19 SMPLRT_DIV, 0x1A CONFIG (DLPF_CFG[2:0]), 0x1B GYRO_CONFIG (FS_SEL[4:3],
 *   FCHOICE_B[1:0]), 0x1C ACCEL_CONFIG (ACCEL_FS_SEL[4:3]), 0x1D ACCEL_CONFIG2
 *   (ACCEL_FCHOICE_B[3], A_DLPF_CFG[2:0]), 0x38 INT_ENABLE, 0x3B..0x48 data
 *   (ACCEL_XOUT_H .. GYRO_ZOUT_L, big endian), 0x6A USER_CTRL,
 *   0x6B PWR_MGMT_1 (DEVICE_RESET[7], SLEEP[6], CLKSEL[2:0]), 0x6C PWR_MGMT_2,
 *   0x75 WHO_AM_I (= 0x19).
 *   Sensitivity: accel 16384/8192/4096/2048 LSB/g, gyro 131/65.5/32.8/16.4
 *   LSB/dps, temperature 326.8 LSB/degC + 25 degC.
 *
 * Output units follow the Sensor API: m/s^2, rad/s, degC.
 * Register layout is a superset of the MPU-6050 data block, but the chip ID,
 * temperature formula, DLPF/ACCEL_CONFIG2 and the reset defaults (PWR_MGMT_1
 * = 0x41 sleep) differ, so a dedicated driver is used.
 *
 * SPDX-License-Identifier: MIT
 */
#define DT_DRV_COMPAT invensense_mpu6886

#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(mpu6886, CONFIG_SENSOR_LOG_LEVEL);

#define REG_SMPLRT_DIV    0x19
#define REG_CONFIG        0x1A
#define REG_GYRO_CONFIG   0x1B
#define REG_ACCEL_CONFIG  0x1C
#define REG_ACCEL_CONFIG2 0x1D
#define REG_INT_ENABLE    0x38
#define REG_DATA_START    0x3B
#define REG_USER_CTRL     0x6A
#define REG_PWR_MGMT_1    0x6B
#define REG_PWR_MGMT_2    0x6C
#define REG_WHO_AM_I      0x75

#define WHO_AM_I_MPU6886  0x19
#define PWR1_DEVICE_RESET BIT(7)
#define PWR1_CLKSEL_AUTO  0x01
#define FS_SHIFT          3

/* gyro sensitivity x10 [LSB/dps] for FS_SEL 0..3 */
static const uint16_t gyro_sens_x10[4] = {1310, 655, 328, 164};

struct mpu6886_config {
	struct i2c_dt_spec i2c;
	uint8_t accel_fs_g;
	uint16_t gyro_fs_dps;
	uint16_t odr_hz;
	uint8_t gyro_dlpf;
	uint8_t accel_dlpf;
	uint8_t axis_order[3];
	uint8_t axis_invert[3];
};

struct mpu6886_data {
	int16_t raw_accel[3];   /* sensor frame */
	int16_t raw_gyro[3];
	int16_t raw_temp;
	uint8_t accel_fs_idx;   /* 0..3 */
	uint8_t gyro_fs_idx;
	uint16_t odr_hz;
	int64_t accel_off_u[3]; /* output frame, micro m/s^2 */
	int64_t gyro_off_u[3];  /* output frame, micro rad/s */
	uint32_t err_count;
	bool ready;
};

static int write_verify(const struct device *dev, uint8_t reg, uint8_t val)
{
	const struct mpu6886_config *cfg = dev->config;
	uint8_t rb;
	int ret = i2c_reg_write_byte_dt(&cfg->i2c, reg, val);

	if (ret == 0) {
		ret = i2c_reg_read_byte_dt(&cfg->i2c, reg, &rb);
	}
	if (ret != 0) {
		LOG_ERR("reg 0x%02x: I2C error %d", reg, ret);
		return ret;
	}
	if (rb != val) {
		LOG_ERR("reg 0x%02x: wrote 0x%02x, read back 0x%02x", reg, val, rb);
		return -EIO;
	}
	return 0;
}

static int set_odr(const struct device *dev, uint32_t hz)
{
	struct mpu6886_data *data = dev->data;

	if (hz < 4 || hz > 1000) {
		return -EINVAL;
	}
	uint32_t div = (1000U / hz) - 1U;
	int ret = write_verify(dev, REG_SMPLRT_DIV, (uint8_t)div);

	if (ret == 0) {
		data->odr_hz = (uint16_t)(1000U / (1U + div));
	}
	return ret;
}

static int set_accel_fs(const struct device *dev, uint32_t g)
{
	struct mpu6886_data *data = dev->data;
	uint8_t idx;

	for (idx = 0; idx < 4; idx++) {
		if ((2U << idx) >= g) {
			break;
		}
	}
	if (idx == 4) {
		return -EINVAL;
	}
	int ret = write_verify(dev, REG_ACCEL_CONFIG, idx << FS_SHIFT);

	if (ret == 0) {
		data->accel_fs_idx = idx;
	}
	return ret;
}

static int set_gyro_fs(const struct device *dev, uint32_t dps)
{
	struct mpu6886_data *data = dev->data;
	uint8_t idx;

	for (idx = 0; idx < 4; idx++) {
		if ((250U << idx) >= dps) {
			break;
		}
	}
	if (idx == 4) {
		return -EINVAL;
	}
	/* FCHOICE_B = 00 -> DLPF in use */
	int ret = write_verify(dev, REG_GYRO_CONFIG, idx << FS_SHIFT);

	if (ret == 0) {
		data->gyro_fs_idx = idx;
	}
	return ret;
}

/* raw (sensor frame) -> output frame in micro units */
static void remap(const struct mpu6886_config *cfg, const int16_t in[3], int64_t out[3])
{
	for (int i = 0; i < 3; i++) {
		int64_t v = in[cfg->axis_order[i]];

		out[i] = cfg->axis_invert[i] ? -v : v;
	}
}

static void accel_u(const struct device *dev, int64_t out[3])
{
	const struct mpu6886_config *cfg = dev->config;
	struct mpu6886_data *data = dev->data;
	int64_t r[3];

	remap(cfg, data->raw_accel, r);
	for (int i = 0; i < 3; i++) {
		/* LSB/g = 16384 >> idx */
		out[i] = ((r[i] * SENSOR_G) >> (14 - data->accel_fs_idx)) - data->accel_off_u[i];
	}
}

static void gyro_u(const struct device *dev, int64_t out[3])
{
	const struct mpu6886_config *cfg = dev->config;
	struct mpu6886_data *data = dev->data;
	int64_t r[3];

	remap(cfg, data->raw_gyro, r);
	for (int i = 0; i < 3; i++) {
		out[i] = (r[i] * SENSOR_PI * 10) / ((int64_t)gyro_sens_x10[data->gyro_fs_idx] * 180) -
			 data->gyro_off_u[i];
	}
}

static void to_sv(struct sensor_value *v, int64_t micro)
{
	v->val1 = (int32_t)(micro / 1000000);
	v->val2 = (int32_t)(micro % 1000000);
}

static int64_t from_sv(const struct sensor_value *v)
{
	return (int64_t)v->val1 * 1000000 + v->val2;
}

static int mpu6886_sample_fetch(const struct device *dev, enum sensor_channel chan)
{
	const struct mpu6886_config *cfg = dev->config;
	struct mpu6886_data *data = dev->data;
	uint8_t buf[14];

	if (chan != SENSOR_CHAN_ALL && chan != SENSOR_CHAN_ACCEL_XYZ &&
	    chan != SENSOR_CHAN_GYRO_XYZ && chan != SENSOR_CHAN_DIE_TEMP) {
		return -ENOTSUP;
	}
	if (!data->ready) {
		return -ENODEV;
	}
	int ret = i2c_burst_read_dt(&cfg->i2c, REG_DATA_START, buf, sizeof(buf));

	if (ret != 0) {
		data->err_count++;
		LOG_WRN("data read failed (%d), errors=%u", ret, data->err_count);
		return -EIO;
	}
	for (int i = 0; i < 3; i++) {
		data->raw_accel[i] = (int16_t)sys_get_be16(&buf[2 * i]);
		data->raw_gyro[i] = (int16_t)sys_get_be16(&buf[8 + 2 * i]);
	}
	data->raw_temp = (int16_t)sys_get_be16(&buf[6]);
	return 0;
}

static int mpu6886_channel_get(const struct device *dev, enum sensor_channel chan,
			       struct sensor_value *val)
{
	struct mpu6886_data *data = dev->data;
	int64_t v[3];

	switch (chan) {
	case SENSOR_CHAN_ACCEL_XYZ:
	case SENSOR_CHAN_ACCEL_X:
	case SENSOR_CHAN_ACCEL_Y:
	case SENSOR_CHAN_ACCEL_Z:
		accel_u(dev, v);
		if (chan == SENSOR_CHAN_ACCEL_XYZ) {
			to_sv(&val[0], v[0]);
			to_sv(&val[1], v[1]);
			to_sv(&val[2], v[2]);
		} else {
			to_sv(val, v[chan - SENSOR_CHAN_ACCEL_X]);
		}
		return 0;
	case SENSOR_CHAN_GYRO_XYZ:
	case SENSOR_CHAN_GYRO_X:
	case SENSOR_CHAN_GYRO_Y:
	case SENSOR_CHAN_GYRO_Z:
		gyro_u(dev, v);
		if (chan == SENSOR_CHAN_GYRO_XYZ) {
			to_sv(&val[0], v[0]);
			to_sv(&val[1], v[1]);
			to_sv(&val[2], v[2]);
		} else {
			to_sv(val, v[chan - SENSOR_CHAN_GYRO_X]);
		}
		return 0;
	case SENSOR_CHAN_DIE_TEMP:
		/* degC = raw / 326.8 + 25 */
		to_sv(val, ((int64_t)data->raw_temp * 10000000) / 3268 + 25000000);
		return 0;
	default:
		return -ENOTSUP;
	}
}

static int mpu6886_attr_set(const struct device *dev, enum sensor_channel chan,
			    enum sensor_attribute attr, const struct sensor_value *val)
{
	struct mpu6886_data *data = dev->data;
	bool is_acc = (chan == SENSOR_CHAN_ACCEL_XYZ);
	bool is_gyr = (chan == SENSOR_CHAN_GYRO_XYZ);

	switch (attr) {
	case SENSOR_ATTR_SAMPLING_FREQUENCY:
		/* accel and gyro share SMPLRT_DIV */
		if (!(is_acc || is_gyr || chan == SENSOR_CHAN_ALL)) {
			return -ENOTSUP;
		}
		return set_odr(dev, (uint32_t)val->val1);
	case SENSOR_ATTR_FULL_SCALE:
		if (is_acc) {
			/* m/s^2 -> g, rounded up */
			int64_t g = DIV_ROUND_UP(from_sv(val), SENSOR_G);

			return set_accel_fs(dev, (uint32_t)g);
		}
		if (is_gyr) {
			/* rad/s -> deg/s */
			int64_t dps = DIV_ROUND_UP(from_sv(val) * 180, SENSOR_PI);

			return set_gyro_fs(dev, (uint32_t)dps);
		}
		return -ENOTSUP;
	case SENSOR_ATTR_OFFSET:
		/* val[0..2]: offset in output frame and SI units, subtracted */
		if (is_acc) {
			for (int i = 0; i < 3; i++) {
				data->accel_off_u[i] = from_sv(&val[i]);
			}
			return 0;
		}
		if (is_gyr) {
			for (int i = 0; i < 3; i++) {
				data->gyro_off_u[i] = from_sv(&val[i]);
			}
			return 0;
		}
		return -ENOTSUP;
	default:
		return -ENOTSUP;
	}
}

static int mpu6886_attr_get(const struct device *dev, enum sensor_channel chan,
			    enum sensor_attribute attr, struct sensor_value *val)
{
	struct mpu6886_data *data = dev->data;

	switch (attr) {
	case SENSOR_ATTR_SAMPLING_FREQUENCY:
		val->val1 = data->odr_hz;
		val->val2 = 0;
		return 0;
	case SENSOR_ATTR_OFFSET:
		if (chan == SENSOR_CHAN_GYRO_XYZ || chan == SENSOR_CHAN_ACCEL_XYZ) {
			const int64_t *o = (chan == SENSOR_CHAN_GYRO_XYZ) ? data->gyro_off_u
									    : data->accel_off_u;
			for (int i = 0; i < 3; i++) {
				to_sv(&val[i], o[i]);
			}
			return 0;
		}
		return -ENOTSUP;
	default:
		return -ENOTSUP;
	}
}

static DEVICE_API(sensor, mpu6886_api) = {
	.sample_fetch = mpu6886_sample_fetch,
	.channel_get = mpu6886_channel_get,
	.attr_set = mpu6886_attr_set,
	.attr_get = mpu6886_attr_get,
};

static int mpu6886_init(const struct device *dev)
{
	const struct mpu6886_config *cfg = dev->config;
	struct mpu6886_data *data = dev->data;
	uint8_t id = 0;
	int ret;

	data->ready = false;
	if (!i2c_is_ready_dt(&cfg->i2c)) {
		LOG_ERR("I2C bus %s not ready", cfg->i2c.bus->name);
		return -ENODEV;
	}

	for (int i = 0; i < 3; i++) {
		if (cfg->axis_order[i] > 2) {
			LOG_ERR("invalid axis-order");
			return -EINVAL;
		}
	}

	/* WHO_AM_I, with a few retries for power-up */
	for (int tries = 0; tries < 5; tries++) {
		ret = i2c_reg_read_byte_dt(&cfg->i2c, REG_WHO_AM_I, &id);
		if (ret == 0) {
			break;
		}
		k_msleep(10);
	}
	if (ret != 0) {
		LOG_ERR("no response at 0x%02x on %s (%d)", cfg->i2c.addr, cfg->i2c.bus->name, ret);
		return -EIO;
	}
	if (id != WHO_AM_I_MPU6886) {
		LOG_ERR("unexpected WHO_AM_I 0x%02x (expected 0x%02x)", id, WHO_AM_I_MPU6886);
		return -ENODEV;
	}

	/* Reset, then wait until DEVICE_RESET self-clears */
	ret = i2c_reg_write_byte_dt(&cfg->i2c, REG_PWR_MGMT_1, PWR1_DEVICE_RESET);
	if (ret != 0) {
		LOG_ERR("reset write failed (%d)", ret);
		return -EIO;
	}
	k_msleep(10);
	for (int tries = 0; tries < 10; tries++) {
		uint8_t v = PWR1_DEVICE_RESET;

		if (i2c_reg_read_byte_dt(&cfg->i2c, REG_PWR_MGMT_1, &v) == 0 &&
		    !(v & PWR1_DEVICE_RESET)) {
			break;
		}
		k_msleep(5);
	}

	/* Wake up with auto clock select (CLKSEL=001 required for full gyro performance) */
	ret = write_verify(dev, REG_PWR_MGMT_1, PWR1_CLKSEL_AUTO);
	ret = ret ?: write_verify(dev, REG_PWR_MGMT_2, 0x00);       /* all axes on */
	ret = ret ?: write_verify(dev, REG_CONFIG, cfg->gyro_dlpf);  /* FIFO off, DLPF */
	ret = ret ?: write_verify(dev, REG_ACCEL_CONFIG2, cfg->accel_dlpf); /* FCHOICE_B=0 */
	ret = ret ?: write_verify(dev, REG_INT_ENABLE, 0x00);
	ret = ret ?: write_verify(dev, REG_USER_CTRL, 0x00);
	ret = ret ?: set_gyro_fs(dev, cfg->gyro_fs_dps);
	ret = ret ?: set_accel_fs(dev, cfg->accel_fs_g);
	ret = ret ?: set_odr(dev, cfg->odr_hz);
	if (ret != 0) {
		LOG_ERR("configuration failed (%d)", ret);
		return -EIO;
	}

	/* Gyro start-up time (datasheet: 35 ms typ.) */
	k_msleep(50);
	data->ready = true;
	LOG_INF("MPU6886 @0x%02x: +-%ug, +-%udps, ODR %u Hz, DLPF g%u a%u", cfg->i2c.addr,
		2U << data->accel_fs_idx, 250U << data->gyro_fs_idx, data->odr_hz, cfg->gyro_dlpf,
		cfg->accel_dlpf);
	return 0;
}

#define MPU6886_DEFINE(inst)                                                                       \
	static struct mpu6886_data mpu6886_data_##inst;                                            \
	static const struct mpu6886_config mpu6886_cfg_##inst = {                                  \
		.i2c = I2C_DT_SPEC_INST_GET(inst),                                                 \
		.accel_fs_g = DT_INST_PROP(inst, accel_fs),                                        \
		.gyro_fs_dps = DT_INST_PROP(inst, gyro_fs),                                        \
		.odr_hz = DT_INST_PROP(inst, odr_hz),                                              \
		.gyro_dlpf = DT_INST_PROP(inst, gyro_dlpf),                                        \
		.accel_dlpf = DT_INST_PROP(inst, accel_dlpf),                                      \
		.axis_order = DT_INST_PROP(inst, axis_order),                                          \
		.axis_invert = DT_INST_PROP(inst, axis_invert),                                    \
	};                                                                                         \
	SENSOR_DEVICE_DT_INST_DEFINE(inst, mpu6886_init, NULL, &mpu6886_data_##inst,               \
				     &mpu6886_cfg_##inst, POST_KERNEL,                             \
				     CONFIG_SENSOR_INIT_PRIORITY, &mpu6886_api);

DT_INST_FOREACH_STATUS_OKAY(MPU6886_DEFINE)
