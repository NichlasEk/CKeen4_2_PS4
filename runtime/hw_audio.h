#ifndef HW_AUDIO_H
#define HW_AUDIO_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_SAMPLE_RATE 48000

void audio_init(void);
void audio_shutdown(void);

/* AdLib / OPL2 (YM3812) ports 0x388 / 0x389 */
uint8_t audio_opl_in8(uint16_t port);
void audio_opl_out8(uint16_t port, uint8_t val);

/* PC Speaker port 0x61 */
void audio_speaker_out61(uint8_t val);

/* Generate interleaved stereo S16 samples at 48 kHz */
void audio_mix_stereo_s16(int16_t *out_lr, size_t num_frames);

#ifdef __cplusplus
}
#endif

#endif /* HW_AUDIO_H */
