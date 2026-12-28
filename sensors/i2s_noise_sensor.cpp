#include "i2s_noise_sensor.h"
#include "../utils.h"
#include "drivers/noise_meter/noise_meter.h"
#include <math.h>
#include "../intl.h"
#include "sensor_names.h"

#define NOISE_READ_TIMEOUT 100

I2SNoiseSensor::I2SNoiseSensor(unsigned long sending_timeout)
    : Sensor(sending_timeout) {
    timeout = NOISE_READ_TIMEOUT;
    sensor_name = I2S_NOISE_SENSOR_NAME;
#if defined(ALTRUIST_BUILD_DEBUG)
    debugNoise = &debugNoiseState;
#endif
}

bool I2SNoiseSensor::readBlock(float &db_mean) {
    NoiseReading reading{};
    bool ok = noiseMeterRead(&reading);
#if defined(ALTRUIST_BUILD_DEBUG)
    const auto &probe = noiseMeterProbe();
    const uint64_t now = debugNowMs();
    const bool active = probe.error == 0 && strcmp(probe.result, "activity") == 0;
    ok = ok && active;
    if (debugPrepared && !ok) {
        const char *reason = "i2s_read_failed";
        if (!debugFetching || strcmp(probe.result, "init_failed") == 0) reason = "i2s_init_failed";
        else if (strcmp(probe.result, "short_read") == 0) reason = "i2s_short_read";
        else if (strcmp(probe.result, "no_activity") == 0) reason = "i2s_no_activity";
        else if (active) reason = "invalid_numeric";
        debugTelemetry.complete(now, 1, 1, reason);
    }
#endif
    if (is_SDS_running || !ok) return false;
    db_mean = reading.laeq;
    // 0..255 dB in the published integers; levels outside that are not a measurement.
    if (reading.lafmax < 0.0f || reading.lafmax >= 256.0f || db_mean < 0.0f || db_mean >= 256.0f) return false;
    const uint8_t block_max = (uint8_t)lroundf(reading.lafmax);
    if (block_max > last_value_DBMETER_max)
        last_value_DBMETER_max = block_max;
    // Levels add as energy: the interval average is 10·log10 of the mean of 10^(L/10).
    last_value_DBMETER_energy += pow(10.0, db_mean / 10.0);
    last_value_DBMETER_count++;
    last_value_DBMETER_mean = (float)(10.0 * log10(last_value_DBMETER_energy / last_value_DBMETER_count));
#if defined(ALTRUIST_BUILD_DEBUG)
    if (debugPrepared) {
        // One completed block advances both running aggregates, independently
        // of the UART publication interval and the 300 s rate windows.
        debugNoise->successfulBlock(now, static_cast<uint8_t>(db_mean));
        debugTelemetry.complete(now, 1, 0);
        debugMetrics[0].update((uint8_t)last_value_DBMETER_mean, now);
        debugMetrics[1].update(last_value_DBMETER_max, now);
    }
#endif
    return true;
}

bool I2SNoiseSensor::begin() {
    float db_mean = 0;
    const bool ok = readBlock(db_mean);
    last_send_time = millis();
    debug_outln_info(F("I2S Noise Sensor started with fetch interval (sec): "), String(sending_timeout/1000));
    if (!ok) {
        logSupportEvent(DEBUG_ERROR, F("sensor"), F("i2s_init_failed"));
    }
    // Stay in activeSensors so a failed first read can recover (#195).
    return true;
}

void I2SNoiseSensor::_fetch(JsonDocument &data) {
	debug_outln_verbose(FPSTR(DBG_TXT_START_READING), sensor_name);
	if (is_SDS_running) {
		debug_outln_verbose(F("Don't measure noise: SDS is running"));
        return;
	}

    float db_mean = 0;
	if (!readBlock(db_mean)) {
		debug_outln_verbose(F("I2S noise: acquisition failed, keep last values"));
		return;
	}

    uint8_t last_value_DBMETER_mean_round = (uint8_t)lroundf(last_value_DBMETER_mean);
    addValueToJSON(data, F("noiseMax"), last_value_DBMETER_max, INTL_NOISE_MAX, F("dBA"));
    addValueToJSON(data, F("noiseAvg"), last_value_DBMETER_mean_round, INTL_NOISE_MEAN, F("dBA"));

    debug_outln_verbose(F("Noise energy sum: "), String(last_value_DBMETER_energy));
    debug_outln_verbose(F("Noise count: "), String(last_value_DBMETER_count));
    debug_outln_verbose(F("I2S noise: "), String(db_mean));
    debug_outln_verbose(F("I2S noiseMax: "), String(last_value_DBMETER_max));
    debug_outln_verbose(F("I2S noiseAvg: "), String(last_value_DBMETER_mean));
	debug_outln_verbose(FPSTR(DBG_TXT_END_READING), sensor_name);
    if (msSince(last_send_time) > sending_timeout) {
        debug_outln_verbose(FPSTR(DBG_TXT_SEP));
        debug_outln_verbose(F("I2S noise: "), String(db_mean));
        debug_outln_verbose(F("I2S noiseMax: "), String(last_value_DBMETER_max));
        debug_outln_verbose(F("I2S noiseAvg: "), String(last_value_DBMETER_mean));

        debug_outln_verbose(F("\r\nJSON memory usage: "), String(data.memoryUsage()));
        last_send_time = millis();
        reset_values();
        debug_outln_verbose(F("Reset noise values"));
    }
}

void I2SNoiseSensor::reset_values() {
    last_value_DBMETER_max = 0;
    last_value_DBMETER_mean = 0.0;
    last_value_DBMETER_count = 0;
    last_value_DBMETER_energy = 0.0;
}
