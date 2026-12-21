#pragma once
#include <stdint.h>
#include <stddef.h>
using esp_err_t = int;
using gpio_num_t = int;
constexpr int ESP_OK = 0, ESP_ERR_INVALID_STATE = 0x103, I2S_GPIO_UNUSED = -1;
constexpr int I2S_STD_SLOT_LEFT = 1;
struct i2s_chan_config_t { int dma_desc_num, dma_frame_num; };
struct i2s_std_slot_config_t { int slot_mask; };
struct i2s_std_config_t {
  int clk_cfg;
  i2s_std_slot_config_t slot_cfg;
  struct {
    gpio_num_t mclk, bclk, ws, dout, din;
    struct { bool mclk_inv, bclk_inv, ws_inv; } invert_flags;
  } gpio_cfg;
};
#define I2S_CHANNEL_DEFAULT_CONFIG(port, role) i2s_chan_config_t{}
#define I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(bits, mode) i2s_std_slot_config_t{}
#define I2S_STD_CLK_DEFAULT_CONFIG(rate) (rate)
struct FakeRx { bool enabled = false; };
using i2s_chan_handle_t = FakeRx *;
extern int installError, pinError, startError, readError, samplePattern;
extern size_t readBytes;
inline int i2s_new_channel(const i2s_chan_config_t *, void *, i2s_chan_handle_t *rx) {
  if (!installError) *rx = new FakeRx;
  return installError;
}
inline int i2s_channel_init_std_mode(i2s_chan_handle_t, const i2s_std_config_t *) {
  return pinError;
}
inline int i2s_channel_enable(i2s_chan_handle_t rx) {
  rx->enabled = !startError;
  return startError;
}
inline int i2s_channel_disable(i2s_chan_handle_t rx) { rx->enabled = false; return 0; }
inline int i2s_del_channel(i2s_chan_handle_t rx) { delete rx; return 0; }
inline int i2s_channel_read(i2s_chan_handle_t rx, void *buffer, size_t size, size_t *read, unsigned) {
  if (!rx->enabled) return ESP_ERR_INVALID_STATE;
  auto *samples = static_cast<int32_t *>(buffer);
  for (size_t i = 0; i < size / sizeof(int32_t); ++i)
    samples[i] = samplePattern == 0 ? 0 : samplePattern == 1 ? 256 :
      samplePattern == 2 ? (i % 16 < 8 ? 131072 : -131072) : (i % 2 ? 2147483392 : INT32_MIN);
  *read = readBytes;
  return readError;
}
