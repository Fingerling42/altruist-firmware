#include "noise_meter.h"

#include <Arduino.h>
#include <driver/i2s_std.h>
#if __has_include(<freertos/FreeRTOS.h>)
#include <freertos/FreeRTOS.h>
#endif
#ifndef pdMS_TO_TICKS
#define pdMS_TO_TICKS(ms) (ms)
#endif

#include "../../../defines.h"  // I2S_PIN_*
#include "noise_levels.h"

static i2s_chan_handle_t s_rx = nullptr;
static bool s_enabled = false;
static uint32_t s_startup_chunks = 0;
static NoiseLevelMeter s_meter;
static NoiseMeterProbe s_probe;
static int32_t s_frames[NOISE_METER_CHUNK_SAMPLES];

static const uint32_t kChunkBytes = NOISE_METER_CHUNK_SAMPLES * sizeof(int32_t);
// Three chunk durations: DMA and scheduling slack, never an unbounded wait.
static const uint32_t kChunkTimeoutMs =
	3u * ((NOISE_METER_CHUNK_SAMPLES * 1000u + NOISE_METER_SAMPLE_RATE - 1u) / NOISE_METER_SAMPLE_RATE);

static void fail(const char *result, int error) {
	s_probe.result = result;
	s_probe.error = error;
	s_probe.hasSignal = false;
}

static bool ensureChannel() {
	if (!s_rx) {
		i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
		chan.dma_desc_num = 4;
		chan.dma_frame_num = 512;
		int err = i2s_new_channel(&chan, nullptr, &s_rx);
		if (err != ESP_OK) {
			s_rx = nullptr;
			fail("init_failed", err);
			return false;
		}
		i2s_std_config_t std_cfg = {
			.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(NOISE_METER_SAMPLE_RATE),
			.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
			.gpio_cfg = {
				.mclk = I2S_GPIO_UNUSED,
				.bclk = (gpio_num_t)I2S_PIN_BCLK,
				.ws = (gpio_num_t)I2S_PIN_WS,
				.dout = I2S_GPIO_UNUSED,
				.din = (gpio_num_t)I2S_PIN_DIN,
				.invert_flags = {false, false, false},
			},
		};
		std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
		err = i2s_channel_init_std_mode(s_rx, &std_cfg);
		if (err != ESP_OK) {
			i2s_del_channel(s_rx);
			s_rx = nullptr;
			fail("init_failed", err);
			return false;
		}
	}
	if (!s_enabled) {
		const int err = i2s_channel_enable(s_rx);
		if (err != ESP_OK) {
			s_probe.bytes = 0;
			fail("read_failed", err);
			return false;
		}
		s_enabled = true;
		s_startup_chunks = NOISE_METER_STARTUP_CHUNKS;
		s_meter.reset();
	}
	return true;
}

// One chunk into s_frames. measure=false settles the filter only.
static bool readChunk(bool measure, bool *signal) {
	size_t got = 0;
	const int err = i2s_channel_read(s_rx, s_frames, kChunkBytes, &got, pdMS_TO_TICKS(kChunkTimeoutMs));
	s_probe.bytes = got;
	if (err != ESP_OK) {
		// A failed read can mean the channel stopped; re-enable on the next reading.
		i2s_channel_disable(s_rx);
		s_enabled = false;
		fail("read_failed", err);
		return false;
	}
	if (got != kChunkBytes) {
		fail("short_read", 0);
		return false;
	}
	if (signal && !noiseMeterFramesCarrySignal(s_frames, NOISE_METER_CHUNK_SAMPLES)) *signal = false;
	for (size_t i = 0; i < NOISE_METER_CHUNK_SAMPLES; ++i) {
		// The A-filter's slowest poles (20.6 Hz) decay in about 8 ms; seed the Fast
		// detector from the second half of each settling chunk only.
		if (!measure && i == NOISE_METER_CHUNK_SAMPLES / 2) s_meter.restartSeed();
		s_meter.push((float)(s_frames[i] >> 8) * (1.0f / 8388608.0f), measure);
	}
	return true;
}

bool noiseMeterRead(NoiseReading *out) {
	s_probe.attempts++;
	if (!ensureChannel()) return false;

	// Start-up chunks after the clock starts, then one chunk to settle the filter after
	// the gap since the previous reading (the DMA ring has wrapped in between).
	const uint32_t settle = s_startup_chunks ? s_startup_chunks : 1u;
	for (uint32_t i = 0; i < settle; ++i)
		if (!readChunk(false, nullptr)) return false;
	s_startup_chunks = 0;

	bool signal = true;
	s_meter.beginBlock();
	for (uint32_t i = 0; i < NOISE_METER_MEASURE_CHUNKS; ++i)
		if (!readChunk(true, &signal)) return false;

	s_probe.transfers++;
	s_probe.error = 0;
	if (!signal) {
		s_probe.result = "no_activity";
		s_probe.hasSignal = false;
		return false;
	}
	const float laeq = s_meter.laeq(), lafmax = s_meter.lafmax();
	if (!isfinite(laeq) || !isfinite(lafmax)) {
		s_probe.result = "no_activity";
		s_probe.hasSignal = false;
		return false;
	}
	s_probe.activity++;
	s_probe.result = "activity";
	s_probe.hasSignal = true;
	s_probe.lastActivity = millis();
	out->laeq = laeq;
	out->lafmax = lafmax;
	return true;
}

const NoiseMeterProbe &noiseMeterProbe() { return s_probe; }
