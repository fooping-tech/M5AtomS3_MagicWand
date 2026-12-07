/*
 * Madgwick IMU orientation filter, written from the published equations.
 * SPDX-License-Identifier: MIT
 */
#include "madgwick.h"

#include <math.h>

#define DEG2RAD 0.0174533f   /* same constant as the reference library */
#define RAD2DEG 57.29578f

static inline float inv_sqrt(float x)
{
	return 1.0f / sqrtf(x);
}

void madgwick_init(struct madgwick *m, float sample_freq_hz, float beta)
{
	m->beta = beta;
	m->q0 = 1.0f;
	m->q1 = 0.0f;
	m->q2 = 0.0f;
	m->q3 = 0.0f;
	m->inv_sample_freq = 1.0f / sample_freq_hz;
}

void madgwick_update_imu(struct madgwick *m, float gx, float gy, float gz,
			 float ax, float ay, float az)
{
	float q0 = m->q0, q1 = m->q1, q2 = m->q2, q3 = m->q3;

	gx *= DEG2RAD;
	gy *= DEG2RAD;
	gz *= DEG2RAD;

	/* q_dot = 0.5 * q (x) [0, w]  (paper eq. 11) */
	float qd0 = 0.5f * (-q1 * gx - q2 * gy - q3 * gz);
	float qd1 = 0.5f * (q0 * gx + q2 * gz - q3 * gy);
	float qd2 = 0.5f * (q0 * gy - q1 * gz + q3 * gx);
	float qd3 = 0.5f * (q0 * gz + q1 * gy - q2 * gx);

	if (!(ax == 0.0f && ay == 0.0f && az == 0.0f)) {
		float n = inv_sqrt(ax * ax + ay * ay + az * az);

		ax *= n;
		ay *= n;
		az *= n;

		/* Objective function for gravity d = [0 0 0 1] (paper eq. 25) */
		float f1 = 2.0f * (q1 * q3 - q0 * q2) - ax;
		float f2 = 2.0f * (q0 * q1 + q2 * q3) - ay;
		float f3 = 2.0f * (0.5f - q1 * q1 - q2 * q2) - az;

		/* Gradient J^T f (paper eq. 26/34) */
		float s0 = -2.0f * q2 * f1 + 2.0f * q1 * f2;
		float s1 = 2.0f * q3 * f1 + 2.0f * q0 * f2 - 4.0f * q1 * f3;
		float s2 = -2.0f * q0 * f1 + 2.0f * q3 * f2 - 4.0f * q2 * f3;
		float s3 = 2.0f * q1 * f1 + 2.0f * q2 * f2;
		float sn = s0 * s0 + s1 * s1 + s2 * s2 + s3 * s3;

		if (sn > 0.0f) {
			sn = inv_sqrt(sn);
			qd0 -= m->beta * s0 * sn;
			qd1 -= m->beta * s1 * sn;
			qd2 -= m->beta * s2 * sn;
			qd3 -= m->beta * s3 * sn;
		}
	}

	q0 += qd0 * m->inv_sample_freq;
	q1 += qd1 * m->inv_sample_freq;
	q2 += qd2 * m->inv_sample_freq;
	q3 += qd3 * m->inv_sample_freq;

	float qn = inv_sqrt(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3);

	m->q0 = q0 * qn;
	m->q1 = q1 * qn;
	m->q2 = q2 * qn;
	m->q3 = q3 * qn;
}

float madgwick_roll(const struct madgwick *m)
{
	return atan2f(m->q0 * m->q1 + m->q2 * m->q3, 0.5f - m->q1 * m->q1 - m->q2 * m->q2) *
	       RAD2DEG;
}

float madgwick_pitch(const struct madgwick *m)
{
	float v = -2.0f * (m->q1 * m->q3 - m->q0 * m->q2);

	v = (v > 1.0f) ? 1.0f : ((v < -1.0f) ? -1.0f : v);
	return asinf(v) * RAD2DEG;
}

float madgwick_yaw(const struct madgwick *m)
{
	return atan2f(m->q1 * m->q2 + m->q0 * m->q3, 0.5f - m->q2 * m->q2 - m->q3 * m->q3) *
		       RAD2DEG + 180.0f;
}
