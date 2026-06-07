#ifndef VGA_SCENE_H
#define VGA_SCENE_H

#include <stdint.h>
#include "system.h"

#ifndef VGA_SCENE_BASE
#  ifdef VGA_SCENE_AVL_0_BASE
#    define VGA_SCENE_BASE VGA_SCENE_AVL_0_BASE
#  else
#    define VGA_SCENE_BASE 0x000001C0u
#  endif
#endif

#define VGA_SCENE_REG_VERSION 0x00u
#define VGA_SCENE_REG_CONTROL 0x04u
#define VGA_SCENE_REG_STATUS  0x08u
#define VGA_SCENE_REG_BG_ADDR 0x0Cu
#define VGA_SCENE_REG_BG_DATA 0x10u
#define VGA_SCENE_REG_PAL_ADDR 0x14u
#define VGA_SCENE_REG_PAL_DATA 0x18u
#define VGA_SCENE_REG_KEYCODE 0x1Cu
#define VGA_SCENE_REG_SCORE_BCD 0x20u
#define VGA_SCENE_REG_COMBO_BCD 0x24u
#define VGA_SCENE_REG_ACC_BCD 0x28u
#define VGA_SCENE_REG_NOTE_SELECT 0x2Cu
#define VGA_SCENE_REG_NOTE_DATA 0x30u
#define VGA_SCENE_REG_INPUT_MASK 0x34u
#define VGA_SCENE_REG_JUDGE_FX 0x38u

#define VGA_SCENE_CTL_ENABLE  (1u << 0)
#define VGA_SCENE_CTL_BG      (1u << 1)
#define VGA_SCENE_CTL_OVERLAY (1u << 2)
#define VGA_SCENE_CTL_GAME_STATE_SHIFT 3u
#define VGA_SCENE_CTL_GAME_STATE_MASK  (3u << VGA_SCENE_CTL_GAME_STATE_SHIFT)
#define VGA_SCENE_CTL_BG_LOWRES (1u << 5)

#define VGA_SCENE_GAME_IDLE    0u
#define VGA_SCENE_GAME_PLAYING 1u
#define VGA_SCENE_GAME_RESULT  2u

#define VGA_SCENE_NOTE_SLOTS 16u
#define VGA_SCENE_NOTE_SELECT_CLEAR (1u << 8)
#define VGA_SCENE_NOTE_SELECT_SKY   (1u << 5)
#define VGA_SCENE_JUDGE_FX_HIT  1u
#define VGA_SCENE_JUDGE_FX_MISS 2u
/* Historical names kept for older call sites. */
#define VGA_SCENE_JUDGE_FX_GOOD VGA_SCENE_JUDGE_FX_HIT
#define VGA_SCENE_JUDGE_FX_LOST VGA_SCENE_JUDGE_FX_MISS

#define VGA_SCENE_JUDGEMENT_NONE 0u
#define VGA_SCENE_JUDGEMENT_PURE 1u
#define VGA_SCENE_JUDGEMENT_GOOD 2u
#define VGA_SCENE_JUDGEMENT_BAD  3u
#define VGA_SCENE_JUDGEMENT_MISS 4u

#define VGA_SCENE_BG_WIDTH 640u
#define VGA_SCENE_BG_HEIGHT 480u
#define VGA_SCENE_BG_PIXELS (VGA_SCENE_BG_WIDTH * VGA_SCENE_BG_HEIGHT)
#define VGA_SCENE_BG_LOWRES_WIDTH 320u
#define VGA_SCENE_BG_LOWRES_HEIGHT 240u
#define VGA_SCENE_BG_LOWRES_PIXELS (VGA_SCENE_BG_LOWRES_WIDTH * VGA_SCENE_BG_LOWRES_HEIGHT)
#define VGA_SCENE_PALETTE_COUNT 256u

typedef struct __attribute__((packed)) {
    char     magic[4];
    uint16_t version;
    uint16_t width;
    uint16_t height;
    uint16_t palette_count;
    uint32_t palette_offset;
    uint32_t pixel_offset;
    uint32_t pixel_size;
    uint32_t crc32;
} bgi8_header_t;

uint32_t vga_scene_read(uint32_t offset);
void     vga_scene_write(uint32_t offset, uint32_t value);
void     vga_scene_init(void);
void     vga_scene_set_game_state(uint8_t state);
void     vga_scene_set_layers(uint8_t bg_enable, uint8_t overlay_enable);
void     vga_scene_set_keycode(uint8_t keycode);
void     vga_scene_set_numbers(uint32_t score_bcd, uint16_t combo_bcd, uint16_t acc_bcd);
void     vga_scene_set_input_mask(uint8_t input_mask);
void     vga_scene_clear_notes(void);
void     vga_scene_begin_note_upload(uint8_t sky_layer);
void     vga_scene_write_note_word(uint32_t note_word);
void     vga_scene_set_note(uint8_t sky_layer, uint8_t slot, uint32_t note_word);
void     vga_scene_trigger_judgement(uint8_t lane_mask, uint8_t feedback_kind,
                                     uint8_t judgement_kind);
void     vga_scene_trigger_judge_fx(uint8_t lane_mask, uint8_t kind);
uint32_t vga_scene_pack_note(uint8_t valid, uint8_t hold, uint8_t type,
                             uint8_t lane, uint16_t y, uint16_t hold_height);
int      vga_scene_load_bgi8(const uint8_t *data, uint32_t size_bytes);

#endif
