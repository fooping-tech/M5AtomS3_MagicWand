/* Host test for the button state machine. */
#include <stdio.h>
#include "button.h"

static int failures;
static const struct button_cfg cfg = {.debounce_ms = 20, .long_ms = 700, .double_ms = 300};

/* Simulate a level waveform: list of (time_ms, level) changes, run until end_ms */
static int run(const int (*wave)[2], int n, int end_ms, enum button_event *evs, int max)
{
	struct button b;
	int k = 0, ne = 0;
	bool level = false;

	button_init(&b, &cfg, false, 0);
	for (int t = 0; t <= end_ms; t += 5) {
		while (k < n && wave[k][0] <= t) {
			level = wave[k][1];
			k++;
		}
		enum button_event e = button_update(&b, level, (uint32_t)t);

		if (e != BTN_NONE && ne < max) {
			evs[ne++] = e;
		}
	}
	return ne;
}

#define EXPECT(name, wave, end, ...)                                                               \
	do {                                                                                       \
		enum button_event exp[] = {__VA_ARGS__}, got[8];                                   \
		int n = run(wave, sizeof(wave) / sizeof(wave[0]), end, got, 8);                    \
		int ok = n == (int)(sizeof(exp) / sizeof(exp[0]));                                 \
		for (int i = 0; ok && i < n; i++)                                                  \
			ok = got[i] == exp[i];                                                     \
		printf("%s %s\n", ok ? "ok  " : "FAIL", name);                                     \
		failures += !ok;                                                                   \
	} while (0)

int main(void)
{
	static const int short_press[][2] = {{100, 1}, {250, 0}};
	static const int bounce_short[][2] = {{100, 1}, {105, 0}, {110, 1}, {250, 0}, {255, 1}, {260, 0}};
	static const int long_press[][2] = {{100, 1}, {1200, 0}};
	static const int dbl[][2] = {{100, 1}, {200, 0}, {350, 1}, {450, 0}};
	static const int two_shorts[][2] = {{100, 1}, {200, 0}, {800, 1}, {900, 0}};
	static const int glitch[][2] = {{100, 1}, {110, 0}};

	EXPECT("short", short_press, 2000, BTN_SHORT);
	EXPECT("short with bounce", bounce_short, 2000, BTN_SHORT);
	EXPECT("long", long_press, 2000, BTN_LONG);
	EXPECT("double", dbl, 2000, BTN_DOUBLE);
	EXPECT("two shorts", two_shorts, 2000, BTN_SHORT, BTN_SHORT);
	{
		enum button_event got[8];
		int n = run(glitch, 2, 2000, got, 8);

		printf("%s glitch ignored\n", n == 0 ? "ok  " : "FAIL");
		failures += n != 0;
	}
	printf("%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
	return failures != 0;
}
