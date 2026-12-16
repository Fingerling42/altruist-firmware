#ifdef ALTRUIST_INSIGHT

#include "leds_controller_insight.h"
#include <string.h>
#include "../utils.h"
#include "../config_manager/config_helpers.h"
#include "../defines.h"

void LedControllerInsight::init() {
    if (LED_PIN != -1 && cfg::leds_on) {
        pixels.begin();
        pixels.clear();
        uint8_t brightness;
        // Scale user setting to 30% max: if user sets 50%, actual brightness is 15% (50% of 30%)
        uint8_t scaled_brightness = (cfg::leds_brightness * 30) / 100;
        if (scaled_brightness > 100) scaled_brightness = 100;
        if (scaled_brightness * 255 / 100 < 0) {
            brightness = 0;
        } else if (scaled_brightness * 255 / 100 > 255) {
            brightness = 255;
        } else {
            brightness = scaled_brightness * 255 / 100;
        }
        pixels.setBrightness(brightness);
        pixels.show();
        debug_outln_info(F("Setup leds on pin "), LED_PIN);
    } else {
        debug_outln_info(F("Will not setup leds on pin "), LED_PIN);
    }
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

void LedControllerInsight::process() {
    if (LED_PIN == -1 || !cfg::leds_on) {
        return;
    }
    if (sleep_mode || _isNightTime()) {
        co2_alert_on = false;
        pixels.clear();
        pixels.show();
        return;
    }
    if (msSince(last_refresh_time) <= REFRESH_INTERVAL) {
        return;
    }
    // The LED ring heats the case and skews the temperature and humidity sensors,
    // so it stays dark unless CO2 is high. Hysteresis keeps it from blinking at the threshold.
    if (!xSemaphoreTake(mutex, pdMS_TO_TICKS(100))) {
        return;
    }
    const bool has_co2 = sensors_data.containsKey("SCD4x") && !sensors_data["SCD4x"]["co2"]["value"].isNull();
    const float co2 = has_co2 ? sensors_data["SCD4x"]["co2"]["value"].as<float>() : 0.0f;
    xSemaphoreGive(mutex);

    if (has_co2 && co2 >= CO2_ALERT_ON_PPM) {
        co2_alert_on = true;
    } else if (!has_co2 || co2 < CO2_ALERT_OFF_PPM) {
        co2_alert_on = false;
    }

    if (co2_alert_on) {
        pixels.setBrightness(CO2_ALERT_BRIGHTNESS);
        _setAllPixels(_getCO2Color(co2));
    } else {
        pixels.clear();
    }
    pixels.show();
    debug_outln_verbose(F("[LED] co2="), String(co2, 0) + (co2_alert_on ? F(" alert ON") : F(" off")));
    last_refresh_time = millis();
}

void LedControllerInsight::setSleepMode(bool enabled) {
    sleep_mode = enabled;
    if (LED_PIN == -1 || !cfg::leds_on) {
        return;
    }
    if (sleep_mode) {
        pixels.clear();
        pixels.show();
    }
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
    const ColorName co2_colors[] = {ColorName::GREEN_LED, ColorName::YELLOW_LED, ColorName::ORANGE_LED, ColorName::RED_LED};
    
    // Temperature thresholds (°C) 
    const float temp_thresholds[] = {1, 10, 27, 35};
    const ColorName temp_colors[] = {ColorName::DARKBLUE_LED, ColorName::BLUE_LED, ColorName::GREEN_LED, ColorName::YELLOW_LED, ColorName::ORANGE_LED};
    
    // PM thresholds 
    // PM10 thresholds (μg/m³)
    const float pm10_thresholds[] = {50, 100, 250, 350};
    // PM2.5 thresholds (μg/m³)
    const float pm25_thresholds[] = {30, 55, 110, 250};
    const ColorName pm_colors[] = {ColorName::GREEN_LED, ColorName::BLUE_LED, ColorName::YELLOW_LED, ColorName::ORANGE_LED, ColorName::RED_LED};
    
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
