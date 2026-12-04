// The start of something magical! ✨

#include "mario.h"
#include "base.h"
#include "interface.h"
#include "vars.h"

#include <string.h>

void smb1_Reset(void);
void smb1_NMI(void);

bool smb2j_load_file(struct SMB_state *state, const char *name);
void smb1_sync_data(void);
void smb1_set_world_and_level(u8 world, u8 level);

#ifdef SMB_NO_SMB2J
// SMB1-only builds (e.g. the Nintendo DS port) don't link the SMB2J core.
static void smb2j_Reset(void) {}
static void smb2j_NMI(void) {}
static void smb2j_sync_data(void) {}
static void smb2j_set_world_and_level(u8 world, u8 level) { (void)world; (void)level; }
#else
void smb2j_Reset(void);
void smb2j_NMI(void);
void smb2j_sync_data(void);
void smb2j_set_world_and_level(u8 world, u8 level);
#endif


struct sprite {
  struct SMB_tile tile;
  bool draw_behind;
};

static inline void transfer_sprite_data(struct sprite sprites[64], const u8 *data) {
  for (int i = 0; i < 64; i++) {
    sprites[i].tile.y = data[i * 4 + 0] + 1;
    sprites[i].tile.tileidx = data[i * 4 + 1];
    u8 attr = data[i * 4 + 2];
    sprites[i].tile.x = data[i * 4 + 3];

    sprites[i].tile.paletteidx = (attr & 0x03) + 4;
    sprites[i].tile.flip_horz = (attr & 0x40) != 0;
    sprites[i].tile.flip_vert = (attr & 0x80) != 0;

    sprites[i].tile.extra_type = TILE_TYPE_SPRITE;
    sprites[i].tile.extra_spriteidx = i;

    sprites[i].draw_behind = (attr & 0x20) != 0;
  }
}

static void draw_graphics(const struct sprite sprites[64]);

#ifdef THREAD_LOCAL_SMBSTATE
thread_local struct SMB_state *SMB_STATE;
#else
struct SMB_state *SMB_STATE;
#endif

// ---------------------------------------------------------------------------
// European (PAL) SMB1 support.
//
// The PAL ROM keeps level, text and CHR data at the NTSC addresses, but its
// code changes shift a few tables, and its music uses PAL tempo/pitch tables.
// The core is a C reimplementation of the NTSC game, so we only need to move
// those tables back to their NTSC addresses and convert the music tables.
// The result plays exactly like NTSC SMB1 at 60 Hz.

struct pal_move { u16 ntsc, pal, length; };

static const struct pal_move PAL_MOVES[] = {
  {0xC06B, 0xC071, 11},   // LoopCmdWorldNumber
  {0xC076, 0xC07C, 11},   // LoopCmdPageNumber
  {0xC081, 0xC087, 11},   // LoopCmdYPosition
  {0xC59D, 0xC5A3, 4},    // FlameYPosData
  {0xE73E, 0xE745, 258},  // EnemyGraphicsTable
  {0xE85B, 0xE862, 27},   // EnemyAttributeData
  {0xEE07, 0xEE0E, 16},   // PlayerGfxTblOffsets
  {0xEE17, 0xEE1E, 208},  // PlayerGraphicsTable
  {0xF3B1, 0xF3B2, 14},   // SwimStompEnvelopeData
  {0xF4D4, 0xF4D5, 6},    // ExtraLifeFreqData
  {0xF4DA, 0xF4DB, 30},   // PowerUpGrabFreqData
  {0xF4F8, 0xF4F9, 32},   // PUp_VGrow_FreqData
  {0xF62B, 0xF62C, 16},   // BrickShatterFreqData
  {0xF90D, 0xF90E, 0xAB}, // MusicHeaderData (its pointers stay PAL-absolute)
};

// NTSC note length table (60 Hz tempo).
static const u8 NTSC_MUSIC_LENGTHS[48] = {
  0x05, 0x0a, 0x14, 0x28, 0x50, 0x1e, 0x3c, 0x02,
  0x04, 0x08, 0x10, 0x20, 0x40, 0x18, 0x30, 0x0c,
  0x03, 0x06, 0x0c, 0x18, 0x30, 0x12, 0x24, 0x08,
  0x36, 0x03, 0x09, 0x06, 0x12, 0x1b, 0x24, 0x0c,
  0x24, 0x02, 0x06, 0x04, 0x0c, 0x12, 0x18, 0x08,
  0x12, 0x01, 0x03, 0x02, 0x06, 0x09, 0x0c, 0x04,
};

static bool smb1_prg_is_pal(const u8 *mem) {
  static const u8 enemy_gfx[6] = {0xfc, 0xfc, 0xaa, 0xab, 0xac, 0xad};
  static const u8 music_hdr[4] = {0xa5, 0x59, 0x54, 0x64};
  return memcmp(mem + 0xE745, enemy_gfx, 6) == 0 &&
         memcmp(mem + 0xE73E, enemy_gfx, 6) != 0 &&
         memcmp(mem + 0xF90E, music_hdr, 4) == 0;
}

static void smb1_convert_pal_to_ntsc(u8 *mem) {
  static u8 pal_copy[0x2000]; // $E000-$FFFF, where all overlapping moves live
  memcpy(pal_copy, mem + 0xE000, sizeof(pal_copy));
  for (size_t i = 0; i < sizeof(PAL_MOVES) / sizeof(PAL_MOVES[0]); i++) {
    const struct pal_move *m = &PAL_MOVES[i];
    const u8 *src = m->pal >= 0xE000 ? pal_copy + (m->pal - 0xE000) : mem + m->pal;
    memmove(mem + m->ntsc, src, m->length);
  }

  // Square/triangle period table: re-tune from the PAL CPU clock to NTSC.
  // Entry 0 ($0088) is identical in both versions and is kept.
  for (int i = 1; i < 51; i++) {
    u8 *e = mem + 0xFF00 + i * 2;
    unsigned period = (e[0] << 8) | e[1];
    if (period == 0) { continue; }
    unsigned ntsc = (unsigned)(((period + 1) * 1789773ull + 1662607ull / 2) / 1662607ull) - 1;
    if (ntsc > 0x7ff) { ntsc = 0x7ff; }
    e[0] = ntsc >> 8;
    e[1] = ntsc & 0xff;
  }
  memcpy(mem + 0xFF66, NTSC_MUSIC_LENGTHS, sizeof(NTSC_MUSIC_LENGTHS));
}

static bool load_smb1(struct SMB_state *state, size_t prg_offset, size_t chr_offset) {
  if (!seek_rom(state, prg_offset)) { return false; }
  if (!read_rom_bytes(state, state->rammem + 0x8000, 0x8000)) { return false; }
  state->converted_from_pal = smb1_prg_is_pal(state->rammem);
  if (state->converted_from_pal) {
    smb1_convert_pal_to_ntsc(state->rammem);
  }
  if (!seek_rom(state, chr_offset)) { return false; }
  if (!read_rom_bytes(state, state->chrrom, 0x2000)) { return false; }
  state->which_game = GAME_SMB1;
  update_pattern_tables(state);
  return true;
}


struct fds_file {
  const char *name;
  size_t file_offset;
  u16 size;
  u16 org;
  int type;
};

#define TYPE_PRGRAM 0
#define TYPE_CHRRAM 1

#define SMB2J_FDS_FILES_COUNT 6

// hard-code some offsets for now
// the offsets are relative to after the 16-byte FDS header
static struct fds_file SMB2J_FDS_FILES[SMB2J_FDS_FILES_COUNT] = {
  {"SM2CHAR1", 0x013C, 0x2000, 0x0000, TYPE_CHRRAM},
  {"SM2CHAR2", 0x214D, 0x0040, 0x0760, TYPE_CHRRAM},
  {"SM2MAIN ", 0x219E, 0x8000, 0x6000, TYPE_PRGRAM},
  {"SM2DATA2", 0xA1AF, 0x0E2F, 0xC470, TYPE_PRGRAM},
  {"SM2DATA3", 0xAFEF, 0x0CCF, 0xC5D0, TYPE_PRGRAM},
  {"SM2DATA4", 0xBCCF, 0x0F4C, 0xC2B4, TYPE_PRGRAM},
};

bool smb2j_load_file(struct SMB_state *state, const char *name) {
  if (strncmp(name, "SM2SAVE ", 8) == 0) {
    // treat the save byte specially

    state->rammem[0xD29F] = smb2j_load_games_beaten();

    return true;
  }

  for (int i = 0; i < SMB2J_FDS_FILES_COUNT; i++) {
    const struct fds_file *a = &SMB2J_FDS_FILES[i];
    bool eq = strncmp(name, a->name, 8) == 0;
    if (eq) {
      // Found it!
      u8 *copy_to;
      if (a->type == TYPE_CHRRAM) {
        // Copy the bytes over to CHRRAM
        copy_to = state->chrrom + a->org;
      } else if (a->type == TYPE_PRGRAM) {
        // Copy the bytes over to RAM
        copy_to = state->rammem + a->org;
      }
      if (!seek_rom(state, state->smb2j_disk_offset + a->file_offset)) { return false; }
      if (!read_rom_bytes(state, copy_to, a->size)) { return false; }

      if (a->type == TYPE_CHRRAM) {
        update_pattern_tables(state);
      }

      return true;
    }
  }
  return false;
}

bool load_smb2j(struct SMB_state *state, size_t disk_offset) {
  // In this case, the 16 bit header is this:
  static char fds_disk_verification[16] = {0x01, '*', 'N', 'I', 'N', 'T', 'E', 'N', 'D', 'O', '-', 'H', 'V', 'C', '*', 0x01};
  u8 headerbuf[16];
  if (!seek_rom(state, disk_offset)) { return false; }
  if (!read_rom_bytes(state, headerbuf, 16)) { return false; }

  bool match = memcmp(headerbuf, fds_disk_verification, 16) == 0;
  if (!match) { return false; }
  state->which_game = GAME_SMB2J;
  state->smb2j_disk_offset = disk_offset;

  // Load these automatically
  smb2j_load_file(state, "SM2CHAR1");
  smb2j_load_file(state, "SM2MAIN ");
  smb2j_load_file(state, "SM2SAVE ");
  return true;
}


static bool detect_and_load_rom(struct SMB_state *state) {
  u8 headerbuf[16];
  if (!read_rom_bytes(state, headerbuf, 16)) {
    return false;
  }

  if (headerbuf[0] == 'N' && headerbuf[1] == 'E' && headerbuf[2] == 'S' && headerbuf[3] == 0x1A) {
    // An INES header. Probably SMB1.
    if (!load_smb1(state, 0x10, 0x8010)) {
      return false;
    }
#ifdef SMB_NO_SMB2J
  } else {
    return false;
#else
  } else if (headerbuf[0] == 'F' && headerbuf[1] == 'D' && headerbuf[2] == 'S' && headerbuf[3] == 0x1A) {
    // An FDS header. Probably SMB2J.
    // TODO: there's an FDS version of SMB1. Maybe handle it?
    if (!load_smb2j(state, 0x10)) {
      return false;
    }
  } else {
    // There are some ROMs that don't include an FDS header, but just the single disk image.
    if (!load_smb2j(state, 0)) {
      return false;
    }
#endif
  }

  SMB_ram_finishwrite(state);

  return true;
}

size_t SMB_state_size(void) { return sizeof(struct SMB_state); }

bool SMB_state_init(struct SMB_state *state, const struct SMB_callbacks *cb) {
  SMB_STATE = state;

  memset(state, 0, sizeof(struct SMB_state));
  state->callbacks = *cb;
  state->start_on_world = 1;
  state->start_on_level = 1;

  return detect_and_load_rom(state);
}

void SMB_start_on_level(struct SMB_state *state, u8 world, u8 level) {
  state->start_on_world = world;
  state->start_on_level = level;
}

int SMB_which_game(const struct SMB_state *state) { return state->which_game; }

u8 *SMB_ram(struct SMB_state *state) { return state->rammem; }

bool SMB_rom_is_pal(const struct SMB_state *state) { return state->converted_from_pal; }

void SMB_get_frame_info(const struct SMB_state *state, struct SMB_frame_info *out) {
  out->screen_on = state->ppu.screen_on;
  out->scroll_x = state->ppu.scroll_x & 0x1ff;
  out->oam = state->frame_oam;
  out->nametables = state->ppuram + 0x2000;
  out->palette = state->ppuram + 0x3F00;
}

u8 *SMB_ppuram(struct SMB_state *state) { return state->ppuram; }

void SMB_ram_finishwrite(struct SMB_state *state) {
  // Set a global variable while accessing the RAM values
  SMB_STATE = state;

  if (state->which_game == GAME_SMB1) {
    smb1_sync_data();
  }
  if (state->which_game == GAME_SMB2J) {
    smb2j_sync_data();
  }
}

void SMB_set_draw_callback(struct SMB_state *state,
                           void (*draw_tile)(void *userdata, const struct SMB_tile tile)) {
  state->callbacks.draw_tile = draw_tile;
}

void SMB_tick(struct SMB_state *state) {
  // Set a global variable while it's being ticked
  SMB_STATE = state;

  struct sprite sprites[64];

  if (state->which_game == GAME_SMB1) {
    if (!state->reset_occurred) {
      smb1_Reset();
    }

    // The NES wrote to OAM registers to initiate copying sprites
    // $2003 = 0
    // $4014 = 2
    transfer_sprite_data(&sprites[0], &Sprite_Data[0]);
    memcpy(state->frame_oam, &Sprite_Data[0], sizeof(state->frame_oam));
    smb1_NMI();

    if (!state->reset_occurred) {
      smb1_set_world_and_level(state->start_on_world - 1, state->start_on_level - 1);
      state->reset_occurred = true;
    }
  }

  if (state->which_game == GAME_SMB2J) {
    if (!state->reset_occurred) {
      smb2j_Reset();
    }

    // The NES wrote to OAM registers to initiate copying sprites
    // $2003 = 0
    // $4014 = 2
    transfer_sprite_data(&sprites[0], &Sprite_Data[0]);
    memcpy(state->frame_oam, &Sprite_Data[0], sizeof(state->frame_oam));
    smb2j_NMI();

    if (!state->reset_occurred) {
      smb2j_set_world_and_level(state->start_on_world - 1, state->start_on_level - 1);
      state->reset_occurred = true;
    }
  }

  draw_graphics(&sprites[0]);
}

static inline void draw_nametable_tile(int x, int y, u16 ppu_offset, int tilex,
                                       int tiley) {
  int j = tilex;
  int i = tiley;
  int off = i * 32 + j;
  int tileidx = PPURAM(ppu_offset + off) + 0x100;
  // Find which part of the pallete to use
  // Look it up in the attribute table

  u8 a = PPURAM(ppu_offset + 0x03c0 + (i / 4) * 8 + (j / 4));
  a >>= ((j / 2) % 2) * 2;
  a >>= ((i / 2) % 2) * 4;
  a &= 0x03;
  int paletteidx = a;

  struct SMB_tile tile;
  tile.x = x;
  tile.y = y;
  tile.tileidx = tileidx;
  tile.paletteidx = paletteidx;
  tile.flip_horz = false;
  tile.flip_vert = false;
  tile.extra_type = TILE_TYPE_BG;
  tile.extra_bg.x = tilex;
  tile.extra_bg.y = tilex;

  draw_tile(tile);
}

static inline void draw_nametable_rect(int x, int y, u16 ppu_offset, int fromx,
                                       int fromy, int tox, int toy) {
  for (int i = fromy; i < toy; i++) {
    for (int j = fromx; j < tox; j++) {
      draw_nametable_tile(x + (j - fromx) * 8, y + (i - fromy) * 8, ppu_offset, j, i);
    }
  }
}

void draw_graphics(const struct sprite sprites[64]) {
  // The palette can change even if the screen is off (the background color, namely)
  update_palette();

  if (!PPU_STATE.screen_on) {
    return;
  }
  if (!can_draw_tile()) {
    return;
  }

  for (int spriteidx = 64-1; spriteidx >= 0; spriteidx--) {
    if (sprites[spriteidx].draw_behind) {
      draw_tile(sprites[spriteidx].tile);
    }
  }

  const u16 scroll_x = PPU_STATE.scroll_x;

  // Status bar
  draw_nametable_rect(0, 0, 0x2000, 0, 0, 32, 4);

  int scroll_off = -(scroll_x % 256);
  int scroll_nametable = scroll_x / 256;

  if (scroll_nametable == 0) {
    draw_nametable_rect(scroll_off, 32, 0x2000, 0, 4, 32, 30);
    draw_nametable_rect(256 + scroll_off, 32, 0x2400, 0, 4, 32, 30);
  } else {
    draw_nametable_rect(scroll_off, 32, 0x2400, 0, 4, 32, 30);
    draw_nametable_rect(256 + scroll_off, 32, 0x2000, 0, 4, 32, 30);
  }

  for (int spriteidx = 64-1; spriteidx >= 0; spriteidx--) {
    if (!sprites[spriteidx].draw_behind) {
      draw_tile(sprites[spriteidx].tile);
    }
  }
}
