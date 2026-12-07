/*
 * Shake detector (hardware independent, no RTOS).
 *
 * A sample is "strong" when the magnitude of the measured acceleration
 * differs from 1 g by more than dev_ms2. A shake starts when at least
 * count strong samples are seen within the last window samples, and ends
 * after quiet consecutive samples that are not strong.
 */
#ifndef SHAKE_H_
#define SHAKE_H_

#include <stdbool.h>
#include <stdint.h>

#define SHAKE_MAX_WINDOW 64

enum shake_event {
	SHAKE_NONE = 0,
	SHAKE_START,
	SHAKE_END,
};

struct shake_cfg {
	float dev_ms2;     /**< | |a| - g | threshold [m/s^2] */
	uint8_t window;    /**< samples (<= SHAKE_MAX_WINDOW) */
	uint8_t count;     /**< strong samples within window to start */
	uint8_t quiet;     /**< consecutive calm samples to end */
};

struct shake_det {
	struct shake_cfg cfg;
	uint8_t hist[SHAKE_MAX_WINDOW];
	uint8_t pos;
	uint8_t strong;   /**< strong samples in hist */
	uint8_t calm;
	bool active;
	float peak;       /**< largest deviation of the current/last shake */
};

void shake_init(struct shake_det *d, const struct shake_cfg *cfg);
enum shake_event shake_update(struct shake_det *d, float ax, float ay, float az);

#endif /* SHAKE_H_ */
