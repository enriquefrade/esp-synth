// Host implementation of the ST7305 driver class (see emulator/shim/display/ST7305_U8g2.h).
// U8g2 runs unchanged; this file only receives its tiles.

#include "display/ST7305_U8g2.h"

#include <stdlib.h>
#include <string.h>

#include "emu_hw.h"

namespace {

constexpr int kWidth = emu::kFrameWidth;    // 400
constexpr int kHeight = emu::kFrameHeight;  // 300
constexpr int kTileCols = kWidth / 8;       // 50
constexpr int kTileRows = (kHeight + 7) / 8;  // 38 (the last row is half used)

// One byte per pixel while U8g2 sends tiles; packed when the refresh completes.
uint8_t g_pixels[kHeight][kWidth];

u8x8_display_info_t g_info = {
  /* chip_enable_level = */ 0,
  /* chip_disable_level = */ 1,
  /* post_chip_enable_wait_ns = */ 0,
  /* pre_chip_disable_wait_ns = */ 0,
  /* reset_pulse_width_ms = */ 0,
  /* post_reset_wait_ms = */ 0,
  /* sda_setup_time_ns = */ 0,
  /* sck_pulse_width_ns = */ 0,
  /* sck_clock_hz = */ 0,
  /* spi_mode = */ 0,
  /* i2c_bus_clock_100kHz = */ 4,
  /* data_setup_time_ns = */ 0,
  /* write_pulse_width_ns = */ 0,
  /* tile_width = */ kTileCols,
  /* tile_height = */ kTileRows,
  /* default_x_offset = */ 0,
  /* flip_mode_x_offset = */ 0,
  /* pixel_width = */ kWidth,
  /* pixel_height = */ kHeight,
};

// A tile is 8 bytes; each byte is one 8-pixel column, least significant bit on top
// (u8g2_ll_hvline_vertical_top_lsb layout).
void copyTiles(const u8x8_tile_t *tile, int repeat) {
  for (int r = 0; r < repeat; r++) {
    for (int t = 0; t < tile->cnt; t++) {
      int tileX = tile->x_pos + r * tile->cnt + t;
      if (tileX >= kTileCols) continue;
      const uint8_t *col = tile->tile_ptr + t * 8;
      for (int cx = 0; cx < 8; cx++) {
        int x = tileX * 8 + cx;
        for (int bit = 0; bit < 8; bit++) {
          int y = tile->y_pos * 8 + bit;
          if (y < kHeight) g_pixels[y][x] = (col[cx] >> bit) & 1;
        }
      }
    }
  }
}

void publish() {
  static uint8_t packed[emu::kFrameBytes];
  memset(packed, 0, sizeof(packed));
  for (int y = 0; y < kHeight; y++) {
    for (int x = 0; x < kWidth; x++) {
      if (g_pixels[y][x]) packed[y * (kWidth / 8) + x / 8] |= (uint8_t)(0x80 >> (x % 8));
    }
  }
  emu::publishFrame(packed);
}

}  // namespace

ST7305_U8g2::ST7305_U8g2(int, int, int, int, int) {}

uint8_t ST7305_U8g2::displayCb(u8x8_t *u8x8, uint8_t msg, uint8_t arg_int, void *arg_ptr) {
  switch (msg) {
    case U8X8_MSG_DISPLAY_SETUP_MEMORY:
      u8x8_d_helper_display_setup_memory(u8x8, &g_info);
      return 1;
    case U8X8_MSG_DISPLAY_INIT:
      memset(g_pixels, 0, sizeof(g_pixels));
      return 1;
    case U8X8_MSG_DISPLAY_SET_POWER_SAVE:
    case U8X8_MSG_DISPLAY_SET_CONTRAST:
    case U8X8_MSG_DISPLAY_SET_FLIP_MODE:
      return 1;
    case U8X8_MSG_DISPLAY_DRAW_TILE:
      copyTiles(static_cast<const u8x8_tile_t *>(arg_ptr), arg_int ? arg_int : 1);
      return 1;
    case U8X8_MSG_DISPLAY_REFRESH:
      // u8g2_SendBuffer() sends every tile row, then this message: the frame is complete.
      publish();
      return 1;
    default:
      return 0;
  }
}

void ST7305_U8g2::begin(uint8_t tile_buf_height, const u8g2_cb_t *rotation) {
  (void)tile_buf_height;
  (void)rotation;  // modelled as a 400x300 R0 panel; see the header

  u8g2_t *u = u8g2_wrapper.getU8g2();
  u8x8_Setup(u8g2_GetU8x8(u), displayCb, u8x8_dummy_cb, u8x8_dummy_cb, u8x8_dummy_cb);

  size_t bufSize = (size_t)kTileCols * 8 * kTileRows;
  buf_ = static_cast<uint8_t *>(calloc(bufSize, 1));
  u8g2_SetupBuffer(u, buf_, kTileRows, u8g2_ll_hvline_vertical_top_lsb, U8G2_R0);
  u8g2_InitDisplay(u);
  u8g2_SetPowerSave(u, 0);
}
