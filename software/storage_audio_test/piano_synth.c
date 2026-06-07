#include "piano_synth.h"
#include "io.h"
#include <unistd.h>

static uint32_t g_control = PIANO_SYNTH_CTL_ENABLE;

uint32_t piano_synth_read(uint32_t offset) {
    return IORD_32DIRECT(PIANO_SYNTH_BASE, offset);
}

void piano_synth_write(uint32_t offset, uint32_t value) {
    IOWR_32DIRECT(PIANO_SYNTH_BASE, offset, value);
}

void piano_synth_init(void) {
    g_control = PIANO_SYNTH_CTL_ENABLE;
    piano_synth_write(PIANO_SYNTH_REG_NOTE, 69u);
    piano_synth_write(PIANO_SYNTH_REG_VELOCITY, 96u);
    piano_synth_write(PIANO_SYNTH_REG_CONTROL,
                      g_control | PIANO_SYNTH_CTL_FIFO_RESET | PIANO_SYNTH_CTL_SAMPLE_RESET);
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control);
}

int piano_synth_wait_codec_ready(uint32_t timeout_us) {
    while (timeout_us > 0u) {
        if (piano_synth_read(PIANO_SYNTH_REG_STATUS) & PIANO_SYNTH_STATUS_CODEC_READY) {
            return 0;
        }
        usleep(1000);
        timeout_us = (timeout_us > 1000u) ? (timeout_us - 1000u) : 0u;
    }
    return -1;
}

void piano_synth_note_on(uint8_t midi_note, uint8_t velocity) {
    if (midi_note < 21u || midi_note > 108u || velocity == 0u) {
        piano_synth_note_off();
        return;
    }
    if (velocity > 127u) {
        velocity = 127u;
    }

    piano_synth_write(PIANO_SYNTH_REG_NOTE, midi_note);
    piano_synth_write(PIANO_SYNTH_REG_VELOCITY, velocity & 0x7Fu);
    g_control = (g_control | PIANO_SYNTH_CTL_ENABLE | PIANO_SYNTH_CTL_GATE) & ~PIANO_SYNTH_CTL_MUTE;
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control | PIANO_SYNTH_CTL_RETRIGGER);
}

void piano_synth_note_off(void) {
    g_control = (g_control | PIANO_SYNTH_CTL_ENABLE) & ~PIANO_SYNTH_CTL_GATE;
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control);
}

void piano_synth_mute(int mute) {
    if (mute) {
        g_control |= PIANO_SYNTH_CTL_MUTE;
    } else {
        g_control &= ~PIANO_SYNTH_CTL_MUTE;
    }
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control);
}

void piano_synth_stream_enable(int enable) {
    if (enable) {
        g_control |= PIANO_SYNTH_CTL_STREAM_ENABLE;
    } else {
        g_control &= ~PIANO_SYNTH_CTL_STREAM_ENABLE;
    }
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control);
}

void piano_synth_fifo_reset(void) {
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control | PIANO_SYNTH_CTL_FIFO_RESET);
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control);
}

void piano_synth_sample_reset(void) {
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control | PIANO_SYNTH_CTL_SAMPLE_RESET);
    piano_synth_write(PIANO_SYNTH_REG_CONTROL, g_control);
}

uint32_t piano_synth_fifo_space_words(void) {
    return piano_synth_read(PIANO_SYNTH_REG_FIFO_SPACE);
}

void piano_synth_fifo_write(uint32_t packed_pcm16) {
    piano_synth_write(PIANO_SYNTH_REG_FIFO_DATA, packed_pcm16);
}

uint32_t piano_synth_sample_count(void) {
    return piano_synth_read(PIANO_SYNTH_REG_SAMPLE_COUNT);
}
