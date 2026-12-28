#pragma once
// Urban noise meter: ICS-43434 on I2S (standard Philips format, left slot, 32-bit frames
// carrying 24-bit samples), read with the ESP-IDF i2s_std driver. One reading is
// NOISE_METER_MEASURE_CHUNKS chunks of NOISE_METER_CHUNK_SAMPLES samples after one
// settling chunk, about 128 ms of blocking read.

#include <stddef.h>
#include <stdint.h>

#define NOISE_METER_CHUNK_SAMPLES 2048u
#define NOISE_METER_MEASURE_CHUNKS 2u
#define NOISE_METER_STARTUP_CHUNKS 3u  // ICS-43434 start-up (~85 ms) after the clock starts

struct NoiseReading {
	float laeq;    // A-weighted equivalent level over the reading, dB
	float lafmax;  // highest A-weighted "Fast" level within the reading, dB
};

struct NoiseMeterProbe {
	uint32_t attempts = 0;      // noiseMeterRead() calls
	uint32_t transfers = 0;     // readings with every chunk read in full
	uint32_t activity = 0;      // readings that carried a usable signal
	int error = 0;              // last ESP-IDF error, 0 when the last read was clean
	size_t bytes = 0;           // bytes returned by the last chunk read
	bool hasSignal = false;     // last reading carried a usable signal
	uint64_t lastActivity = 0;  // millis() of the last usable reading
	const char *result = "";    // init_failed, read_failed, short_read, no_activity, activity
};

// Reads one reading. False on any I2S failure or when the samples carry no signal
// (all equal, or stuck at the rails); out is then left untouched.
bool noiseMeterRead(NoiseReading *out);
const NoiseMeterProbe &noiseMeterProbe();

