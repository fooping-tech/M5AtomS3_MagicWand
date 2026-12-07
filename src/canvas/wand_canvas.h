/*
 * 28x28 wand trajectory canvas, behaviour-compatible with the original
 * Spresense CANVAS::WandDraw28() but without the 240x240 int buffer and
 * without dynamic allocation (784 bytes, uint8_t).
 *
 * Coordinate system (kept from the original):
 *   virtual 240x240 plane, centre (120,120)
 *   vx = (int)(-heading * 1.4f + 120), vy = (int)(-roll * 1.4f + 120)
 *   cell = v * 28 / 240  (C integer division)
 *   pixel index = cy * 28 + cx  (row-major, this is the CNN input layout;
 *   the original stored output[x*28+y] and transposed it in CheckCommand()).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef WAND_CANVAS_H_
#define WAND_CANVAS_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WAND_CANVAS_SIZE     28
#define WAND_CANVAS_PIXELS   (WAND_CANVAS_SIZE * WAND_CANVAS_SIZE)
#define WAND_CANVAS_VIRT     240
#define WAND_CANVAS_LINE_PTS 5

struct wand_canvas {
	uint8_t px[WAND_CANVAS_PIXELS]; /**< 0 or 1, row-major */
	int32_t x0;                     /**< previous point, virtual coords */
	int32_t y0;
	uint32_t strokes;               /**< number of draw() calls since reset */
};

void wand_canvas_reset(struct wand_canvas *c);

/** Add one trajectory point (degrees). Same as CANVAS::WandDraw28(x=heading, y=roll). */
void wand_canvas_draw(struct wand_canvas *c, float heading_deg, float roll_deg);

/** Number of set pixels. */
uint32_t wand_canvas_count(const struct wand_canvas *c);

#ifdef __cplusplus
}
#endif

#endif /* WAND_CANVAS_H_ */
