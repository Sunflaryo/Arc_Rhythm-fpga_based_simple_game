#include "vga_scene.h"

#include <string.h>
#include "io.h"

static uint32_t g_control = VGA_SCENE_CTL_ENABLE | VGA_SCENE_CTL_OVERLAY |
                            VGA_SCENE_CTL_BG_LOWRES |
                            (VGA_SCENE_GAME_IDLE << VGA_SCENE_CTL_GAME_STATE_SHIFT);

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

uint32_t vga_scene_read(uint32_t offset) {
    return IORD_32DIRECT(VGA_SCENE_BASE, offset);
}

void vga_scene_write(uint32_t offset, uint32_t value) {
    IOWR_32DIRECT(VGA_SCENE_BASE, offset, value);
}

static void vga_scene_apply_control(void) {
    vga_scene_write(VGA_SCENE_REG_CONTROL, g_control);
}

void vga_scene_init(void) {
    g_control = VGA_SCENE_CTL_ENABLE | VGA_SCENE_CTL_OVERLAY |
                VGA_SCENE_CTL_BG_LOWRES |
                (VGA_SCENE_GAME_IDLE << VGA_SCENE_CTL_GAME_STATE_SHIFT);
    vga_scene_apply_control();
    vga_scene_set_numbers(0x00000000u, 0x0000u, 0x0000u);
    vga_scene_set_keycode(0u);
    vga_scene_set_input_mask(0u);
    vga_scene_clear_notes();
}

void vga_scene_set_game_state(uint8_t state) {
    g_control = (g_control & ~VGA_SCENE_CTL_GAME_STATE_MASK) |
                (((uint32_t)state & 3u) << VGA_SCENE_CTL_GAME_STATE_SHIFT);
    vga_scene_apply_control();
}

void vga_scene_set_layers(uint8_t bg_enable, uint8_t overlay_enable) {
    if (bg_enable) {
        g_control |= VGA_SCENE_CTL_BG;
    } else {
        g_control &= ~VGA_SCENE_CTL_BG;
    }

    if (overlay_enable) {
        g_control |= VGA_SCENE_CTL_OVERLAY;
    } else {
        g_control &= ~VGA_SCENE_CTL_OVERLAY;
    }

    g_control |= VGA_SCENE_CTL_ENABLE;
    vga_scene_apply_control();
}

void vga_scene_set_keycode(uint8_t keycode) {
    vga_scene_write(VGA_SCENE_REG_KEYCODE, keycode);
}

void vga_scene_set_numbers(uint32_t score_bcd, uint16_t combo_bcd, uint16_t acc_bcd) {
    vga_scene_write(VGA_SCENE_REG_SCORE_BCD, score_bcd);
    vga_scene_write(VGA_SCENE_REG_COMBO_BCD, combo_bcd);
    vga_scene_write(VGA_SCENE_REG_ACC_BCD, acc_bcd);
}

void vga_scene_set_input_mask(uint8_t input_mask) {
    vga_scene_write(VGA_SCENE_REG_INPUT_MASK, input_mask);
}

void vga_scene_clear_notes(void) {
    vga_scene_write(VGA_SCENE_REG_NOTE_SELECT, VGA_SCENE_NOTE_SELECT_CLEAR);
}

void vga_scene_begin_note_upload(uint8_t sky_layer) {
    uint32_t select = sky_layer ? VGA_SCENE_NOTE_SELECT_SKY : 0u;
    vga_scene_write(VGA_SCENE_REG_NOTE_SELECT, select);
}

void vga_scene_write_note_word(uint32_t note_word) {
    vga_scene_write(VGA_SCENE_REG_NOTE_DATA, note_word);
}

void vga_scene_set_note(uint8_t sky_layer, uint8_t slot, uint32_t note_word) {
    uint32_t select = (sky_layer ? VGA_SCENE_NOTE_SELECT_SKY : 0u) |
                      ((uint32_t)slot & (VGA_SCENE_NOTE_SLOTS - 1u));
    vga_scene_write(VGA_SCENE_REG_NOTE_SELECT, select);
    vga_scene_write(VGA_SCENE_REG_NOTE_DATA, note_word);
}

void vga_scene_trigger_judgement(uint8_t lane_mask, uint8_t feedback_kind,
                                 uint8_t judgement_kind) {
    vga_scene_write(VGA_SCENE_REG_JUDGE_FX,
                    ((uint32_t)(judgement_kind & 7u) << 10) |
                    ((uint32_t)(feedback_kind & 3u) << 8) |
                    (uint32_t)lane_mask);
}

void vga_scene_trigger_judge_fx(uint8_t lane_mask, uint8_t kind) {
    vga_scene_trigger_judgement(lane_mask, kind, VGA_SCENE_JUDGEMENT_NONE);
}

uint32_t vga_scene_pack_note(uint8_t valid, uint8_t hold, uint8_t type,
                             uint8_t lane, uint16_t y, uint16_t hold_height) {
    return ((uint32_t)(valid ? 1u : 0u) << 31) |
           ((uint32_t)(hold ? 1u : 0u) << 30) |
           ((uint32_t)(type & 3u) << 28) |
           ((uint32_t)(lane & 0x0Fu) << 24) |
           ((uint32_t)(y & 0x03FFu) << 14) |
           ((uint32_t)(hold_height & 0x03FFu) << 4);
}

int vga_scene_load_bgi8(const uint8_t *data, uint32_t size_bytes) {
    if (!data || size_bytes < sizeof(bgi8_header_t)) {
        return -1;
    }

    if (memcmp(data, "BGI8", 4) != 0) {
        return -2;
    }

    uint16_t version = rd16(&data[4]);
    uint16_t width = rd16(&data[6]);
    uint16_t height = rd16(&data[8]);
    uint16_t palette_count = rd16(&data[10]);
    uint32_t palette_offset = rd32(&data[12]);
    uint32_t pixel_offset = rd32(&data[16]);
    uint32_t pixel_size = rd32(&data[20]);

    uint8_t lowres = 0u;
    uint32_t expected_pixels = 0u;
    if (width == VGA_SCENE_BG_WIDTH && height == VGA_SCENE_BG_HEIGHT) {
        expected_pixels = VGA_SCENE_BG_PIXELS;
    } else if (width == VGA_SCENE_BG_LOWRES_WIDTH && height == VGA_SCENE_BG_LOWRES_HEIGHT) {
        expected_pixels = VGA_SCENE_BG_LOWRES_PIXELS;
        lowres = 1u;
    }

    if (version != 1u ||
        palette_count != VGA_SCENE_PALETTE_COUNT ||
        expected_pixels == 0u ||
        pixel_size != expected_pixels) {
        return -3;
    }

    if (palette_offset + VGA_SCENE_PALETTE_COUNT * 3u > size_bytes ||
        pixel_offset + pixel_size > size_bytes) {
        return -4;
    }

    const uint8_t *palette = data + palette_offset;
    for (uint32_t i = 0; i < VGA_SCENE_PALETTE_COUNT; i++) {
        uint32_t rgb = ((uint32_t)palette[i * 3u + 0u] << 16) |
                       ((uint32_t)palette[i * 3u + 1u] << 8) |
                       ((uint32_t)palette[i * 3u + 2u]);
        vga_scene_write(VGA_SCENE_REG_PAL_ADDR, i);
        vga_scene_write(VGA_SCENE_REG_PAL_DATA, rgb);
    }

    const uint8_t *pixels = data + pixel_offset;
    if (lowres) {
        g_control |= VGA_SCENE_CTL_BG_LOWRES;
    } else {
        g_control &= ~VGA_SCENE_CTL_BG_LOWRES;
    }
    vga_scene_apply_control();

    vga_scene_write(VGA_SCENE_REG_BG_ADDR, 0u);
    for (uint32_t i = 0; i < pixel_size; i += 4u) {
        uint32_t word = (uint32_t)pixels[i] |
                        ((uint32_t)pixels[i + 1u] << 8) |
                        ((uint32_t)pixels[i + 2u] << 16) |
                        ((uint32_t)pixels[i + 3u] << 24);
        vga_scene_write(VGA_SCENE_REG_BG_DATA, word);
    }

    g_control |= VGA_SCENE_CTL_ENABLE | VGA_SCENE_CTL_BG | VGA_SCENE_CTL_OVERLAY;
    vga_scene_apply_control();
    return 0;
}
