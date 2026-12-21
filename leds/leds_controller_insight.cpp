#ifdef ALTRUIST_INSIGHT

#include "leds_controller_insight.h"
#include <math.h>
#include <string.h>
#include "../utils.h"
#include "../config_manager/config_helpers.h"
#include "../defines.h"

/** User 100% in settings is this actual PWM cap. Urban is unchanged. */
static constexpr unsigned kInsightLedMaxPercent = 10;
/** Alert breath: fraction of full RGB. Keep near Always on (10% PWM) — 0.55 read as a lamp. */
static constexpr float kAlertRgbFloor = 0.06f;
static constexpr float kAlertRgbPeak = 0.16f;

static uint32_t scaleColor(uint32_t color, uint8_t percent) {
    if (percent >= 100) return color;
    uint8_t r = (color >> 16) & 0xFF;
    uint8_t g = (color >> 8) & 0xFF;
    uint8_t b = color & 0xFF;
    r = (uint8_t)((r * percent) / 100);
    g = (uint8_t)((g * percent) / 100);
    b = (uint8_t)((b * percent) / 100);
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

static uint32_t scaleColorF(uint32_t color, float mul) {
    if (mul <= 0.f) return 0;
    if (mul >= 1.f) return color;
    uint8_t r = (color >> 16) & 0xFF;
    uint8_t g = (color >> 8) & 0xFF;
    uint8_t b = color & 0xFF;
    uint16_t r2 = (uint16_t)((float)r * mul + 0.5f);
    uint16_t g2 = (uint16_t)((float)g * mul + 0.5f);
    uint16_t b2 = (uint16_t)((float)b * mul + 0.5f);
    if (r2 > 255) r2 = 255;
    if (g2 > 255) g2 = 255;
    if (b2 > 255) b2 = 255;
    // Keep G/R so amber/brown does not collapse to red at low PWM (WS2812 green falls off first).
    if (r > 0 && g > 0 && r2 > 0) {
        const uint16_t g_keep = (uint16_t)((r2 * (uint16_t)g + (uint16_t)(r / 2)) / r);
        if (g2 < g_keep) {
            g2 = g_keep > 255 ? 255 : g_keep;
        }
    }
    // Keep B/R so purple does not collapse to red (WS2812 blue is weakest).
    if (r > 0 && b > 0 && r2 > 0) {
        const uint16_t b_keep = (uint16_t)((r2 * (uint16_t)b + (uint16_t)(r / 2)) / r);
        if (b2 < b_keep) {
            b2 = b_keep > 255 ? 255 : b_keep;
        }
    }
    return ((uint32_t)r2 << 16) | ((uint32_t)g2 << 8) | (uint32_t)b2;
}

/** Whole-strip PM glow vs CO2 breath when both alerts are on. */
static constexpr unsigned long kAlertDualSlotMs = 30000UL;


void LedControllerInsight::init() {
    if (LED_PIN == -1) {
        debug_outln_info(F("Will not setup leds on pin "), LED_PIN);
        return;
    }
    pixels.begin();
    pixels.clear();
    pixels.show();
    strip_idle = true;
    debug_outln_info(F("Setup leds on pin "), LED_PIN);
    last_refresh_time = millis() - REFRESH_INTERVAL;
}

void LedControllerInsight::scheduleNextLedRefresh(unsigned long delay_ms) {
    if (delay_ms < 500UL) {
        delay_ms = 500UL;
    }
    if (delay_ms > REFRESH_INTERVAL - 2000UL) {
        delay_ms = REFRESH_INTERVAL - 2000UL;
    }
    const unsigned long now = millis();
    last_refresh_time = now + delay_ms - REFRESH_INTERVAL - 1UL;
}

void LedControllerInsight::_clearStripIdle() {
    if (strip_idle) {
        return;
    }
    pixels.clear();
    pixels.show();
    strip_idle = true;
}

bool LedControllerInsight::wantsHighRateLedTicks() const {
    if (sleep_mode || loading_lights || cfg::leds_mode != LEDS_MODE_ALERTS) {
        return false;
    }
    // Fade-out needs 100 ms ticks too — otherwise a pulse freezes after CO2 drops.
    return alert_pm_shown > 0.05f || alert_co2_shown > 0.05f;
}

void LedControllerInsight::_fadeLoadingBar(float from, float to) {
    _applyAlertBrightness();
    const uint32_t color = pixels.Color(255, 240, 224);
    constexpr unsigned kSteps = 16;
    constexpr unsigned kStepMs = 80;
    for (unsigned i = 0; i <= kSteps; i++) {
        const float t = (float)i / (float)kSteps;
        const float s = 0.5f - 0.5f * cosf(3.14159265f * t);
        const float env = from + (to - from) * s;
        if (env <= 0.02f) {
            pixels.clear();
        } else {
            _setAllPixels(scaleColorF(color, kAlertRgbPeak * 0.44f * env));
        }
        pixels.show();
        delay(kStepMs);
        yield();
    }
}

void LedControllerInsight::setLoadingLights(bool on) {
    if (LED_PIN == -1) {
        return;
    }
    if (on) {
        if (sleep_mode || cfg::leds_mode == LEDS_MODE_OFF) {
            return;
        }
        if (loading_lights) {
            return;
        }
        loading_lights = true;
        _fadeLoadingBar(0.f, 1.f);
        strip_idle = false;
        return;
    }
    if (!loading_lights) {
        return;
    }
    _fadeLoadingBar(1.f, 0.f);
    loading_lights = false;
    strip_idle = true;
}

void LedControllerInsight::process() {
    if (LED_PIN == -1) {
        return;
    }
    if (loading_lights) {
        return;
    }
    if (sleep_mode || cfg::leds_mode == LEDS_MODE_OFF) {
        alert_mode_seen = 255;
        _resetAlertRuntime();
        _clearStripIdle();
        return;
    }

    if (cfg::leds_mode == LEDS_MODE_ALERTS) {
        _processAlerts();
        return;
    }

    if (alert_mode_seen == LEDS_MODE_ALERTS) {
        _resetAlertRuntime();
    }
    if (alert_mode_seen != (uint8_t)cfg::leds_mode) {
        last_refresh_time = 0;
        skip_segment_pulse = true;
    }
    alert_mode_seen = (uint8_t)cfg::leds_mode;

    if (!cfg::leds_on) {
        _clearStripIdle();
        return;
    }

    // Always-on rainbow: night schedule still turns the strip off.
    if (_isNightTime()) {
        _clearStripIdle();
        return;
    }

    strip_idle = false;
    
    if (msSince(last_refresh_time) > REFRESH_INTERVAL) {
        static unsigned long mutex_diag_window_start_ms = 0;
        static unsigned long mutex_diag_last_warn_ms = 0;
        static uint32_t mutex_diag_fails_in_window = 0;
        static uint32_t mutex_diag_success_in_window = 0;
        static uint32_t mutex_diag_fail_streak = 0;
        static unsigned long last_forced_on_ms = 0;
        const unsigned long mutex_diag_window_ms = 10000UL;       // 10s summary window
        const unsigned long mutex_diag_warn_cooldown_ms = 5000UL; // throttle detailed warnings
        const unsigned long led_force_on_after_ms = 5UL * 60UL * 1000UL;   // 5 min without successful update
        const unsigned long led_force_on_cooldown_ms = 60UL * 1000UL;      // max one forced fallback per 60s

        // Calculate brightness:
        // 1. Scale user setting to kInsightLedMaxPercent (100% user = 10% actual)
        // 2. Apply time-based dimming as a percentage of that
        uint8_t scaled_brightness = (uint8_t)((cfg::leds_brightness * kInsightLedMaxPercent) / 100);
        if (scaled_brightness > 100) scaled_brightness = 100;
        uint8_t time_percent = _calculateTimeBrightness(); // 0-100 percent
        uint8_t final_brightness = (scaled_brightness * 255 / 100); // Convert to 0-255
        final_brightness = (final_brightness * time_percent) / 100;  // Apply time dimming
        if (final_brightness > 255) final_brightness = 255;
        pixels.setBrightness(final_brightness);
        
        // Calculate percentage for logging
        float brightness_percent = (final_brightness * 100.0f) / 255.0f;
        debug_outln_verbose(F("LED brightness: user_setting="), String(cfg::leds_brightness) + F("% -> scaled=") + 
                        String(scaled_brightness) + F("% -> time=") + String(time_percent) + F("% -> final=") + String(brightness_percent, 1) + F("%"));
        
        // Acquire mutex while reading sensors_data to prevent race conditions
        // If we can't get it (display is updating), skip this cycle - try again next time
        if (!xSemaphoreTake(mutex, pdMS_TO_TICKS(100))) {
            const unsigned long now_ms = millis();
            if (mutex_diag_window_start_ms == 0) {
                mutex_diag_window_start_ms = now_ms;
            }
            mutex_diag_fails_in_window++;
            mutex_diag_fail_streak++;

            // Immediate warning for long fail streaks, throttled.
            if (mutex_diag_fail_streak >= 20 &&
                (now_ms - mutex_diag_last_warn_ms) > mutex_diag_warn_cooldown_ms) {
                mutex_diag_last_warn_ms = now_ms;
                debug_outln_info(F("[LED][WARN] mutex busy streak"),
                    String(mutex_diag_fail_streak) + F(" (100ms timeout each)"));
            }

            // Periodic summary to correlate with "LEDs stuck OFF" reports.
            if ((now_ms - mutex_diag_window_start_ms) >= mutex_diag_window_ms) {
                debug_outln_verbose(F("[LED][DIAG] mutex window"),
                    String(mutex_diag_window_ms / 1000) + F("s fails=") + String(mutex_diag_fails_in_window) +
                    F(" ok=") + String(mutex_diag_success_in_window) +
                    F(" streak=") + String(mutex_diag_fail_streak));
                mutex_diag_window_start_ms = now_ms;
                mutex_diag_fails_in_window = 0;
                mutex_diag_success_in_window = 0;
            }

            // Daytime safety fallback:
            // If we cannot update LEDs for a long time,
            // force a neutral ON state without touching shared sensor data.
            // This prevents "stuck OFF after night" behavior.
            if (final_brightness > 0 &&
                mutex_diag_fail_streak >= 30 &&
                msSince(last_refresh_time) > led_force_on_after_ms &&
                msSince(last_forced_on_ms) > led_force_on_cooldown_ms) {
                pixels.setBrightness(final_brightness);
                _setAllPixels(pixels.Color(255, 255, 255));
                pixels.show();
                last_forced_on_ms = now_ms;
                debug_outln_info(F("[LED][FALLBACK] Forced neutral ON"),
                    String(F("mutex busy, age_ms=")) + String(msSince(last_refresh_time)) +
                    String(F(", fail_streak=")) + String(mutex_diag_fail_streak));
            }
            // Couldn't get mutex, skip LED update this cycle (don't flash white)
            return;
        }

        // Successful lock acquisition: update diagnostics.
        const unsigned long now_ms = millis();
        if (mutex_diag_window_start_ms == 0) {
            mutex_diag_window_start_ms = now_ms;
        }
        mutex_diag_success_in_window++;
        mutex_diag_fail_streak = 0;
        if ((now_ms - mutex_diag_window_start_ms) >= mutex_diag_window_ms) {
            debug_outln_verbose(F("[LED][DIAG] mutex window"),
                String(mutex_diag_window_ms / 1000) + F("s fails=") + String(mutex_diag_fails_in_window) +
                F(" ok=") + String(mutex_diag_success_in_window) +
                F(" streak=") + String(mutex_diag_fail_streak));
            mutex_diag_window_start_ms = now_ms;
            mutex_diag_fails_in_window = 0;
            mutex_diag_success_in_window = 0;
        }
        
        // Build target colors in the same reading order as the main screen:
        // Noise(avg,max) -> PM(pm10,pm2.5) -> CO2 -> Temp(U/I) -> Hum(U/I) -> Pressure(U/I)
        uint32_t white = pixels.Color(255, 255, 255);
        uint32_t urban_temp_color = white;
        uint32_t insight_temp_color = white;
        uint32_t urban_humidity_color = white;
        uint32_t insight_humidity_color = white;
        uint32_t co2_color = white;
        uint32_t noise_avg_color = white;
        uint32_t noise_max_color = white;
        uint32_t pm10_color = white;
        uint32_t pm25_color = white;
        uint32_t urban_pressure_color = white;
        uint32_t insight_pressure_color = white;

        enum class urban_link_state_t : uint8_t { FRESH, STALE, OFFLINE };
        urban_link_state_t urban_link_state = urban_link_state_t::FRESH;
        if (!cfg::standalone) {
        // Apply the same TTL semantics as the main screen (with stale debounce).
        // UX requirement: show WHITE only when Urban is OFFLINE (not just stale).
        {
            static uint8_t urban_led_stale_confirm = 0;
            static uint32_t urban_led_tracked_last_ok_ms = 0xFFFFFFFFu;

            uint32_t last_ok_ms = 0;
            if (sensors_data.containsKey("service_data")) {
                JsonObjectConst service = sensors_data["service_data"].as<JsonObjectConst>();
                if (!service.isNull() && service.containsKey("urban_last_ok_ms")) {
                    last_ok_ms = service["urban_last_ok_ms"].as<uint32_t>();
                }
            }
            if (last_ok_ms != urban_led_tracked_last_ok_ms) {
                urban_led_stale_confirm = 0;
                urban_led_tracked_last_ok_ms = last_ok_ms;
            }

            const uint32_t now_ms = (uint32_t)millis();
            if (last_ok_ms != 0 && last_ok_ms <= now_ms) {
                const uint32_t age_ms = (uint32_t)(now_ms - last_ok_ms);
                if (age_ms > URBAN_OFFLINE_AFTER_MS) {
                    urban_led_stale_confirm = 0;
                    urban_link_state = urban_link_state_t::OFFLINE;
                } else if (age_ms > URBAN_STALE_AFTER_MS) {
                    if (urban_led_stale_confirm < URBAN_STALE_CONFIRMATIONS_REQUIRED) {
                        urban_led_stale_confirm++;
                    }
                    urban_link_state =
                        (urban_led_stale_confirm < URBAN_STALE_CONFIRMATIONS_REQUIRED)
                            ? urban_link_state_t::FRESH
                            : urban_link_state_t::STALE;
                } else {
                    urban_led_stale_confirm = 0;
                    urban_link_state = urban_link_state_t::FRESH;
                }
            } else if (last_ok_ms > now_ms) {
                // Invalid timestamp; don't force "disconnected" instantly.
                urban_link_state = urban_link_state_t::FRESH;
            }
        }

        const bool allow_urban_values = (urban_link_state != urban_link_state_t::OFFLINE);
        if (allow_urban_values && sensors_data.containsKey(ATRUIST_URBAN_SENSOR)) {
            if (sensors_data[ATRUIST_URBAN_SENSOR].containsKey("SDS_P1")) {
                pm10_color = _getColorByThresholds(
                    sensors_data[ATRUIST_URBAN_SENSOR]["SDS_P1"]["value"].as<float>(),
                    SensorConfigs::pm10_thresholds,
                    SensorConfigs::pm_colors,
                    5
                );
            }
            if (sensors_data[ATRUIST_URBAN_SENSOR].containsKey("SDS_P2")) {
                pm25_color = _getColorByThresholds(
                    sensors_data[ATRUIST_URBAN_SENSOR]["SDS_P2"]["value"].as<float>(),
                    SensorConfigs::pm25_thresholds,
                    SensorConfigs::pm_colors,
                    5
                );
            }
            
            // Noise is split to match main screen: avg first, then max.
            if (sensors_data[ATRUIST_URBAN_SENSOR].containsKey("PCBA_noiseAvg")) {
                noise_avg_color = _getNoiseColor(sensors_data[ATRUIST_URBAN_SENSOR]["PCBA_noiseAvg"]["value"].as<float>());
                debug_outln_verbose(F("Set Noise AVG color "), getColorName(noise_avg_color));
            }
            if (sensors_data[ATRUIST_URBAN_SENSOR].containsKey("PCBA_noiseMax")) {
                noise_max_color = _getNoiseColor(sensors_data[ATRUIST_URBAN_SENSOR]["PCBA_noiseMax"]["value"].as<float>());
                debug_outln_verbose(F("Set Noise MAX color "), getColorName(noise_max_color));
            }
            if (sensors_data[ATRUIST_URBAN_SENSOR].containsKey("BME280_temperature")) {
                urban_temp_color = _getTempColor(sensors_data[ATRUIST_URBAN_SENSOR]["BME280_temperature"]["value"].as<float>());
                debug_outln_verbose(F("Set U Temp color "), getColorName(urban_temp_color));
            }
            if (sensors_data[ATRUIST_URBAN_SENSOR].containsKey("BME280_humidity")) {
                urban_humidity_color = _getHumidityColor(sensors_data[ATRUIST_URBAN_SENSOR]["BME280_humidity"]["value"].as<float>());
                debug_outln_verbose(F("Set U Humidity color "), getColorName(urban_humidity_color));
            }
            if (sensors_data[ATRUIST_URBAN_SENSOR].containsKey("BME280_pressure")) {
                urban_pressure_color = _getPressureColor(sensors_data[ATRUIST_URBAN_SENSOR]["BME280_pressure"]["value"].as<float>() * 0.0075);
                debug_outln_verbose(F("Set U Pressure color "), getColorName(urban_pressure_color));
            }
        }
        }
        if (sensors_data.containsKey("BME680")) {
            insight_temp_color = _getTempColor(sensors_data["BME680"]["temperature"]["value"].as<float>());
            debug_outln_verbose(F("Set Temp color "), getColorName(insight_temp_color));
            insight_humidity_color = _getHumidityColor(sensors_data["BME680"]["humidity"]["value"].as<float>());
            debug_outln_verbose(F("Set Humidity color "), getColorName(insight_humidity_color));
            insight_pressure_color = _getPressureColor(sensors_data["BME680"]["pressure"]["value"].as<float>() * 0.0075);
            debug_outln_verbose(F("Set Pressure color "), getColorName(insight_pressure_color));
        }
        
        if (sensors_data.containsKey("SCD4x")) {
            co2_color = _getCO2Color(sensors_data["SCD4x"]["co2"]["value"].as<float>());
            debug_outln_verbose(F("Set CO2 color "), getColorName(co2_color));
        }

        if (cfg::standalone) {
            // No Urban stream: reuse Insight + CO2 semantics so the bar is coherent (not long white runs).
            pm10_color = co2_color;
            pm25_color = co2_color;
            noise_avg_color = co2_color;
            noise_max_color = co2_color;
            urban_temp_color = insight_temp_color;
            urban_humidity_color = insight_humidity_color;
            urban_pressure_color = insight_pressure_color;
        }
        xSemaphoreGive(mutex);

        // If Urban link is stale (not offline), dim Urban-driven segments instead of turning them white.
        // White is reserved for OFFLINE only.
        if (urban_link_state == urban_link_state_t::STALE) {
            const uint8_t stale_dim_percent = 35;
            pm10_color = scaleColor(pm10_color, stale_dim_percent);
            pm25_color = scaleColor(pm25_color, stale_dim_percent);
            noise_avg_color = scaleColor(noise_avg_color, stale_dim_percent);
            noise_max_color = scaleColor(noise_max_color, stale_dim_percent);
            urban_temp_color = scaleColor(urban_temp_color, stale_dim_percent);
            urban_humidity_color = scaleColor(urban_humidity_color, stale_dim_percent);
            urban_pressure_color = scaleColor(urban_pressure_color, stale_dim_percent);
        }

        // Map metrics to physical LED ranges so the bar order is:
        // Noise -> PM -> CO2 -> Temp -> Hum -> Pressure
        const uint8_t seg_start[SEGMENT_COUNT] = {
            1,  // Noise avg (Urban)
            4,  // Noise max (Urban)
            7,  // PM10 (Urban)
            10, // PM2.5 (Urban)
            13, // CO2 (Insight)
            16, // Temp (Urban)
            17, // Temp (Insight)
            19, // Hum (Urban)
            20, // Hum (Insight)
            22, // Pressure (Urban)
            26  // Pressure (Insight)
        };
        const uint8_t seg_end[SEGMENT_COUNT] = {
            3,
            6,
            9,
            12,
            15,
            16,
            18,
            19,
            21,
            25,
            28
        };
        const uint32_t seg_color[SEGMENT_COUNT] = {
            noise_avg_color,
            noise_max_color,
            pm10_color,
            pm25_color,
            co2_color,
            urban_temp_color,
            insight_temp_color,
            urban_humidity_color,
            insight_humidity_color,
            urban_pressure_color,
            insight_pressure_color
        };

        const uint8_t pulse_percent = 40;  
        const uint16_t pulse_ms = 25;     
        bool has_changed_segments = false;
        bool changed_segments[SEGMENT_COUNT] = {false};

        for (uint8_t i = 0; i < SEGMENT_COUNT; i++) {
            bool changed = segment_initialized[i] && segment_last_color[i] != seg_color[i];
            changed_segments[i] = changed;
            if (changed) {
                has_changed_segments = true;
            }
            segment_last_color[i] = seg_color[i];
            segment_initialized[i] = true;
            uint32_t initial_color = changed ? scaleColor(seg_color[i], pulse_percent) : seg_color[i];
            _setPartColor(seg_start[i], seg_end[i], initial_color);
        }

        // Subtle one-shot dim pulse only for segments that changed color.
        // Skip after a mode switch — pulsing every segment looks like a blink.
        if (has_changed_segments && !skip_segment_pulse) {
            pixels.show();
            delay(pulse_ms);
            for (uint8_t i = 0; i < SEGMENT_COUNT; i++) {
                if (changed_segments[i]) {
                    _setPartColor(seg_start[i], seg_end[i], seg_color[i]);
                }
            }
        }
        skip_segment_pulse = false;
        pixels.show();
        last_refresh_time = millis();  // Only mark as refreshed after successful update
    }
}

void LedControllerInsight::setSleepMode(bool enabled) {
    sleep_mode = enabled;
    if (LED_PIN == -1) {
        return;
    }
    if (sleep_mode) {
        loading_lights = false;
        pixels.clear();
        pixels.show();
        strip_idle = true;
        alert_mode_seen = 255;
        _resetAlertRuntime();
    }
}

void LedControllerInsight::_resetAlertRuntime() {
    alert_co2_latched = false;
    alert_pm_latched = false;
    alert_co2_shown = 0.f;
    alert_pm_shown = 0.f;
    alert_co2_severity = 0.f;
    alert_pm_severity = 0.f;
    alert_co2_severity_target = 0.f;
    alert_pm_severity_target = 0.f;
    alert_dual = false;
    alert_dual_start_ms = 0;
    last_paint_dual_co2 = false;
    last_paint_pm_glow = -1.f;
    last_paint_co2_env = -1.f;
    last_paint_pm_sev = -1.f;
    last_paint_co2_sev = -1.f;
    alert_last_sample_ms = 0;
    alert_last_frame_ms = 0;
}

namespace {
constexpr float kAlertCo2OnPpm = 1000.f;
constexpr float kAlertCo2OffPpm = 990.f;
constexpr float kAlertCo2RedPpm = 2000.f;
constexpr float kAlertPm25On = 30.f;
constexpr float kAlertPm25Off = 25.f;
constexpr float kAlertPm25Red = 110.f;
constexpr float kAlertPm10On = 50.f;
constexpr float kAlertPm10Off = 40.f;
constexpr float kAlertPm10Red = 250.f;
constexpr unsigned long kAlertFrameMs = 100UL;
constexpr unsigned long kAlertSampleMs = 1000UL;
constexpr float kAlertSlewTauUpS = 6.5f;
constexpr float kAlertSlewTauDownS = 14.f;
constexpr float kAlertColorTauS = 7.f;
constexpr float kBreathePeriodMs = 4000.f;

float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

float severityFromRange(float value, float start, float red) {
    if (red <= start) return 0.f;
    return clampf((value - start) / (red - start), 0.f, 1.f);
}

float slewToward(float current, float target, float dt, float tau) {
    float k = 1.f - expf(-dt / tau);
    k = clampf(k, 0.f, 1.f);
    return current + (target - current) * k;
}

float fadeHueT(float shown) {
    // Hit yellow/blue early so the midpoint is not orange/magenta; then only dim.
    return clampf((1.f - shown) * 2.2f, 0.f, 1.f);
}

uint32_t mixRgb(uint32_t from, uint32_t toward, float t) {
    t = clampf(t, 0.f, 1.f);
    const uint8_t r0 = (from >> 16) & 0xFF;
    const uint8_t g0 = (from >> 8) & 0xFF;
    const uint8_t b0 = from & 0xFF;
    const uint8_t r1 = (toward >> 16) & 0xFF;
    const uint8_t g1 = (toward >> 8) & 0xFF;
    const uint8_t b1 = toward & 0xFF;
    const uint8_t r = (uint8_t)((float)r0 + ((float)r1 - (float)r0) * t + 0.5f);
    const uint8_t g = (uint8_t)((float)g0 + ((float)g1 - (float)g0) * t + 0.5f);
    const uint8_t b = (uint8_t)((float)b0 + ((float)b1 - (float)b0) * t + 0.5f);
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/** One inhale (38%) then a longer cosine exhale. phase 0..1 → 0..1..0. */
float breatheShape(float phase) {
    phase = clampf(phase, 0.f, 1.f);
    constexpr float kRise = 0.38f;
    if (phase < kRise) {
        const float t = phase / kRise;
        return 0.5f - 0.5f * cosf(3.14159265f * t);
    }
    const float t = (phase - kRise) / (1.f - kRise);
    return 0.5f + 0.5f * cosf(3.14159265f * t);
}
} // namespace

void LedControllerInsight::_applyAlertBrightness() {
    // Full PWM range: 10% setBrightness left too few steps, so the breath
    // either went red (floor 0.12) or looked static (floor 0.55).
    if (current_time_brightness != 255) {
        pixels.setBrightness(255);
        current_time_brightness = 255;
    }
}

uint32_t LedControllerInsight::_alertColorCo2(float severity) {
    const float s = clampf(severity, 0.f, 1.f);
    // Lilac → deep magenta-violet (gas). Extra blue so dim PWM does not go pink-red.
    const uint8_t r = (uint8_t)(150.f + 70.f * s + 0.5f);
    const uint8_t g = (uint8_t)(28.f * (1.f - s) + 0.5f);
    const uint8_t b = (uint8_t)(255.f - 110.f * s + 0.5f);
    return pixels.Color(r, g, b);
}

uint32_t LedControllerInsight::_alertColorPm(float severity) {
    const float s = clampf(severity, 0.f, 1.f);
    // Brick red-brown (dust). Keep some G so it is not traffic-light red.
    const uint8_t r = (uint8_t)(215.f + 30.f * s + 0.5f);
    const uint8_t g = (uint8_t)(42.f * (1.f - s) + 14.f + 0.5f);
    const uint8_t b = (uint8_t)(8.f * (1.f - s) + 0.5f);
    return pixels.Color(r, g, b);
}

void LedControllerInsight::_paintSolid(uint8_t from, uint8_t to_ex, uint32_t color, float envelope,
                                       bool fade_keep_hue) {
    if (from >= to_ex || from >= LED_COUNT) {
        return;
    }
    if (to_ex > LED_COUNT) {
        to_ex = LED_COUNT;
    }
    const float env = clampf(envelope, 0.f, 1.f);
    if (fade_keep_hue) {
        // Dim PWM washes hue on WS2812. Shrink the bar, keep the same color.
        const uint8_t count = (uint8_t)(to_ex - from);
        uint8_t lit = (uint8_t)((float)count * env + 0.5f);
        if (lit == 0) {
            return;
        }
        if (lit > count) {
            lit = count;
        }
        const uint8_t pad = (uint8_t)((count - lit) / 2);
        const uint32_t c = scaleColorF(color, kAlertRgbPeak);
        const uint8_t start = (uint8_t)(from + pad);
        const uint8_t stop = (uint8_t)(start + lit);
        for (uint8_t i = start; i < stop && i < to_ex; i++) {
            pixels.setPixelColor(i, c);
        }
        return;
    }
    const uint32_t c = scaleColorF(color, kAlertRgbPeak * 0.72f * env);
    for (uint8_t i = from; i < to_ex; i++) {
        pixels.setPixelColor(i, c);
    }
}

void LedControllerInsight::_paintBreathe(uint8_t from, uint8_t to_ex, uint32_t color,
                                        float envelope, unsigned long now) {
    if (from >= to_ex || from >= LED_COUNT) {
        return;
    }
    if (to_ex > LED_COUNT) {
        to_ex = LED_COUNT;
    }
    const float env = clampf(envelope, 0.f, 1.f);
    const float phase = fmodf((float)(now % (unsigned long)kBreathePeriodMs), kBreathePeriodMs) / kBreathePeriodMs;
    const float shape = breatheShape(phase);
    // Same cosine breath; map onto 9–28% of full RGB so it reads as a pulse
    // (10% setBrightness crushed that range).
    const float bri = env * (kAlertRgbFloor + (kAlertRgbPeak - kAlertRgbFloor) * shape);
    const uint32_t c = scaleColorF(color, bri);
    for (uint8_t i = from; i < to_ex; i++) {
        pixels.setPixelColor(i, c);
    }
}

void LedControllerInsight::_sampleAlerts() {
    if (!xSemaphoreTake(mutex, pdMS_TO_TICKS(20))) {
        return;
    }

    float co2 = -1.f;
    if (sensors_data.containsKey("SCD4x") && sensors_data["SCD4x"].containsKey("co2")) {
        co2 = sensors_data["SCD4x"]["co2"]["value"].as<float>();
    }

    bool urban_ok = false;
    float pm10 = -1.f;
    float pm25 = -1.f;
    if (!cfg::standalone) {
        uint32_t last_ok_ms = 0;
        if (sensors_data.containsKey("service_data")) {
            JsonObjectConst service = sensors_data["service_data"].as<JsonObjectConst>();
            if (!service.isNull() && service.containsKey("urban_last_ok_ms")) {
                last_ok_ms = service["urban_last_ok_ms"].as<uint32_t>();
            }
        }
        const uint32_t now_ms = (uint32_t)millis();
        if (last_ok_ms != 0 && last_ok_ms <= now_ms &&
            (uint32_t)(now_ms - last_ok_ms) <= URBAN_OFFLINE_AFTER_MS) {
            urban_ok = true;
        }
        if (urban_ok && sensors_data.containsKey(ATRUIST_URBAN_SENSOR)) {
            JsonObjectConst urban = sensors_data[ATRUIST_URBAN_SENSOR].as<JsonObjectConst>();
            if (!urban.isNull()) {
                if (urban.containsKey("SDS_P1")) {
                    pm10 = urban["SDS_P1"]["value"].as<float>();
                }
                if (urban.containsKey("SDS_P2")) {
                    pm25 = urban["SDS_P2"]["value"].as<float>();
                }
            }
        }
    }
    xSemaphoreGive(mutex);

    if (co2 >= 0.f) {
        if (!alert_co2_latched) {
            alert_co2_latched = (co2 >= kAlertCo2OnPpm);
        } else {
            alert_co2_latched = (co2 > kAlertCo2OffPpm);
        }
        if (alert_co2_latched) {
            alert_co2_severity_target =
                severityFromRange(co2, kAlertCo2OnPpm, kAlertCo2RedPpm);
        }
    } else {
        alert_co2_latched = false;
    }

    if (cfg::standalone || !urban_ok || (pm10 < 0.f && pm25 < 0.f)) {
        alert_pm_latched = false;
    } else {
        bool on = false;
        bool hold = false;
        if (pm25 >= 0.f) {
            on = on || (pm25 >= kAlertPm25On);
            hold = hold || (pm25 >= kAlertPm25Off);
        }
        if (pm10 >= 0.f) {
            on = on || (pm10 >= kAlertPm10On);
            hold = hold || (pm10 >= kAlertPm10Off);
        }
        if (!alert_pm_latched) {
            alert_pm_latched = on;
        } else {
            alert_pm_latched = hold;
        }
        if (alert_pm_latched) {
            const float s25 = (pm25 >= 0.f) ? severityFromRange(pm25, kAlertPm25On, kAlertPm25Red) : 0.f;
            const float s10 = (pm10 >= 0.f) ? severityFromRange(pm10, kAlertPm10On, kAlertPm10Red) : 0.f;
            alert_pm_severity_target = (s25 > s10) ? s25 : s10;
        }
    }
}

void LedControllerInsight::_processAlerts() {
    const unsigned long now = millis();
    if (alert_mode_seen != LEDS_MODE_ALERTS) {
        _resetAlertRuntime();
        alert_mode_seen = LEDS_MODE_ALERTS;
        _sampleAlerts();
        alert_last_sample_ms = now;
    }
    if (alert_last_sample_ms == 0 || msSince(alert_last_sample_ms) >= kAlertSampleMs) {
        _sampleAlerts();
        alert_last_sample_ms = now;
    }
    if (alert_last_frame_ms != 0 && msSince(alert_last_frame_ms) < kAlertFrameMs) {
        return;
    }
    const float dt = (alert_last_frame_ms == 0)
                         ? 0.04f
                         : clampf((float)msSince(alert_last_frame_ms) / 1000.f, 0.02f, 0.2f);
    alert_last_frame_ms = now;

    const float pm_target = alert_pm_latched ? 1.f : 0.f;
    const float co2_target = alert_co2_latched ? 1.f : 0.f;
    if (pm_target > 0.f && alert_pm_shown < 0.03f) {
        alert_pm_severity = alert_pm_severity_target;
    }
    if (co2_target > 0.f && alert_co2_shown < 0.03f) {
        alert_co2_severity = alert_co2_severity_target;
        // Skip the near-black PWM band where hue collapses, then snaps.
        alert_co2_shown = 0.28f;
    }
    alert_pm_shown = slewToward(alert_pm_shown, pm_target, dt,
                                pm_target > alert_pm_shown ? kAlertSlewTauUpS : kAlertSlewTauDownS);
    alert_co2_shown = slewToward(alert_co2_shown, co2_target, dt,
                                 co2_target > alert_co2_shown ? kAlertSlewTauUpS : kAlertSlewTauDownS);
    if (alert_pm_latched) {
        alert_pm_severity = slewToward(alert_pm_severity, alert_pm_severity_target, dt, kAlertColorTauS);
    }
    if (alert_co2_latched) {
        alert_co2_severity = slewToward(alert_co2_severity, alert_co2_severity_target, dt, kAlertColorTauS);
    }
    if (alert_pm_shown < 0.08f && pm_target == 0.f) {
        alert_pm_shown = 0.f;
        alert_pm_severity = 0.f;
        alert_pm_severity_target = 0.f;
    }
    if (alert_co2_shown < 0.08f && co2_target == 0.f) {
        alert_co2_shown = 0.f;
        alert_co2_severity = 0.f;
        alert_co2_severity_target = 0.f;
    }

    if (alert_pm_shown <= 0.f && alert_co2_shown <= 0.f) {
        last_paint_pm_glow = -1.f;
        last_paint_co2_env = -1.f;
        alert_dual = false;
        alert_dual_start_ms = 0;
        last_paint_dual_co2 = false;
        _clearStripIdle();
        return;
    }

    const bool both = alert_pm_shown > 0.18f && alert_co2_shown > 0.18f;
    if (both && alert_dual_start_ms == 0) {
        alert_dual_start_ms = now;
    }
    alert_dual = both;
    bool dual_co2 = false;
    unsigned long dual_in_slot = 0;
    if (alert_dual) {
        const unsigned long pos = msSince(alert_dual_start_ms) % (kAlertDualSlotMs * 2UL);
        dual_co2 = pos >= kAlertDualSlotMs;
        dual_in_slot = dual_co2 ? (pos - kAlertDualSlotMs) : pos;
    }
    const bool show_co2 = alert_dual ? dual_co2 : (alert_co2_shown >= alert_pm_shown);

    uint32_t pm_c = _alertColorPm(alert_pm_severity);
    uint32_t co2_c = _alertColorCo2(alert_co2_severity);
    const bool pm_fade = !alert_pm_latched && alert_pm_shown > 0.f;
    const bool co2_fade = !alert_co2_latched && alert_co2_shown > 0.f;
    if (pm_fade) {
        // Extra green: (255,200,0) reads orange on WS2812.
        pm_c = mixRgb(pm_c, pixels.Color(210, 255, 0), fadeHueT(alert_pm_shown));
    }
    if (co2_fade) {
        co2_c = mixRgb(co2_c, pixels.Color(1, 70, 200), fadeHueT(alert_co2_shown));
    }
    const float pm_glow = alert_pm_latched
                              ? alert_pm_shown * (0.40f + 0.60f * alert_pm_severity)
                              : alert_pm_shown;
    const bool breathe = show_co2 && alert_co2_latched && alert_co2_shown >= 0.82f;
    const bool fading = (alert_pm_shown > 0.f && !alert_pm_latched) ||
                        (alert_co2_shown > 0.f && !alert_co2_latched);
    const bool dual_flipped = alert_dual && (dual_co2 != last_paint_dual_co2);
    if (!breathe && !fading && !dual_flipped &&
        fabsf(pm_glow - last_paint_pm_glow) < 0.02f &&
        fabsf(alert_co2_shown - last_paint_co2_env) < 0.02f &&
        fabsf(alert_pm_severity - last_paint_pm_sev) < 0.02f &&
        fabsf(alert_co2_severity - last_paint_co2_sev) < 0.02f) {
        return;
    }
    last_paint_pm_glow = pm_glow;
    last_paint_co2_env = alert_co2_shown;
    last_paint_pm_sev = alert_pm_severity;
    last_paint_co2_sev = alert_co2_severity;
    last_paint_dual_co2 = dual_co2;

    strip_idle = false;
    _applyAlertBrightness();
    pixels.clear();
    if (show_co2) {
        if (breathe) {
            _paintBreathe(0, LED_COUNT, co2_c, alert_co2_shown,
                          alert_dual ? dual_in_slot : now);
        } else {
            _paintSolid(0, LED_COUNT, co2_c, alert_co2_shown, false);
        }
    } else {
        _paintSolid(0, LED_COUNT, pm_c, pm_glow, false);
    }
    pixels.show();
}

void LedControllerInsight::_setAllPixels(uint32_t color) {
    for (int pixel = 0; pixel < LED_COUNT; pixel++) {
        pixels.setPixelColor(pixel, color);
    }
}

void LedControllerInsight::_setPartColor(uint8_t start_led, uint8_t end_led, uint32_t color) {
    for (int pixel = start_led - 1; pixel < end_led; pixel++) {
        pixels.setPixelColor(pixel, color);
    }
}

// Sensor threshold configurations - definitions (declared in header)
namespace SensorConfigs {
    // Noise thresholds (dB)
    const float noise_thresholds[] = {50, 70, 85, 100};
    const ColorName noise_colors[] = {ColorName::GREEN_LED, ColorName::BLUE_LED, ColorName::YELLOW_LED, ColorName::ORANGE_LED, ColorName::RED_LED};
    
    // CO2 thresholds (ppm)
    const float co2_thresholds[] = {1000, 2000, 5000};
    const ColorName co2_colors[] = {ColorName::GREEN_LED, ColorName::PURPLE_LED, ColorName::VIOLET_LED, ColorName::MAGENTA_LED};
    
    // Temperature thresholds (°C) 
    const float temp_thresholds[] = {1, 10, 27, 35};
    const ColorName temp_colors[] = {ColorName::DARKBLUE_LED, ColorName::BLUE_LED, ColorName::GREEN_LED, ColorName::YELLOW_LED, ColorName::ORANGE_LED};
    
    // PM thresholds 
    // PM10 thresholds (μg/m³)
    const float pm10_thresholds[] = {50, 100, 250, 350};
    // PM2.5 thresholds (μg/m³)
    const float pm25_thresholds[] = {30, 55, 110, 250};
    const ColorName pm_colors[] = {ColorName::GREEN_LED, ColorName::BLUE_LED, ColorName::BROWN_LED, ColorName::RUST_LED, ColorName::REDBROWN_LED};
    
    // Humidity thresholds (%)
    const float humidity_thresholds[] = {30, 40, 60, 70};
    const ColorName humidity_colors[] = {ColorName::ORANGE_LED, ColorName::YELLOW_LED, ColorName::GREEN_LED, ColorName::BLUE_LED, ColorName::DARKBLUE_LED};
    
    // Pressure thresholds (mmHg)
    const float pressure_thresholds[] = {747, 768, 775};
    const ColorName pressure_colors[] = {ColorName::BLUE_LED, ColorName::GREEN_LED, ColorName::YELLOW_LED, ColorName::ORANGE_LED};
}

// Generic function to get color based on value and thresholds
// thresholds array should be in ascending order, colors array should have count elements
// (one color for each threshold range, and the last color is used for values above all thresholds)
uint32_t LedControllerInsight::_getColorByThresholds(float value, const float* thresholds, const ColorName* colors, uint8_t count) {
    for (uint8_t i = 0; i < count; i++) {
        if (value < thresholds[i]) {
            return getColor(colors[i]);
        }
    }
    // Value is above all thresholds, return the last color from the array
    return getColor(colors[count - 1]);
}

// PM color function
uint32_t LedControllerInsight::_getPMColor(float pm10, float pm25) {
    // PM color requires checking both PM10 and PM2.5 values simultaneously
    // Arrays have 4 thresholds (indices 0-3) and 5 colors (indices 0-4)
    const uint8_t threshold_count = 4;
    const uint8_t color_count = 5;
    
    // Check for invalid/negative values
    if (pm10 < 0 || pm25 < 0) {
        return getColor(SensorConfigs::pm_colors[0]); // Return GREEN for invalid data
    }
    
    if (pm10 >= SensorConfigs::pm10_thresholds[threshold_count - 1] || 
        pm25 >= SensorConfigs::pm25_thresholds[threshold_count - 1]) {
        return getColor(SensorConfigs::pm_colors[color_count - 1]); // RED
    }
    
    uint8_t worst_level = 0;
    for (uint8_t i = 0; i < threshold_count; i++) {
        if (pm10 >= SensorConfigs::pm10_thresholds[i] || pm25 >= SensorConfigs::pm25_thresholds[i]) {
            worst_level = i + 1; // Next color level (since we exceeded this threshold)
        }
    }
    
    // Clamp to valid color index (0-4)
    if (worst_level >= color_count) {
        worst_level = color_count - 1;
    }
    
    return getColor(SensorConfigs::pm_colors[worst_level]);
}

uint32_t LedControllerInsight::_getNoiseColor(float noise) {
    return _getColorByThresholds(noise, SensorConfigs::noise_thresholds, SensorConfigs::noise_colors, 5);
}

uint32_t LedControllerInsight::_getCO2Color(float co2) {
    return _getColorByThresholds(co2, SensorConfigs::co2_thresholds, SensorConfigs::co2_colors, 4);
}

uint32_t LedControllerInsight::_getTempColor(float temperature) {
    // Use SensorConfigs thresholds and colors directly
    return _getColorByThresholds(temperature, SensorConfigs::temp_thresholds, SensorConfigs::temp_colors, 5);
}

uint32_t LedControllerInsight::_getHumidityColor(float humidity) {
    return _getColorByThresholds(humidity, SensorConfigs::humidity_thresholds, SensorConfigs::humidity_colors, 5);
}

uint32_t LedControllerInsight::_getPressureColor(float pressure) {
    return _getColorByThresholds(pressure, SensorConfigs::pressure_thresholds, SensorConfigs::pressure_colors, 4);
}

// Calculate brightness based on time of day
// Returns 0-100 (percentage of brightness to apply)
uint8_t LedControllerInsight::_calculateTimeBrightness() {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) {
        // If we can't get time, use full brightness
        return 100;
    }

    const int minutes_since_midnight = (timeinfo.tm_hour * 60) + timeinfo.tm_min;
    const int off_hour = (cfg::leds_off_hour <= 23) ? (int)cfg::leds_off_hour : 0;
    const int on_hour = (cfg::leds_on_hour <= 23) ? (int)cfg::leds_on_hour : 6;

    // Equal values mean "no nightly auto-off period".
    if (off_hour == on_hour) {
        return 100;
    }

    // Smooth dimming starts 2 hours before configured off hour.
    const int dim_duration_minutes = 120;
    const int off_minutes = off_hour * 60;
    const int dim_start_minutes = (off_minutes - dim_duration_minutes + 1440) % 1440;

    bool in_dimming_window = false;
    int minutes_into_dimming = 0;
    if (dim_start_minutes <= off_minutes) {
        in_dimming_window = (minutes_since_midnight >= dim_start_minutes) &&
                            (minutes_since_midnight < off_minutes);
        minutes_into_dimming = minutes_since_midnight - dim_start_minutes;
    } else {
        // Window wraps midnight (e.g. off at 01:00 => dim starts at 23:00).
        in_dimming_window = (minutes_since_midnight >= dim_start_minutes) ||
                            (minutes_since_midnight < off_minutes);
        if (minutes_since_midnight >= dim_start_minutes) {
            minutes_into_dimming = minutes_since_midnight - dim_start_minutes;
        } else {
            minutes_into_dimming = (1440 - dim_start_minutes) + minutes_since_midnight;
        }
    }

    if (in_dimming_window) {
        int percent = 100 - ((100 * minutes_into_dimming) / dim_duration_minutes);
        if (percent < 0) percent = 0;
        if (percent > 100) percent = 100;
        return (uint8_t)percent;
    }

    // Outside dimming window and outside night-time => full brightness.
    return 100;
}

// Check if it's night time (complete LED turn-off period)
bool LedControllerInsight::_isNightTime() {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) {
        // If we can't get time, don't turn off LEDs for safety
        return false;
    }

    const int hour = timeinfo.tm_hour;
    const int off_hour = (cfg::leds_off_hour <= 23) ? (int)cfg::leds_off_hour : 0;
    const int on_hour = (cfg::leds_on_hour <= 23) ? (int)cfg::leds_on_hour : 6;

    // Equal values mean "no nightly auto-off period".
    if (off_hour == on_hour) {
        return false;
    }

    // Night-time period: [off_hour, on_hour), handling midnight wrap.
    if (off_hour < on_hour) {
        return (hour >= off_hour && hour < on_hour);
    }
    return (hour >= off_hour || hour < on_hour);
}

#endif
