/*
 * Shared application definitions: inter-thread messages, events and the
 * mutex-protected shared state.
 *
 * Data flow
 *   k_timer (ISR: give sem only) -> Sensor thread: IMU read, AHRS
 *       -> k_msgq pose_q -> Canvas thread: 28x28 trajectory (mutex)
 *   Inference thread (period): snapshot canvas -> CNN -> result (mutex)
 *   Display thread (period): snapshot canvas + result -> LCD
 *   Event thread: button (GPIO IRQ -> k_event), serial commands, actions
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef APP_H_
#define APP_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>

#include "wand_canvas.h"
#include "wand_cnn.h"

/* ---- events (app_events) ---- */
#define EV_BUTTON          BIT(0)  /* button edge (GPIO ISR) */
#define EV_REQ_RESET       BIT(1)  /* event -> sensor: reset AHRS + canvas */
#define EV_REQ_RECAL       BIT(2)  /* event -> sensor: gyro recalibration + reset */
#define EV_CANVAS_CHANGED  BIT(3)  /* canvas -> display/inference */
#define EV_RESULT          BIT(4)  /* inference -> display/ble */
#define EV_UI_CHANGED      BIT(5)  /* status / debug view changed */

extern struct k_event app_events;

/* ---- pose messages (sensor -> canvas) ---- */
#define POSE_FLAG_RESET BIT(0)     /* clear canvas before drawing this sample */
#define POSE_FLAG_DRAW  BIT(1)     /* sample should be drawn */

struct pose_msg {
	uint32_t t_ms;
	float roll;
	float pitch;
	float heading;
	uint8_t flags;
};

extern struct k_msgq pose_q;

/* ---- status ---- */
enum app_status {
	APP_ST_BOOT = 0,
	APP_ST_CALIBRATING,
	APP_ST_RUNNING,
	APP_ST_IMU_ERROR,
};

struct app_result {
	struct wand_cnn_result cnn;
	uint32_t infer_us;
	uint32_t seq;              /* inference counter */
	uint32_t canvas_strokes;   /* canvas state the result belongs to */
};

struct app_shared {
	struct k_mutex lock;
	struct wand_canvas canvas; /* 784 B image + state */
	struct app_result result;
	struct pose_msg last_pose;
	enum app_status status;
	bool debug_view;
	uint8_t label;             /* data collection label (0..5) */
	uint32_t event_no;         /* confirmed gestures */
	uint32_t imu_errors;
	uint32_t pose_drops;       /* msgq full */
	uint32_t sensor_overruns;  /* sensor thread missed periods */
	/* sampling timing since the last 'd' command (us) */
	uint32_t period_min_us, period_max_us, work_max_us, period_n;
};

extern struct app_shared app;

/* Copy helpers (take app.lock internally) */
void app_snapshot_canvas(struct wand_canvas *dst);
void app_snapshot_result(struct app_result *dst);
void app_set_status(enum app_status st);

/* thread entry points / module init */
int imu_module_init(void);
void sensor_thread_fn(void *, void *, void *);
void canvas_thread_fn(void *, void *, void *);
void inference_thread_fn(void *, void *, void *);
void display_thread_fn(void *, void *, void *);
void event_thread_fn(void *, void *, void *);
int display_module_init(void);
int event_module_init(void);
int ble_module_init(void);
void ble_notify_result(uint8_t gesture, uint8_t confidence, uint32_t infer_us, uint32_t event_no);

/* diagnostics */
void app_print_stacks(void);
void cnn_selftest_run(bool bench);

#endif /* APP_H_ */
