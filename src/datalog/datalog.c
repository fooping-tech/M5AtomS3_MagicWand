/*
 * Serial data protocol (one record per 's' command). Every line starts with
 * '#' so that it can be separated from log output:
 *
 *   #BEGIN seq=<n> label=<l> t=<ms> n_imu=<k> classes=<C>
 *   #IMG <784 chars '0'/'1', row-major, row = roll axis>
 *   #CNN cls=<i> p=<p0>,<p1>,... t_us=<us> infer_seq=<n>
 *   #POSE roll=<deg> pitch=<deg> heading=<deg>
 *   #IMU t_ms,ax,ay,az,gx,gy,gz,roll,pitch,heading      (header)
 *   #S <t_ms>,<ax>,...,<heading>                          (k lines)
 *   #END seq=<n> crc=<crc32 of the #IMG payload>
 *
 * Output goes straight to the console UART with uart_poll_out() so that the
 * record is not routed through (and possibly dropped by) the log buffer.
 *
 * SPDX-License-Identifier: MIT
 */
#include "datalog.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/crc.h>

#include "app.h"

static const struct device *const console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

static struct imu_record ring[CONFIG_APP_DATALOG_RECORDS];
static uint32_t ring_head;   /* next write index */
static uint32_t ring_count;
static uint32_t ring_dropped;
static bool ring_frozen;     /* set while a dump reads the ring */
static K_MUTEX_DEFINE(ring_lock);

void datalog_clear(void)
{
	k_mutex_lock(&ring_lock, K_FOREVER);
	ring_head = 0;
	ring_count = 0;
	ring_dropped = 0;
	k_mutex_unlock(&ring_lock);
}

/* Called from the sensor thread: never blocks for long (the lock is only
 * held for a few instructions; dumps read the ring while it is frozen). */
void datalog_push(const struct imu_record *r)
{
	k_mutex_lock(&ring_lock, K_FOREVER);
	if (ring_frozen) {
		ring_dropped++;
		k_mutex_unlock(&ring_lock);
		return;
	}
	ring[ring_head] = *r;
	ring_head = (ring_head + 1) % CONFIG_APP_DATALOG_RECORDS;
	if (ring_count < CONFIG_APP_DATALOG_RECORDS) {
		ring_count++;
	}
	k_mutex_unlock(&ring_lock);
}

void datalog_write(const char *s)
{
	if (!device_is_ready(console)) {
		return;
	}
	while (*s) {
		if (*s == '\n') {
			uart_poll_out(console, '\r');
		}
		uart_poll_out(console, *s++);
	}
}

void datalog_printf(const char *fmt, ...)
{
	char buf[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	datalog_write(buf);
}

/* Use integer formatting for floats: avoids depending on printf float support */
static void fmt_fixed(char *out, size_t n, float v, int decimals)
{
	int32_t scale = 1;

	for (int i = 0; i < decimals; i++) {
		scale *= 10;
	}
	/* clamp to +-1e5 so that the integer part fits comfortably */
	v = (v > 1e5f) ? 1e5f : ((v < -1e5f) ? -1e5f : v);
	int64_t q = (int64_t)(v * (float)scale + (v >= 0 ? 0.5f : -0.5f));
	const char *sign = (q < 0) ? "-" : "";

	if (q < 0) {
		q = -q;
	}
	snprintf(out, n, "%s%u.%0*u", sign, (unsigned int)(q / scale), decimals,
		 (unsigned int)(q % scale));
}

void datalog_print_image(void)
{
	static struct wand_canvas snap;
	char line[WAND_CANVAS_SIZE + 2];

	app_snapshot_canvas(&snap);
	datalog_write("----------------------------\n");
	for (int y = 0; y < WAND_CANVAS_SIZE; y++) {
		for (int x = 0; x < WAND_CANVAS_SIZE; x++) {
			line[x] = snap.px[y * WAND_CANVAS_SIZE + x] ? '1' : '0';
		}
		line[WAND_CANVAS_SIZE] = '\n';
		line[WAND_CANVAS_SIZE + 1] = '\0';
		datalog_write(line);
	}
}

void datalog_send_sample(uint32_t seq)
{
	static struct wand_canvas snap;
	static char img[WAND_CANVAS_PIXELS + 1];
	struct app_result res;
	struct pose_msg pose;
	uint8_t label;
	char a[32], b[32], c[32];

	app_snapshot_canvas(&snap);
	app_snapshot_result(&res);
	k_mutex_lock(&app.lock, K_FOREVER);
	pose = app.last_pose;
	label = app.label;
	k_mutex_unlock(&app.lock);

	for (int i = 0; i < WAND_CANVAS_PIXELS; i++) {
		img[i] = snap.px[i] ? '1' : '0';
	}
	img[WAND_CANVAS_PIXELS] = '\0';
	uint32_t crc = crc32_ieee((const uint8_t *)img, WAND_CANVAS_PIXELS);

	k_mutex_lock(&ring_lock, K_FOREVER);
	ring_frozen = true;
	uint32_t n = ring_count;
	uint32_t start = (ring_head + CONFIG_APP_DATALOG_RECORDS - n) % CONFIG_APP_DATALOG_RECORDS;
	k_mutex_unlock(&ring_lock);

	datalog_printf("#BEGIN seq=%u label=%u t=%u n_imu=%u classes=%d\n", seq, label,
		       k_uptime_get_32(), n, WAND_MODEL_CLASSES);
	datalog_write("#IMG ");
	datalog_write(img);
	datalog_write("\n#CNN cls=");
	datalog_printf("%d p=", res.cnn.class_idx);
	for (int i = 0; i < WAND_MODEL_CLASSES; i++) {
		fmt_fixed(a, sizeof(a), res.cnn.prob[i], 6);
		datalog_printf("%s%s", a, (i + 1 < WAND_MODEL_CLASSES) ? "," : "");
	}
	datalog_printf(" t_us=%u infer_seq=%u\n", res.infer_us, res.seq);
	fmt_fixed(a, sizeof(a), pose.roll, 3);
	fmt_fixed(b, sizeof(b), pose.pitch, 3);
	fmt_fixed(c, sizeof(c), pose.heading, 3);
	datalog_printf("#POSE roll=%s pitch=%s heading=%s\n", a, b, c);
	datalog_write("#IMU t_ms,ax,ay,az,gx,gy,gz,roll,pitch,heading\n");
	for (uint32_t k = 0; k < n; k++) {
		const struct imu_record *r = &ring[(start + k) % CONFIG_APP_DATALOG_RECORDS];
		const float v[9] = {r->acc[0], r->acc[1], r->acc[2], r->gyr[0], r->gyr[1],
				    r->gyr[2], r->roll,   r->pitch,  r->heading};

		datalog_printf("#S %u", r->t_ms);
		for (int j = 0; j < 9; j++) {
			fmt_fixed(a, sizeof(a), v[j], 4);
			datalog_printf(",%s", a);
		}
		datalog_write("\n");
	}
	k_mutex_lock(&ring_lock, K_FOREVER);
	ring_frozen = false;
	uint32_t dropped = ring_dropped;
	k_mutex_unlock(&ring_lock);
	datalog_printf("#END seq=%u crc=%08x dropped=%u\n", seq, crc, dropped);
}
