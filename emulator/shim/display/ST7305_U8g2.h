#pragma once

// Host stand-in for the Waveshare ST7305 driver. Same interface as
// firmware/libraries/waveshare_rlcd/src/display/ST7305_U8g2.h, but instead of SPI it
// copies U8g2's tiles into a 400x300 framebuffer and publishes it on every refresh.
//
// The board uses a 300x400 panel with U8G2_R1. Here the panel is modelled directly as
// 400x300 with U8G2_R0, which is the same logical canvas the firmware draws on.

#include <stdint.h>

#include "U8g2lib.h"

class ST7305_U8g2 {
public:
  ST7305_U8g2(int sck = 11, int mosi = 12, int dc = 5, int cs = 40, int rst = 41);

  void begin(uint8_t tile_buf_height = 0, const u8g2_cb_t *rotation = U8G2_R0);

  U8G2 *getU8g2() { return &u8g2_wrapper; }

private:
  U8G2 u8g2_wrapper;
  uint8_t *buf_ = nullptr;

  static uint8_t displayCb(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr);
};
