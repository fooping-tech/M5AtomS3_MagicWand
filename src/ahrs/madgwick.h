/*
 * Madgwick IMU (6-axis) orientation filter.
 *
 * Independent implementation of the gradient-descent algorithm from
 * S. O. H. Madgwick, "An efficient orientation filter for inertial and
 * inertial/magnetic sensor arrays" (2010), with the same interface
 * conventions as the Arduino "Madgwick" library 1.2.0 used by the original
 * Spresense sketch:
 *   - gyro input in deg/s, accel in any unit (it is normalised)
 *   - beta = 0.1, sample frequency set with madgwick_begin()
 *   - roll/pitch/yaw returned in degrees, yaw offset by +180 deg
 *     (Madgwick::getYaw() returns yaw*57.29578f + 180.0f)
 * Magnetometer fusion is not implemented (the original passes 0,0,0 which
 * selects the IMU-only update).
 *
 * The state is a plain struct: no allocation; re-initialising is a call to
 * madgwick_init() on the same storage (fixes the original `new Madgwick()`
 * leak on every canvas reset).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef MADGWICK_H_
#define MADGWICK_H_

#ifdef __cplusplus
extern "C" {
#endif

#define MADGWICK_BETA_DEFAULT 0.1f

struct madgwick {
	float beta;
	float q0, q1, q2, q3;
	float inv_sample_freq;
};

void madgwick_init(struct madgwick *m, float sample_freq_hz, float beta);
void madgwick_update_imu(struct madgwick *m, float gx_dps, float gy_dps, float gz_dps,
			 float ax, float ay, float az);
/* Degrees. Same conventions as Arduino Madgwick::getRoll/getPitch/getYaw. */
float madgwick_roll(const struct madgwick *m);
float madgwick_pitch(const struct madgwick *m);
float madgwick_yaw(const struct madgwick *m);

#ifdef __cplusplus
}
#endif

#endif /* MADGWICK_H_ */
