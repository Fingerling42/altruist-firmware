// Exercise the real driver and UART adapter with a simulated I2C device.
#define ALTRUIST_INSIGHT
#define __I2C_H__
#define __SparkFun_SCD4x_ARDUINO_LIBARARY_H__
#define __SENSORS_NAMES_H__
#define SCD4X_SENSOR_NAME "SCD4x"
#define intl_h
#define INTL_CO2 "CO2"
#define debug_outln_error(...) ((void)0)
#include "Arduino.h"
#include <cassert>
#include <iostream>

uint64_t fakeNow = 20000;
FakeSerial Serial;
bool refuseStringReserve = false;
static bool ready = true;
struct I2cBusLock { bool ok() { return true; } };
void delay(unsigned long) {}
struct SCD4x {
  bool begin(bool, bool, bool, bool) { return true; }
  bool readMeasurement() { return ready; }
  uint16_t getCO2() { return 520; }
  float getTemperature() { return 24.5f; }
  float getHumidity() { return 45.5f; }
};
#include "sensors/scd4x_sensor.cpp"

int main() {
  SCD4xSensor sensor;
  sensor.debugPrepare();
  assert(sensor.begin());
  DynamicJsonDocument data(2048);
  for (bool ok : {true, false, true}) {
    ready = ok;
    sensor.fetch(data);
    assert(data["SCD4x"].size() == 1 && data["SCD4x"]["co2"]["value"] == 520);
    Serial.output.clear();
    sensor.debugSnapshotIfDue();
    DynamicJsonDocument snapshot(8192);
    assert(!deserializeJson(snapshot, Serial.output.c_str()));
    auto channel = snapshot["_observations"]["channels"]["main"];
    if (ok) {
      assert(channel["state"] == "ok");
      assert(snapshot["SCD4x"]["co2"]["value"] == 520);
      assert(snapshot["SCD4x"]["temperature"]["value"] == 24.5);
      assert(snapshot["SCD4x"]["humidity"]["value"] == 45.5);
    } else {
      assert(channel["reason"] == "scd4x_read_timeout");
    }
    std::cout << "measured_scd4x\t" << Serial.output;
    fakeNow += 300000;
  }
}
