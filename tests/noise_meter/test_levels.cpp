// Host test: A-weighted levels from synthetic tones, against the ICS-43434 calibration
// (94 dB SPL 1 kHz = −26 dBFS) and IEC 61672-1 A-weights. Signal check on raw frames.
#include "noise_levels.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

static int failures = 0;
#define CHECK_NEAR(value, expected, tol, what) do { \
  const double v_ = (value), e_ = (expected); \
  if (std::fabs(v_ - e_) > (tol)) { std::fprintf(stderr, "FAIL %s: %.2f, expected %.2f ± %.2f\n", what, v_, e_, (double)(tol)); failures++; } \
  else std::fprintf(stderr, "ok   %s: %.2f\n", what, v_); } while (0)
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s\n", #c); failures++; } } while (0)

// Amplitude of a sine that reads `spl` dB at 1 kHz on the ICS-43434 (full-scale units).
static double amplitudeFor(double spl) {
  const double dbfs = spl - 94.0 + NOISE_METER_MIC_SENSITIVITY_DBFS;
  return std::pow(10.0, dbfs / 20.0);
}

static NoiseLevelMeter tone(double freq, double amplitude, double seconds = 1.0) {
  NoiseLevelMeter m;
  const double fs = NOISE_METER_SAMPLE_RATE;
  const int settle = (int)(0.5 * fs), n = (int)(seconds * fs);
  for (int i = 0; i < settle; ++i) {
    if (i == settle / 2) m.restartSeed();
    m.push((float)(amplitude * std::sin(2 * M_PI * freq * i / fs)), false);
  }
  m.beginBlock();
  for (int i = settle; i < settle + n; ++i) m.push((float)(amplitude * std::sin(2 * M_PI * freq * i / fs)), true);
  return m;
}

int main() {
  CHECK_NEAR(tone(1000, amplitudeFor(94)).laeq(), 94.0, 0.05, "1 kHz at 94 dB SPL, LAeq");
  CHECK_NEAR(tone(1000, amplitudeFor(94)).lafmax(), 94.0, 0.3, "1 kHz at 94 dB SPL, LAFmax");
  CHECK_NEAR(tone(1000, amplitudeFor(40)).laeq(), 40.0, 0.05, "1 kHz at 40 dB SPL");
  // IEC 61672-1 Table 3 nominal A-weights, class 1 tolerance
  CHECK_NEAR(tone(100, amplitudeFor(94)).laeq(), 94.0 - 19.1, 1.0, "100 Hz, A = -19.1 dB");
  CHECK_NEAR(tone(250, amplitudeFor(94)).laeq(), 94.0 - 8.6, 1.0, "250 Hz, A = -8.6 dB");
  CHECK_NEAR(tone(4000, amplitudeFor(94)).laeq(), 94.0 + 1.0, 1.0, "4 kHz, A = +1.0 dB");
  CHECK_NEAR(tone(8000, amplitudeFor(94)).laeq(), 94.0 - 1.1, 1.5, "8 kHz, A = -1.1 dB");
  // Start-up: a tone switched on from silence; the seed skips the filter transient
  {
    NoiseLevelMeter m;
    const double fs = NOISE_METER_SAMPLE_RATE, a = amplitudeFor(40);
    for (int i = 0; i < 6144; ++i) {
      if (i == 6144 - 1024) m.restartSeed();
      m.push((float)(0.05 + a * std::sin(2 * M_PI * 1000 * i / fs)), false);  // DC step at start
    }
    m.beginBlock();
    for (int i = 6144; i < 6144 + 4096; ++i) m.push((float)(0.05 + a * std::sin(2 * M_PI * 1000 * i / fs)), true);
    CHECK_NEAR(m.laeq(), 40.0, 0.3, "after start-up, LAeq");
    CHECK_NEAR(m.lafmax(), 40.0, 0.5, "after start-up, LAFmax");
  }
  // A DC offset on the microphone does not count as sound
  {
    NoiseLevelMeter m;
    for (int i = 0; i < 24000; ++i) m.push(0.01f, false);
    m.beginBlock();
    for (int i = 0; i < 48000; ++i) m.push(0.01f, true);
    CHECK(m.laeq() < 10.0f);
  }
  // Short loud event: LAFmax rises, LAeq over the block much less
  {
    NoiseLevelMeter m;
    const double fs = NOISE_METER_SAMPLE_RATE, quiet = amplitudeFor(40), loud = amplitudeFor(90);
    for (int i = 0; i < 24000; ++i) m.push((float)(quiet * std::sin(2 * M_PI * 1000 * i / fs)), false);
    m.beginBlock();
    for (int i = 0; i < 48000; ++i) {
      const double a = (i >= 24000 && i < 24000 + 4800) ? loud : quiet;  // 100 ms burst
      m.push((float)(a * std::sin(2 * M_PI * 1000 * i / fs)), true);
    }
    CHECK_NEAR(m.laeq(), 90.0 + 10 * std::log10(0.1), 0.3, "100 ms 90 dB burst in 1 s, LAeq");
    CHECK(m.lafmax() > 87.0f && m.lafmax() < 90.5f);
  }
  // Signal check on raw 32-bit frames (24-bit samples in the upper bits)
  {
    std::vector<int32_t> f(2048, 0);
    CHECK(!noiseMeterFramesCarrySignal(f.data(), f.size()));
    for (auto &v : f) v = 256;
    CHECK(!noiseMeterFramesCarrySignal(f.data(), f.size()));
    for (size_t i = 0; i < f.size(); ++i) f[i] = (i % 16 < 8) ? 131072 : -131072;
    CHECK(noiseMeterFramesCarrySignal(f.data(), f.size()));
    for (size_t i = 0; i < f.size(); ++i) f[i] = (i % 2) ? 2147483392 : INT32_MIN;
    CHECK(!noiseMeterFramesCarrySignal(f.data(), f.size()));
    CHECK(!noiseMeterFramesCarrySignal(f.data(), 0));
  }
  if (failures) { std::fprintf(stderr, "%d failure(s)\n", failures); return 1; }
  std::fprintf(stderr, "PASS noise meter levels\n");
  return 0;
}
