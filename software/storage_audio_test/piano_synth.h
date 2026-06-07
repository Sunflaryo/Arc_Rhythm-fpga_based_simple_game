#ifndef PIANO_SYNTH_H
#define PIANO_SYNTH_H

#include <stdint.h>
#include "system.h"

#ifndef PIANO_SYNTH_BASE
#  ifdef PIANO_SYNTH_AVL_0_BASE
#    define PIANO_SYNTH_BASE PIANO_SYNTH_AVL_0_BASE
#  elif defined(PIANO_SYNTH_AVL_BASE)
#    define PIANO_SYNTH_BASE PIANO_SYNTH_AVL_BASE
#  else
#    define PIANO_SYNTH_BASE 0x00000080u
#  endif
#endif

#define PIANO_SYNTH_REG_NOTE      0x00u
#define PIANO_SYNTH_REG_VELOCITY  0x04u
#define PIANO_SYNTH_REG_CONTROL   0x08u
#define PIANO_SYNTH_REG_STATUS    0x0Cu
#define PIANO_SYNTH_REG_VERSION   0x10u
#define PIANO_SYNTH_REG_FIFO_DATA 0x14u
#define PIANO_SYNTH_REG_FIFO_SPACE 0x18u
#define PIANO_SYNTH_REG_SAMPLE_COUNT 0x1Cu

#define PIANO_SYNTH_CTL_ENABLE    (1u << 0)
#define PIANO_SYNTH_CTL_GATE      (1u << 1)
#define PIANO_SYNTH_CTL_RETRIGGER (1u << 2)
#define PIANO_SYNTH_CTL_MUTE      (1u << 3)
#define PIANO_SYNTH_CTL_STREAM_ENABLE (1u << 4)
#define PIANO_SYNTH_CTL_FIFO_RESET    (1u << 5)
#define PIANO_SYNTH_CTL_SAMPLE_RESET  (1u << 6)

#define PIANO_SYNTH_STATUS_CODEC_READY (1u << 0)
#define PIANO_SYNTH_STATUS_ACTIVE      (1u << 1)
#define PIANO_SYNTH_STATUS_VALID_NOTE  (1u << 2)
#define PIANO_SYNTH_STATUS_FIFO_EMPTY  (1u << 3)
#define PIANO_SYNTH_STATUS_FIFO_ALMOST_EMPTY (1u << 4)
#define PIANO_SYNTH_STATUS_UNDERFLOW   (1u << 5)
#define PIANO_SYNTH_STATUS_FIFO_FULL   (1u << 6)

#define PIANO_SYNTH_AUDIO_FS_HZ 48828u
#define PIANO_SYNTH_FIFO_WORD_CAPACITY 4096u

#ifdef __cplusplus
extern "C" {
#endif

uint32_t piano_synth_read(uint32_t offset);
void     piano_synth_write(uint32_t offset, uint32_t value);

void     piano_synth_init(void);
int      piano_synth_wait_codec_ready(uint32_t timeout_us);
void     piano_synth_note_on(uint8_t midi_note, uint8_t velocity);
void     piano_synth_note_off(void);
void     piano_synth_mute(int mute);
void     piano_synth_stream_enable(int enable);
void     piano_synth_fifo_reset(void);
void     piano_synth_sample_reset(void);
uint32_t piano_synth_fifo_space_words(void);
void     piano_synth_fifo_write(uint32_t packed_pcm16);
uint32_t piano_synth_sample_count(void);

#ifdef __cplusplus
}
#endif

#endif
