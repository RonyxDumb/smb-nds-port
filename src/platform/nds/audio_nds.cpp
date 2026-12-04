// NES APU emulation (Blargg's Nes_Snd_Emu) streamed to the DS through Maxmod.
//
// Improvements over a plain mono mix:
//   * 32 kHz output (was 16 kHz): the square waves keep their brightness.
//   * Stereo: pulse 1 slightly left, pulse 2 slightly right, triangle and
//     noise centred, like many modern NES remasters. Set STEREO_WIDTH to 0
//     for the original mono sound.
//   * The emulated APU is clocked so that one DS frame (59.83 Hz) produces
//     exactly one NES frame of audio, and a small drift correction keeps the
//     ring buffer level stable: no periodic crackles from under/overflow.
#include "audio_nds.h"
#include <maxmod9.h>
#include <nds.h>
#include <cstring>
#include "nes_apu/Nes_Apu.h"

namespace {
constexpr unsigned RATE = 32768;
constexpr unsigned RING_SIZE = 8192;          // stereo frames
constexpr unsigned TARGET_FILL = 1600;        // ~49 ms of buffered audio
constexpr int STEREO_WIDTH = 40;              // 0..128, how far pulses pan
static_assert((RING_SIZE & (RING_SIZE - 1)) == 0, "Power of two ring");

// NES CPU clock scaled from 60.0988 Hz (NES) to 59.8261 Hz (DS) frames.
constexpr long APU_CLOCK = 1781650;
constexpr int FRAME_CLOCKS = 29781;

Blip_Buffer *buf_center, *buf_left, *buf_right;
Nes_Apu* apu = nullptr;
volatile unsigned read_pos = 0;
volatile unsigned write_pos = 0;
blip_sample_t tmp_c[1024], tmp_l[1024], tmp_r[1024];
u32 ring[RING_SIZE] __attribute__((aligned(32)));  // packed L | R << 16
blip_time_t apu_clock = 0;
mm_word bank[1] = {0};

int dmc_read(int) { return 0x55; }

mm_word fill_stream(mm_word length, mm_addr destination, mm_stream_formats) {
  u32* out = reinterpret_cast<u32*>(destination);
  unsigned rd = read_pos;
  const unsigned wr = write_pos;
  u32 last = rd ? ring[(rd - 1) & (RING_SIZE - 1)] : 0;
  for (mm_word i = 0; i < length; ++i) {
    if (rd != wr) last = ring[(rd++) & (RING_SIZE - 1)];
    out[i] = last;  // on underrun hold the last sample instead of clicking to 0
  }
  __sync_synchronize();
  read_pos = rd;
  return length;
}

inline s16 clamp16(int v) {
  return v > 32767 ? 32767 : v < -32768 ? -32768 : (s16)v;
}

inline u32 pack(int l, int r) {
  return (u16)clamp16(l) | ((u32)(u16)clamp16(r) << 16);
}
}  // namespace

extern "C" bool nds_audio_init(void) {
  buf_center = new Blip_Buffer();
  buf_left = new Blip_Buffer();
  buf_right = new Blip_Buffer();
  apu = new Nes_Apu();
  if (!buf_center || !buf_left || !buf_right || !apu) return false;
  for (Blip_Buffer* b : {buf_center, buf_left, buf_right}) {
    b->clock_rate(APU_CLOCK);
    if (b->set_sample_rate(RATE, 100)) return false;
    b->bass_freq(30);  // gentle DC blocking, keeps the low end of the triangle
  }
  apu->dmc_reader = dmc_read;
  apu->set_output(0, buf_left);    // pulse 1
  apu->set_output(1, buf_right);   // pulse 2
  apu->set_output(2, buf_center);  // triangle
  apu->set_output(3, buf_center);  // noise
  apu->set_output(4, buf_center);  // DMC (unused by SMB1)
  // Soften the harsh top end of the square waves on the DS speakers.
  apu->treble_eq(blip_eq_t(-8.0, 9000, RATE));

  mm_ds_system sys = {};
  sys.mem_bank = bank;
  mmInit(&sys);
  mm_stream stream = {};
  stream.sampling_rate = RATE;
  stream.buffer_length = 1024;
  stream.callback = fill_stream;
  stream.format = MM_STREAM_16BIT_STEREO;
  stream.manual = 0;  // Maxmod fills audio on its own thread.
  mmStreamOpen(&stream);
  return true;
}

extern "C" void nds_audio_write(uint16_t addr, uint8_t value) {
  if (!apu) return;
  apu->write_register(apu_clock, addr, value);
  apu_clock += 4;
}

extern "C" void nds_audio_end_frame(void) {
  if (!apu) return;
  apu->end_frame(FRAME_CLOCKS);
  buf_center->end_frame(FRAME_CLOCKS);
  buf_left->end_frame(FRAME_CLOCKS);
  buf_right->end_frame(FRAME_CLOCKS);
  apu_clock = 0;

  int n = buf_center->samples_avail();
  if (n > 1024) n = 1024;
  buf_center->read_samples(tmp_c, n);
  buf_left->read_samples(tmp_l, n);
  buf_right->read_samples(tmp_r, n);

  const unsigned fill = write_pos - read_pos;
  // Drift correction: drop or repeat one sample per frame when far off target.
  int drop = 0, repeat = 0;
  if (fill > TARGET_FILL + 256) drop = 1;
  else if (fill + 256 < TARGET_FILL) repeat = 1;

  constexpr int near_gain = 128 + STEREO_WIDTH, far_gain = 128 - STEREO_WIDTH;
  unsigned wr = write_pos;
  const unsigned rd = read_pos;
  if (fill < 64) {
    // Start-up or underrun: rebuild the safety margin by holding the last value.
    const u32 hold = wr ? ring[(wr - 1) & (RING_SIZE - 1)] : 0;
    while (wr - rd < TARGET_FILL) ring[(wr++) & (RING_SIZE - 1)] = hold;
  }
  for (int i = drop; i < n; ++i) {
    int c = tmp_c[i], pl = tmp_l[i], pr = tmp_r[i];
    int l = c + ((pl * near_gain + pr * far_gain) >> 7);
    int r = c + ((pr * near_gain + pl * far_gain) >> 7);
    if (wr - rd >= RING_SIZE - 2) break;
    ring[(wr++) & (RING_SIZE - 1)] = pack(l, r);
    if (repeat && i == n - 1) ring[(wr++) & (RING_SIZE - 1)] = pack(l, r);
  }
  __sync_synchronize();  // samples are visible before the new write position
  write_pos = wr;
}
