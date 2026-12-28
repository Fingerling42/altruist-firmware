#pragma once
// A-weighted sound level from a digital MEMS microphone, written for Altruist Urban
// (TDK InvenSense ICS-43434) from the microphone datasheet and IEC 61672-1:
//  - samples are full-scale normalised (±1.0 = digital full scale);
//  - ICS-43434 sensitivity: a 94 dB SPL 1 kHz tone reads −26 dBFS, where 0 dBFS is a
//    full-scale sine (mean square 0.5), so L = 10·log10(mean square) + 3.01 + 26 + 94;
//  - A-weighting: kAWeightingSos (tools/gen_a_weighting.py), "Fast" time weighting 125 ms.
// Pure C++ so tests/noise_meter can run it on the host.

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "a_weighting.h"

#define NOISE_METER_MIC_SENSITIVITY_DBFS (-26.0f)
#define NOISE_METER_REFERENCE_SPL_DB 94.0f
#define NOISE_METER_FAST_TAU_S 0.125f

struct NoiseLevelMeter {
	float state[3][2] = {};
	float fast = 0.0f;
	double block_energy = 0.0;
	uint32_t block_samples = 0;
	float block_fast_max = 0.0f;
	double settle_energy = 0.0;
	uint32_t settle_samples = 0;

	static float toDb(double mean_square) {
		if (!(mean_square > 0.0)) return 0.0f;
		return (float)(10.0 * log10(mean_square)) + 3.0103f - NOISE_METER_MIC_SENSITIVITY_DBFS +
		       NOISE_METER_REFERENCE_SPL_DB;
	}

	void reset() { *this = NoiseLevelMeter(); }

	// Settling samples pushed after this seed the Fast detector at beginBlock(); call it
	// once the filter has settled, so the start-up or pause transient is left out.
	void restartSeed() {
		settle_energy = 0.0;
		settle_samples = 0;
	}

	// Starts a measured block. The Fast detector starts from the mean square of the
	// settling samples, so a short block after a pause does not read low.
	void beginBlock() {
		if (settle_samples) fast = (float)(settle_energy / settle_samples);
		settle_energy = 0.0;
		settle_samples = 0;
		block_energy = 0.0;
		block_samples = 0;
		block_fast_max = 0.0f;
	}

	// Filters one sample; with measure=false it only settles the filter and the detector.
	void push(float x, bool measure) {
		for (int s = 0; s < 3; ++s) {
			const float *c = kAWeightingSos[s];
			const float y = c[0] * x + state[s][0];
			state[s][0] = c[1] * x - c[3] * y + state[s][1];
			state[s][1] = c[2] * x - c[4] * y;
			x = y;
		}
		const float sq = x * x;
		static const float alpha = 1.0f - expf(-1.0f / ((float)NOISE_METER_SAMPLE_RATE * NOISE_METER_FAST_TAU_S));
		fast += alpha * (sq - fast);
		if (!measure) {
			settle_energy += sq;
			settle_samples++;
			return;
		}
		block_energy += sq;
		block_samples++;
		if (fast > block_fast_max) block_fast_max = fast;
	}

	float laeq() const { return block_samples ? toDb(block_energy / block_samples) : 0.0f; }
	float lafmax() const { return toDb(block_fast_max); }
};

// Raw 32-bit I2S frames (24-bit sample in the upper bits) carry a signal: not all equal,
// and not stuck at the rails, as with a missing or failed microphone.
inline bool noiseMeterFramesCarrySignal(const int32_t *frames, size_t count) {
	if (!count) return false;
	int32_t lo = frames[0], hi = frames[0];
	size_t at_rail = 0;
	for (size_t i = 0; i < count; ++i) {
		const int32_t v = frames[i] >> 8;  // 24-bit sample in the upper bits of the frame
		if (frames[i] < lo) lo = frames[i];
		if (frames[i] > hi) hi = frames[i];
		if (v >= 0x7FFFFE || v <= -0x7FFFFF) at_rail++;
	}
	return (hi >> 8) != (lo >> 8) && at_rail * 100u < count;
}
