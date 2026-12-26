#include "bmx680i2c_sensor.h"
#include "../intl.h"
#include "../config_manager/config_helpers.h"
#include "sensor_names.h"
#include "../utils.h"

#include <time.h>
#include <string.h>
#include <math.h>
#include <SPIFFS.h>
#include <ArduinoJson.h>

#define ROOM_TEMP_OFFSET_C     -3.0f   // Измеренное смещение
#define ESP_TEMP_NOMINAL_C     30.0f   // Типичная температура ESP32-C6 в режиме ожидания
#define ESP_TEMP_FACTOR        0.25f   // °C датчика на °C ESP
#define MAX_ESP_COMP_C         2.5f    // Ограничение безопасности

#define RH_PER_DEG_C           2.0f    // %RH на °C

/** Wide-open window (~outdoor). A crack night at 650–850 ppm is still occupied indoor. */
static constexpr float kAbcFreshCo2Ppm = 550.f;
/** Product default. Change this pair for a heater A/B; ln gain follows. */
static constexpr uint16_t kGasHeaterTemp = 350;
static constexpr uint16_t kGasHeaterMs = 200;

BME680Sensor::BME680Sensor(unsigned long sending_timeout)
    : Sensor(sending_timeout) 
    {
    if (sending_timeout > BME680_SENSOR_MIN_TIMEOUT) {
        timeout = sending_timeout;
    } else {
        timeout = BME680_SENSOR_MIN_TIMEOUT;
    }
    sensor_name = BME680_SENSOR_NAME;
#if defined(ALTRUIST_BUILD_DEBUG)
    debugTelemetry.gas = &debugGas;
#endif
}

BME680Sensor::~BME680Sensor() {
    delete bme680;
}

bool BME680Sensor::begin() {
    debug_outln_info(F("Begin BME680Sensor"));
    I2cBusLock bus;
    if (!bus.ok()) {
        debugReadingError("bme680_bus_lock_failed");
        logSupportEvent(DEBUG_ERROR, F("sensor"), F("bme680_bus_lock_failed"));
        debug_outln_error(F("BME680 I2C bus lock failed"));
        return false;
    }

    for (uint8_t addr : {0x77, 0x76}) {
        auto test_bme680 = new Adafruit_BME680(I2C_NUM_0, addr);
        if (test_bme680->begin()) {
            // VOC probe: heater from kGasHeaterTemp / kGasHeaterMs (default 350 °C / 200 ms).
            // T/H/P of the same forced sample are taken before the heater runs.
            test_bme680->setGasHeater(kGasHeaterTemp, kGasHeaterMs);
            bme680 = test_bme680;
            sensor_address = addr;
            break;
        }
        delete test_bme680; // не наш адрес
    }

    if (bme680) {
        debug_outln_info(F("BME680 Sensor started at address: 0x"), String(sensor_address, HEX));
        debug_outln_info(F("Fetch interval (sec): "), String(timeout / 1000));
        loadVocDay();
        loadVocAbc();
        // Loaded 5-day baseline: only skip a couple of heater samples.
        // Empty ABC: keep ~30 min so a cold first R does not become "clean air".
        abc_boot_skip = (abc_r_clean > 0.0f) ? 2 : 6;
        last_fetch_time = millis() - timeout;
        return true;
    }

    debugReadingError("bme680_not_found");

    logSupportEvent(DEBUG_ERROR, F("sensor"), F("bme680_not_found"));
    return false;
}


// bool BME680Sensor::begin() {
//     debug_outln_info(F("Begin BME680Sensor"));
//     i2c_master_init();
//     bool res = bme680.begin(); 
//     deinit_i2c();
//     if (res) {
//         debug_outln_info(F("BME680 Sensor started with fetch interval (sec): "), String(timeout / 1000));
//     }
//     last_fetch_time = millis() - timeout;
//     return res;
// }

void BME680Sensor::_fetch(JsonDocument &data) {
    debug_outln_verbose(F("fetch BME680"));

    float raw_temp = 0.0f;
    float raw_humidity = 0.0f;
    float pressure = 0.0f;
    uint32_t gas_ohm = 0;
    bool gas_ok = false;
    {
        I2cBusLock bus;
        if (!bus.ok()) {
            debugReadingError("bme680_bus_lock_failed");
            logSupportEvent(DEBUG_ERROR, F("sensor"), F("bme680_bus_lock_failed"));
            debug_outln_error(F("BME680 I2C bus lock failed in fetch"));
            return;
        }

        const bool readOk = bme680->performReading();
#if defined(ALTRUIST_BUILD_DEBUG)
        debugGas.status = bme680->debugStatus;
        debugGas.resistance = bme680->debugGasResistance;
        debugGas.error = bme680->debugReadCode;
        if (readOk && !bme680->debugNewData) debugReadingError("bme680_no_new_data");
#endif
        if (!readOk) {
            debugReadingError("bme680_read_failed");
            logSupportEvent(DEBUG_ERROR, F("sensor"), F("bme680_read_failed"));
            debug_outln_error(F("BME680 reading failed"));
            return;
        }

        raw_temp     = bme680->temperature;
        raw_humidity = bme680->humidity;
        pressure     = bme680->pressure;
        gas_ohm      = bme680->gas_resistance;
        gas_ok       = bme680->gas_valid && gas_ohm > 0;
#if defined(ALTRUIST_BUILD_DEBUG)
        debugGas.valid = gas_ok && bme680->debugNewData;
#endif
        last_gas_status = bme680->gas_status;
        last_gas_range = bme680->gas_range;
        last_gas_variant_id = bme680->gasVariantId();
    }

    // ---------------- СЫРЫЕ ЗНАЧЕНИЯ ----------------
    // Config offset is in hPa; BME680 reports Pa.
    pressure += readCorrectionOffset(cfg::pressure_correction) * 100.0f;

    // ---------------- ТЕМПЕРАТУРА ----------------
    // 1. Фиксированное смещение комнатной температуры
    float corrected_temp = raw_temp + ROOM_TEMP_OFFSET_C;

    // 2. Компенсация самонагрева ESP
    float esp_temp = getESPTemperature();
    float esp_comp = 0.0f;

    if (!isnan(esp_temp)) {
        float esp_excess = esp_temp - ESP_TEMP_NOMINAL_C;

        if (esp_excess > 0.0f) {
            esp_comp = esp_excess * ESP_TEMP_FACTOR;
            if (esp_comp > MAX_ESP_COMP_C) {
                esp_comp = MAX_ESP_COMP_C;
            }

            corrected_temp -= esp_comp;
        }

        if (corrected_temp < -40.0f) corrected_temp = -40.0f;
        if (corrected_temp > 85.0f)  corrected_temp = 85.0f;

        debug_outln_verbose(
            F("[BME680] Temp comp: raw="),
            String(raw_temp, 1) +
            F("°C, offset=") + String(ROOM_TEMP_OFFSET_C, 1) +
            F("°C, esp=") + String(esp_temp, 1) +
            F("°C, esp_comp=") + String(esp_comp, 2) +
            F("°C, final=") + String(corrected_temp, 1) + F("°C")
        );
    } else {
        debug_outln_verbose(F("[BME680] ESP temp unavailable, skipping ESP compensation"));
    }

    // ---------------- ВЛАЖНОСТЬ ----------------
    // Компенсация нагрева ESP: когда температура датчика скорректирована вниз,
    // нужно вернуть влажность, которая была "потеряна" из-за нагрева
    // Влажность уменьшается примерно на 4.5% на °C при типичных комнатных условиях
    // temp_error положителен, когда мы скорректировали температуру ВНИЗ (сырое значение было слишком высоким)
    float temp_error = raw_temp - corrected_temp;
    float corrected_humidity = raw_humidity + (temp_error * RH_PER_DEG_C);

    if (corrected_humidity > 100.0f) corrected_humidity = 100.0f;
    if (corrected_humidity < 0.0f)  corrected_humidity = 0.0f; 

    // ---------------- СГЛАЖИВАНИЕ ----------------
    // Применяем простое экспоненциальное скользящее среднее для уменьшения скачков
    // alpha = 0.2 => новое значение 20%, старое 80%
    static float smoothed_humidity = corrected_humidity;  // сохраняем состояние между вызовами
    const float alpha = 0.2f;
    smoothed_humidity = smoothed_humidity * (1.0f - alpha) + corrected_humidity * alpha;

    // ---------------- СОХРАНЕНИЕ ----------------
    last_temperature_value = corrected_temp;
    last_humidity_value    = smoothed_humidity;  // Используем сглаженное значение
    last_pressure_value    = pressure;
    bool fresh_air = false;
    if (data.containsKey(SCD4X_SENSOR_NAME)) {
        JsonObjectConst scd = data[SCD4X_SENSOR_NAME];
        if (scd.containsKey("co2")) {
            const float co2 = scd["co2"]["value"].as<float>();
            if (co2 > 200.f && co2 < 8000.f && co2 < kAbcFreshCo2Ppm) {
                fresh_air = true;
            }
        }
    }
    if (gas_ok) {
        last_gas_resistance_value = gas_ohm;
        updateVocSpikeDetector(fresh_air);
    } else {
        debug_outln_info(F("BME680 gas invalid"),
            String(F("R=")) + String(gas_ohm) +
            F(" st=0x") + String(last_gas_status, HEX) +
            F(" range=") + String(last_gas_range) +
            F(" var=") + String(last_gas_variant_id) +
            F(" (need heater-stable and gas-valid)"));
    }

    // ---------------- ОТЛАДКА ----------------
    debug_outln_verbose(F("BME680 temperature: "), String(last_temperature_value, 1));
    debug_outln_verbose(
        F("[BME680] Humidity comp: raw="),
        String(raw_humidity, 1) +
        F("%, temp_error=") + String(temp_error, 2) +
        F("°C, corrected=") + String(corrected_humidity, 1) +
        F("%, smoothed=") + String(smoothed_humidity, 1) + F("%")
    );
    debug_outln_verbose(F("BME680 pressure: "), String(last_pressure_value));
    debug_outln_info(F("BME680 gas resistance (Ohm)"),
        String(last_gas_resistance_value) +
        F(" st=0x") + String(last_gas_status, HEX) +
        F(" range=") + String(last_gas_range) +
        F(" var=") + String(last_gas_variant_id));

    // ---------------- JSON ----------------
    addValueToJSON(data, F("temperature"), last_temperature_value, INTL_TEMPERATURE, F("°C"));
    addValueToJSON(data, F("pressure"),    last_pressure_value,    INTL_PRESSURE,    F("Pa"));
    addValueToJSON(data, F("humidity"),    last_humidity_value,    INTL_HUMIDITY,    F("%"));
    const char *voc_phrase = INTL_VOC_PHRASE_NONE;
    if (voc_level >= 3) {
        voc_phrase = INTL_VOC_PHRASE_HIGH;
    } else if (voc_level == 2) {
        voc_phrase = INTL_VOC_PHRASE_MED;
    } else if (voc_level == 1) {
        voc_phrase = INTL_VOC_PHRASE_LOW;
    }
    addValueToJSON(data, F("voc_phrase"), String(voc_phrase), INTL_VOC_ORGANIC, F(""));
    addValueToJSON(data, F("voc_ppb"), voc_ppb, INTL_VOC_PPB, F("ppb"));
    addValueToJSON(data, F("voc_ppb_raw"), voc_ppb_raw, INTL_VOC_PPB, F("ppb"));
    addValueToJSON(data, F("voc_index"), voc_index, INTL_VOC_INDEX, INTL_VOC_AU);
    addValueToJSON(data, F("voc_level"), (int)voc_level, INTL_VOC_ORGANIC, F(""));
    addValueToJSON(data, F("voc_spikes_today"), voc_spikes_today, INTL_VOC_SPIKES_TODAY, F(""));
    addValueToJSON(data, F("gas_resistance"), last_gas_resistance_value, INTL_GAS_RESISTANCE, F("Ohm"));
    addValueToJSON(data, F("gas_r_clean"), (uint32_t)(abc_r_clean + 0.5f), INTL_GAS_RCLEAN, F("Ohm"));
    addValueToJSON(data, F("gas_r_target"), abc_r_target, INTL_GAS_RTARGET, F("Ohm"));
    addValueToJSON(data, F("gas_baseline"), (uint32_t)(gas_baseline_ohm + 0.5f), INTL_GAS_BASELINE, F("Ohm"));
    addValueToJSON(data, F("gas_status"), last_gas_status, INTL_GAS_STATUS, F(""));
    addValueToJSON(data, F("gas_range"), last_gas_range, INTL_GAS_RANGE, F(""));
    addValueToJSON(data, F("gas_variant_id"), last_gas_variant_id, INTL_GAS_VARIANT, F(""));


}

void BME680Sensor::updateVocSpikeDetector(bool fresh_air) {
    (void)fresh_air;
    // Spikes (#172): sudden drop vs the short rolling baseline, not ppm.
    // ppb: ABC vs 48 h occupied peak compensated R (wide-open hours ignored).
    // Ignore drops while the package is cooling — MOX resistance follows T/H.
    // Spike count is local calendar day (until 00:00), persisted on SPIFFS.
    static constexpr uint8_t kWarmupSamples = 2;
    static constexpr float kSpikeRatio = 0.92f;
    static constexpr float kSuddenRatio = 0.92f;
    static constexpr float kRecoverRatio = 0.92f;
    static constexpr uint8_t kEventTimeoutSamples = 6;
    static constexpr float kCoolingDeltaC = 0.6f;

    const uint16_t count_before = voc_spikes_today;
    const bool event_before = voc_event_open;
    const int yday_before = voc_spikes_yday;
    const int year_before = voc_spikes_year;

    struct tm timeinfo;
    if (getLocalTime(&timeinfo, 0)) {
        if (voc_spikes_year != timeinfo.tm_year || voc_spikes_yday != timeinfo.tm_yday) {
            voc_spikes_year = timeinfo.tm_year;
            voc_spikes_yday = timeinfo.tm_yday;
            voc_spikes_today = 0;
            voc_event_open = false;
            voc_event_samples = 0;
        }
    }

    auto persist_if_changed = [this, count_before, event_before, yday_before, year_before]() {
        if (voc_spikes_today != count_before || voc_event_open != event_before ||
            voc_spikes_yday != yday_before || voc_spikes_year != year_before) {
            persistVocDay();
        }
    };

    const uint32_t r = last_gas_resistance_value;
    if (r == 0) {
        voc_level = -1;
        voc_index = 0;
        voc_ppb = 0;
        persist_if_changed();
        return;
    }

    const float rf = (float)r;
    const float t = last_temperature_value;
    const bool cooling = prev_gas_valid && (prev_temp_c - t) > kCoolingDeltaC;
    const bool sudden = prev_gas_valid && (rf < prev_gas_ohm * kSuddenRatio);

    if (gas_baseline_samples < kWarmupSamples) {
        if (gas_baseline_ohm <= 0.0f) {
            gas_baseline_ohm = rf;
        } else {
            gas_baseline_ohm = 0.5f * gas_baseline_ohm + 0.5f * rf;
        }
        gas_baseline_samples++;
        prev_gas_ohm = rf;
        prev_temp_c = t;
        prev_gas_valid = true;
        const float r_comp = abcCompensate(rf, t, last_humidity_value);
        const bool allow_abc = (abc_boot_skip == 0);
        if (abc_boot_skip > 0) {
            abc_boot_skip--;
        }
        abcNoteSample(r_comp, cooling, allow_abc, fresh_air);
        applyVocFromAbc(r_comp, cooling, fresh_air);
        if (allow_abc && r_comp > abc_r_session) {
            abc_r_session = r_comp;
        }
        if (voc_ppb == 0 && (gas_baseline_samples < kWarmupSamples || !abcPrimed())) {
            voc_level = -1;
            voc_ppb_smooth = false;
        }
        persistVocAbc();
        debug_outln_info(F("BME680 gas baseline warmup"),
            String((int)gas_baseline_samples) + F("/") + String((int)kWarmupSamples) +
            F(" R=") + String(r) + F(" baseline=") + String((uint32_t)(gas_baseline_ohm + 0.5f)) +
            (fresh_air ? F(" fresh") : F("")));
        persist_if_changed();
        return;
    }

    if (cooling && voc_event_open) {
        voc_event_open = false;
        voc_event_samples = 0;
        debug_outln_info(F("BME680 VOC spike ignored (cooling)"),
            String(F("R=")) + String(r) + F(" dT=") + String(prev_temp_c - t, 2));
    }

    if (!voc_event_open && sudden && !cooling && rf < gas_baseline_ohm * kSpikeRatio) {
        voc_event_open = true;
        voc_event_samples = 0;
        if (voc_spikes_today < 65535) {
            voc_spikes_today++;
        }
        debug_outln_info(F("BME680 VOC spike"),
            String(F("today=")) + String(voc_spikes_today) +
            F(" R=") + String(r) +
            F(" baseline=") + String((uint32_t)(gas_baseline_ohm + 0.5f)));
    } else if (voc_event_open) {
        if (voc_event_samples < 255) {
            voc_event_samples++;
        }
        const bool recovered = rf >= gas_baseline_ohm * kRecoverRatio;
        const bool timed_out = voc_event_samples >= kEventTimeoutSamples;
        if (recovered || timed_out) {
            voc_event_open = false;
            voc_event_samples = 0;
            debug_outln_info(timed_out ? F("BME680 VOC spike timed out") : F("BME680 VOC spike recovered"),
                             String(r));
        }
    } else if (!voc_event_open && rf < gas_baseline_ohm * kSpikeRatio && (cooling || !sudden)) {
        debug_outln_info(F("BME680 VOC drop skipped"),
            String(F("R=")) + String(r) +
            F(" baseline=") + String((uint32_t)(gas_baseline_ohm + 0.5f)) +
            (cooling ? F(" cooling") : F(" slow")));
    }

    if (!voc_event_open) {
        if (rf >= gas_baseline_ohm) {
            gas_baseline_ohm = 0.4f * rf + 0.6f * gas_baseline_ohm;
        } else if (cooling) {
            gas_baseline_ohm = 0.35f * rf + 0.65f * gas_baseline_ohm;
        } else {
            gas_baseline_ohm = 0.1f * rf + 0.9f * gas_baseline_ohm;
        }
    }

    const float r_comp = abcCompensate(rf, t, last_humidity_value);
    const bool allow_abc = (abc_boot_skip == 0);
    if (abc_boot_skip > 0) {
        abc_boot_skip--;
    }
    abcNoteSample(r_comp, cooling, allow_abc, fresh_air);
    applyVocFromAbc(r_comp, cooling, fresh_air);
    if (allow_abc && r_comp > abc_r_session) {
        abc_r_session = r_comp;
    }
    if (voc_ppb == 0 && !abcPrimed()) {
        voc_level = -1;
        voc_ppb_smooth = false;
    }
    persistVocAbc();
    debug_outln_info(F("BME680 VOC ppb"),
        String(voc_ppb) + F(" R=") + String(r) +
        F(" Rc=") + String((uint32_t)(r_comp + 0.5f)) +
        F(" Rclean=") + String((uint32_t)(abc_r_clean + 0.5f)) +
        F(" Rtgt=") + String(abc_r_target) +
        F(" Rsess=") + String((uint32_t)(abc_r_session + 0.5f)) +
        (fresh_air ? F(" fresh") : F("")));

    prev_gas_ohm = rf;
    prev_temp_c = t;
    prev_gas_valid = true;
    persist_if_changed();
}

void BME680Sensor::loadVocDay() {
    if (!SPIFFS.begin(false)) {
        return;
    }
    File f = SPIFFS.open(F("/voc_day.json"), "r");
    if (!f) {
        return;
    }
    DynamicJsonDocument doc(256);
    const DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) {
        return;
    }
    voc_spikes_year = doc["y"] | -1;
    voc_spikes_yday = doc["d"] | -1;
    voc_spikes_today = doc["n"] | 0;
    voc_event_open = doc["e"] | false;

    struct tm timeinfo;
    if (getLocalTime(&timeinfo, 0)) {
        if (voc_spikes_year != timeinfo.tm_year || voc_spikes_yday != timeinfo.tm_yday) {
            voc_spikes_year = timeinfo.tm_year;
            voc_spikes_yday = timeinfo.tm_yday;
            voc_spikes_today = 0;
            voc_event_open = false;
            voc_event_samples = 0;
            persistVocDay();
        }
    }
    debug_outln_info(F("BME680 VOC day loaded"), String(voc_spikes_today));
}

void BME680Sensor::persistVocDay() {
    if (!SPIFFS.begin(false)) {
        return;
    }
    DynamicJsonDocument doc(256);
    doc["y"] = voc_spikes_year;
    doc["d"] = voc_spikes_yday;
    doc["n"] = voc_spikes_today;
    doc["e"] = voc_event_open;
    File f = SPIFFS.open(F("/voc_day.json"), "w");
    if (!f) {
        logSupportEvent(DEBUG_ERROR, F("sensor"), F("bme680_voc_save_failed"));
        debug_outln_error(F("BME680 VOC day save failed"));
        return;
    }
    serializeJson(doc, f);
    f.close();
}

// ABC on BME680. Humidity: water vapor drops MOX R and looks like VOC.
// Compensate with Magnus absolute humidity:
// R_comp = R * exp(0.03 * AH[g/m³]).
//
// Baseline: 48 h cleanest *occupied* hour (CO2 ≥ kAbcFreshCo2Ppm) plus 6%
// headroom. Do not seed R_clean from the first sample after boot skip
// (heater still warming). Wait 3 hours, and skip seed while R is still
// rising >2%/hour. First 24 h after seed, R_clean chases r_target with
// no 2%/day cap. After that it may rise at most 2% per unix day. It falls
// immediately if the occupied peak drops. Wide-open (~outdoor, CO2 below
// the threshold) stays in the ring but is not the peak. Live ppb is vs
// R_clean (not the spike gas_baseline).
//
// Current hour excluded. Persist /voc_abc.bin. Do not delete on OTA.
//
// Scale: 0–10000 ppb, Good <250 / Elevated 250–2000 / High ≥2000.
// Relative MOS equivalent, not lab TVOC. Logarithmic:
//   ppb = abcLnGain() * ln(R_clean / R_comp).
// Ln gain is per heater: the same air moves R by a different fraction
// at 320/150, 300/100 and 350/200. First ~30 min after boot does not
// raise the baseline.
// ABC10: ABC9 plus unix hour of the first seed.
static constexpr uint32_t kAbcMagic = 0x3A434241u; // "ABC:" (ABC10)
static constexpr float kAbcHumSlope = 0.03f;
static constexpr float kAbcLnGainDefault = 2498.8f; // (250 / ln(1.08))

static float abcLnGain() {
	if (kGasHeaterTemp == 350 && kGasHeaterMs == 200) {
		return 970.f;
	}
	if (kGasHeaterTemp == 300 && kGasHeaterMs == 100) {
		return 3176.f;
	}
	if (kGasHeaterTemp == 320 && kGasHeaterMs == 150) {
		return 3967.f;
	}
	return kAbcLnGainDefault;
}
static constexpr uint16_t kAbcMaxPpb = 10000;
static constexpr uint16_t kAbcMinPpb = 30;
static constexpr uint16_t kAbcGoodPpb = 250;
static constexpr uint16_t kAbcPoorPpb = 2000;
static constexpr float kAbcSmooth = 0.70f; // was 0.45
static constexpr uint8_t kAbcCleanWindowHours = 48;
/** Occupied peak sits this far below R_clean (~145 ppb at the cleanest indoor hour). */
static constexpr float kAbcTypicalHeadroom = 1.06f;
/** Cap how fast a new occupied peak becomes the scale (unix day). Rise only. */
static constexpr float kAbcRisePerDay = 1.02f;
/** Do not seed R_clean until this many unix hours of ring exist. */
static constexpr uint8_t kAbcSeedMinHours = 3;
/** Still warming: current hour max rose more than this vs the previous hour. */
static constexpr float kAbcSeedHourRise = 1.02f;
static constexpr uint8_t kAbcHourUnknown = 0;
static constexpr uint8_t kAbcHourOccupied = 1;
static constexpr uint8_t kAbcHourFresh = 2; 

static bool abcUnixHour(uint32_t *out) {
    if (!out) {
        return false;
    }
    const time_t now = time(nullptr);
    if (now < 1700000000LL) {
        return false;
    }
    *out = (uint32_t)((uint64_t)now / 3600ULL);
    return true;
}

float BME680Sensor::abcAbsHumidity(float t_c, float rh) const {
    if (t_c < -40.0f) {
        t_c = -40.0f;
    } else if (t_c > 85.0f) {
        t_c = 85.0f;
    }
    if (rh < 0.0f) {
        rh = 0.0f;
    } else if (rh > 100.0f) {
        rh = 100.0f;
    }
    const float e_hpa = 6.112f * expf((17.625f * t_c) / (243.04f + t_c));
    return 216.7f * (rh / 100.0f) * e_hpa / (t_c + 273.15f);
}

float BME680Sensor::abcCompensate(float r_ohm, float t_c, float rh) const {
    if (r_ohm <= 0.0f) {
        return 0.0f;
    }
    const float ah = abcAbsHumidity(t_c, rh);
    float factor = expf(kAbcHumSlope * ah);
    if (factor < 1.0f) {
        factor = 1.0f;
    } else if (factor > 4.0f) {
        factor = 4.0f;
    }
    return r_ohm * factor;
}

void BME680Sensor::abcClearRing() {
    memset(abc_slot, 0, sizeof(abc_slot));
    memset(abc_slot_hour, 0, sizeof(abc_slot_hour));
    memset(abc_slot_fresh, 0, sizeof(abc_slot_fresh));
    abc_cur_hour = 0;
    abc_cur_max = 0;
    abc_cur_fresh = false;
    abc_live_fresh = false;
    abc_r_clean = 0.0f;
    abc_r_target = 0;
    abc_rise_hour = 0;
    abc_seed_hour = 0;
}

static bool abcHourInWindow(uint32_t slot_hour, uint32_t now_hour, uint8_t window) {
    if (slot_hour == 0 || now_hour == 0) {
        return false;
    }
    if (slot_hour > now_hour) {
        return false;
    }
    return (now_hour - slot_hour) < window;
}

static uint32_t abcXorWords(uint32_t crc, const uint32_t *w, size_t n) {
    for (size_t i = 0; i < n; i++) {
        crc ^= w[i];
    }
    return crc;
}

static uint32_t abcXorBytes(uint32_t crc, const uint8_t *b, size_t n) {
    uint32_t w = 0;
    for (size_t i = 0; i < n; i++) {
        w |= (uint32_t)b[i] << ((i & 3u) * 8u);
        if ((i & 3u) == 3u) {
            crc ^= w;
            w = 0;
        }
    }
    if ((n & 3u) != 0) {
        crc ^= w;
    }
    return crc;
}

uint32_t BME680Sensor::abcRingBestOccupied(uint32_t now_hour) const {
    uint32_t best_r = 0;
    for (uint8_t i = 0; i < kAbcHours; i++) {
        if (abc_slot[i] > 0 && abc_slot_fresh[i] == kAbcHourOccupied &&
            abc_slot_hour[i] != now_hour &&
            abcHourInWindow(abc_slot_hour[i], now_hour, kAbcCleanWindowHours)) {
            if (abc_slot[i] > best_r) {
                best_r = abc_slot[i];
            }
        }
    }
    return best_r;
}

uint32_t BME680Sensor::abcRingTypical(uint32_t now_hour) const {
    uint32_t vals[kAbcCleanWindowHours];
    uint8_t n = 0;
    for (uint8_t i = 0; i < kAbcHours && n < kAbcCleanWindowHours; i++) {
        if (abc_slot[i] > 0 && abc_slot_fresh[i] != kAbcHourFresh &&
            abc_slot_hour[i] != now_hour &&
            abcHourInWindow(abc_slot_hour[i], now_hour, kAbcCleanWindowHours)) {
            vals[n++] = abc_slot[i];
        }
    }
    if (n == 0) {
        return 0;
    }
    for (uint8_t i = 1; i < n; i++) {
        const uint32_t v = vals[i];
        uint8_t j = i;
        while (j > 0 && vals[j - 1] > v) {
            vals[j] = vals[j - 1];
            j--;
        }
        vals[j] = v;
    }
    return vals[n / 2];
}

uint32_t BME680Sensor::abcRingTarget(uint32_t now_hour) const {
    uint32_t base = abcRingBestOccupied(now_hour);
    if (base == 0) {
        base = abcRingTypical(now_hour);
    }
    if (base == 0) {
        return 0;
    }
    uint32_t target = (uint32_t)((float)base * kAbcTypicalHeadroom + 0.5f);
    if (target <= base) {
        target = base + 1u;
    }
    return target;
}

bool BME680Sensor::abcReadyToSeed(uint32_t now_hour) const {
    if (now_hour == 0) {
        return false;
    }
    uint32_t start = abc_cur_hour;
    for (uint8_t i = 0; i < kAbcHours; i++) {
        if (abc_slot[i] > 0 && abc_slot_hour[i] > 0) {
            if (start == 0 || abc_slot_hour[i] < start) {
                start = abc_slot_hour[i];
            }
        }
    }
    if (start == 0 || now_hour < start + (uint32_t)kAbcSeedMinHours) {
        return false;
    }
    if (abc_cur_max == 0) {
        return true;
    }
    const uint32_t prev_hour = abc_cur_hour - 1u;
    uint32_t prev_r = 0;
    for (uint8_t i = 0; i < kAbcHours; i++) {
        if (abc_slot_hour[i] == prev_hour && abc_slot[i] > 0) {
            prev_r = abc_slot[i];
            break;
        }
    }
    if (prev_r == 0) {
        return true;
    }
    // Heater still climbing. A falling hour is indoor VOC, not warmup.
    return (float)abc_cur_max <= (float)prev_r * kAbcSeedHourRise;
}

void BME680Sensor::abcRefreshClean() {
    uint32_t now_hour = abc_cur_hour;
    uint32_t live = 0;
    if (abcUnixHour(&live) && live > 0) {
        now_hour = live;
    }
    const uint32_t target = abcRingTarget(now_hour);
    abc_r_target = target;
    if (target == 0) {
        return;
    }
    if (abc_r_clean <= 0.0f) {
        if (!abcReadyToSeed(now_hour)) {
            return;
        }
        abc_r_clean = (float)target;
        abc_seed_hour = now_hour;
        abc_rise_hour = now_hour;
        abc_dirty = true;
        return;
    }
    if ((float)target < abc_r_clean) {
        abc_r_clean = (float)target;
        abc_rise_hour = now_hour;
        abc_dirty = true;
        return;
    }
    if ((float)target <= abc_r_clean) {
        return;
    }
    const bool first_day =
        (abc_seed_hour != 0 && now_hour < abc_seed_hour + 24u);
    if (first_day) {
        abc_r_clean = (float)target;
        abc_dirty = true;
        return;
    }
    const uint32_t now_day = now_hour / 24u;
    const uint32_t last_day = abc_rise_hour / 24u;
    // rise_hour 0 means "never saved" — do not treat that as a new day.
    // A clock still unset, or jumped back, must not stack another +2%.
    if (abc_rise_hour != 0 && (now_day == last_day || abc_rise_hour > now_hour)) {
        return;
    }
    float next = abc_r_clean * kAbcRisePerDay;
    if (next > (float)target) {
        next = (float)target;
    }
    if (next > abc_r_clean) {
        abc_r_clean = next;
        abc_dirty = true;
    }
    abc_rise_hour = now_hour;
}

bool BME680Sensor::abcPrimed() const {
    return abc_r_clean > 0.0f || abc_r_session > 0.0f;
}

void BME680Sensor::abcNoteSample(float r_comp, bool cooling, bool allow_baseline, bool fresh_air) {
    if (cooling || r_comp <= 0.0f) {
        return;
    }
    if (r_comp < 1000.0f || r_comp > 8000000.0f) {
        return;
    }
    const uint32_t r = (uint32_t)(r_comp + 0.5f);
    if (!allow_baseline) {
        // Do not seed R_clean from a cold first sample. That pins ppb at 0
        // while the heater is still rising (current R looks "cleaner").
        return;
    }
    uint32_t hour = 0;
    if (!abcUnixHour(&hour)) {
        abcApplyLiveBaseline(r, fresh_air);
        if (r > abc_cur_max) {
            abc_cur_max = r;
            abc_dirty = true;
        }
        return;
    }
    if (abc_cur_hour == 0) {
        abc_cur_hour = hour;
        abc_cur_fresh = fresh_air;
        abc_cur_max = r;
        abc_dirty = true;
    } else if (hour != abc_cur_hour) {
        if (abc_cur_max > 0) {
            const uint8_t idx = (uint8_t)(abc_cur_hour % kAbcHours);
            abc_slot[idx] = abc_cur_max;
            abc_slot_hour[idx] = abc_cur_hour;
            abc_slot_fresh[idx] = abc_cur_fresh ? kAbcHourFresh : kAbcHourOccupied;
        }
        if (hour > abc_cur_hour) {
            const uint32_t gap = hour - abc_cur_hour;
            if (gap >= (uint32_t)kAbcHours) {
                abcClearRing();
            } else {
                for (uint32_t h = abc_cur_hour + 1; h < hour; h++) {
                    const uint8_t g = (uint8_t)(h % kAbcHours);
                    abc_slot[g] = 0;
                    abc_slot_hour[g] = 0;
                    abc_slot_fresh[g] = kAbcHourUnknown;
                }
            }
        } else {
            const uint32_t back = abc_cur_hour - hour;
            if (back >= (uint32_t)kAbcHours) {
                abcClearRing();
            } else {
                for (uint8_t i = 0; i < kAbcHours; i++) {
                    if (abc_slot_hour[i] > hour) {
                        abc_slot[i] = 0;
                        abc_slot_hour[i] = 0;
                        abc_slot_fresh[i] = kAbcHourUnknown;
                    }
                }
            }
        }
        abc_cur_hour = hour;
        abc_cur_fresh = fresh_air;
        abc_cur_max = r;
        abc_dirty = true;
    } else {
        if (r > abc_cur_max) {
            abc_cur_max = r;
            abc_dirty = true;
        }
        if (fresh_air && !abc_cur_fresh) {
            abc_cur_fresh = true;
            abc_dirty = true;
        }
    }
    abcRefreshClean();
    abcApplyLiveBaseline(r, fresh_air);
}

void BME680Sensor::abcApplyLiveBaseline(uint32_t r, bool fresh_air) {
    (void)r;
    // Live R does not seed R_clean. A first sample after skip is still
    // warmup; abcRefreshClean seeds from the ring after 3 h / a quiet hour.
    abc_live_fresh = fresh_air;
}

uint16_t BME680Sensor::abcToPpb(float r_comp, float r_clean) const {
    if (r_clean <= 0.0f || r_comp <= 0.0f) {
        return 0;
    }
    float ratio = r_clean / r_comp;
    if (ratio < 1.0f) {
        return 0;
    }
    if (ratio > 50.0f) {
        ratio = 50.0f;
    }
    const float ppb = abcLnGain() * logf(ratio);
    if (ppb < 0.0f) {
        return 0;
    }
    if (ppb > (float)kAbcMaxPpb) {
        return kAbcMaxPpb;
    }
    return (uint16_t)(ppb + 0.5f);
}

void BME680Sensor::applyVocFromAbc(float r_comp, bool cooling, bool fresh_air) {
    (void)fresh_air;
#if defined(ALTRUIST_BUILD_DEBUG)
    debugGas.voc = cooling ? "cooling" : "warming";
#endif
    if (cooling) {
        return;
    }
    float r_ref = abc_r_clean;
    if (r_ref <= 0.0f) {
        r_ref = abc_r_session;
    }
    if (r_ref <= 0.0f) {
        voc_ppb = 0;
        voc_ppb_raw = 0;
        voc_ppb_f = 0.0f;
        voc_index = 0;
        voc_level = -1;
        voc_ppb_smooth = false;
        return;
    }
    uint16_t raw = abcToPpb(r_comp, r_ref);
#if defined(ALTRUIST_BUILD_DEBUG)
    debugGas.voc = "updated";
#endif
    if (raw < kAbcMinPpb) {
        raw = kAbcMinPpb;
    }
    voc_ppb_raw = raw;
    if (!voc_ppb_smooth) {
        voc_ppb_f = (float)raw;
        voc_ppb_smooth = true;
    } else {
        voc_ppb_f = kAbcSmooth * (float)raw + (1.0f - kAbcSmooth) * voc_ppb_f;
    }
    voc_ppb = (uint16_t)(voc_ppb_f + 0.5f);
    if (voc_ppb < kAbcMinPpb) {
        voc_ppb = kAbcMinPpb;
    }
    if (voc_ppb > kAbcMaxPpb) {
        voc_ppb = kAbcMaxPpb;
    }
    uint32_t idx = ((uint32_t)voc_ppb * 100u + (uint32_t)kAbcPoorPpb / 2u) / (uint32_t)kAbcPoorPpb;
    voc_index = idx > 100u ? 100 : (uint8_t)idx;
    if (voc_index < 1) {
        voc_index = 1;
    }
    if (voc_ppb >= kAbcPoorPpb) {
        voc_level = 3;
    } else if (voc_ppb >= 1000) {
        voc_level = 2;
    } else if (voc_ppb >= kAbcGoodPpb) {
        voc_level = 1;
    } else {
        voc_level = 0;
    }
}

void BME680Sensor::loadVocAbc() {
    if (!SPIFFS.begin(false)) {
        return;
    }
    File f = SPIFFS.open(F("/voc_abc.bin"), "r");
    if (!f) {
        return;
    }
    uint32_t magic = 0;
    if (f.read((uint8_t *)&magic, 4) != 4) {
        f.close();
        return;
    }
    if (magic != kAbcMagic) {
        f.close();
        debug_outln_info(F("BME680 VOC ABC ignored (old file, start fresh)"));
        return;
    }
    const size_t need = 16u + sizeof(abc_slot) + sizeof(abc_slot_hour) + 4u + kAbcHours + 5u + 4u;
    uint32_t crc_file = 0;
    uint32_t r_clean_u32 = 0;
    uint8_t cur_fresh_u8 = 0;
    uint32_t rise_hour_u32 = 0;
    uint32_t seed_hour_u32 = 0;
    if (f.size() < need ||
        f.read((uint8_t *)&abc_cur_hour, 4) != 4 ||
        f.read((uint8_t *)&abc_cur_max, 4) != 4 ||
        f.read((uint8_t *)abc_slot, sizeof(abc_slot)) != sizeof(abc_slot) ||
        f.read((uint8_t *)abc_slot_hour, sizeof(abc_slot_hour)) != sizeof(abc_slot_hour) ||
        f.read((uint8_t *)&r_clean_u32, 4) != 4 ||
        f.read(abc_slot_fresh, kAbcHours) != kAbcHours ||
        f.read(&cur_fresh_u8, 1) != 1 ||
        f.read((uint8_t *)&rise_hour_u32, 4) != 4 ||
        f.read((uint8_t *)&seed_hour_u32, 4) != 4 ||
        f.read((uint8_t *)&crc_file, 4) != 4) {
        abcClearRing();
        f.close();
        return;
    }
    f.close();
    uint32_t crc = magic ^ abc_cur_hour ^ abc_cur_max;
    crc = abcXorWords(crc, abc_slot, kAbcHours);
    crc = abcXorWords(crc, abc_slot_hour, kAbcHours);
    crc ^= r_clean_u32;
    crc = abcXorBytes(crc, abc_slot_fresh, kAbcHours);
    crc ^= (uint32_t)cur_fresh_u8;
    crc ^= rise_hour_u32;
    crc ^= seed_hour_u32;
    if (crc != crc_file) {
        abcClearRing();
        debug_outln_error(F("BME680 VOC ABC ignored (checksum)"));
        return;
    }
    if (r_clean_u32 > 0) {
        abc_r_clean = (float)r_clean_u32;
    }
    abc_cur_fresh = (cur_fresh_u8 != 0);
    abc_rise_hour = rise_hour_u32;
    abc_seed_hour = seed_hour_u32;
    uint32_t now_hour = 0;
    if (abcUnixHour(&now_hour)) {
        if (abc_cur_hour > now_hour) {
            for (uint8_t i = 0; i < kAbcHours; i++) {
                if (abc_slot_hour[i] > now_hour) {
                    abc_slot[i] = 0;
                    abc_slot_hour[i] = 0;
                    abc_slot_fresh[i] = kAbcHourUnknown;
                }
            }
            abc_cur_hour = now_hour;
            abc_cur_max = 0;
            abc_cur_fresh = false;
        }
        if (abc_rise_hour > now_hour) {
            abc_rise_hour = now_hour;
        }
        if (abc_seed_hour > now_hour) {
            abc_seed_hour = now_hour;
        }
        for (uint8_t i = 0; i < kAbcHours; i++) {
            if (abc_slot[i] > 0 && !abcHourInWindow(abc_slot_hour[i], now_hour, kAbcHours)) {
                abc_slot[i] = 0;
                abc_slot_hour[i] = 0;
                abc_slot_fresh[i] = kAbcHourUnknown;
            }
        }
    }
    abcRefreshClean();
    if (abc_r_clean > 0.0f) {
        abc_from_file = true;
    }
    debug_outln_info(F("BME680 VOC ABC loaded"),
        String(F("Rclean=")) + String((uint32_t)(abc_r_clean + 0.5f)) +
        F(" Rtgt=") + String(abc_r_target));
    if (abc_dirty) {
        persistVocAbc();
    }
}

void BME680Sensor::persistVocAbc() {
    if (!abc_dirty) {
        return;
    }
    if (!SPIFFS.begin(false)) {
        return;
    }
    File f = SPIFFS.open(F("/voc_abc.bin"), "w");
    if (!f) {
        debug_outln_error(F("BME680 VOC ABC save failed"));
        return;
    }
    const uint32_t magic = kAbcMagic;
    const uint32_t r_clean_u32 = (abc_r_clean > 0.0f) ? (uint32_t)(abc_r_clean + 0.5f) : 0u;
    const uint8_t cur_fresh_u8 = abc_cur_fresh ? 1 : 0;
    uint32_t crc = magic ^ abc_cur_hour ^ abc_cur_max ^ r_clean_u32;
    crc = abcXorWords(crc, abc_slot, kAbcHours);
    crc = abcXorWords(crc, abc_slot_hour, kAbcHours);
    crc = abcXorBytes(crc, abc_slot_fresh, kAbcHours);
    crc ^= (uint32_t)cur_fresh_u8;
    crc ^= abc_rise_hour;
    crc ^= abc_seed_hour;
    if (f.write((const uint8_t *)&magic, 4) != 4 ||
        f.write((const uint8_t *)&abc_cur_hour, 4) != 4 ||
        f.write((const uint8_t *)&abc_cur_max, 4) != 4 ||
        f.write((const uint8_t *)abc_slot, sizeof(abc_slot)) != sizeof(abc_slot) ||
        f.write((const uint8_t *)abc_slot_hour, sizeof(abc_slot_hour)) != sizeof(abc_slot_hour) ||
        f.write((const uint8_t *)&r_clean_u32, 4) != 4 ||
        f.write(abc_slot_fresh, kAbcHours) != kAbcHours ||
        f.write(&cur_fresh_u8, 1) != 1 ||
        f.write((const uint8_t *)&abc_rise_hour, 4) != 4 ||
        f.write((const uint8_t *)&abc_seed_hour, 4) != 4 ||
        f.write((const uint8_t *)&crc, 4) != 4) {
        f.close();
        debug_outln_error(F("BME680 VOC ABC save failed"));
        return;
    }
    f.close();
    abc_dirty = false;
}
