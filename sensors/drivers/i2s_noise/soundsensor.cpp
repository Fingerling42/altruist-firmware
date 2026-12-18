/*--------------------------------------------------------------------
  This file is part of the TTN-Apeldoorn Sound Sensor.

  This code is free software:
  you can redistribute it and/or modify it under the terms of a Creative
  Commons Attribution-NonCommercial 4.0 International License
  (http://creativecommons.org/licenses/by-nc/4.0/) by
  TTN-Apeldoorn (https://www.thethingsnetwork.org/community/apeldoorn/) 

  The program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
  --------------------------------------------------------------------*/

/*!
 * \file SoundSensor.cpp
 * \author Marcel Meek, Remko Welling (remko@rfsee.nl)
 */

#ifdef ESP32

#include "soundsensor.h"
#if defined(ALTRUIST_BUILD_DEBUG)
#include "i2s_noise.h"
#include <esp_timer.h>
#endif
#include "arduinoFFT.h"
#include "../../../defines.h"

static gpio_num_t i2sPin(int pin) {
  return pin < 0 ? I2S_GPIO_UNUSED : static_cast<gpio_num_t>(pin);
}

static void i2sDeleteRx(i2s_chan_handle_t *rx, bool enabled) {
  if (!rx || !*rx) {
    return;
  }
  // IDF 6 logs an error if disable is called before enable.
  if (enabled) {
    (void)i2s_channel_disable(*rx);
  }
  (void)i2s_del_channel(*rx);
  *rx = nullptr;
}

SoundSensor::SoundSensor() {
  _fft = new arduinoFFT(_real, _imag, SAMPLES, SAMPLES);
  _runningDC = 0.0;
  _runningN = 0;
  _i2s = false;
}

SoundSensor::~SoundSensor(){
  i2sDeleteRx(&_rx, _i2s);
  delete _fft;
}

bool SoundSensor::begin(){
  i2sDeleteRx(&_rx, _i2s);
  _i2s = false;
  if (I2S_PIN_DIN < 0 || I2S_PIN_BCLK < 0 || I2S_PIN_WS < 0) {
    return false;
  }

  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan_cfg.dma_desc_num = 8;
  chan_cfg.dma_frame_num = 1024;
  _err = i2s_new_channel(&chan_cfg, nullptr, &_rx);
#if defined(ALTRUIST_BUILD_DEBUG)
  i2sDebugProbe().error = _err;
#endif
  if (_err != ESP_OK || !_rx) {
#if defined(ALTRUIST_BUILD_DEBUG)
    Serial.printf("Failed installing I2S driver: %d\r\n", _err);
#endif
    _rx = nullptr;
    return false;
  }

  i2s_std_slot_config_t slot_cfg =
      I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO);
  slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
  i2s_std_config_t std_cfg = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_FREQ),
      .slot_cfg = slot_cfg,
      .gpio_cfg = {
          .mclk = I2S_GPIO_UNUSED,
          .bclk = i2sPin(I2S_PIN_BCLK),
          .ws = i2sPin(I2S_PIN_WS),
          .dout = i2sPin(I2S_PIN_DOUT),
          .din = i2sPin(I2S_PIN_DIN),
          .invert_flags = {
              .mclk_inv = false,
              .bclk_inv = false,
              .ws_inv = false,
          },
      },
  };
  _err = i2s_channel_init_std_mode(_rx, &std_cfg);
#if defined(ALTRUIST_BUILD_DEBUG)
  i2sDebugProbe().error = _err;
#endif
  if (_err != ESP_OK) {
#if defined(ALTRUIST_BUILD_DEBUG)
    Serial.printf("Failed setting pin: %d\r\n", _err);
#endif
    i2sDeleteRx(&_rx, false);
    return false;
  }
  return true;
}

bool SoundSensor::start() {
  if (!_rx) {
    _i2s = false;
    return false;
  }
#if defined(ALTRUIST_BUILD_DEBUG)
  _debugStartError = i2s_channel_enable(_rx);
  _err = _debugStartError;
  i2sDebugProbe().error = _err;
#else
  _err = i2s_channel_enable(_rx);
#endif
  if (_err != ESP_OK && _err != ESP_ERR_INVALID_STATE) {
#if defined(ALTRUIST_BUILD_DEBUG)
    Serial.printf("Failed starting I2S: %d\r\n", _err);
#endif
    _i2s = false;
    return false;
  }
  _i2s = true;
  return true;
}

void SoundSensor::stop() {
  if (_rx && _i2s) {
    (void)i2s_channel_disable(_rx);
  }
  _i2s = false;
}

void SoundSensor::disable() {
  i2sDeleteRx(&_rx, _i2s);
  _i2s = false;
}

float* SoundSensor::readSamples(){
  // Read multiple samples at once and calculate the sound pressure
   
  size_t num_bytes_read = 0;
  if (!_rx) {
    return nullptr;
  }
  _err = i2s_channel_read(_rx, _samples, I2S_NOISE_BLOCK_BYTES, &num_bytes_read,
                          i2sNoiseReadTimeoutMs());

  const bool full = i2sNoiseReadBlockValid((int)_err, num_bytes_read, I2S_NOISE_BLOCK_BYTES);
#if defined(ALTRUIST_BUILD_DEBUG)
  auto &probe = i2sDebugProbe();
  probe.error = _debugStartError != ESP_OK ? _debugStartError : _err;
  probe.bytes = num_bytes_read;
  probe.expectedBytes = I2S_NOISE_BLOCK_BYTES;
  probe.hasSignal = full;
  const uint64_t readAt = static_cast<uint64_t>(esp_timer_get_time()) / 1000;
#endif
  if (!full) {
#if defined(ALTRUIST_BUILD_DEBUG)
    Serial.printf("I2S read failed err=%d bytes=%u expected=%u\r\n",
                  (int)_err, (unsigned)num_bytes_read, (unsigned)I2S_NOISE_BLOCK_BYTES);
    probe.record(readAt, false, false,
                 probe.error != ESP_OK ? "read_failed" : "short_read");
#endif
    return nullptr;
  }

  const bool activity = integerToFloat(_samples, _real, _imag, SAMPLES);
#if defined(ALTRUIST_BUILD_DEBUG)
  probe.record(readAt, true, activity, activity ? "activity" : "no_activity");
#else
  (void)activity;
#endif

  // apply HANN window, optimal for energy calculations
  _fft->Windowing(FFT_WIN_TYP_HANN, FFT_FORWARD);     // changed was FFT_WIN_TYP_FLT_TOP
 
  // do FFT processing
  _fft->Compute(FFT_FORWARD);

  // calculate energy in each bin
  calculateEnergy(_real, _imag, SAMPLES);

  // sum up energy in bin for each octave
  sumEnergy(_real, _energy);

  // Absolute SPL needs mean-square in ±1.0 FS units (REF_ENERGY in Measurement).
  // arduinoFFT forward transform is unnormalized: sum |X[k]|^2 = N * sum x[n]^2,
  // so mean-square = sum|X|^2 / N^2. Octave bins already cover the positive half
  // used by this pipeline; divide by N^2 here so quiet-room levels land near the
  // ICS-43434 expectation (~36-38 dBA).
  // Hann window mean power is 0.375 of true power → compensate by 1/0.375.
  const float FFT_ENERGY_TO_MS = 1.0f / ((float)SAMPLES * (float)SAMPLES);
  const float HANN_ENERGY_COMPENSATION = 2.6666667f;
  for (uint8_t i = 0; i < OCTAVES; i++) {
    _energy[i] *= FFT_ENERGY_TO_MS * HANN_ENERGY_COMPENSATION;
  }

  return _energy;
}

// Convert 24-bit I2S samples to float normalized to Full Scale ±1.0 (ICS-43434).
// DC removal kept for MEMS offset; absolute SPL uses FS = 2^23.
bool SoundSensor::integerToFloat(int32_t * samples, float *vReal, float *vImag, uint16_t size) {
#if defined(ALTRUIST_BUILD_DEBUG)
  auto &probe = i2sDebugProbe();
  bool unsaturated = false;
  if (probe.hasSignal) probe.signalMin = probe.signalMax = samples[0] >> 8;
#endif
  float sum = 0.0;
  // calculate offset
   for (uint16_t i = 0; i < size; i++) {
    int32_t val = (samples[i] >> 8);            // move 24 value bits on the correct place in a long
#if defined(ALTRUIST_BUILD_DEBUG)
    if (probe.hasSignal) {
      if (val < probe.signalMin) probe.signalMin = val;
      if (val > probe.signalMax) probe.signalMax = val;
      unsaturated = unsaturated || (val > -8388608 && val < 8388607);
    }
#endif
    vReal[i] = (float)val;
    sum += vReal[i];
  }
  float offs = sum / (float)size;   //dc component
  if( _runningN < 100)
    _runningN++;
  float newDC = _runningDC + (offs - _runningDC)/_runningN;
  _runningDC = newDC;

  const float FS = 8388608.0f;  // ±2^23 LSB full scale
  for (uint16_t i = 0; i < size; i++) {
    vReal[i] = (vReal[i] - newDC) / FS;
    vImag[i] = 0.0f;
  }
#if defined(ALTRUIST_BUILD_DEBUG)
  return probe.hasSignal && probe.signalMin < probe.signalMax && unsaturated;
#else
  return false;
#endif
}

// calculates energy from Re and Im parts and places it back in the Re part (Im part is zeroed)
void SoundSensor::calculateEnergy(float *vReal, float *vImag, uint16_t samples)
{
  for (uint16_t i = 0; i < samples; i++) {
    vReal[i] = sq(vReal[i]) + sq(vImag[i]);
    vImag[i] = 0.0;
  }
}

// sums up energy in whole octave bins
void SoundSensor::sumEnergy(const float *samples, float *energies) {

  // skip the first two bins
  int bin_size = 2;
  int bin = bin_size;
  for (int octave = 0; octave < OCTAVES; octave++){
    float sum = 0.0;
    for (int i = 0; i < bin_size; i++){
      sum += samples[bin++];
    }
    energies[octave] = sum;
    bin_size *= 2;
    //printf("octaaf=%d, bin=%d, sum=%f\n", octave, bin-1, sum);
  }
}

/*
// generate test sinus
static void generateSineWave( int32_t* samples, float amplitude, float freq) {
  float c = round( freq / (SAMPLE_FREQ / (float)SAMPLES)) / SAMPLES;     // put a multipe of complete sinewaves in buffer
  for ( int i = 0; i < BLOCK_SIZE; i++) {
    int32_t temp = 256 * amplitude * sin((float)i * c * twoPi );        // sine wave
    samples[i] = temp & 0xFFFFFF00;  // convert to WAV integers
  }
}
*/

#endif // ESP32
