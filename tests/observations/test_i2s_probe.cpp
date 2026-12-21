// Execute the bundled acquisition/helper/FFT path. Only the ESP I2S API is fake.
#include "sensors/drivers/i2s_noise/i2s_noise.h"
#include "sensors/i2s_noise_sensor.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
uint64_t fakeNow = 0;
FakeSerial Serial;
bool refuseStringReserve = false;
int installError = 0, pinError = 0, startError = 0, readError = 0, samplePattern = 2;
size_t readBytes = 8192;
#define CHECK(condition) do { if (!(condition)) { \
  std::cerr << __LINE__ << ": " << #condition << '\n'; std::exit(1); \
} } while (false)
static void read(const char *expected, bool transfer, bool activity) {
  auto prior = i2sDebugProbe();
  uint8_t maximum = 0;
  float mean = 0;
  fakeNow += 1000;
  const bool measured = fetchSensorI2sSound(&maximum, &mean);
  const auto &p = i2sDebugProbe();
  CHECK(std::string(p.result) == expected);
  CHECK(p.attempts == prior.attempts + 1);
  CHECK(p.transfers == prior.transfers + unsigned(transfer));
  CHECK(p.activity == prior.activity + unsigned(activity));
  if (activity) CHECK(measured && std::isfinite(mean));
  if (!transfer || samplePattern == 0) CHECK(!measured && maximum == 0 && mean == 0);
}
static void emit(I2SNoiseSensor &sensor) {
  Serial.output.clear();
  sensor.debugSnapshotIfDue();
  CHECK(!Serial.output.empty());
  std::cout << "measured_i2s\t" << Serial.output;
}

static void measureBlocks() {
  DynamicJsonDocument data(4096);
  I2SNoiseSensor sensor(30000);
  sensor.debugPrepare();
  sensor.debugSetSdsAvailable(true);
  CHECK(sensor.begin());
  emit(sensor);
  fakeNow += 30100;
  sensor.fetch(data);
  CHECK(sensor.jsonUpdated());
  CHECK(!data.containsKey("_observations"));
  emit(sensor);
  fakeNow += 1000;
  Sensor::debugSdsTransition(true);
  sensor.setSDSRunning(true);
  emit(sensor);
  fakeNow += 20000;
  sensor.fetch(data);
  CHECK(!sensor.jsonUpdated());
  sensor.setSDSRunning(false);
  Sensor::debugSdsTransition(false);
  emit(sensor);
  fakeNow += 1000;
  readBytes = 32;
  sensor.fetch(data);
  CHECK(!sensor.jsonUpdated());
  emit(sensor);
  fakeNow += 1000;
  readBytes = 8192;
  samplePattern = 0;
  sensor.fetch(data);
  CHECK(!sensor.jsonUpdated());
  emit(sensor);
  fakeNow += 1000;
  samplePattern = 2;
  sensor.fetch(data);
  CHECK(sensor.jsonUpdated());
  emit(sensor);
}

int main() {
  installError = -1; read("init_failed", false, false); installError = 0;
  pinError = -2; read("init_failed", false, false); pinError = 0;
  startError = -3; read("read_failed", false, false); startError = 0;
  CHECK(i2sDebugProbe().error == -3 && !i2sDebugProbe().hasSignal);
  readError = -4; read("read_failed", false, false); readError = 0;
  readBytes = 0; read("short_read", false, false);
  readBytes = 100; read("short_read", false, false);
  readBytes = 8192;
  samplePattern = 0; read("no_activity", true, false);
  samplePattern = 1; read("no_activity", true, false);
  samplePattern = 3; read("no_activity", true, false);
  samplePattern = 2; read("activity", true, true);
  startError = -7; read("read_failed", false, false); startError = 0;
  CHECK(i2sDebugProbe().error == -7 && i2sDebugProbe().bytes == 0);
  CHECK(!i2sDebugProbe().hasSignal && i2sDebugProbe().lastActivity < fakeNow);
  readError = -5; read("read_failed", false, false); readError = 0;
  read("activity", true, true);
  CHECK(i2sDebugProbe().lastActivity == fakeNow);
  measureBlocks();
  std::cerr << "PASS real I2S helper: install/pin/start/read errors, zero/short blocks, "
               "zero/constant/rail signals, full activity and recovery\n";
}
