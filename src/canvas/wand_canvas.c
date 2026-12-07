/*
 * SPDX-License-Identifier: MIT
 */
#include "wand_canvas.h"

#include <string.h>

#define GAIN    1.4f   /* CANVAS::a  */
#define CENTER  (WAND_CANVAS_VIRT / 2)

void wand_canvas_reset(struct wand_canvas *c)
{
	memset(c->px, 0, sizeof(c->px));
	c->x0 = CENTER;
	c->y0 = CENTER;
	c->strokes = 0;
}

/* CANVAS::DrawPointsOnLine(): numPoints samples, t in [0,1], C truncation */
static void draw_points_on_line(struct wand_canvas *c, int x1, int y1, int x2, int y2, int n)
{
	const float t_step = (float)(1.0 / (n - 1));
	float t = 0.0f;

	for (int i = 0; i < n; ++i) {
		int x = (int)((float)x1 + t * (float)(x2 - x1));
		int y = (int)((float)y1 + t * (float)(y2 - y1));

		if (x >= 0 && x < WAND_CANVAS_SIZE && y >= 0 && y < WAND_CANVAS_SIZE) {
			c->px[y * WAND_CANVAS_SIZE + x] = 1U;
		}
		t += t_step;
	}
}

void wand_canvas_draw(struct wand_canvas *c, float heading_deg, float roll_deg)
{
	/* x1 = -1 * (x + bx) * a + xoffset; (bx = by = 0) -> float, then int */
	int32_t x1 = (int32_t)((-1.0f * heading_deg) * GAIN + (float)CENTER);
	int32_t y1 = (int32_t)((-1.0f * roll_deg) * GAIN + (float)CENTER);

	int _x1 = x1 * WAND_CANVAS_SIZE / WAND_CANVAS_VIRT;
	int _y1 = y1 * WAND_CANVAS_SIZE / WAND_CANVAS_VIRT;
	int _x0 = c->x0 * WAND_CANVAS_SIZE / WAND_CANVAS_VIRT;
	int _y0 = c->y0 * WAND_CANVAS_SIZE / WAND_CANVAS_VIRT;

	draw_points_on_line(c, _x0, _y0, _x1, _y1, WAND_CANVAS_LINE_PTS);
	c->x0 = x1;
	c->y0 = y1;
	c->strokes++;
}

uint32_t wand_canvas_count(const struct wand_canvas *c)
{
	uint32_t n = 0;

	for (int i = 0; i < WAND_CANVAS_PIXELS; i++) {
		n += c->px[i];
	}
	return n;
}
