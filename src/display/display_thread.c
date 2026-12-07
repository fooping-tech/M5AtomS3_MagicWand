/*
 * LCD (128x128, ST7789V-compatible controller via MIPI-DBI SPI) using the
 * Zephyr Display API directly, without LVGL and without a frame buffer.
 *
 * Layout (pixels)
 *   (2,2)   84x84  trajectory, 28x28 cells scaled x3
 *   (90,4)  status column: state / point count
 *   (0,92)  line 1: label + confidence      (10x16 font, 12 chars)
 *   (0,110) line 2: inference time / event  (debug view: roll / heading)
 *
 * Drawing uses one static 4 KiB strip buffer (128 x 16 RGB565). Regions are
 * only re-sent when their content changed.
 *
 * Text glyphs come from the Zephyr CFB font table (10x16, vertically packed,
 * LSB = top pixel), read directly; the CFB framebuffer itself is not used.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/display.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/iterable_sections.h>

#include "app.h"

LOG_MODULE_REGISTER(display, CONFIG_APP_LOG_LEVEL);

#define LCD_W     128
#define LCD_H     128
#define IMG_X     2
#define IMG_Y     2
#define IMG_SCALE 3
#define IMG_PX    (WAND_CANVAS_SIZE * IMG_SCALE) /* 84 */
#define TXT_W     10
#define TXT_H     16
#define STRIP_H   16

/* RGB565. The AtomS3 panel (GC9107 driven as ST7789V) shows red and blue
 * swapped with the board's default MADCTL (yellow appeared cyan on the
 * device), so colours are composed in BGR order when APP_DISPLAY_BGR=y.
 */
#if defined(CONFIG_APP_DISPLAY_BGR)
#define RGB(r, g, b) ((uint16_t)((((b) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((r) >> 3)))
#else
#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#endif
#define C_BG      RGB(0, 0, 0)
#define C_CELL0   RGB(16, 24, 48)
#define C_CELL1   RGB(255, 220, 0)
#define C_FRAME   RGB(90, 90, 90)
#define C_TEXT    RGB(255, 255, 255)
#define C_LABEL   RGB(80, 255, 120)
#define C_WARN    RGB(255, 80, 60)
#define C_DIM     RGB(150, 150, 150)

static const struct device *const lcd = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static uint16_t strip[LCD_W * STRIP_H]; /* 4096 B, display thread only */
static const struct cfb_font *font;
static bool lcd_ok;

static inline uint16_t px(uint16_t c)
{
	/* Panel expects big-endian RGB565 on the wire (see board LV_COLOR_16_SWAP) */
	return sys_cpu_to_be16(c);
}

static int blit(int x, int y, int w, int h)
{
#if defined(CONFIG_APP_DISPLAY_ROTATE_180)
	/* 180 deg: reverse the w*h block and mirror its position */
	for (int i = 0, j = w * h - 1; i < j; i++, j--) {
		uint16_t t = strip[i];

		strip[i] = strip[j];
		strip[j] = t;
	}
	x = LCD_W - x - w;
	y = LCD_H - y - h;
#endif
	struct display_buffer_descriptor d = {
		.buf_size = (uint32_t)w * h * 2U,
		.width = (uint16_t)w,
		.height = (uint16_t)h,
		.pitch = (uint16_t)w,
		.frame_incomplete = false,
	};
	return display_write(lcd, x, y, &d, strip);
}

static void fill(int x, int y, int w, int h, uint16_t color)
{
	for (int i = 0; i < w * STRIP_H; i++) {
		strip[i] = px(color);
	}
	for (int yy = y; yy < y + h; yy += STRIP_H) {
		blit(x, yy, w, MIN(STRIP_H, y + h - yy));
	}
}

/* Render one text line of width w (pixels) at (x,y), padded with background */
static void text(int x, int y, int w, const char *s, uint16_t fg, uint16_t bg)
{
	const uint16_t f = px(fg), b = px(bg);
	const int nchar = w / TXT_W;
	const size_t len = strlen(s);

	for (int i = 0; i < w * TXT_H; i++) {
		strip[i] = b;
	}
	for (int ci = 0; ci < nchar && ci < (int)len && font != NULL; ci++) {
		uint8_t ch = (uint8_t)s[ci];

		if (ch < font->first_char || ch > font->last_char) {
			ch = '?';
		}
		const uint8_t *g = (const uint8_t *)font->data +
				   (size_t)(ch - font->first_char) * font->width * (font->height / 8U);

		for (int gx = 0; gx < TXT_W; gx++) {
			for (int gy = 0; gy < TXT_H; gy++) {
				if (g[gx * (TXT_H / 8) + gy / 8] & BIT(gy % 8)) {
					strip[gy * w + ci * TXT_W + gx] = f;
				}
			}
		}
	}
	blit(x, y, w, TXT_H);
}

static void draw_image(const uint8_t *img)
{
	const uint16_t on = px(C_CELL1), off = px(C_CELL0);
	const int rows_per_strip = 4; /* 4 cells = 12 px, 84*12*2 = 2016 B */

	for (int cy0 = 0; cy0 < WAND_CANVAS_SIZE; cy0 += rows_per_strip) {
		for (int r = 0; r < rows_per_strip; r++) {
			const uint8_t *row = &img[(cy0 + r) * WAND_CANVAS_SIZE];

			for (int sy = 0; sy < IMG_SCALE; sy++) {
				uint16_t *dst = &strip[(r * IMG_SCALE + sy) * IMG_PX];

				for (int cx = 0; cx < WAND_CANVAS_SIZE; cx++) {
					uint16_t c = row[cx] ? on : off;

					dst[cx * 3] = c;
					dst[cx * 3 + 1] = c;
					dst[cx * 3 + 2] = c;
				}
			}
		}
		blit(IMG_X, IMG_Y + cy0 * IMG_SCALE, IMG_PX, rows_per_strip * IMG_SCALE);
	}
}

int display_module_init(void)
{
	STRUCT_SECTION_FOREACH(cfb_font, f) {
		if (f->width == TXT_W && f->height == TXT_H) {
			font = f;
		}
	}
	if (font == NULL) {
		LOG_WRN("10x16 font not found, text disabled");
	}
	if (!device_is_ready(lcd)) {
		LOG_ERR("display %s not ready", lcd->name);
		return -ENODEV;
	}
	struct display_capabilities cap;

	display_get_capabilities(lcd, &cap);
	LOG_INF("display %s %ux%u fmt 0x%x", lcd->name, cap.x_resolution, cap.y_resolution,
		cap.current_pixel_format);
	if (cap.current_pixel_format != PIXEL_FORMAT_RGB_565) {
		LOG_WRN("unexpected pixel format, colors may be wrong");
	}
	fill(0, 0, LCD_W, LCD_H, C_BG);
	fill(IMG_X - 1, IMG_Y - 1, IMG_PX + 2, IMG_PX + 2, C_FRAME);
	display_blanking_off(lcd);
	lcd_ok = true;
	return 0;
}

static const char *status_str(enum app_status st)
{
	switch (st) {
	case APP_ST_BOOT:
		return "INI";
	case APP_ST_CALIBRATING:
		return "CAL";
	case APP_ST_RUNNING:
		return "RUN";
	case APP_ST_IMU_ERROR:
		return "ERR";
	}
	return "?";
}

/* Format a float with one decimal using integers (no FP printf needed) */
static void fmt1(char *out, size_t n, float v)
{
	int t = (int)(v * 10.0f + (v >= 0 ? 0.5f : -0.5f));
	int a = t < 0 ? -t : t;

	snprintf(out, n, "%s%d.%d", t < 0 ? "-" : "+", a / 10, a % 10);
}

void display_thread_fn(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	static struct wand_canvas snap;
	static uint8_t shown[WAND_CANVAS_PIXELS];
	static char prev_l1[24], prev_l2[48], prev_s1[8], prev_s2[8];
	bool first = true;

	if (!lcd_ok) {
		LOG_WRN("display thread: no display, thread exits");
		return;
	}

	while (true) {
		struct app_result res;
		struct pose_msg pose;
		enum app_status st;
		bool dbg;
		uint32_t ev_no;
		char l1[24], l2[48], s1[8], s2[8], a[16], b[16];

		app_snapshot_canvas(&snap);
		app_snapshot_result(&res);
		k_mutex_lock(&app.lock, K_FOREVER);
		pose = app.last_pose;
		st = app.status;
		dbg = app.debug_view;
		ev_no = app.event_no;
		k_mutex_unlock(&app.lock);

		uint32_t t0 = k_cycle_get_32();

		if (first || memcmp(shown, snap.px, sizeof(shown)) != 0) {
			draw_image(snap.px);
			memcpy(shown, snap.px, sizeof(shown));
		}

		int cls = res.cnn.class_idx;

		if (res.seq == 0) {
			snprintf(l1, sizeof(l1), "----");
		} else {
			snprintf(l1, sizeof(l1), "%-7s%3d%%", wand_cnn_label(cls),
				 (int)(res.cnn.prob[cls] * 100.0f + 0.5f));
		}
		if (dbg) {
			fmt1(a, sizeof(a), pose.roll);
			fmt1(b, sizeof(b), pose.heading);
			snprintf(l2, sizeof(l2), "R%s H%s", a, b);
		} else {
			snprintf(l2, sizeof(l2), "%u.%02ums #%u", res.infer_us / 1000,
				 (res.infer_us % 1000) / 10, ev_no);
		}
		snprintf(s1, sizeof(s1), "%s", status_str(st));
		snprintf(s2, sizeof(s2), "%3u", MIN(wand_canvas_count(&snap), 999U));

		if (first || strcmp(l1, prev_l1) != 0) {
			text(0, 92, LCD_W, l1, C_LABEL, C_BG);
			strcpy(prev_l1, l1);
		}
		if (first || strcmp(l2, prev_l2) != 0) {
			text(0, 110, LCD_W, l2, dbg ? C_DIM : C_TEXT, C_BG);
			strcpy(prev_l2, l2);
		}
		if (first || strcmp(s1, prev_s1) != 0) {
			text(90, 4, 30, s1, st == APP_ST_RUNNING ? C_TEXT : C_WARN, C_BG);
			strcpy(prev_s1, s1);
		}
		if (first || strcmp(s2, prev_s2) != 0) {
			text(90, 24, 30, s2, C_DIM, C_BG);
			strcpy(prev_s2, s2);
		}
		first = false;

		uint32_t us = k_cyc_to_us_near32(k_cycle_get_32() - t0);

		if (us > CONFIG_APP_DISPLAY_PERIOD_MS * 1000U) {
			LOG_DBG("display update took %u us", us);
		}
		k_msleep(CONFIG_APP_DISPLAY_PERIOD_MS);
	}
}
