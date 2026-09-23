#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "smbcore/mario.h"
#include "platform/palette_builtin.h"
#ifdef SMB_NDS_AUDIO
#include "audio_nds.h"
#endif

#define W 256
#define H 240
// Render directly at the DS resolution; map source NES rows to visible rows.
static u8 visible[W * 192] __attribute__((aligned(32)));
static signed short visible_row[H];
static u8 patterns[512][8][8];
static u8 pal[32];
static struct SMB_state *game;
extern const u8 _binary_nds_data_smb_nes_start[];
extern const u8 _binary_nds_data_smb_nes_end[];
static size_t rom_pos;
static struct SMB_buttons keys;

static void set_view(bool pixel_view) {
  for (int y = 0; y < H; ++y) visible_row[y] = -1;
  for (int y = 0; y < 192; ++y) {
    int src_y = pixel_view ? (y < 32 ? y : y + 48) : y * 5 / 4;
    visible_row[src_y] = y;
  }
}

static bool rom_read(void *unused, u8 *dest, size_t size) {
  (void)unused;
  size_t length = (size_t)(_binary_nds_data_smb_nes_end - _binary_nds_data_smb_nes_start);
  if (rom_pos > length || size > length - rom_pos) return false;
  memcpy(dest, _binary_nds_data_smb_nes_start + rom_pos, size);
  rom_pos += size;
  return true;
}
static bool rom_seek(void *unused, size_t offset) {
  (void)unused;
  if (offset > (size_t)(_binary_nds_data_smb_nes_end - _binary_nds_data_smb_nes_start)) return false;
  rom_pos = offset;
  return true;
}
static void load_patterns(void *unused, const u8 *chr) {
  (void)unused;
  for (int t = 0; t < 512; ++t)
    for (int y = 0; y < 8; ++y)
      for (int x = 0; x < 8; ++x)
        patterns[t][y][x] = ((chr[t * 16 + y] >> (7 - x)) & 1) |
          (((chr[t * 16 + y + 8] >> (7 - x)) & 1) << 1);
}
static void load_palette(void *unused, const u8 *indices) {
  (void)unused;
  memcpy(pal, indices, 32);
}
static void draw_tile(void *unused, const struct SMB_tile tile) {
  (void)unused;
  if ((unsigned)tile.tileidx >= 512 || (unsigned)tile.paletteidx >= 8) return;
  // The core submits both side-by-side nametables. Usually one whole
  // nametable is outside the 256-pixel viewport: reject its tiles up front.
  if (tile.x <= -8 || tile.x >= W || tile.y <= -8 || tile.y >= H) return;
  const u8 *tile_pixels = &patterns[tile.tileidx][0][0];
  const u8 *tile_palette = &pal[tile.paletteidx * 4];
  if ((unsigned)tile.x <= W - 8 && (unsigned)tile.y <= H - 8) {
    // Most tiles are fully inside the viewport: avoid 64 bounds checks.
    for (int y = 0; y < 8; ++y) {
      int row = visible_row[tile.y + (tile.flip_vert ? 7 - y : y)];
      if (row < 0) continue;
      u8 *dst = visible + row * W + tile.x;
      const u8 *src = tile_pixels + y * 8;
      if (!tile.flip_horz) {
        for (int x = 0; x < 8; ++x)
          if (src[x]) dst[x] = (tile_palette[src[x]] & 63) + 1;
      } else {
        for (int x = 0; x < 8; ++x)
          if (src[x]) dst[7 - x] = (tile_palette[src[x]] & 63) + 1;
      }
    }
    return;
  }
  for (int y = 0; y < 8; ++y) {
    int dy = tile.y + (tile.flip_vert ? 7 - y : y);
    if ((unsigned)dy >= H) continue;
    int row = visible_row[dy];
    if (row < 0) continue;
    for (int x = 0; x < 8; ++x) {
      int dx = tile.x + (tile.flip_horz ? 7 - x : x);
      if ((unsigned)dx >= W) continue;
      u8 pixel = patterns[tile.tileidx][y][x];
      if (pixel) visible[row * W + dx] = (pal[tile.paletteidx * 4 + pixel] & 63) + 1;
    }
  }
}
static void joy(void *unused, struct SMB_buttons *out) {
  (void)unused;
  *out = keys;
}
static void joy2(void *unused, struct SMB_buttons *out) {
  (void)unused;
  *out = (struct SMB_buttons){0};
}
#ifdef SMB_NDS_AUDIO
static void apu_write(void *unused, u16 addr, u8 value) {
  (void)unused;
  nds_audio_write(addr, value);
}
static void apu_end(void *unused) {
  (void)unused;
  nds_audio_end_frame();
}
#endif
static void fail(const char *why) {
  iprintf("ERRORE: %s\n", why);
  while (1) swiWaitForVBlank();
}
int main(void) {
  powerOn(POWER_ALL_2D);
  videoSetMode(MODE_5_2D);
  vramSetBankA(VRAM_A_MAIN_BG);
  int upper_bg = bgInit(2, BgType_Bmp8, BgSize_B8_256x256, 0, 0);
  videoSetModeSub(MODE_0_2D);
  vramSetBankC(VRAM_C_SUB_BG);
  consoleDemoInit();
  iprintf("Super Mario Bros\nNintendo DS Port\nBy Francesco Pio Pipino\n\n");
  const size_t rom_size = (size_t)(_binary_nds_data_smb_nes_end - _binary_nds_data_smb_nes_start);
  const u8 *header = _binary_nds_data_smb_nes_start;
  if (rom_size < 16 + 32768 + 8192 || memcmp(header, "NES\x1a", 4) ||
      header[4] != 2 || header[5] != 1 || (header[6] & 0xf4) ||
      (header[7] & 0xf0)) fail("Serve ROM SMB1 NROM 32K+8K");
  game = malloc(SMB_state_size());
  if (!game) fail("Memoria insufficiente");
  struct SMB_callbacks cb = {0};
  cb.read_rom_bytes = rom_read;
  cb.seek_rom = rom_seek;
  cb.update_pattern_tables = load_patterns;
  cb.update_palette = load_palette;
  cb.draw_tile = draw_tile;
  cb.joy1 = joy;
  cb.joy2 = joy2;
#ifdef SMB_NDS_AUDIO
  if (!nds_audio_init()) fail("Errore inizializzazione audio");
  cb.apu_write_register = apu_write;
  cb.apu_end_frame = apu_end;
#endif
  if (!SMB_state_init(game, &cb) || SMB_which_game(game) != GAME_SMB1)
    fail("ROM SMB1 incompatibile");
  for (int i = 0; i < 64; ++i) {
    const u8 *p = PALETTE_BUILTIN[i];
    u16 color = RGB15(p[0] >> 3, p[1] >> 3, p[2] >> 3);
    BG_PALETTE[i + 1] = color;
  }
  bool paused = false;
  bool pixel_view = false;
  bool skip_next_render = false;
  set_view(pixel_view);
  while (1) {
    cpuStartTiming(0);
    scanKeys();
    u32 held = keysHeld();
    if (keysDown() & KEY_L) paused = !paused;
    if (keysDown() & KEY_R) {
      pixel_view = !pixel_view;
      set_view(pixel_view);
    }
    keys = (struct SMB_buttons){0};
    keys.u = !!(held & KEY_UP);
    keys.d = !!(held & KEY_DOWN);
    keys.l = !!(held & KEY_LEFT);
    keys.r = !!(held & KEY_RIGHT);
    keys.a = !!(held & (KEY_A | KEY_X));
    keys.b = !!(held & (KEY_B | KEY_Y));
    keys.select = !!(held & KEY_SELECT);
    keys.start = !!(held & KEY_START);
    if (!paused) {
      bool render_enabled = !skip_next_render;
      if (render_enabled) memset(visible, (pal[0x10] & 63) + 1, sizeof(visible));
      // The core skips tile enumeration entirely when its callback is absent.
      SMB_set_draw_callback(game, render_enabled ? draw_tile : NULL);
      SMB_tick(game);
      if (render_enabled) {
        DC_FlushRange(visible, sizeof(visible));
        dmaCopy(visible, bgGetGfxPtr(upper_bg), sizeof(visible));
      }
      unsigned us = timerTicks2usec(cpuEndTiming());
      // The old unconditional VBlank wait doubled a frame just over 16 ms
      // to about 33 ms. Wait only when we actually finish early.
      if (us < 15000) swiWaitForVBlank();
      skip_next_render = us > 16600 && render_enabled;
    } else {
      cpuEndTiming();
      swiWaitForVBlank();
    }
  }
}
