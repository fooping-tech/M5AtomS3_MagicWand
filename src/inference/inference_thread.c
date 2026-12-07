/*
 * Inference thread: every CONFIG_APP_INFER_PERIOD_MS, snapshot the canvas
 * (784 B copy under the mutex) and run the CNN outside the lock, so IMU
 * sampling and drawing are never blocked by inference.
 * SPDX-License-Identifier: MIT
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "app.h"

LOG_MODULE_REGISTER(infer, CONFIG_APP_LOG_LEVEL);

static K_TIMER_DEFINE(infer_timer, NULL, NULL);

void inference_thread_fn(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	static struct wand_canvas snap;
	static struct wand_cnn_scratch scratch;
	struct app_result r = {0};
	uint32_t last_strokes = UINT32_MAX;
	int last_class = -1;

	k_timer_start(&infer_timer, K_MSEC(CONFIG_APP_INFER_PERIOD_MS),
		      K_MSEC(CONFIG_APP_INFER_PERIOD_MS));

	while (true) {
		k_timer_status_sync(&infer_timer);

		app_snapshot_canvas(&snap);
		if (IS_ENABLED(CONFIG_APP_INFER_ONLY_ON_CHANGE) && snap.strokes == last_strokes) {
			continue;
		}
		last_strokes = snap.strokes;

		uint32_t t0 = k_cycle_get_32();

		wand_cnn_infer(snap.px, &scratch, &r.cnn);
		r.infer_us = k_cyc_to_us_near32(k_cycle_get_32() - t0);
		r.seq++;
		r.canvas_strokes = snap.strokes;

		k_mutex_lock(&app.lock, K_FOREVER);
		app.result = r;
		k_mutex_unlock(&app.lock);
		k_event_post(&app_events, EV_RESULT);

		if (r.cnn.class_idx != last_class) {
			LOG_DBG("class %s (%d%%) %u us", wand_cnn_label(r.cnn.class_idx),
				(int)(r.cnn.prob[r.cnn.class_idx] * 100.0f), r.infer_us);
			last_class = r.cnn.class_idx;
		}
	}
}
