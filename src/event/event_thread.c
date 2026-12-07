/*
 * Event thread: user button (GPIO interrupt -> k_event, gesture state
 * machine in thread context) and serial commands.
 *
 *   button short  : confirm current gesture, then reset trajectory
 *   button long   : re-initialise attitude estimation (gyro recalibration)
 *   button double : toggle debug view
 *
 *   serial 's' send sample (image, label, IMU log, pose, CNN output)
 *          'l' next label (0..5)   'p' print 28x28 image   'r' reset
 *          't' CNN self-test       'b' CNN benchmark       'd' diagnostics
 *          'h' help
 *
 * SPDX-License-Identifier: MIT
 */
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zephyr/sys/sys_heap.h>

#include "app.h"
#include "button.h"
#include "datalog.h"

LOG_MODULE_REGISTER(event, CONFIG_APP_LOG_LEVEL);

static const struct gpio_dt_spec btn = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static const struct device *const console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
static struct gpio_callback btn_cb;
static bool btn_ok;

static void btn_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	k_event_post(&app_events, EV_BUTTON); /* no work in ISR context */
}

int event_module_init(void)
{
	if (!gpio_is_ready_dt(&btn)) {
		LOG_ERR("button GPIO not ready");
		return -ENODEV;
	}
	int ret = gpio_pin_configure_dt(&btn, GPIO_INPUT);

	ret = ret ?: gpio_pin_interrupt_configure_dt(&btn, GPIO_INT_EDGE_BOTH);
	if (ret == 0) {
		gpio_init_callback(&btn_cb, btn_isr, BIT(btn.pin));
		ret = gpio_add_callback_dt(&btn, &btn_cb);
	}
	if (ret != 0) {
		LOG_ERR("button setup failed (%d)", ret);
		return ret;
	}
	btn_ok = true;
	return 0;
}

/* Data collection: while on, a short press also sends the sample ('s') before the reset */
static bool collect_mode;
static uint32_t sample_seq;

static void confirm_gesture(void)
{
	struct app_result r;
	uint32_t ev;

	app_snapshot_result(&r);
	k_mutex_lock(&app.lock, K_FOREVER);
	ev = ++app.event_no;
	k_mutex_unlock(&app.lock);

	int cls = r.cnn.class_idx;
	int conf = (int)(r.cnn.prob[cls] * 100.0f + 0.5f);

	datalog_printf("#GESTURE event=%u cls=%d label=%s conf=%d t_us=%u infer_seq=%u\n", ev,
		       cls, wand_cnn_label(cls), conf, r.infer_us, r.seq);
	LOG_INF("gesture #%u: %s (%d%%)", ev, wand_cnn_label(cls), conf);
	if (IS_ENABLED(CONFIG_APP_BLE)) {
		ble_notify_result((uint8_t)cls, (uint8_t)conf, r.infer_us, ev);
	}
}

static void print_diag(void)
{
	k_mutex_lock(&app.lock, K_FOREVER);
	uint32_t e = app.imu_errors, d = app.pose_drops, o = app.sensor_overruns;
	uint32_t strokes = app.canvas.strokes;
	uint32_t pmin = app.period_min_us, pmax = app.period_max_us, pn = app.period_n;
	uint32_t wmax = app.work_max_us;

	app.period_min_us = UINT32_MAX;
	app.period_max_us = 0;
	app.period_n = 0;
	app.work_max_us = 0;
	k_mutex_unlock(&app.lock);

	datalog_printf("#DIAG uptime_ms=%u imu_errors=%u pose_drops=%u sensor_overruns=%u "
		       "strokes=%u\n",
		       k_uptime_get_32(), e, d, o, strokes);
	datalog_printf("#TIMING periods=%u period_min_us=%u period_max_us=%u sensor_work_max_us=%u\n",
		       pn, pn ? pmin : 0U, pmax, wmax);
	app_print_stacks();
#if defined(CONFIG_SYS_HEAP_RUNTIME_STATS) && (K_HEAP_MEM_POOL_SIZE > 0)
	extern struct k_heap _system_heap;
	struct sys_memory_stats st;

	if (sys_heap_runtime_stats_get(&_system_heap.heap, &st) == 0) {
		datalog_printf("#HEAP size=%u free=%u allocated=%u max_allocated=%u\n",
			       (unsigned)K_HEAP_MEM_POOL_SIZE, (unsigned)st.free_bytes,
			       (unsigned)st.allocated_bytes, (unsigned)st.max_allocated_bytes);
	}
#endif
}

static void handle_char(uint8_t c)
{
	switch (c) {
	case 'c': /* collect mode on */
	case 'C': /* collect mode off */
		collect_mode = (c == 'c');
		datalog_printf("collect=%d\n", collect_mode ? 1 : 0);
		break;
	case 's':
		datalog_send_sample(sample_seq++);
		datalog_write("Done!\n");
		break;
	case 'l': {
		k_mutex_lock(&app.lock, K_FOREVER);
		app.label = (app.label + 1) % 6; /* original: label++ ; if (label > 5) label = 0 */
		uint8_t l = app.label;

		k_mutex_unlock(&app.lock);
		datalog_printf("label=%u\n", l);
		break;
	}
	case 'p':
		datalog_print_image();
		break;
	case 'r':
		k_event_post(&app_events, EV_REQ_RESET);
		datalog_write("reset\n");
		break;
	case 't':
		cnn_selftest_run(false);
		break;
	case 'b':
		cnn_selftest_run(true);
		break;
	case 'd':
		print_diag();
		break;
	case 'h':
	case '?':
		datalog_write("cmds: s=send sample l=label p=print r=reset t=selftest b=bench "
			      "d=diag c/C=collect on/off (button sends sample)\n");
		break;
	default:
		break;
	}
}

void event_thread_fn(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	static const struct button_cfg cfg = {
		.debounce_ms = CONFIG_APP_BUTTON_DEBOUNCE_MS,
		.long_ms = CONFIG_APP_BUTTON_LONG_MS,
		.double_ms = CONFIG_APP_BUTTON_DOUBLE_MS,
	};
	struct button b;

	button_init(&b, &cfg, btn_ok ? gpio_pin_get_dt(&btn) > 0 : false, k_uptime_get_32());

	while (true) {
		/* Woken by the button ISR, otherwise poll UART / button timing */
		k_event_wait(&app_events, EV_BUTTON, false, K_MSEC(10));
		k_event_clear(&app_events, EV_BUTTON);

		if (btn_ok) {
			switch (button_update(&b, gpio_pin_get_dt(&btn) > 0, k_uptime_get_32())) {
			case BTN_SHORT:
				confirm_gesture();
				if (collect_mode) {
					datalog_send_sample(sample_seq++);
				}
				k_event_post(&app_events, EV_REQ_RESET);
				break;
			case BTN_LONG:
				LOG_INF("long press: re-initialising attitude estimation");
				k_event_post(&app_events, EV_REQ_RECAL);
				break;
			case BTN_DOUBLE:
				k_mutex_lock(&app.lock, K_FOREVER);
				app.debug_view = !app.debug_view;
				k_mutex_unlock(&app.lock);
				k_event_post(&app_events, EV_UI_CHANGED);
				break;
			default:
				break;
			}
		}

		unsigned char c;

		while (device_is_ready(console) && uart_poll_in(console, &c) == 0) {
			handle_char(c);
		}
	}
}
