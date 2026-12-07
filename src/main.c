/*
 * Magic wand gesture recognition for M5Stack AtomS3 (ESP32-S3) on Zephyr.
 *
 * All threads are created here with static stacks after every module has
 * been initialised (the original sketch attached its timer interrupt before
 * the filter and canvas existed).
 *
 * SPDX-License-Identifier: MIT
 */
#include <zephyr/kernel.h>
#include <zephyr/version.h>
#include <zephyr/logging/log.h>

#include "app.h"
#include "datalog.h"

LOG_MODULE_REGISTER(main, CONFIG_APP_LOG_LEVEL);

K_EVENT_DEFINE(app_events);
K_MSGQ_DEFINE(pose_q, sizeof(struct pose_msg), 16, 4);

struct app_shared app;

void app_snapshot_canvas(struct wand_canvas *dst)
{
	k_mutex_lock(&app.lock, K_FOREVER);
	*dst = app.canvas;
	k_mutex_unlock(&app.lock);
}

void app_snapshot_result(struct app_result *dst)
{
	k_mutex_lock(&app.lock, K_FOREVER);
	*dst = app.result;
	k_mutex_unlock(&app.lock);
}

void app_set_status(enum app_status st)
{
	k_mutex_lock(&app.lock, K_FOREVER);
	app.status = st;
	k_mutex_unlock(&app.lock);
	k_event_post(&app_events, EV_UI_CHANGED);
}

/* Priorities: lower number = higher priority (preemptible threads) */
#define PRIO_SENSOR    2
#define PRIO_CANVAS    3
#define PRIO_EVENT     4
#define PRIO_INFER     6
#define PRIO_DISPLAY   7

#define THREAD(name, fn, prio, stack)                                                              \
	static K_THREAD_STACK_DEFINE(name##_stack, stack);                                         \
	static struct k_thread name##_thread

THREAD(sensor, sensor_thread_fn, PRIO_SENSOR, CONFIG_APP_STACK_SENSOR);
THREAD(canvas, canvas_thread_fn, PRIO_CANVAS, CONFIG_APP_STACK_CANVAS);
THREAD(infer, inference_thread_fn, PRIO_INFER, CONFIG_APP_STACK_INFER);
THREAD(display, display_thread_fn, PRIO_DISPLAY, CONFIG_APP_STACK_DISPLAY);
THREAD(event, event_thread_fn, PRIO_EVENT, CONFIG_APP_STACK_EVENT);

struct thread_info {
	struct k_thread *t;
	const char *name;
	size_t size;
};

static const struct thread_info threads[] = {
	{&sensor_thread, "sensor", CONFIG_APP_STACK_SENSOR},
	{&canvas_thread, "canvas", CONFIG_APP_STACK_CANVAS},
	{&infer_thread, "infer", CONFIG_APP_STACK_INFER},
	{&display_thread, "display", CONFIG_APP_STACK_DISPLAY},
	{&event_thread, "event", CONFIG_APP_STACK_EVENT},
};

void app_print_stacks(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(threads); i++) {
		size_t unused = 0;
		int ret = k_thread_stack_space_get(threads[i].t, &unused);

		datalog_printf("#STACK %s size=%u used=%u ret=%d\n", threads[i].name,
			       (unsigned)threads[i].size,
			       ret == 0 ? (unsigned)(threads[i].size - unused) : 0U, ret);
	}
	size_t unused = 0;

	if (k_thread_stack_space_get(k_current_get(), &unused) == 0) {
		datalog_printf("#STACK self(event) unused=%u\n", (unsigned)unused);
	}
}

#define START(name, fn, prio)                                                                      \
	k_thread_create(&name##_thread, name##_stack, K_THREAD_STACK_SIZEOF(name##_stack), fn,     \
			NULL, NULL, NULL, prio, 0, K_NO_WAIT);                                     \
	k_thread_name_set(&name##_thread, #name)

int main(void)
{
	LOG_INF("Magic wand (Zephyr %s) model %d classes, %u MACs", KERNEL_VERSION_STRING,
		WAND_MODEL_CLASSES, wand_cnn_macs());

	k_mutex_init(&app.lock);
	wand_canvas_reset(&app.canvas);
	app.status = APP_ST_BOOT;
	app.period_min_us = UINT32_MAX;

	if (IS_ENABLED(CONFIG_APP_CNN_SELFTEST)) {
		cnn_selftest_run(false);
	}

	int imu_ret = imu_module_init();

	display_module_init();
	event_module_init();
	if (IS_ENABLED(CONFIG_APP_BLE)) {
		ble_module_init();
	}
	if (imu_ret != 0) {
		app.status = APP_ST_IMU_ERROR;
	}

	/* Consumers first, producer (sensor, which starts the sampling timer) last */
	START(canvas, canvas_thread_fn, PRIO_CANVAS);
	START(infer, inference_thread_fn, PRIO_INFER);
	START(display, display_thread_fn, PRIO_DISPLAY);
	START(event, event_thread_fn, PRIO_EVENT);
	START(sensor, sensor_thread_fn, PRIO_SENSOR);

	LOG_INF("threads started");
	return 0;
}

#if !defined(CONFIG_APP_BLE)
int ble_module_init(void)
{
	return -ENOTSUP;
}

void ble_notify_result(uint8_t gesture, uint8_t confidence, uint32_t infer_us, uint32_t event_no)
{
	ARG_UNUSED(gesture);
	ARG_UNUSED(confidence);
	ARG_UNUSED(infer_us);
	ARG_UNUSED(event_no);
}
#endif
