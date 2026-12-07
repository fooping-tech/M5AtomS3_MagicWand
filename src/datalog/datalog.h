/*
 * IMU/pose ring buffer (since last canvas reset) and the serial data
 * protocol used by tools/collect_dataset.py.
 * SPDX-License-Identifier: MIT
 */
#ifndef DATALOG_H_
#define DATALOG_H_

#include <stdint.h>

struct imu_record {
	uint32_t t_ms;
	float acc[3];   /* m/s^2, board frame */
	float gyr[3];   /* deg/s, offset corrected */
	float roll, pitch, heading; /* deg */
};

void datalog_clear(void);
void datalog_push(const struct imu_record *r);

/* Serial protocol output (event thread only) */
void datalog_send_sample(uint32_t seq);   /* 's' */
void datalog_print_image(void);           /* 'p' */
void datalog_write(const char *s);        /* raw text to the console UART */
void datalog_printf(const char *fmt, ...);

#endif
