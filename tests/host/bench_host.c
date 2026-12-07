/* Host timing of the native engine (informational only). */
#include <stdio.h>
#include <time.h>
#include "wand_cnn.h"
#include "wand_golden_data.h"

int main(void)
{
	static uint8_t img[WAND_CNN_INPUT_SIZE];
	static struct wand_cnn_scratch s;
	struct wand_cnn_result r;
	const int iters = 2000;
	volatile int sink = 0;

	for (int i = 0; i < WAND_CNN_INPUT_SIZE; i++) {
		img[i] = (wand_golden_images[0].bits[i >> 3] >> (i & 7)) & 1U;
	}
	struct timespec a, b;

	clock_gettime(CLOCK_MONOTONIC, &a);
	for (int i = 0; i < iters; i++) {
		sink += wand_cnn_infer(img, &s, &r);
	}
	clock_gettime(CLOCK_MONOTONIC, &b);
	double us = ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / 1e3 / iters;
	printf("host: %.2f us/inference (%u dense MACs)\n", us, (unsigned)wand_cnn_macs());
	return sink < 0;
}
