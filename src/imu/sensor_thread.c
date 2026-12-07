/*
 * Sensor thread: IMU sampling (Sensor API), unit/axis handling, gyro bias
 * calibration and Madgwick attitude estimation.
 *
 * Timing: a k_timer whose expiry function only gives a semaphore (no I/O in
 * interrupt context). The thread has the highest application priority so
 * CNN inference / LCD transfers cannot delay sampling.
 *
 * Units:
 *   Sensor API: accel m/s^2, gyro rad/s  (MPU6886 driver, board frame)
 *   Madgwick  : gyro deg/s (as the original Arduino library), accel any unit
 *
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "app.h"
#include "datalog.h"
#include "madgwick.h"
#include "shake.h"

LOG_MODULE_REGISTER(sensor, CONFIG_APP_LOG_LEVEL);

#define RAD2DEG      57.29577951f
#define AHRS_FREQ_HZ (1000.0f / ((float)CONFIG_APP_IMU_PERIOD_MS * CONFIG_APP_IMU_OVERSAMPLE))

static const struct device *const imu = DEVICE_DT_GET(DT_ALIAS(accel0));

static K_SEM_DEFINE(tick_sem, 0, 1);
static uint32_t tick_missed;

static void tick_fn(struct k_timer *t)
{
	ARG_UNUSED(t);
	if (k_sem_count_get(&tick_sem) != 0U) {
		tick_missed++;
	}
	k_sem_give(&tick_sem);
}

static K_TIMER_DEFINE(tick_timer, tick_fn, NULL);

struct imu_sample {
	float acc[3]; /* m/s^2 */
	float gyr[3]; /* deg/s */
};

static int imu_read(struct imu_sample *s)
{
	struct sensor_value a[3], g[3];
	int ret = sensor_sample_fetch(imu);

	if (ret == 0) {
		ret = sensor_channel_get(imu, SENSOR_CHAN_ACCEL_XYZ, a);
	}
	if (ret == 0) {
		ret = sensor_channel_get(imu, SENSOR_CHAN_GYRO_XYZ, g);
	}
	if (ret != 0) {
		return ret;
	}
	for (int i = 0; i < 3; i++) {
		s->acc[i] = sensor_value_to_float(&a[i]);
		s->gyr[i] = sensor_value_to_float(&g[i]) * RAD2DEG; /* rad/s -> deg/s */
	}
	return 0;
}

int imu_module_init(void)
{
	if (!device_is_ready(imu)) {
		LOG_ERR("IMU %s not ready (init failed, see driver log)", imu->name);
		return -ENODEV;
	}
	LOG_INF("IMU %s ready", imu->name);
	return 0;
}

/*
 * Gyro bias: mean of CONFIG_APP_GYRO_CAL_SAMPLES readings taken 10 ms apart
 * while the device is still. Replaces the original GyroInit(), which summed
 * variables that were not updated during the loop.
 */
static int gyro_calibrate(void)
{
	struct sensor_value zero[3] = {0};
	const int n = CONFIG_APP_GYRO_CAL_SAMPLES;

	sensor_attr_set(imu, SENSOR_CHAN_GYRO_XYZ, SENSOR_ATTR_OFFSET, zero);

	for (int attempt = 1; attempt <= 3; attempt++) {
		double sum[3] = {0}, sq[3] = {0}, anorm = 0;
		int ok = 0;

		for (int i = 0; i < n; i++) {
			struct imu_sample s;

			k_msleep(10);
			if (imu_read(&s) != 0) {
				continue;
			}
			for (int k = 0; k < 3; k++) {
				double gk = (double)s.gyr[k];

				sum[k] += gk;
				sq[k] += gk * gk;
			}
			double ax = (double)s.acc[0], ay = (double)s.acc[1], az = (double)s.acc[2];

			anorm += sqrt(ax * ax + ay * ay + az * az);
			ok++;
		}
		if (ok < n / 2) {
			LOG_ERR("gyro calibration: too many read errors (%d/%d)", ok, n);
			return -EIO;
		}
		double mean[3], sd_max = 0;

		for (int k = 0; k < 3; k++) {
			mean[k] = sum[k] / ok;
			double var = sq[k] / ok - mean[k] * mean[k];
			double sd = var > 0 ? sqrt(var) : 0;

			sd_max = sd > sd_max ? sd : sd_max;
		}
		anorm /= ok;
		bool still = (sd_max < 1.0) && (fabs(anorm - 9.80665) < 1.0);

		LOG_INF("gyro cal #%d: bias %.3f %.3f %.3f dps, sd %.3f dps, |a| %.3f m/s2 %s",
			attempt, mean[0], mean[1], mean[2], sd_max, anorm,
			still ? "(still)" : "(MOVING)");
		if (still || attempt == 3) {
			struct sensor_value off[3];

			for (int k = 0; k < 3; k++) {
				sensor_value_from_double(&off[k], mean[k] / (double)RAD2DEG); /* deg/s -> rad/s */
			}
			sensor_attr_set(imu, SENSOR_CHAN_GYRO_XYZ, SENSOR_ATTR_OFFSET, off);
			if (!still) {
				LOG_WRN("device was moving during calibration; bias may be wrong");
			}
			return 0;
		}
	}
	return 0;
}

static void send_reset_marker(void)
{
	struct pose_msg m = {.t_ms = k_uptime_get_32(), .flags = POSE_FLAG_RESET};

	k_msgq_purge(&pose_q);
	if (k_msgq_put(&pose_q, &m, K_NO_WAIT) != 0) {
		app.pose_drops++;
	}
	datalog_clear();
}

void sensor_thread_fn(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	static struct madgwick filt;
	float gacc[3] = {0}, acc_last[3] = {0};
	int nacc = 0;
	uint32_t consecutive_err = 0;

#if defined(CONFIG_APP_SHAKE_RESET)
	static struct shake_det shake;
	const struct shake_cfg shake_cfg = {
		.dev_ms2 = (float)CONFIG_APP_SHAKE_DEV_X10 / 10.0f,
		.window = (uint8_t)MAX(1, CONFIG_APP_SHAKE_WINDOW_MS / CONFIG_APP_IMU_PERIOD_MS),
		.count = CONFIG_APP_SHAKE_COUNT,
		.quiet = (uint8_t)MAX(1, CONFIG_APP_SHAKE_QUIET_MS / CONFIG_APP_IMU_PERIOD_MS),
	};

	shake_init(&shake, &shake_cfg);
#endif

	if (!device_is_ready(imu)) {
		app_set_status(APP_ST_IMU_ERROR);
		LOG_ERR("sensor thread: no IMU, thread exits");
		return;
	}

	app_set_status(APP_ST_CALIBRATING);
	gyro_calibrate();
	madgwick_init(&filt, AHRS_FREQ_HZ, CONFIG_APP_MADGWICK_BETA_X1000 / 1000.0f);
	send_reset_marker();
	app_set_status(APP_ST_RUNNING);
	LOG_INF("AHRS: Madgwick beta=%.3f, %.1f Hz (IMU %d ms x %d)",
		(double)(CONFIG_APP_MADGWICK_BETA_X1000 / 1000.0f), (double)AHRS_FREQ_HZ,
		CONFIG_APP_IMU_PERIOD_MS, CONFIG_APP_IMU_OVERSAMPLE);

	/* Timer is started only after everything above is initialised. */
	k_timer_start(&tick_timer, K_MSEC(CONFIG_APP_IMU_PERIOD_MS),
		      K_MSEC(CONFIG_APP_IMU_PERIOD_MS));

	uint32_t t_prev = 0;

	while (true) {
		k_sem_take(&tick_sem, K_FOREVER);
		const uint32_t t_wake = k_cycle_get_32();

		if (t_prev != 0U) {
			uint32_t p_us = k_cyc_to_us_near32(t_wake - t_prev);

			k_mutex_lock(&app.lock, K_FOREVER);
			app.period_min_us = MIN(app.period_min_us, p_us);
			app.period_max_us = MAX(app.period_max_us, p_us);
			app.period_n++;
			k_mutex_unlock(&app.lock);
		}
		t_prev = t_wake;

		/* Requests from the event thread */
		uint32_t req = k_event_test(&app_events, EV_REQ_RESET | EV_REQ_RECAL);

		if (req) {
			k_event_clear(&app_events, req);
			if (req & EV_REQ_RECAL) {
				k_timer_stop(&tick_timer);
				app_set_status(APP_ST_CALIBRATING);
				gyro_calibrate();
				k_sem_reset(&tick_sem);
				k_timer_start(&tick_timer, K_MSEC(CONFIG_APP_IMU_PERIOD_MS),
					      K_MSEC(CONFIG_APP_IMU_PERIOD_MS));
				app_set_status(APP_ST_RUNNING);
				t_prev = 0;
			}
			/* Same as the original ResetCanvas(): new filter + new canvas */
			madgwick_init(&filt, AHRS_FREQ_HZ, CONFIG_APP_MADGWICK_BETA_X1000 / 1000.0f);
			nacc = 0;
			gacc[0] = gacc[1] = gacc[2] = 0;
			send_reset_marker();
			continue;
		}

		struct imu_sample s;

		if (imu_read(&s) != 0) {
			k_mutex_lock(&app.lock, K_FOREVER);
			app.imu_errors++;
			k_mutex_unlock(&app.lock);
			if (++consecutive_err == 10) {
				LOG_ERR("IMU: 10 consecutive read errors");
				app_set_status(APP_ST_IMU_ERROR);
			}
			continue;
		}
		if (consecutive_err >= 10) {
			LOG_INF("IMU recovered");
			app_set_status(APP_ST_RUNNING);
		}
		consecutive_err = 0;

#if defined(CONFIG_APP_SHAKE_RESET)
		/* Strong shake = canvas reset (without saving): once when the shake is
		 * detected, and again when it has calmed down so that nothing drawn
		 * while shaking stays on the canvas. Handled at the next tick by the
		 * normal reset path above.
		 */
		switch (shake_update(&shake, s.acc[0], s.acc[1], s.acc[2])) {
		case SHAKE_START:
			LOG_INF("shake: reset");
			k_event_post(&app_events, EV_REQ_RESET);
			break;
		case SHAKE_END:
			LOG_INF("shake end (peak %.1f m/s2): reset", (double)shake.peak);
			k_event_post(&app_events, EV_REQ_RESET);
			break;
		default:
			break;
		}
#endif

		/* Oversampling: average gyro over the AHRS period, latest accel */
		for (int k = 0; k < 3; k++) {
			gacc[k] += s.gyr[k];
			acc_last[k] = s.acc[k];
		}
		if (++nacc < CONFIG_APP_IMU_OVERSAMPLE) {
			continue;
		}
		float g[3] = {gacc[0] / nacc, gacc[1] / nacc, gacc[2] / nacc};

		nacc = 0;
		gacc[0] = gacc[1] = gacc[2] = 0;

		madgwick_update_imu(&filt, g[0], g[1], g[2], acc_last[0], acc_last[1], acc_last[2]);

		/* Original: roll = getRoll()-roll0 (0), heading = getYaw()-head0 (180) */
		struct pose_msg m = {
			.t_ms = k_uptime_get_32(),
			.roll = madgwick_roll(&filt),
			.pitch = madgwick_pitch(&filt),
			.heading = madgwick_yaw(&filt) - 180.0f,
			.flags = POSE_FLAG_DRAW,
		};

		if (k_msgq_put(&pose_q, &m, K_NO_WAIT) != 0) {
			k_mutex_lock(&app.lock, K_FOREVER);
			app.pose_drops++;
			k_mutex_unlock(&app.lock);
		}

		struct imu_record r = {
			.t_ms = m.t_ms,
			.acc = {acc_last[0], acc_last[1], acc_last[2]},
			.gyr = {g[0], g[1], g[2]},
			.roll = m.roll,
			.pitch = m.pitch,
			.heading = m.heading,
		};
		datalog_push(&r);

		uint32_t w_us = k_cyc_to_us_near32(k_cycle_get_32() - t_wake);

		k_mutex_lock(&app.lock, K_FOREVER);
		app.work_max_us = MAX(app.work_max_us, w_us);
		k_mutex_unlock(&app.lock);

		if (tick_missed) {
			k_mutex_lock(&app.lock, K_FOREVER);
			app.sensor_overruns += tick_missed;
			k_mutex_unlock(&app.lock);
			tick_missed = 0;
		}
	}
}
