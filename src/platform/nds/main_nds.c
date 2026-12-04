// Super Mario Bros. for Nintendo DS.
//
// The game logic runs in the C core (src/smbcore). This frontend maps the NES
// picture straight onto the DS 2D hardware instead of drawing it in software:
//   * top screen    - the playfield: NES nametables -> one 512x256 tiled BG with
//                     hardware scrolling, NES OAM -> DS sprites (no 8-per-line
//                     sprite limit, so no flicker).
//   * bottom screen - the status bar, redrawn at 2x with the game's own font,
//                     plus lives, power-up, pause and title information.
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "smbcore/mario.h"
#include "platform/palette_builtin.h"
#ifdef SMB_NDS_AUDIO
#include "audio_nds.h"
#endif

extern const u8 _binary_nds_data_smb_nes_start[];
extern const u8 _binary_nds_data_smb_nes_end[];

// NES RAM addresses used by the bottom screen (SMB1).
enum {
  RAM_PLAYER_Y_HIGH = 0x00B5,
  RAM_PLAYER_Y = 0x00CE,
  RAM_CURRENT_PLAYER = 0x0753,
  RAM_PLAYER_STATUS = 0x0756,
  RAM_LIVES = 0x075A,
  RAM_LEVEL = 0x075C,
  RAM_WORLD = 0x075F,
  RAM_OPER_MODE = 0x0770,
  RAM_PAUSE = 0x0776,
  RAM_TOP_SCORE = 0x07D7,     // 6 digits
  RAM_SCORE_MARIO = 0x07DD,   // 6 digits
  RAM_SCORE_LUIGI = 0x07E3,   // 6 digits
  RAM_COINS_MARIO = 0x07ED,   // 2 digits
  RAM_COINS_LUIGI = 0x07F3,   // 2 digits
  RAM_TIMER = 0x07F8,         // 3 digits
  ROM_PLAYER_GFX = 0xEE17,    // PlayerGraphicsTable (NTSC layout)
};
enum { OPER_TITLE = 0, OPER_GAME = 1, OPER_VICTORY = 2, OPER_GAMEOVER = 3 };

static struct SMB_state *game;
static size_t rom_pos;
static struct SMB_buttons keys;
static u8 chr[0x2000];
static u16 nes_rgb15[64];

// ---------------------------------------------------------------------------
// ROM access (the ROM is linked into the binary)

static size_t rom_size(void) {
  return (size_t)(_binary_nds_data_smb_nes_end - _binary_nds_data_smb_nes_start);
}
static bool rom_read(void *unused, u8 *dest, size_t size) {
  (void)unused;
  if (rom_pos > rom_size() || size > rom_size() - rom_pos) return false;
  memcpy(dest, _binary_nds_data_smb_nes_start + rom_pos, size);
  rom_pos += size;
  return true;
}
static bool rom_seek(void *unused, size_t offset) {
  (void)unused;
  if (offset > rom_size()) return false;
  rom_pos = offset;
  return true;
}

// ---------------------------------------------------------------------------
// Top screen: hardware tiles and sprites

#define BG_TILE_BASE_IDX 1   // BG tiles at +16 KiB, maps at +0 and +2 KiB
static u16 map_shadow[2][32 * 32] __attribute__((aligned(32)));
static u16 oam_shadow[128 * 4] __attribute__((aligned(32)));
static u16 bg_pal_shadow[64] __attribute__((aligned(4)));
static u16 obj_pal_shadow[64] __attribute__((aligned(4)));
static u16 shadow_scroll_x;
static int camera_y = 32;      // NES scanline shown at the top of the screen
static bool shadow_screen_on;

// NES 2bpp planar tile -> DS 4bpp packed tile (one u32 per row).
static void convert_tiles(const u8 *src, u32 *dst, int count) {
  for (int t = 0; t < count; ++t) {
    for (int y = 0; y < 8; ++y) {
      u8 p0 = src[t * 16 + y], p1 = src[t * 16 + y + 8];
      u32 row = 0;
      for (int x = 0; x < 8; ++x) {
        u32 v = ((p0 >> (7 - x)) & 1) | (((p1 >> (7 - x)) & 1) << 1);
        row |= v << (x * 4);
      }
      dst[t * 8 + y] = row;
    }
  }
}

static void load_patterns(void *unused, const u8 *chrrom) {
  (void)unused;
  memcpy(chr, chrrom, sizeof(chr));
  static u32 tiles[256 * 8] __attribute__((aligned(32)));
  convert_tiles(chrrom, tiles, 256);              // $0000: sprites
  DC_FlushRange(tiles, sizeof(tiles));
  dmaCopy(tiles, SPRITE_GFX, sizeof(tiles));
  convert_tiles(chrrom + 0x1000, tiles, 256);     // $1000: background
  DC_FlushRange(tiles, sizeof(tiles));
  dmaCopy(tiles, BG_TILE_RAM(BG_TILE_BASE_IDX), sizeof(tiles));
}

static void build_frame(void) {
  struct SMB_frame_info fi;
  SMB_get_frame_info(game, &fi);
  shadow_screen_on = fi.screen_on;
  shadow_scroll_x = fi.scroll_x;

  // NES colour 0 of every palette is the shared backdrop ($3F00 / $3F10).
  bg_pal_shadow[0] = nes_rgb15[fi.palette[0x10] & 63];
  for (int p = 0; p < 4; ++p) {
    for (int k = 1; k < 4; ++k) {
      bg_pal_shadow[p * 16 + k] = nes_rgb15[fi.palette[p * 4 + k] & 63];
      obj_pal_shadow[p * 16 + k] = nes_rgb15[fi.palette[0x10 + p * 4 + k] & 63];
    }
  }

  // Both nametables, 32x30 tiles each, with attribute-table palettes.
  for (int n = 0; n < 2; ++n) {
    const u8 *nt = fi.nametables + n * 0x400;
    u16 *dst = map_shadow[n];
    for (int r = 0; r < 30; ++r) {
      const u8 *attr_row = nt + 0x3C0 + (r >> 2) * 8;
      int vshift = (r & 2) << 1;
      for (int c = 0; c < 32; ++c) {
        int pal = (attr_row[c >> 2] >> (vshift | (c & 2))) & 3;
        dst[r * 32 + c] = nt[r * 32 + c] | (pal << 12);
      }
    }
  }

  // Camera: show NES lines 32..223 normally, slide down to 48..239 while the
  // player is near the ground so both rows of floor and pits stay visible.
  int target = 32;
  const u8 *ram = SMB_ram(game);
  if (ram[RAM_OPER_MODE] == OPER_GAME) {
    target = 48;
    if (ram[RAM_PLAYER_Y_HIGH] == 1 && ram[RAM_PLAYER_Y] < 136) target = 32;
  }
  if (camera_y < target) ++camera_y;
  else if (camera_y > target) --camera_y;

  // Sprites. DS OAM order matches NES priority (lower index on top), and NES
  // "behind background" sprites map to a DS priority below the BG layer.
  for (int i = 0; i < 64; ++i) {
    const u8 *s = fi.oam + i * 4;
    u16 *o = oam_shadow + i * 4;
    int y = s[0] + 1 - camera_y;
    if (s[0] >= 0xEF || y <= -8 || y >= 192) {
      o[0] = ATTR0_DISABLED;
      continue;
    }
    u8 attr = s[2];
    o[0] = (y & 0xFF) | ATTR0_COLOR_16 | ATTR0_SQUARE;
    o[1] = s[3] | ATTR1_SIZE_8 | ((attr & 0x40) ? ATTR1_FLIP_X : 0) |
           ((attr & 0x80) ? ATTR1_FLIP_Y : 0);
    o[2] = s[1] | ATTR2_PRIORITY((attr & 0x20) ? 2 : 0) | ATTR2_PALETTE(attr & 3);
  }
}

// Called during VBlank: push the prepared frame to the hardware.
static void present_frame(void) {
  if (shadow_screen_on) {
    REG_DISPCNT = MODE_0_2D | DISPLAY_BG0_ACTIVE | DISPLAY_SPR_ACTIVE | DISPLAY_SPR_1D;
  } else {
    REG_DISPCNT = MODE_0_2D;
  }
  DC_FlushRange(map_shadow, sizeof(map_shadow));
  DC_FlushRange(oam_shadow, sizeof(oam_shadow));
  dmaCopy(map_shadow, BG_MAP_RAM(0), sizeof(map_shadow));
  dmaCopy(oam_shadow, OAM, sizeof(oam_shadow));
  // Palette RAM only accepts 16/32-bit writes, so no memcpy here.
  for (int i = 0; i < 64; ++i) {
    BG_PALETTE[i] = bg_pal_shadow[i];
    SPRITE_PALETTE[i] = obj_pal_shadow[i];
  }
  REG_BG0HOFS = shadow_scroll_x;
  REG_BG0VOFS = camera_y;
}

// ---------------------------------------------------------------------------
// Bottom screen: 8bpp bitmap redrawn only when its content changes

enum {
  COL_BACKDROP = 0,      // follows the level's sky colour
  COL_NES = 1,           // 1..64: NES palette
  COL_PANEL = 100,
  COL_PANEL_EDGE,
  COL_TEXT,
  COL_SHADOW,
  COL_GOLD,
  COL_DIM,
  COL_ICON = 120,        // 120..123: live player palette, 124..127: coin
};

static u8 sub_fb[256 * 192] __attribute__((aligned(32)));
static u16 *sub_vram;
static u8 hud_last[64];

static void fill_rect(int x, int y, int w, int h, u8 c) {
  for (int j = y; j < y + h; ++j) memset(sub_fb + j * 256 + x, c, w);
}

static void panel(int x, int y, int w, int h) {
  fill_rect(x, y, w, h, COL_PANEL_EDGE);
  fill_rect(x + 2, y + 2, w - 4, h - 4, COL_PANEL);
}

// Draw one CHR tile scaled by `scale`. colours[v] for pixel value v (0 = skip).
static void draw_chr(int tile, int x, int y, int scale, bool hflip, const u8 colours[4]) {
  const u8 *t = chr + tile * 16;
  for (int ty = 0; ty < 8; ++ty) {
    for (int tx = 0; tx < 8; ++tx) {
      int sx = hflip ? 7 - tx : tx;
      int v = ((t[ty] >> (7 - sx)) & 1) | (((t[ty + 8] >> (7 - sx)) & 1) << 1);
      if (!v) continue;
      int px = x + tx * scale, py = y + ty * scale;
      if (px < 0 || py < 0 || px + scale > 256 || py + scale > 192) continue;
      fill_rect(px, py, scale, scale, colours[v]);
    }
  }
}

static int font_tile(char ch) {
  if (ch >= '0' && ch <= '9') return 0x100 + (ch - '0');
  if (ch >= 'A' && ch <= 'Z') return 0x10A + (ch - 'A');
  switch (ch) {
  case '-': return 0x128;
  case '*': return 0x129;   // the game's "x" multiplication sign
  case '!': return 0x12B;
  default: return -1;
  }
}

// Text with a drop shadow, using the game's own font.
static void text(int x, int y, int scale, u8 colour, const char *s) {
  const u8 shadow[4] = {0, COL_SHADOW, COL_SHADOW, COL_SHADOW};
  const u8 fg[4] = {0, colour, colour, colour};
  for (int i = 0; s[i]; ++i) {
    int t = font_tile(s[i]);
    if (t < 0) continue;
    draw_chr(t, x + i * 8 * scale + scale, y + scale, scale, false, shadow);
    draw_chr(t, x + i * 8 * scale, y, scale, false, fg);
  }
}

static void text_centered(int y, int scale, u8 colour, const char *s) {
  text((256 - (int)strlen(s) * 8 * scale) / 2, y, scale, colour, s);
}

static void digits(char *out, const u8 *src, int n) {
  for (int i = 0; i < n; ++i) out[i] = '0' + (src[i] % 10);
  out[n] = 0;
}

static void draw_player_icon(int x, int y, bool big) {
  // PlayerGraphicsTable: 8 tiles (2 wide x 4 tall). Small standing at $B8,
  // big standing at $C8 (same offsets as PlayerGfxTblOffsets).
  const u8 *table = SMB_ram(game) + ROM_PLAYER_GFX + (big ? 0xC8 : 0xB8);
  const u8 colours[4] = {0, COL_ICON + 1, COL_ICON + 2, COL_ICON + 3};
  for (int i = 0; i < 8; ++i) {
    if (table[i] == 0xFC) continue;  // empty tile
    // Like the game, a row that repeats the same tile is mirrored on the right
    // (symmetric legs/body of the standing poses).
    bool mirror = (i & 1) && table[i] == table[i - 1];
    draw_chr(table[i], x + (i & 1) * 16, y + (i >> 1) * 16, 2, mirror, colours);
  }
}

static void update_bottom_screen(bool force) {
  const u8 *ram = SMB_ram(game);
  struct SMB_frame_info fi;
  SMB_get_frame_info(game, &fi);
  const bool luigi = ram[RAM_CURRENT_PLAYER] != 0;

  // Everything the screen shows; redraw only when this changes.
  u8 sig[64] = {0};
  int n = 0;
  sig[n++] = ram[RAM_OPER_MODE];
  sig[n++] = ram[RAM_PAUSE] & 1;
  sig[n++] = luigi;
  sig[n++] = ram[RAM_PLAYER_STATUS];
  sig[n++] = ram[RAM_LIVES];
  sig[n++] = ram[RAM_WORLD];
  sig[n++] = ram[RAM_LEVEL];
  memcpy(sig + n, ram + RAM_TOP_SCORE, 36); n += 36;  // all display digits
  sig[n++] = fi.palette[0x10];
  memcpy(sig + n, fi.palette + 0x11, 3); n += 3;      // player colours
  memcpy(sig + n, fi.palette + 0x0D, 3); n += 3;      // coin colours
  if (!force && memcmp(sig, hud_last, sizeof(sig)) == 0) return;
  memcpy(hud_last, sig, sizeof(sig));

  // Palette: sky follows the game, icons use the live NES colours.
  BG_PALETTE_SUB[COL_BACKDROP] = nes_rgb15[fi.palette[0x10] & 63];
  for (int k = 1; k < 4; ++k) {
    BG_PALETTE_SUB[COL_ICON + k] = nes_rgb15[fi.palette[0x10 + k] & 63];
    BG_PALETTE_SUB[COL_ICON + 4 + k] = nes_rgb15[fi.palette[0x0C + k] & 63];
  }

  memset(sub_fb, COL_BACKDROP, sizeof(sub_fb));
  const int mode = ram[RAM_OPER_MODE];
  char buf[16];

  if (mode == OPER_TITLE) {
    panel(16, 16, 224, 72);
    text_centered(28, 2, COL_TEXT, "SUPER MARIO");
    text_centered(52, 2, COL_GOLD, "BROS");
    panel(16, 100, 224, 76);
    text_centered(110, 1, COL_TEXT, "A-X SALTO   B-Y CORSA");
    text_centered(124, 1, COL_TEXT, "SELECT SCEGLI GIOCATORI");
    text_centered(138, 1, COL_TEXT, "START GIOCA - PAUSA");
    text_centered(156, 1, COL_GOLD, "TOCCA LO SCHERMO PER PAUSA");
    digits(buf, ram + RAM_TOP_SCORE, 6);
    text(48, 178, 1, COL_DIM, "RECORD");
    text(112, 178, 1, COL_DIM, buf);
  } else {
    // Player, score and coins.
    panel(4, 4, 140, 92);
    text(14, 12, 2, COL_TEXT, luigi ? "LUIGI" : "MARIO");
    digits(buf, ram + (luigi ? RAM_SCORE_LUIGI : RAM_SCORE_MARIO), 6);
    text(14, 34, 2, COL_TEXT, buf);
    const u8 coin_colours[4] = {0, COL_ICON + 5, COL_ICON + 6, COL_ICON + 7};
    draw_chr(0x12E, 14, 62, 3, false, coin_colours);
    digits(buf, ram + (luigi ? RAM_COINS_LUIGI : RAM_COINS_MARIO), 2);
    char coins[8] = "*";
    strcat(coins, buf);
    text(44, 64, 2, COL_TEXT, coins);

    // World and time.
    panel(148, 4, 104, 92);
    text(158, 12, 2, COL_TEXT, "MONDO");
    buf[0] = '1' + ram[RAM_WORLD] % 9;
    buf[1] = '-';
    buf[2] = '1' + ram[RAM_LEVEL] % 9;
    buf[3] = 0;
    text(174, 34, 2, COL_GOLD, buf);
    text(158, 60, 1, COL_TEXT, "TEMPO");
    digits(buf, ram + RAM_TIMER, 3);
    text(178, 72, 2, COL_TEXT, buf);

    // Lives and power-up.
    panel(4, 100, 248, 68);
    const u8 status = ram[RAM_PLAYER_STATUS];
    const bool big = status != 0;
    draw_player_icon(16, 102, big);
    // NumberofLives is 0-based and wraps to $FF on game over.
    int lives = ram[RAM_LIVES] >= 0x80 ? 0 : ram[RAM_LIVES] + 1;
    if (lives > 99) lives = 99;
    buf[0] = '*';
    if (lives >= 10) { buf[1] = '0' + lives / 10; buf[2] = '0' + lives % 10; buf[3] = 0; }
    else { buf[1] = '0' + lives; buf[2] = 0; }
    text(56, 114, 2, COL_TEXT, buf);
    text(56, 140, 1, COL_GOLD, status == 2 ? "FUOCO" : big ? "SUPER" : "NORMALE");
    text(132, 112, 1, COL_DIM, "RECORD");
    digits(buf, ram + RAM_TOP_SCORE, 6);
    text(132, 124, 2, COL_TEXT, buf);

    if (mode == OPER_GAMEOVER) {
      text_centered(173, 2, COL_TEXT, "GAME OVER");
    } else if (ram[RAM_PAUSE] & 1) {
      text_centered(173, 2, COL_GOLD, "PAUSA");
    } else {
      text_centered(178, 1, COL_DIM, "TOCCA PER PAUSA");
    }
  }

  DC_FlushRange(sub_fb, sizeof(sub_fb));
  dmaCopy(sub_fb, sub_vram, sizeof(sub_fb));
}

static void init_bottom_screen(void) {
  videoSetModeSub(MODE_5_2D | DISPLAY_BG3_ACTIVE);
  vramSetBankC(VRAM_C_SUB_BG);
  int bg = bgInitSub(3, BgType_Bmp8, BgSize_B8_256x256, 0, 0);
  bgUpdate();  // write the identity affine matrix for the bitmap layer
  sub_vram = bgGetGfxPtr(bg);
  for (int i = 0; i < 64; ++i) BG_PALETTE_SUB[COL_NES + i] = nes_rgb15[i];
  BG_PALETTE_SUB[COL_PANEL] = RGB15(3, 3, 6);
  BG_PALETTE_SUB[COL_PANEL_EDGE] = RGB15(31, 31, 31);
  BG_PALETTE_SUB[COL_TEXT] = RGB15(31, 31, 31);
  BG_PALETTE_SUB[COL_SHADOW] = RGB15(0, 0, 0);
  BG_PALETTE_SUB[COL_GOLD] = RGB15(31, 24, 6);
  BG_PALETTE_SUB[COL_DIM] = RGB15(20, 20, 24);
}

// ---------------------------------------------------------------------------

static void joy(void *unused, struct SMB_buttons *out) {
  (void)unused;
  *out = keys;
}
static void load_palette(void *unused, const u8 *indices) {
  (void)unused;
  (void)indices;  // read through SMB_get_frame_info() instead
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
  videoSetModeSub(MODE_0_2D);
  vramSetBankC(VRAM_C_SUB_BG);
  consoleDemoInit();
  iprintf("\n  Super Mario Bros. DS\n\n  ERRORE:\n  %s\n", why);
  while (1) swiWaitForVBlank();
}

int main(void) {
  powerOn(POWER_ALL_2D);
  lcdMainOnTop();
  for (int i = 0; i < 64; ++i) {
    const u8 *p = PALETTE_BUILTIN[i];
    nes_rgb15[i] = RGB15(p[0] >> 3, p[1] >> 3, p[2] >> 3);
  }

  // Top screen: BG0 = 64x32 tile map (two NES nametables), 4bpp, plus sprites.
  vramSetBankA(VRAM_A_MAIN_BG);
  vramSetBankB(VRAM_B_MAIN_SPRITE);
  REG_DISPCNT = MODE_0_2D;
  REG_BG0CNT = BG_64x32 | BG_COLOR_16 | BG_MAP_BASE(0) |
               BG_TILE_BASE(BG_TILE_BASE_IDX) | BG_PRIORITY(1);
  for (int i = 0; i < 128; ++i) oam_shadow[i * 4] = ATTR0_DISABLED;
  memset(map_shadow, 0, sizeof(map_shadow));

  const u8 *header = _binary_nds_data_smb_nes_start;
  if (rom_size() < 16 + 32768 + 8192 || memcmp(header, "NES\x1a", 4) ||
      header[4] != 2 || header[5] != 1)
    fail("Serve la ROM di Super\n  Mario Bros. (NROM 32K+8K)");

  game = malloc(SMB_state_size());
  if (!game) fail("Memoria insufficiente");
  struct SMB_callbacks cb = {0};
  cb.read_rom_bytes = rom_read;
  cb.seek_rom = rom_seek;
  cb.update_pattern_tables = load_patterns;
  cb.update_palette = load_palette;
  cb.draw_tile = NULL;  // hardware rendering: tile enumeration is not needed
  cb.joy1 = joy;
#ifdef SMB_NDS_AUDIO
  if (!nds_audio_init()) fail("Errore inizializzazione audio");
  cb.apu_write_register = apu_write;
  cb.apu_end_frame = apu_end;
#endif
  if (!SMB_state_init(game, &cb) || SMB_which_game(game) != GAME_SMB1)
    fail("ROM non riconosciuta.\n  Usa Super Mario Bros.\n  NES USA/Giappone o Europa.");

  init_bottom_screen();
  update_bottom_screen(true);

  int touch_start = 0;
  while (1) {
    swiWaitForVBlank();
    present_frame();

    scanKeys();
    u32 held = keysHeld();
    // Tapping the touch screen presses START (pause / resume / start game).
    if (keysDown() & KEY_TOUCH) touch_start = 3;
    keys = (struct SMB_buttons){0};
    keys.u = !!(held & KEY_UP);
    keys.d = !!(held & KEY_DOWN);
    keys.l = !!(held & KEY_LEFT);
    keys.r = !!(held & KEY_RIGHT);
    keys.a = !!(held & (KEY_A | KEY_X));
    keys.b = !!(held & (KEY_B | KEY_Y));
    keys.select = !!(held & KEY_SELECT);
    keys.start = !!(held & KEY_START) || touch_start > 0;
    if (touch_start > 0) --touch_start;

    SMB_tick(game);
    build_frame();
    update_bottom_screen(false);
  }
}
