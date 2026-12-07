/* Golden tests: native CNN vs. NNabla C Runtime outputs, canvas vs. the
 * bit-accurate Python model of the original CANVAS::WandDraw28, and basic
 * Madgwick filter properties. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "madgwick.h"
#include "wand_canvas.h"
#include "wand_cnn.h"
#include "wand_golden_data.h"

#define TOL 1e-5f

static int failures;

#define CHECK(cond, ...)                                                                           \
	do {                                                                                       \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			printf("FAIL %s:%d: ", __FILE__, __LINE__);                                \
			printf(__VA_ARGS__);                                                       \
			printf("\n");                                                              \
		}                                                                                  \
	} while (0)

static void unpack(const uint8_t *bits, uint8_t *img)
{
	for (int i = 0; i < WAND_CNN_INPUT_SIZE; i++) {
		img[i] = (bits[i >> 3] >> (i & 7)) & 1U;
	}
}

static void test_cnn(void)
{
	static uint8_t img[WAND_CNN_INPUT_SIZE];
	static struct wand_cnn_scratch s;
	struct wand_cnn_result r;
	float worst = 0.0f;

	for (int k = 0; k < WAND_GOLDEN_IMAGES; k++) {
		const struct wand_golden_image *g = &wand_golden_images[k];

		unpack(g->bits, img);
		wand_cnn_infer(img, &s, &r);
		for (int c = 0; c < WAND_MODEL_CLASSES; c++) {
			float d = fabsf(r.prob[c] - g->prob[c]);

			worst = d > worst ? d : worst;
			CHECK(d <= TOL, "cnn %s class %d: %g vs %g", g->name, c, (double)r.prob[c],
			      (double)g->prob[c]);
		}
		CHECK(r.class_idx == g->cls, "cnn %s argmax %d vs %d", g->name, r.class_idx, g->cls);
	}
	printf("cnn: %d images, max |diff| = %.3e (tol %.0e)\n", WAND_GOLDEN_IMAGES, (double)worst,
	       (double)TOL);
}

static void test_canvas(void)
{
	static uint8_t ref[WAND_CNN_INPUT_SIZE];
	static struct wand_canvas c;

	for (int k = 0; k < WAND_GOLDEN_TRAJS; k++) {
		const struct wand_golden_traj *t = &wand_golden_trajs[k];

		wand_canvas_reset(&c);
		for (int i = 0; i < t->n; i++) {
			wand_canvas_draw(&c, t->heading[i], t->roll[i]);
		}
		unpack(wand_golden_images[t->image].bits, ref);
		CHECK(memcmp(c.px, ref, sizeof(ref)) == 0, "canvas %s differs", t->name);
	}
	printf("canvas: %d trajectories compared bit-exactly\n", WAND_GOLDEN_TRAJS);
	CHECK(sizeof(c.px) == 784, "canvas buffer must be 784 bytes");
}

static void test_madgwick(void)
{
	struct madgwick m;

	/* Initial state: identical to Arduino Madgwick (roll 0, pitch 0, yaw 180) */
	madgwick_init(&m, 10.0f, MADGWICK_BETA_DEFAULT);
	CHECK(fabsf(madgwick_roll(&m)) < 1e-6f, "roll0");
	CHECK(fabsf(madgwick_pitch(&m)) < 1e-6f, "pitch0");
	CHECK(fabsf(madgwick_yaw(&m) - 180.0f) < 1e-4f, "yaw0 %f", (double)madgwick_yaw(&m));

	/* Stationary, gravity on +Z: stays level */
	for (int i = 0; i < 100; i++) {
		madgwick_update_imu(&m, 0, 0, 0, 0, 0, 9.80665f);
	}
	CHECK(fabsf(madgwick_roll(&m)) < 1e-3f && fabsf(madgwick_pitch(&m)) < 1e-3f, "level");

	/* Pure yaw rotation 90 deg/s for 1 s at 10 Hz -> yaw +90 (no accel feedback on yaw) */
	madgwick_init(&m, 10.0f, MADGWICK_BETA_DEFAULT);
	for (int i = 0; i < 10; i++) {
		madgwick_update_imu(&m, 0, 0, 90.0f, 0, 0, 1.0f);
	}
	float yaw = madgwick_yaw(&m) - 180.0f;

	CHECK(fabsf(yaw - 90.0f) < 0.5f, "yaw integration %f", (double)yaw);

	/* Tilted gravity converges: accel along +Y means roll = +90 deg */
	madgwick_init(&m, 10.0f, MADGWICK_BETA_DEFAULT);
	for (int i = 0; i < 400; i++) {
		madgwick_update_imu(&m, 0, 0, 0, 0, 1.0f, 0.0f);
	}
	CHECK(fabsf(madgwick_roll(&m) - 90.0f) < 1.0f, "roll convergence %f",
	      (double)madgwick_roll(&m));
	printf("madgwick: basic properties checked\n");
}

int main(void)
{
	test_cnn();
	test_canvas();
	test_madgwick();
	printf("%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
	return failures ? 1 : 0;
}
