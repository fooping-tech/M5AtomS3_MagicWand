/*
 * Native FP32 inference engine for the Spresense magic-wand CNN.
 *
 * Network (verified from model.nnb, see docs/original_architecture.md):
 *   x[1,1,28,28] -> Convolution(10, 7x7, pad 0, stride 1) -> [1,10,22,22]
 *     -> MaxPooling(4x4, stride 4, ignore_border) -> [1,10,5,5]
 *     -> ReLU -> Affine(250 -> N) -> Softmax(axis 1)
 *
 * Implementation notes
 *  - Convolution and max pooling are fused: only the 20x20 convolution
 *    outputs that are covered by a pooling window are computed (rows/cols
 *    20,21 are discarded by ignore_border anyway), so no [10,22,22] buffer
 *    (19,360 B) is needed.
 *  - The bias is added before the max, exactly as in the reference graph.
 *  - Two convolution kernels are provided:
 *    WAND_CNN_SKIP_ZERO=1 (default): "scatter" form for sparse inputs. Each
 *      non-zero input pixel adds w*x to the outputs it contributes to. For
 *      every output the terms are still added in (kernel row, kernel col)
 *      order after the bias, i.e. in exactly the same order as the dense
 *      loop, and terms with x == 0 are exactly +0.0f, so both kernels give
 *      bit-identical results while the scatter form costs
 *      (set pixels x 49 x 10) MACs instead of 196,000.
 *    WAND_CNN_SKIP_ZERO=0: dense direct convolution (reference form).
 *
 * SPDX-License-Identifier: MIT
 */
#include "wand_cnn.h"

#include <math.h>
#include <stddef.h>

#ifndef WAND_CNN_SKIP_ZERO
#define WAND_CNN_SKIP_ZERO 1
#endif

#define IN_W   WAND_MODEL_IN_W
#define K      WAND_MODEL_CONV_K
#define C      WAND_MODEL_CONV_CH
#define P      WAND_MODEL_POOL
#define PH     WAND_MODEL_POOL_OUT_H
#define PW     WAND_MODEL_POOL_OUT_W
#define NCLS   WAND_MODEL_CLASSES
#define NFEAT  WAND_MODEL_FEATURES

#if !WAND_CNN_SKIP_ZERO
static inline float conv_at(const uint8_t *img, const float *w, float bias, int y, int x)
{
	float acc = bias;
	const uint8_t *row = img + y * IN_W + x;

	for (int i = 0; i < K; i++, row += IN_W, w += K) {
		for (int j = 0; j < K; j++) {
			acc += w[j] * (float)row[j];
		}
	}
	return acc;
}
#endif

#define CH (WAND_CNN_POOLED_H) /* conv rows actually used by the pooling */
#define CW (WAND_CNN_POOLED_W)

/* Fill s->conv[CH][CW] with channel c of the convolution (bias included). */
static void conv_channel(const uint8_t *img, int c, struct wand_cnn_scratch *s)
{
	const float *w = &wand_conv_w[c * K * K];
	const float b = wand_conv_b[c];
	float *out = s->conv;

#if WAND_CNN_SKIP_ZERO
	for (int i = 0; i < CH * CW; i++) {
		out[i] = b;
	}
	/* Row-major scan of the input == increasing (i, j) for every output */
	for (int y = 0; y < CH + K - 1; y++) {
		const uint8_t *row = &img[y * IN_W];

		for (int x = 0; x < CW + K - 1; x++) {
			const uint8_t v = row[x];

			if (v == 0U) {
				continue;
			}
			const float xv = (float)v;
			/* outputs (oy, ox) = (y - i, x - j) with 0 <= oy < CH, 0 <= ox < CW */
			const int i0 = (y - (CH - 1) > 0) ? y - (CH - 1) : 0;
			const int i1 = (y < K - 1) ? y : K - 1;
			const int j0 = (x - (CW - 1) > 0) ? x - (CW - 1) : 0;
			const int j1 = (x < K - 1) ? x : K - 1;

			for (int i = i0; i <= i1; i++) {
				float *o = &out[(y - i) * CW + x];
				const float *wr = &w[i * K];

				for (int j = j0; j <= j1; j++) {
					o[-j] += wr[j] * xv;
				}
			}
		}
	}
#else
	for (int oy = 0; oy < CH; oy++) {
		for (int ox = 0; ox < CW; ox++) {
			out[oy * CW + ox] = conv_at(img, w, b, oy, ox);
		}
	}
#endif
}

int wand_cnn_infer(const uint8_t img[WAND_CNN_INPUT_SIZE], struct wand_cnn_scratch *s,
		   struct wand_cnn_result *out)
{
	/* Conv + MaxPool + ReLU, written in NNabla flatten order (C, H, W). */
	for (int c = 0; c < C; c++) {
		conv_channel(img, c, s);

		for (int py = 0; py < PH; py++) {
			for (int px = 0; px < PW; px++) {
				float m = -INFINITY;

				for (int dy = 0; dy < P; dy++) {
					const float *r = &s->conv[(py * P + dy) * CW + px * P];

					for (int dx = 0; dx < P; dx++) {
						if (r[dx] > m) {
							m = r[dx];
						}
					}
				}
				s->features[(c * PH + py) * PW + px] = (m > 0.0f) ? m : 0.0f;
			}
		}
	}

	/* Affine: y[n] = b[n] + sum_k x[k] * W[k][n] */
	for (int n = 0; n < NCLS; n++) {
		s->logits[n] = wand_fc_b[n];
	}
	for (int k = 0; k < NFEAT; k++) {
		const float xk = s->features[k];
		const float *wr = &wand_fc_w[k * NCLS];

		if (xk == 0.0f) {
			continue; /* ReLU output is often exactly zero */
		}
		for (int n = 0; n < NCLS; n++) {
			s->logits[n] += xk * wr[n];
		}
	}

	/* Softmax (max-subtracted for numerical stability). */
	float mx = s->logits[0];
	int best = 0;

	for (int n = 1; n < NCLS; n++) {
		if (s->logits[n] > mx) {
			mx = s->logits[n];
			best = n;
		}
	}
	float sum = 0.0f;

	for (int n = 0; n < NCLS; n++) {
		out->prob[n] = expf(s->logits[n] - mx);
		sum += out->prob[n];
	}
	for (int n = 0; n < NCLS; n++) {
		out->prob[n] /= sum;
	}
	out->class_idx = best;
	return best;
}

uint32_t wand_cnn_macs(void)
{
	return (uint32_t)C * WAND_MODEL_CONV_OUT_H * WAND_MODEL_CONV_OUT_W * K * K +
	       (uint32_t)NFEAT * NCLS;
}

const char *wand_cnn_label(int idx)
{
	if (idx < 0 || idx >= NCLS) {
		return "?";
	}
	return wand_model_labels[idx];
}
