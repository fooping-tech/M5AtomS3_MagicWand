#include "shake.h"

#include <math.h>
#include <string.h>

#define G_MS2 9.80665f

void shake_init(struct shake_det *d, const struct shake_cfg *cfg)
{
	memset(d, 0, sizeof(*d));
	d->cfg = *cfg;
	if (d->cfg.window == 0U || d->cfg.window > SHAKE_MAX_WINDOW) {
		d->cfg.window = SHAKE_MAX_WINDOW;
	}
}

enum shake_event shake_update(struct shake_det *d, float ax, float ay, float az)
{
	const float dev = fabsf(sqrtf(ax * ax + ay * ay + az * az) - G_MS2);
	const uint8_t s = dev > d->cfg.dev_ms2 ? 1U : 0U;

	d->strong = (uint8_t)(d->strong - d->hist[d->pos] + s);
	d->hist[d->pos] = s;
	d->pos = (uint8_t)((d->pos + 1U) % d->cfg.window);

	if (!d->active) {
		if (s && d->strong >= d->cfg.count) {
			d->active = true;
			d->calm = 0;
			d->peak = dev;
			return SHAKE_START;
		}
		return SHAKE_NONE;
	}
	if (dev > d->peak) {
		d->peak = dev;
	}
	d->calm = s ? 0U : (uint8_t)(d->calm + 1U);
	if (d->calm >= d->cfg.quiet) {
		d->active = false;
		memset(d->hist, 0, sizeof(d->hist));
		d->strong = 0;
		return SHAKE_END;
	}
	return SHAKE_NONE;
}
