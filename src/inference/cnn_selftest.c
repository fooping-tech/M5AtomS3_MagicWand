/*
 * On-target golden test: runs the native engine on the golden images that
 * were produced on the PC with the official NNabla C Runtime
 * (tools/reference_inference.py) and replays the golden trajectories
 * through the canvas. Prints a machine readable "#SELFTEST" line.
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "app.h"
#include "datalog.h"
#include "wand_golden_data.h"

LOG_MODULE_REGISTER(selftest, CONFIG_APP_LOG_LEVEL);

static void unpack(const uint8_t *bits, uint8_t *img)
{
	for (int i = 0; i < WAND_CNN_INPUT_SIZE; i++) {
		img[i] = (bits[i >> 3] >> (i & 7)) & 1U;
	}
}

static unsigned int popcount(const uint8_t *img)
{
	unsigned int n = 0;

	for (int i = 0; i < WAND_CNN_INPUT_SIZE; i++) {
		n += img[i];
	}
	return n;
}

void cnn_selftest_run(bool bench)
{
	static uint8_t img[WAND_CNN_INPUT_SIZE];
	static struct wand_cnn_scratch s;
	static struct wand_canvas c;
	struct wand_cnn_result r;
	float worst = 0.0f;
	int argmax_ok = 0, canvas_ok = 0;
	uint32_t t_min = UINT32_MAX, t_max = 0;
	uint64_t t_sum = 0;
	int runs = 0;

	BUILD_ASSERT(WAND_GOLDEN_CLASSES == WAND_MODEL_CLASSES, "golden data / model mismatch");

	for (int k = 0; k < WAND_GOLDEN_IMAGES; k++) {
		const struct wand_golden_image *g = &wand_golden_images[k];
		int reps = bench ? CONFIG_APP_BENCH_REPEAT : 1;
		uint64_t img_sum = 0;

		unpack(g->bits, img);
		for (int rep = 0; rep < reps; rep++) {
			uint32_t t0 = k_cycle_get_32();

			wand_cnn_infer(img, &s, &r);
			uint32_t us = k_cyc_to_us_near32(k_cycle_get_32() - t0);

			t_min = MIN(t_min, us);
			t_max = MAX(t_max, us);
			t_sum += us;
			img_sum += us;
			runs++;
		}
		float d_img = 0.0f;

		for (int i = 0; i < WAND_MODEL_CLASSES; i++) {
			d_img = MAX(d_img, fabsf(r.prob[i] - g->prob[i]));
		}
		worst = MAX(worst, d_img);
		if (!bench) {
			/* probabilities as raw IEEE-754 bits for exact comparison on the PC */
			uint32_t b0, b1;

			memcpy(&b0, &r.prob[0], 4);
			memcpy(&b1, &r.prob[WAND_MODEL_CLASSES - 1], 4);
			datalog_printf("#SELFTESTIMG name=%s cls=%d diff_e9=%u p0=0x%08x pN=0x%08x\n",
				       g->name, r.class_idx, (unsigned)(d_img * 1e9f), b0, b1);
		}
		argmax_ok += (r.class_idx == g->cls);
		if (bench) {
			datalog_printf("#BENCHIMG name=%s px=%u cls=%d t_us_avg=%u\n", g->name,
				       popcount(img), r.class_idx, (unsigned)(img_sum / reps));
		}
	}
	for (int k = 0; k < WAND_GOLDEN_TRAJS; k++) {
		const struct wand_golden_traj *t = &wand_golden_trajs[k];

		wand_canvas_reset(&c);
		for (int i = 0; i < t->n; i++) {
			wand_canvas_draw(&c, t->heading[i], t->roll[i]);
		}
		unpack(wand_golden_images[t->image].bits, img);
		canvas_ok += (memcmp(img, c.px, sizeof(img)) == 0);
	}
	bool pass = (worst <= 1e-5f) && (argmax_ok == WAND_GOLDEN_IMAGES) &&
		    (canvas_ok == WAND_GOLDEN_TRAJS);
	/* integer formatting of the max error: units of 1e-9 */
	datalog_printf("#SELFTEST %s images=%d argmax_ok=%d max_abs_diff_e9=%u canvas_ok=%d/%d "
		       "t_us_min=%u t_us_avg=%u t_us_max=%u runs=%d macs=%u cyc_hz=%u\n",
		       pass ? "PASS" : "FAIL", WAND_GOLDEN_IMAGES, argmax_ok,
		       (unsigned)(worst * 1e9f), canvas_ok, WAND_GOLDEN_TRAJS, t_min,
		       (unsigned)(t_sum / runs), t_max, runs, wand_cnn_macs(),
		       (unsigned)sys_clock_hw_cycles_per_sec());
	if (!pass) {
		LOG_ERR("CNN/canvas self-test FAILED");
	}
}
