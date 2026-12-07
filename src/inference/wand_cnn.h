/*
 * Native FP32 inference engine for the Spresense magic-wand CNN.
 *
 * Hardware independent C99: no RTOS, no heap, no globals other than the
 * read-only model parameters (models/converted/wand_model_data.c).  Scratch
 * memory is a caller-provided struct so the engine is reentrant.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef WAND_CNN_H_
#define WAND_CNN_H_

#include <stdint.h>
#include "wand_model_data.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WAND_CNN_INPUT_SIZE (WAND_MODEL_IN_H * WAND_MODEL_IN_W)

#define WAND_CNN_POOLED_H (WAND_MODEL_POOL_OUT_H * WAND_MODEL_POOL)  /* 20 */
#define WAND_CNN_POOLED_W (WAND_MODEL_POOL_OUT_W * WAND_MODEL_POOL)  /* 20 */

/** Scratch buffers (~2.6 KiB). Static allocation recommended. */
struct wand_cnn_scratch {
	float conv[WAND_CNN_POOLED_H * WAND_CNN_POOLED_W]; /* one channel at a time */
	float features[WAND_MODEL_FEATURES];
	float logits[WAND_MODEL_CLASSES];
};

struct wand_cnn_result {
	int class_idx;                     /**< argmax of probabilities */
	float prob[WAND_MODEL_CLASSES];    /**< softmax output */
};

/**
 * Run the network.
 *
 * @param img  row-major image, img[y * W + x], values 0 or 1 (any value is
 *             accepted and used as-is, like the NNabla float input).
 * @param s    scratch memory
 * @param out  result
 * @return class index (>= 0)
 */
int wand_cnn_infer(const uint8_t img[WAND_CNN_INPUT_SIZE], struct wand_cnn_scratch *s,
		   struct wand_cnn_result *out);

/** Number of multiply-accumulate operations of the dense formulation. */
uint32_t wand_cnn_macs(void);

const char *wand_cnn_label(int idx);

#ifdef __cplusplus
}
#endif

#endif /* WAND_CNN_H_ */
