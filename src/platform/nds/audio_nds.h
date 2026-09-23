#ifndef SMB_AUDIO_NDS_H
#define SMB_AUDIO_NDS_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool nds_audio_init(void);
void nds_audio_write(uint16_t addr, uint8_t value);
void nds_audio_end_frame(void);
#ifdef __cplusplus
}
#endif
#endif
