/* Reads N*784 bytes (0/1 images, row-major) from stdin and prints the
 * probabilities of the native engine, one image per line. Used by
 * tools/reference_inference.py --native. */
#include <stdio.h>
#include "wand_cnn.h"

int main(void)
{
	static uint8_t img[WAND_CNN_INPUT_SIZE];
	static struct wand_cnn_scratch s;
	struct wand_cnn_result r;

	while (fread(img, 1, sizeof(img), stdin) == sizeof(img)) {
		wand_cnn_infer(img, &s, &r);
		for (int i = 0; i < WAND_MODEL_CLASSES; i++) {
			printf("%.9e%c", (double)r.prob[i], i + 1 < WAND_MODEL_CLASSES ? ' ' : '\n');
		}
	}
	return 0;
}
