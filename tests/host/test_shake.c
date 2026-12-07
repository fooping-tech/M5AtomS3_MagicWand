/* Host test for src/imu/shake.c */
#include <assert.h>
#include <stdio.h>

#include "shake.h"

static const struct shake_cfg cfg = {.dev_ms2 = 7.0f, .window = 10, .count = 3, .quiet = 5};

static int feed(struct shake_det *d, float ax, int n, int *starts, int *ends)
{
	for (int i = 0; i < n; i++) {
		enum shake_event e = shake_update(d, ax, 0.0f, 9.80665f);

		*starts += e == SHAKE_START;
		*ends += e == SHAKE_END;
	}
	return 0;
}

int main(void)
{
	struct shake_det d;
	int s = 0, e = 0;

	/* at rest and gentle motion: nothing */
	shake_init(&d, &cfg);
	feed(&d, 0.0f, 50, &s, &e);
	feed(&d, 8.0f, 2, &s, &e);   /* |a| = 12.66 -> dev 2.9 */
	assert(s == 0 && e == 0);

	/* two isolated strong samples within the window: not a shake */
	feed(&d, 19.0f, 1, &s, &e);
	feed(&d, 0.0f, 3, &s, &e);
	feed(&d, -19.0f, 1, &s, &e);
	feed(&d, 0.0f, 20, &s, &e);
	assert(s == 0 && e == 0);

	/* shake: alternating strong samples -> one start, then one end after 5 calm */
	for (int i = 0; i < 8; i++) {
		feed(&d, (i & 1) ? -19.0f : 19.0f, 1, &s, &e);
	}
	assert(s == 1 && e == 0);
	feed(&d, 0.0f, 4, &s, &e);
	assert(e == 0);
	feed(&d, 0.0f, 1, &s, &e);
	assert(e == 1);
	assert(d.peak > 11.0f);

	/* history is cleared at the end: a single strong sample does not restart */
	feed(&d, 19.0f, 1, &s, &e);
	assert(s == 1);
	printf("test_shake: PASS\n");
	return 0;
}
