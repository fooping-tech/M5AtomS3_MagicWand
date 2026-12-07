/*
 * SPDX-License-Identifier: MIT
 */
#include "button.h"

enum {
	ST_IDLE = 0,
	ST_DOWN,        /* first press, waiting for release or long */
	ST_UP_WAIT,     /* released, waiting for a second press */
	ST_WAIT_RELEASE /* event already emitted, ignore until release */
};

void button_init(struct button *b, const struct button_cfg *cfg, bool pressed, uint32_t now_ms)
{
	b->cfg = *cfg;
	b->raw = pressed;
	b->stable = pressed;
	b->raw_since = now_ms;
	b->t_mark = now_ms;
	/* A button held at boot must be released first */
	b->state = pressed ? ST_WAIT_RELEASE : ST_IDLE;
}

bool button_busy(const struct button *b)
{
	return b->state != ST_IDLE || b->raw != b->stable;
}

enum button_event button_update(struct button *b, bool pressed, uint32_t now)
{
	if (pressed != b->raw) {
		b->raw = pressed;
		b->raw_since = now;
	}
	bool edge = false;

	if (b->raw != b->stable && (now - b->raw_since) >= b->cfg.debounce_ms) {
		b->stable = b->raw;
		edge = true;
	}

	switch (b->state) {
	case ST_IDLE:
		if (edge && b->stable) {
			b->state = ST_DOWN;
			b->t_mark = now;
		}
		break;
	case ST_DOWN:
		if (edge && !b->stable) {
			b->state = ST_UP_WAIT;
			b->t_mark = now;
		} else if (b->stable && (now - b->t_mark) >= b->cfg.long_ms) {
			b->state = ST_WAIT_RELEASE;
			return BTN_LONG;
		}
		break;
	case ST_UP_WAIT:
		if (edge && b->stable) {
			b->state = ST_WAIT_RELEASE;
			return BTN_DOUBLE;
		}
		if ((now - b->t_mark) >= b->cfg.double_ms) {
			b->state = ST_IDLE;
			return BTN_SHORT;
		}
		break;
	case ST_WAIT_RELEASE:
	default:
		if (!b->stable) {
			b->state = ST_IDLE;
		}
		break;
	}
	return BTN_NONE;
}
