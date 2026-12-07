/*
 * Canvas thread: consumes pose messages and updates the shared 28x28
 * trajectory image (protected by app.lock).
 * SPDX-License-Identifier: MIT
 */
#include <zephyr/kernel.h>

#include "app.h"

void canvas_thread_fn(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	struct pose_msg m;

	while (true) {
		k_msgq_get(&pose_q, &m, K_FOREVER);

		k_mutex_lock(&app.lock, K_FOREVER);
		if (m.flags & POSE_FLAG_RESET) {
			wand_canvas_reset(&app.canvas);
		}
		if (m.flags & POSE_FLAG_DRAW) {
			wand_canvas_draw(&app.canvas, m.heading, m.roll);
			app.last_pose = m;
		}
		k_mutex_unlock(&app.lock);
		k_event_post(&app_events, EV_CANVAS_CHANGED);
	}
}
