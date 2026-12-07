/*
 * Method C (evaluation only): run the original model.nnb with the official
 * NNabla C Runtime (sony/nnabla-c-runtime) on the ESP32-S3.
 *
 * Provides the same API as the native engine (wand_cnn.h) so the rest of the
 * firmware and the self-test are unchanged. The runtime allocates its context
 * and activation buffers with malloc-style callbacks; they are routed to
 * k_malloc so the usage is visible in the system heap statistics.
 *
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <nnablart/network.h>
#include <nnablart/runtime.h>

#include "wand_cnn.h"

LOG_MODULE_REGISTER(nnablart, CONFIG_APP_LOG_LEVEL);

static const uint8_t model_nnb[] __aligned(4) = {
#include "model_nnb.inc"
};

static rt_context_pointer ctx;
static K_MUTEX_DEFINE(rt_lock);

static void *rt_alloc(size_t n)
{
	return k_malloc(n);
}

static int ensure_ctx(void)
{
	if (ctx != NULL) {
		return 0;
	}
	rt_set_malloc(rt_alloc);
	rt_set_variable_malloc(rt_alloc);
	rt_set_free(k_free);
	rt_set_variable_free(k_free);
	if (rt_allocate_context(&ctx) != RT_RET_NOERROR) {
		LOG_ERR("rt_allocate_context failed");
		return -ENOMEM;
	}
	/* The runtime only reads the network (it is kept in flash). */
	rt_return_value_t r = rt_initialize_context(ctx, (nn_network_t *)model_nnb);

	if (r != RT_RET_NOERROR) {
		LOG_ERR("rt_initialize_context failed (%d)", r);
		rt_free_context(&ctx);
		ctx = NULL;
		return -EIO;
	}
	LOG_INF("NNabla C Runtime context ready (nnb %u bytes)", (unsigned)sizeof(model_nnb));
	return 0;
}

int wand_cnn_infer(const uint8_t img[WAND_CNN_INPUT_SIZE], struct wand_cnn_scratch *s,
		   struct wand_cnn_result *out)
{
	ARG_UNUSED(s);
	int best = 0;

	k_mutex_lock(&rt_lock, K_FOREVER);
	if (ensure_ctx() != 0) {
		k_mutex_unlock(&rt_lock);
		memset(out, 0, sizeof(*out));
		return 0;
	}
	float *in = rt_input_buffer(ctx, 0);

	for (int i = 0; i < WAND_CNN_INPUT_SIZE; i++) {
		in[i] = (float)img[i];
	}
	rt_forward(ctx);
	const float *o = rt_output_buffer(ctx, 0);

	for (int n = 0; n < WAND_MODEL_CLASSES; n++) {
		out->prob[n] = o[n];
		if (o[n] > o[best]) {
			best = n;
		}
	}
	k_mutex_unlock(&rt_lock);
	out->class_idx = best;
	return best;
}

uint32_t wand_cnn_macs(void)
{
	return (uint32_t)WAND_MODEL_CONV_CH * WAND_MODEL_CONV_OUT_H * WAND_MODEL_CONV_OUT_W *
		       WAND_MODEL_CONV_K * WAND_MODEL_CONV_K +
	       (uint32_t)WAND_MODEL_FEATURES * WAND_MODEL_CLASSES;
}

const char *wand_cnn_label(int idx)
{
	return (idx < 0 || idx >= WAND_MODEL_CLASSES) ? "?" : wand_model_labels[idx];
}
