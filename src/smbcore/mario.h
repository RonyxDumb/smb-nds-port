#ifndef MARIO_H
#define MARIO_H

#include "base_public.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GAME_SMB1 0
#define GAME_SMB2J 1

struct SMB_buttons {
  bool u : 1;
  bool d : 1;
  bool l : 1;
  bool r : 1;
  bool a : 1;
  bool b : 1;
  bool select : 1;
  bool start : 1;
};

#define TILE_TYPE_SPRITE 0
#define TILE_TYPE_BG 1

struct SMB_tile {
  int tileidx;
  int paletteidx;
  bool flip_horz;
  bool flip_vert;
  int x;
  int y;

  u8 extra_type;
  union {
  u8 extra_spriteidx;
  struct {
    u16 x;
    u16 y;
  } extra_bg;
  };
};

struct SMB_callbacks {
  void *userdata;
  bool (*read_rom_bytes)(void *userdata, u8 *buf, size_t size);
  bool (*seek_rom)(void *userdata, size_t offset);
  u8 (*smb2j_load_games_beaten)(void *userdata);
  bool (*smb2j_save_games_beaten)(void *userdata, u8 games_beaten);

  void (*update_pattern_tables)(void *userdata, const u8 *chrrom);
  void (*update_palette)(void *userdata, const u8 *palette_indices);
  void (*draw_tile)(void *userdata, const struct SMB_tile tile);

  void (*apu_write_register)(void *userdata, u16 addr, u8 data);
  void (*apu_end_frame)(void *userdata);

  void (*joy1)(void *userdata, struct SMB_buttons *buttons);
  void (*joy2)(void *userdata, struct SMB_buttons *buttons);
};

struct SMB_state;

size_t SMB_state_size(void);
bool SMB_state_init(struct SMB_state *state, const struct SMB_callbacks *cb);
int SMB_which_game(const struct SMB_state *state);
void SMB_start_on_level(struct SMB_state *state, u8 world, u8 level);
void SMB_tick(struct SMB_state *state);
// Pass NULL to skip graphics work for a frame while retaining game logic.
void SMB_set_draw_callback(struct SMB_state *state,
                           void (*draw_tile)(void *userdata, const struct SMB_tile tile));
// Raw PPU frame state for frontends that use hardware tile/sprite engines
// instead of the draw_tile callback. Valid after SMB_tick().
struct SMB_frame_info {
  bool screen_on;
  u16 scroll_x;          // 0..511, selects nametable $2000/$2400
  const u8 *oam;         // 64 sprites * 4 bytes, NES OAM layout
  const u8 *nametables;  // PPU $2000-$27FF (two 1 KiB nametables)
  const u8 *palette;     // PPU $3F00-$3F1F
};
void SMB_get_frame_info(const struct SMB_state *state, struct SMB_frame_info *out);
// True when the European (PAL) SMB1 ROM was detected and converted to the
// NTSC data layout and timing used by this port.
bool SMB_rom_is_pal(const struct SMB_state *state);

u8 *SMB_ram(struct SMB_state *state);
u8 *SMB_ppuram(struct SMB_state *state);

// Syncs up internal data structures to match the contents of RAM.
// Call this after updating the RAM via SMB_ram().
void SMB_ram_finishwrite(struct SMB_state *state);

#ifdef __cplusplus
}
#endif

#endif
