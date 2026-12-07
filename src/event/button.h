/*
 * Hardware independent button gesture state machine
 * (short / long / double click with debounce).
 * SPDX-License-Identifier: MIT
 */
#ifndef BUTTON_H_
#define BUTTON_H_

#include <stdbool.h>
#include <stdint.h>

enum button_event {
	BTN_NONE = 0,
	BTN_SHORT,
	BTN_LONG,
	BTN_DOUBLE,
};

struct button_cfg {
	uint32_t debounce_ms;
	uint32_t long_ms;
	uint32_t double_ms;
};

struct button {
	struct button_cfg cfg;
	int state;
	bool raw;            /* last raw level (true = pressed) */
	uint32_t raw_since;  /* time of last raw change */
	bool stable;         /* debounced level */
	uint32_t t_mark;
};

void button_init(struct button *b, const struct button_cfg *cfg, bool pressed, uint32_t now_ms);
/** Feed the current level; returns at most one event. */
enum button_event button_update(struct button *b, bool pressed, uint32_t now_ms);
/** true while the state machine needs periodic updates (not idle). */
bool button_busy(const struct button *b);

#endif
