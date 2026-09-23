// NES APU + Blip_Buffer from the project's original audio backend,
// streamed to the DS through Maxmod. Audio remains experimental on real DS.
#include "audio_nds.h"
#include <maxmod9.h>
#include <nds.h>
#include <cstring>
#include "nes_apu/Nes_Apu.h"

namespace {
constexpr unsigned RATE = 16000;
constexpr unsigned RING_SIZE = 8192;
static_assert((RING_SIZE & (RING_SIZE - 1)) == 0, "Power of two ring");
Blip_Buffer* blip = nullptr;
Nes_Apu* apu = nullptr;
volatile unsigned read_pos = 0;
volatile unsigned write_pos = 0;
blip_sample_t sample_buf[512];
int16_t ring[RING_SIZE] __attribute__((aligned(32)));
int frame_parity = 0;
blip_time_t apu_clock = 0;
mm_word bank[1] = {0};

int dmc_read(int) { return 0x55; }

mm_word fill_stream(mm_word length, mm_addr destination, mm_stream_formats format) {
  (void)format;
  int16_t* out = reinterpret_cast<int16_t*>(destination);
  unsigned rd = read_pos;
  const unsigned wr = write_pos;
  for (mm_word i = 0; i < length; ++i) {
    out[i] = rd == wr ? 0 : ring[(rd++) & (RING_SIZE - 1)];
  }
  __sync_synchronize();
  read_pos = rd;
  return length;
}
}

extern "C" bool nds_audio_init(void) {
  blip = new Blip_Buffer();
  apu = new Nes_Apu();
  if (!blip || !apu) return false;
  blip->clock_rate(1789773);
  if (blip->set_sample_rate(RATE)) return false;
  apu->dmc_reader = dmc_read;
  apu->set_output(blip);
  mm_ds_system sys = {};
  sys.mem_bank = bank;
  mmInit(&sys);
  mm_stream stream = {};
  stream.sampling_rate = RATE;
  stream.buffer_length = 1024;
  stream.callback = fill_stream;
  stream.format = MM_STREAM_16BIT_MONO;
  stream.manual = 0; // Maxmod fills audio on its background thread.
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
  frame_parity ^= 1;
  const blip_time_t clocks = frame_parity ? 29780 : 29781;
  apu->end_frame(clocks);
  blip->end_frame(clocks);
  apu_clock = 0;
  int n = blip->read_samples(sample_buf, 512);
  unsigned wr = write_pos;
  const unsigned rd = read_pos;
  for (int i = 0; i < n; ++i) {
    if (wr - rd >= RING_SIZE - 1) break;
    ring[wr & (RING_SIZE - 1)] = sample_buf[i];
    ++wr;
  }
  __sync_synchronize();
  write_pos = wr;
}
