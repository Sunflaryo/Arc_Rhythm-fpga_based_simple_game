// main.c
// SD root BG0.BGI + BGM.RAW/SONG.RAW + CHART16.BIN bring-up:
//   load SD background into VGA scene IP, stream PCM BGM through the audio FIFO,
//   and keep the existing piano chart notes mixed above the background music.
// Optional SONGDB.BIN adds the Opening 2 -> KEY1 -> SEL.BGI -> SW[1:0]
// song-select flow without changing the PCM FIFO service or gameplay keyboard
// polling loops below.

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "system.h"
#include "io.h"

#include "memtest.h"
#include "sd_spi.h"
#include "fat32.h"
#include "piano_synth.h"
#include "space_grotesk_700_7px.h"
#include "usb_keyboard.h"
#include "usb_hid_keycodes.h"
#include "vga_scene.h"

#define CHART_FILE_NAME "CHART16.BIN"
#define BGM_FILE_NAME   "BGM.RAW"
#define SONG_FILE_NAME  "SONG.RAW"
#define MENU_FILE_NAME  "MENU.RAW"
#define BG_FILE_NAME    "BG0.BGI"
#define SELECT_BG_FILE_NAME "SEL.BGI"
#define SONGDB_FILE_NAME    "SONGDB.BIN"
#define RESULT_BG_COUNT     4u
#define PAL_IDX_RANK_LETTER 252u
#define PAL_IDX_GRADE       253u
#define PAL_IDX_RANK        254u
#define PAL_IDX_STAT        255u

#define SONGDB_MAX_SONGS 4u
#define SONGDB_NAME_LEN  13u
#define SONGDB_VERSION   1u

#define DEFAULT_TAP_MS 160u
#define AUDIO_SERVICE_CHUNK_WORDS PIANO_SYNTH_FIFO_WORD_CAPACITY
#define AUDIO_POLL_SAFE_SPACE_WORDS 512u
#define USB_PLAYBACK_POLL_INTERVAL_MS 8u

#ifndef AUDIO_DEBUG_INTERVAL_MS
#define AUDIO_DEBUG_INTERVAL_MS 10000u
#endif

#define AUDIO_FIFO_SPACE_DIRECT() \
    IORD_32DIRECT(PIANO_SYNTH_BASE, PIANO_SYNTH_REG_FIFO_SPACE)
#define AUDIO_FIFO_WRITE_DIRECT(word_) \
    IOWR_32DIRECT(PIANO_SYNTH_BASE, PIANO_SYNTH_REG_FIFO_DATA, (word_))

// Temporary software switch: 0 keeps chart timing/BGM active but disables
// the 88-key DDS piano notes from piano_synth_avl.sv.
#ifndef ENABLE_CHART_PIANO_AUDIO
#define ENABLE_CHART_PIANO_AUDIO 0
#endif

#ifndef ENABLE_CHART_NOTE_LOG
#define ENABLE_CHART_NOTE_LOG 0
#endif

#define LED_CODEC_READY (1u << 0)
#define LED_SD_OK       (1u << 1)
#define LED_CHART_OK    (1u << 2)
#define LED_USB_OK      (1u << 3)
#define LED_PLAYING     (1u << 4)
#define LED_DONE        (1u << 5)
#define LED_ERROR       (1u << 6)
#define LED_SPACE       (1u << 7)

#ifndef LED_BASE
#define LED_BASE 0x00000100u
#endif

#ifndef ACC_KEY_BASE
#define ACC_KEY_BASE 0x000000E0u
#endif

#ifndef SWITCH_BASE
#define SWITCH_BASE 0x000000F0u
#endif

#define LED_SELECT_MASK (LED_PLAYING | LED_DONE | LED_ERROR | LED_SPACE)

#define CHART_FLAG_PLAYABLE 0x01u
#define CHART_FLAG_SKY      0x02u
#define CHART_FLAG_HOLD     0x04u

// Slightly wider timing windows than the source defaults so the real chart is
// playable with USB polling, display latency, and physical-key variance.
#define JUDGE_SHINY_MS 50u
#define JUDGE_PURE_MS  80u
#define JUDGE_FAR_MS   150u
#define HOLD_TICK_MS   200u

#define NOTE_SCROLL_PX_PER_SEC 180
#define GROUND_TOP_Y 94
#define GROUND_BOTTOM_Y 470
#define GROUND_JUDGE_Y 408
#define SKY_TOP_Y 46
#define SKY_BOTTOM_Y 194
#define SKY_JUDGE_Y 178
#define VGA_REFRESH_INTERVAL_MS 33u

#define NOTE_STATE_PENDING 0u
#define NOTE_STATE_HOLDING 1u
#define NOTE_STATE_JUDGED  2u
#define NOTE_STATE_LOST    3u

#define JUDGE_GRADE_NONE 0u
#define JUDGE_GRADE_MAX  1u
#define JUDGE_GRADE_PURE 2u
#define JUDGE_GRADE_FAR  3u

typedef struct __attribute__((packed)) {
    uint32_t time_ms;
    uint16_t duration_ms;
    uint8_t  lane;
    uint8_t  type;
    int16_t  x0;
    int16_t  x1;
    uint8_t  midi_note;
    uint8_t  velocity;
    uint8_t  instrument;
    uint8_t  flags;
} chart16_note_t;

typedef struct __attribute__((packed)) {
    char bgm_name[SONGDB_NAME_LEN];
    char chart_name[SONGDB_NAME_LEN];
} songdb_entry_t;

typedef struct __attribute__((packed)) {
    char magic[4];
    uint16_t version;
    uint16_t count;
    songdb_entry_t entries[SONGDB_MAX_SONGS];
} songdb_t;

typedef struct {
    uint8_t *data;
    uint32_t size_bytes;
    uint32_t offset;
    const char *name;
} pcm_stream_t;

typedef struct {
    const char *name;
    uint32_t thresholds[11];
    uint32_t next_threshold;
    uint8_t  next_index;
} sd_load_progress_t;

typedef struct {
    uint32_t max_pure;
    uint32_t pure;
    uint32_t far;
    uint32_t lost;
    uint32_t combo;
    uint32_t max_combo;
    uint32_t total_notes;
} score_state_t;

typedef struct {
    uint32_t pure;
    uint32_t good;
    uint32_t bad;
    uint32_t fail;
    uint32_t max_combo;
    uint32_t score;
    uint32_t accuracy_x100;
    uint32_t total_judgements;
} game_result_stats_t;

static uint8_t g_leds = 0;
static game_result_stats_t g_last_result_stats;

static uint32_t service_audio_fifo_looping(pcm_stream_t *stream);

const game_result_stats_t *storage_audio_last_result_stats(void) {
    return &g_last_result_stats;
}

static const char *result_bg_name_for_song(uint8_t song_index) {
    static const char *names[RESULT_BG_COUNT] = {
        "S1RES.BGI",
        "S2RES.BGI",
        "S3RES.BGI",
        "S4RES.BGI",
    };
    return names[song_index < RESULT_BG_COUNT ? song_index : 0u];
}

static void leds_set(uint8_t mask) {
    g_leds |= mask;
    IOWR_32DIRECT(LED_BASE, 0, g_leds);
}

static void leds_clear(uint8_t mask) {
    g_leds &= (uint8_t)~mask;
    IOWR_32DIRECT(LED_BASE, 0, g_leds);
}

static void fatal_idle(void) {
    leds_set(LED_ERROR);
    piano_synth_mute(1);
    while (1) {}
}

static int key1_pressed(void) {
    return (IORD_32DIRECT(ACC_KEY_BASE, 0) & 1u) == 0u;
}

static uint8_t switch_song_index(void) {
    return (uint8_t)(IORD_32DIRECT(SWITCH_BASE, 0) & 0x3u);
}

static void leds_show_selected_song(uint8_t song_index) {
    uint8_t bit = (uint8_t)(LED_PLAYING << (song_index & 3u));
    g_leds = (uint8_t)((g_leds & (uint8_t)~LED_SELECT_MASK) | bit);
    IOWR_32DIRECT(LED_BASE, 0, g_leds);
}

static void wait_for_key1_press_release(const char *prompt, pcm_stream_t *menu_stream) {
    if (prompt) {
        printf("%s\n", prompt);
    }

    while (key1_pressed()) {
        (void)service_audio_fifo_looping(menu_stream);
        usleep(1000);
    }
    while (!key1_pressed()) {
        (void)service_audio_fifo_looping(menu_stream);
        usleep(1000);
    }
    while (key1_pressed()) {
        (void)service_audio_fifo_looping(menu_stream);
        usleep(1000);
    }
}

static uint32_t sample_to_ms(uint32_t sample_count) {
    return (uint32_t)(((uint64_t)sample_count * 1000u) / PIANO_SYNTH_AUDIO_FS_HZ);
}

static uint32_t sd_load_threshold(uint32_t total_bytes, uint32_t percent) {
    return (uint32_t)(((uint64_t)total_bytes * percent + 99u) / 100u);
}

static void sd_load_progress_begin(sd_load_progress_t *progress, const char *name, uint32_t total_bytes) {
    progress->name = name;
    progress->next_index = 1u;
    for (uint32_t i = 0; i <= 10u; i++) {
        progress->thresholds[i] = sd_load_threshold(total_bytes, i * 10u);
    }
    progress->next_threshold = progress->thresholds[progress->next_index];
    printf("%s SD load progress: 0%%\n", name);
}

static void sd_load_progress_report(uint32_t bytes_read, void *user) {
    sd_load_progress_t *progress = (sd_load_progress_t *)user;

    if (bytes_read >= progress->next_threshold) {
        do {
            printf("%s SD load progress: %u%%\n",
                   progress->name,
                   (unsigned)(progress->next_index * 10u));
            progress->next_index++;
            if (progress->next_index <= 10u) {
                progress->next_threshold = progress->thresholds[progress->next_index];
            }
        } while (progress->next_index <= 10u && bytes_read >= progress->next_threshold);
    }
}

static int load_file_alloc_internal(const fat32_fs_t *fs, const char *name,
                                    uint8_t **out_data, uint32_t *out_size,
                                    int show_progress) {
    fat32_file_t file;
    int rc = fat32_find_file(fs, name, &file);
    if (rc != 0) {
        return rc;
    }

    printf("Loading %s (%lu bytes) from SD...\n",
           name, (unsigned long)file.size_bytes);
    fflush(stdout);

    uint8_t *data = (uint8_t *)malloc(file.size_bytes ? file.size_bytes : 1u);
    if (!data) {
        printf("malloc failed for %s (%lu bytes).\n", name, (unsigned long)file.size_bytes);
        return -100;
    }

    sd_load_progress_t progress;
    fat32_read_progress_cb_t progress_cb = NULL;
    void *progress_user = NULL;
    if (show_progress) {
        sd_load_progress_begin(&progress, name, file.size_bytes);
        progress_cb = sd_load_progress_report;
        progress_user = &progress;
    }

    uint32_t bytes_read = 0;
    rc = fat32_read_file_with_progress(fs, &file, data, file.size_bytes,
                                       &bytes_read, progress_cb, progress_user);
    if (show_progress && rc == 0 && file.size_bytes == 0u) {
        sd_load_progress_report(bytes_read, &progress);
    }
    if (rc != 0 || bytes_read != file.size_bytes) {
        printf("%s read failed rc=%d read=%lu/%lu: %s\n",
               name, rc, (unsigned long)bytes_read,
               (unsigned long)file.size_bytes, fat32_last_error());
        free(data);
        return -101;
    }

    *out_data = data;
    *out_size = bytes_read;
    return 0;
}

static int load_file_alloc(const fat32_fs_t *fs, const char *name, uint8_t **out_data, uint32_t *out_size) {
    return load_file_alloc_internal(fs, name, out_data, out_size, 0);
}

static int load_file_alloc_with_progress(const fat32_fs_t *fs, const char *name, uint8_t **out_data, uint32_t *out_size) {
    return load_file_alloc_internal(fs, name, out_data, out_size, 1);
}

static int load_background_file(const fat32_fs_t *fs, const char *name,
                                uint8_t overlay_enable, const char *fallback_note) {
    uint8_t *bg = NULL;
    uint32_t bg_size = 0;
    int rc = load_file_alloc(fs, name, &bg, &bg_size);
    if (rc != 0) {
        printf("%s not loaded rc=%d: %s; %s.\n",
               name, rc, fat32_last_error(), fallback_note);
        return rc;
    }

    rc = vga_scene_load_bgi8(bg, bg_size);
    if (rc == 0) {
        printf("%s loaded into VGA scene buffer (%lu bytes).\n",
               name, (unsigned long)bg_size);
        vga_scene_set_layers(1u, overlay_enable);
    } else {
        printf("%s rejected by VGA loader rc=%d; %s.\n",
               name, rc, fallback_note);
    }
    free(bg);
    return rc;
}

static int load_optional_background(const fat32_fs_t *fs) {
    int rc = load_background_file(fs, BG_FILE_NAME, 1u,
                                  "using procedural VGA background");
    if (rc != 0) {
        vga_scene_init();
    }
    return rc;
}

static int load_select_background(const fat32_fs_t *fs) {
    int rc = load_background_file(fs, SELECT_BG_FILE_NAME, 0u,
                                  "keeping Opening 2 as the selection backdrop");
    if (rc != 0) {
        vga_scene_init();
    }
    return rc;
}

static int load_bgm_named(const fat32_fs_t *fs, const char *name, pcm_stream_t *stream) {
    memset(stream, 0, sizeof(*stream));
    stream->name = name;

    int rc = load_file_alloc_with_progress(fs, name, &stream->data, &stream->size_bytes);
    if (rc != 0) {
        printf("%s not found/readable rc=%d: %s\n", name, rc, fat32_last_error());
        stream->data = NULL;
        stream->size_bytes = 0;
        stream->offset = 0;
        return rc;
    }

    if (stream->size_bytes & 1u) {
        stream->size_bytes--;
    }
    stream->offset = 0;
    printf("%s loaded: %lu bytes PCM16 mono @ %u Hz.\n",
           stream->name,
           (unsigned long)stream->size_bytes,
           (unsigned)PIANO_SYNTH_AUDIO_FS_HZ);
    return 0;
}

static int load_bgm_or_song(const fat32_fs_t *fs, pcm_stream_t *stream) {
    memset(stream, 0, sizeof(*stream));
    stream->name = BGM_FILE_NAME;

    int rc = load_file_alloc_with_progress(fs, BGM_FILE_NAME, &stream->data, &stream->size_bytes);
    if (rc != 0) {
        printf("%s not found/readable rc=%d: %s; trying %s fallback.\n",
               BGM_FILE_NAME, rc, fat32_last_error(), SONG_FILE_NAME);
        stream->name = SONG_FILE_NAME;
        rc = load_file_alloc_with_progress(fs, SONG_FILE_NAME, &stream->data, &stream->size_bytes);
    }

    if (rc != 0) {
        printf("No PCM BGM available; chart timing will still run from the audio clock.\n");
        stream->data = NULL;
        stream->size_bytes = 0;
        stream->offset = 0;
        return rc;
    }

    if (stream->size_bytes & 1u) {
        stream->size_bytes--;
    }
    stream->offset = 0;
    printf("%s loaded: %lu bytes PCM16 mono @ %u Hz.\n",
           stream->name,
           (unsigned long)stream->size_bytes,
           (unsigned)PIANO_SYNTH_AUDIO_FS_HZ);
    return 0;
}

static int songdb_name_present(const char name[SONGDB_NAME_LEN]) {
    if (name[0] == '\0') {
        return 0;
    }
    for (uint32_t i = 0; i < SONGDB_NAME_LEN; i++) {
        if (name[i] == '\0') {
            return 1;
        }
    }
    return 1;
}

static void songdb_copy_name(char dst[SONGDB_NAME_LEN], const char src[SONGDB_NAME_LEN]) {
    memcpy(dst, src, SONGDB_NAME_LEN);
    dst[SONGDB_NAME_LEN - 1u] = '\0';
}

static int load_songdb(const fat32_fs_t *fs, songdb_t *songdb) {
    uint8_t *data = NULL;
    uint32_t size = 0;
    int rc = load_file_alloc(fs, SONGDB_FILE_NAME, &data, &size);
    if (rc != 0) {
        printf("%s not found/readable rc=%d: %s; falling back to fixed single-song files.\n",
               SONGDB_FILE_NAME, rc, fat32_last_error());
        return rc;
    }

    if (size < sizeof(songdb_t)) {
        printf("%s invalid size %lu; expected at least %lu bytes.\n",
               SONGDB_FILE_NAME,
               (unsigned long)size,
               (unsigned long)sizeof(songdb_t));
        free(data);
        return -100;
    }

    memcpy(songdb, data, sizeof(songdb_t));
    free(data);

    if (memcmp(songdb->magic, "SDB1", 4) != 0 ||
        songdb->version != SONGDB_VERSION ||
        songdb->count == 0u ||
        songdb->count > SONGDB_MAX_SONGS) {
        printf("%s invalid header magic/version/count (%c%c%c%c v%u count=%u).\n",
               SONGDB_FILE_NAME,
               songdb->magic[0], songdb->magic[1], songdb->magic[2], songdb->magic[3],
               (unsigned)songdb->version,
               (unsigned)songdb->count);
        return -101;
    }

    for (uint32_t i = 0; i < songdb->count; i++) {
        if (!songdb_name_present(songdb->entries[i].bgm_name) ||
            !songdb_name_present(songdb->entries[i].chart_name)) {
            printf("%s entry %lu has an empty BGM or chart filename.\n",
                   SONGDB_FILE_NAME, (unsigned long)i);
            return -102;
        }
    }

    printf("%s loaded: %u song entries.\n", SONGDB_FILE_NAME, (unsigned)songdb->count);
    return 0;
}

static int load_chart_named(const fat32_fs_t *fs, const char *name,
                            uint8_t **out_chart_bytes, uint32_t *out_note_count) {
    uint8_t *chart_bytes = NULL;
    uint32_t chart_size = 0;
    int rc = load_file_alloc(fs, name, &chart_bytes, &chart_size);
    if (rc != 0) {
        printf("%s not found/readable rc=%d: %s\n", name, rc, fat32_last_error());
        return rc;
    }

    if (chart_size == 0u || (chart_size % sizeof(chart16_note_t)) != 0u) {
        printf("%s has invalid size %lu; expected a multiple of %lu bytes.\n",
               name,
               (unsigned long)chart_size,
               (unsigned long)sizeof(chart16_note_t));
        free(chart_bytes);
        return -100;
    }

    *out_chart_bytes = chart_bytes;
    *out_note_count = chart_size / sizeof(chart16_note_t);
    printf("%s loaded: %lu bytes, %lu notes.\n",
           name,
           (unsigned long)chart_size,
           (unsigned long)*out_note_count);
    return 0;
}

static uint8_t wait_for_song_select(uint8_t song_count, pcm_stream_t *menu_stream) {
    uint8_t last_selected = 0xFFu;
    int last_key1 = key1_pressed();

    printf("\nSong Select: SW[1:0] chooses song 1-%u; press KEY1 to confirm.\n",
           (unsigned)song_count);

    while (1) {
        uint8_t raw_index = switch_song_index();
        uint8_t selected = raw_index;
        if (selected >= song_count) {
            selected = (uint8_t)(song_count - 1u);
        }

        if (selected != last_selected) {
            leds_show_selected_song(selected);
            printf("Selected song %u (SW[1:0]=%u).\n",
                   (unsigned)(selected + 1u),
                   (unsigned)raw_index);
            last_selected = selected;
        }

        int key1 = key1_pressed();
        if (key1 && !last_key1) {
            while (key1_pressed()) {
                (void)service_audio_fifo_looping(menu_stream);
                usleep(1000);
            }
            return selected;
        }
        last_key1 = key1;
        (void)service_audio_fifo_looping(menu_stream);
        usleep(1000);
    }
}

static uint32_t service_audio_fifo(pcm_stream_t *stream) {
    uint32_t space = AUDIO_FIFO_SPACE_DIRECT();

    if (!stream || !stream->data || stream->offset >= stream->size_bytes) {
        return space;
    }

    uint32_t words = 0;
    while (space > 0u &&
           words < AUDIO_SERVICE_CHUNK_WORDS &&
           stream->offset < stream->size_bytes) {
        uint32_t remaining = stream->size_bytes - stream->offset;
        uint32_t word = 0;
        if (remaining >= 4u) {
            word = *(const uint32_t *)&stream->data[stream->offset];
            stream->offset += 4u;
        } else {
            for (uint32_t i = 0; i < remaining; i++) {
                word |= ((uint32_t)stream->data[stream->offset + i]) << (8u * i);
            }
            stream->offset = stream->size_bytes;
        }
        AUDIO_FIFO_WRITE_DIRECT(word);
        words++;
        space--;
    }

    return space;
}

static void prime_audio_fifo(pcm_stream_t *stream) {
    for (int i = 0; i < 12; i++) {
        if (service_audio_fifo(stream) < AUDIO_POLL_SAFE_SPACE_WORDS) {
            break;
        }
    }
}

static uint32_t service_audio_fifo_looping(pcm_stream_t *stream) {
    uint32_t space = AUDIO_FIFO_SPACE_DIRECT();

    if (!stream || !stream->data || stream->size_bytes == 0u) {
        return space;
    }

    uint32_t words = 0;
    while (space > 0u && words < AUDIO_SERVICE_CHUNK_WORDS) {
        uint32_t word = 0;

        if (stream->offset >= stream->size_bytes) {
            stream->offset = 0;
        }

        uint32_t remaining = stream->size_bytes - stream->offset;
        if (remaining >= 4u) {
            word = *(const uint32_t *)&stream->data[stream->offset];
            stream->offset += 4u;
        } else {
            for (uint32_t i = 0; i < 4u; i++) {
                if (stream->offset >= stream->size_bytes) {
                    stream->offset = 0;
                }
                word |= ((uint32_t)stream->data[stream->offset]) << (8u * i);
                stream->offset++;
            }
        }

        AUDIO_FIFO_WRITE_DIRECT(word);
        words++;
        space--;
    }

    return space;
}

static void prime_audio_fifo_looping(pcm_stream_t *stream) {
    for (int i = 0; i < 12; i++) {
        if (service_audio_fifo_looping(stream) < AUDIO_POLL_SAFE_SPACE_WORDS) {
            break;
        }
    }
}

static int pcm_stream_has_audio(const pcm_stream_t *stream) {
    return (stream && stream->data && stream->size_bytes != 0u);
}

static void start_menu_audio(pcm_stream_t *menu_stream) {
    if (!pcm_stream_has_audio(menu_stream)) {
        return;
    }

    printf("Starting looping menu BGM from %s (%lu bytes).\n",
           menu_stream->name ? menu_stream->name : MENU_FILE_NAME,
           (unsigned long)menu_stream->size_bytes);
    piano_synth_fifo_reset();
    piano_synth_sample_reset();
    menu_stream->offset = 0;
    prime_audio_fifo_looping(menu_stream);
    piano_synth_stream_enable(1);
}

static void stop_menu_audio(pcm_stream_t *menu_stream) {
    if (!pcm_stream_has_audio(menu_stream)) {
        return;
    }

    piano_synth_stream_enable(0);
    piano_synth_fifo_reset();
    menu_stream->offset = 0;
    printf("Stopped menu BGM and cleared audio FIFO.\n");
}

static void free_pcm_stream(pcm_stream_t *stream) {
    if (!stream) {
        return;
    }
    free(stream->data);
    memset(stream, 0, sizeof(*stream));
}

static uint8_t keycode_to_input_mask(uint8_t keycode) {
    switch (keycode) {
    case HID_KEY_Z: return 1u << 0;
    case HID_KEY_X: return 1u << 1;
    case HID_KEY_C: return 1u << 2;
    case HID_KEY_V: return 1u << 3;
    case HID_KEY_A: return 1u << 4;
    case HID_KEY_S: return 1u << 5;
    case HID_KEY_D: return 1u << 6;
    case HID_KEY_F: return 1u << 7;
    default:        return 0u;
    }
}

static uint8_t report_first_key(const usb_keyboard_report_t *report) {
    if (!report) {
        return 0u;
    }
    for (uint32_t i = 0; i < USB_KEYBOARD_MAX_KEYS; i++) {
        if (report->keycodes[i] != 0u) {
            return report->keycodes[i];
        }
    }
    return 0u;
}

static int report_has_key(const usb_keyboard_report_t *report, uint8_t keycode) {
    if (!report) {
        return 0;
    }
    for (uint32_t i = 0; i < USB_KEYBOARD_MAX_KEYS; i++) {
        if (report->keycodes[i] == keycode) {
            return 1;
        }
    }
    return 0;
}

static uint8_t report_to_input_mask(const usb_keyboard_report_t *report) {
    uint8_t mask = 0u;
    if (!report) {
        return 0u;
    }
    for (uint32_t i = 0; i < USB_KEYBOARD_MAX_KEYS; i++) {
        mask |= keycode_to_input_mask(report->keycodes[i]);
    }
    return mask;
}

static uint8_t chart_note_is_sky(const chart16_note_t *note) {
    if ((note->flags & CHART_FLAG_SKY) != 0u) {
        return 1u;
    }
    // Compatibility for early synthetic CHART16.BIN files that had flags=0
    // and used type=2 to mean a sky note. New assets use flags[1].
    return (note->flags == 0u && note->type == 2u) ? 1u : 0u;
}

static uint8_t chart_note_is_hold(const chart16_note_t *note) {
    return ((note->flags & CHART_FLAG_HOLD) != 0u || note->duration_ms != 0u) ? 1u : 0u;
}

static uint8_t chart_note_lane0(const chart16_note_t *note) {
    if (note->flags != 0u && note->lane >= 1u && note->lane <= 4u) {
        return (uint8_t)(note->lane - 1u);
    }
    return (uint8_t)(note->lane & 3u);
}

static uint8_t note_input_bit(const chart16_note_t *note) {
    return (uint8_t)((chart_note_is_sky(note) ? 4u : 0u) + chart_note_lane0(note));
}

static uint32_t abs_delta_ms(uint32_t a, uint32_t b) {
    return (a >= b) ? (a - b) : (b - a);
}

static uint8_t grade_for_delta(uint32_t delta_ms) {
    if (delta_ms <= JUDGE_SHINY_MS) {
        return JUDGE_GRADE_MAX;
    }
    if (delta_ms <= JUDGE_PURE_MS) {
        return JUDGE_GRADE_PURE;
    }
    if (delta_ms <= JUDGE_FAR_MS) {
        return JUDGE_GRADE_FAR;
    }
    return JUDGE_GRADE_NONE;
}

static uint8_t judgement_text_for_grade(uint8_t grade) {
    if (grade == JUDGE_GRADE_MAX) {
        return VGA_SCENE_JUDGEMENT_PURE;
    }
    if (grade == JUDGE_GRADE_PURE) {
        return VGA_SCENE_JUDGEMENT_GOOD;
    }
    if (grade == JUDGE_GRADE_FAR) {
        return VGA_SCENE_JUDGEMENT_BAD;
    }
    return VGA_SCENE_JUDGEMENT_NONE;
}

static void trigger_grade_judgement(uint8_t lane_mask, uint8_t grade) {
    vga_scene_trigger_judgement(lane_mask, VGA_SCENE_JUDGE_FX_HIT,
                                judgement_text_for_grade(grade));
}

static uint32_t hold_tick_count_for_note(const chart16_note_t *note) {
    uint32_t duration_ms = note->duration_ms;
    uint32_t ticks = (duration_ms + HOLD_TICK_MS - 1u) / HOLD_TICK_MS;
    return ticks ? ticks : 1u;
}

static uint32_t chart_note_judgement_count(const chart16_note_t *note) {
    return chart_note_is_hold(note) ? hold_tick_count_for_note(note) : 1u;
}

static uint32_t count_total_judgements(const chart16_note_t *notes, uint32_t note_count) {
    uint32_t total = 0u;
    for (uint32_t i = 0; i < note_count; i++) {
        total += chart_note_judgement_count(&notes[i]);
    }
    return total;
}

static void apply_score_grade(score_state_t *score, uint8_t grade) {
    if (grade == JUDGE_GRADE_MAX) {
        score->max_pure++;
    } else if (grade == JUDGE_GRADE_PURE) {
        score->pure++;
    } else if (grade == JUDGE_GRADE_FAR) {
        score->far++;
    } else {
        return;
    }

    score->combo++;
    if (score->combo > score->max_combo) {
        score->max_combo = score->combo;
    }
}

static void apply_lost(score_state_t *score) {
    score->lost++;
    score->combo = 0u;
}

static void apply_lost_ticks(score_state_t *score, uint32_t ticks) {
    score->lost += ticks;
    score->combo = 0u;
}

static int clamp_i(int value, int lo, int hi) {
    if (value < lo) {
        return lo;
    }
    if (value > hi) {
        return hi;
    }
    return value;
}

static uint32_t bin_to_bcd32(uint32_t value) {
    uint32_t bcd = 0u;

    for (int bit = 31; bit >= 0; bit--) {
        for (uint32_t digit = 0; digit < 8u; digit++) {
            uint32_t shift = digit * 4u;
            uint32_t nibble = (bcd >> shift) & 0xFu;
            if (nibble >= 5u) {
                bcd += 3u << shift;
            }
        }
        bcd = (bcd << 1) | ((value >> bit) & 1u);
    }

    return bcd;
}

static uint32_t calc_arcaea_score(const score_state_t *score) {
    if (!score || score->total_notes == 0u) {
        return 0u;
    }

    uint64_t weighted = 2ull * score->max_pure + 2ull * score->pure + score->far;
    uint64_t numerator = 10000000ull * weighted;
    uint64_t denominator = 2ull * score->total_notes;
    uint64_t value = numerator / denominator + score->max_pure;
    return (value > 99999999ull) ? 99999999u : (uint32_t)value;
}

static uint32_t calc_accuracy_x100(const score_state_t *score) {
    if (!score) {
        return 0u;
    }

    uint64_t judged = (uint64_t)score->max_pure + score->pure + score->far + score->lost;
    if (judged == 0ull) {
        return 0u;
    }

    uint64_t weighted = 2ull * score->max_pure + 2ull * score->pure + score->far;
    uint64_t numerator = 10000ull * weighted;
    uint64_t denominator = 2ull * judged;
    return (uint32_t)(numerator / denominator);
}

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void capture_result_stats(const score_state_t *score) {
    memset(&g_last_result_stats, 0, sizeof(g_last_result_stats));
    if (!score) {
        return;
    }

    // Result-screen naming follows the on-screen judgement text:
    // MAX_PURE -> pure, PURE -> good, FAR -> bad, LOST/MISS -> fail.
    g_last_result_stats.pure = score->max_pure;
    g_last_result_stats.good = score->pure;
    g_last_result_stats.bad = score->far;
    g_last_result_stats.fail = score->lost;
    g_last_result_stats.max_combo = score->max_combo;
    g_last_result_stats.score = calc_arcaea_score(score);
    g_last_result_stats.accuracy_x100 = calc_accuracy_x100(score);
    g_last_result_stats.total_judgements = score->total_notes;
}

static int bgi_get_layout(uint8_t *bg, uint32_t bg_size,
                          uint16_t *width_out,
                          uint16_t *height_out,
                          uint32_t *palette_offset,
                          uint32_t *pixel_offset,
                          uint32_t *pixel_size,
                          uint8_t **pixels) {
    if (!bg || bg_size < sizeof(bgi8_header_t)) {
        return -1;
    }
    if (memcmp(bg, "BGI8", 4) != 0) {
        return -2;
    }

    uint16_t version = read_le16(&bg[4]);
    uint16_t width = read_le16(&bg[6]);
    uint16_t height = read_le16(&bg[8]);
    uint16_t palette_count = read_le16(&bg[10]);
    uint32_t pal_off = read_le32(&bg[12]);
    uint32_t pix_off = read_le32(&bg[16]);
    uint32_t pix_size = read_le32(&bg[20]);

    uint32_t expected_pixels = 0u;
    if (width == VGA_SCENE_BG_WIDTH && height == VGA_SCENE_BG_HEIGHT) {
        expected_pixels = VGA_SCENE_BG_PIXELS;
    } else if (width == VGA_SCENE_BG_LOWRES_WIDTH && height == VGA_SCENE_BG_LOWRES_HEIGHT) {
        expected_pixels = VGA_SCENE_BG_LOWRES_PIXELS;
    }

    if (version != 1u ||
        palette_count != VGA_SCENE_PALETTE_COUNT ||
        expected_pixels == 0u ||
        pix_size != expected_pixels) {
        return -3;
    }
    if (pal_off > bg_size || pix_off > bg_size ||
        pal_off + VGA_SCENE_PALETTE_COUNT * 3u > bg_size ||
        pix_off + pix_size > bg_size) {
        return -4;
    }

    if (width_out) {
        *width_out = width;
    }
    if (height_out) {
        *height_out = height;
    }
    if (palette_offset) {
        *palette_offset = pal_off;
    }
    if (pixel_offset) {
        *pixel_offset = pix_off;
    }
    if (pixel_size) {
        *pixel_size = pix_size;
    }
    if (pixels) {
        *pixels = bg + pix_off;
    }
    return 0;
}

static int bgi_set_palette_rgb(uint8_t *bg, uint32_t bg_size, uint8_t idx,
                               uint8_t r, uint8_t g, uint8_t b) {
    uint32_t palette_offset = 0;
    int rc = bgi_get_layout(bg, bg_size, NULL, NULL, &palette_offset, NULL, NULL, NULL);
    if (rc != 0) {
        return rc;
    }

    uint8_t *palette = bg + palette_offset;
    palette[(uint32_t)idx * 3u + 0u] = r;
    palette[(uint32_t)idx * 3u + 1u] = g;
    palette[(uint32_t)idx * 3u + 2u] = b;
    return 0;
}

static int sg700_scaled_by_height(int value, int src_h, int dst_h) {
    if (value <= 0 || src_h <= 0 || dst_h <= 0) {
        return 0;
    }
    int scaled = (value * dst_h + src_h / 2) / src_h;
    return scaled < 1 ? 1 : scaled;
}

static int sg700_dest_height(const sg700_7_glyph_t *g, int extra_px) {
    if (!g || g->h == 0u) {
        return 0;
    }
    int dst_h = (int)g->h + extra_px;
    return dst_h < 1 ? 1 : dst_h;
}

static int sg700_char_advance(char c, int extra_px) {
    const sg700_7_glyph_t *g = sg700_7_get_glyph(c);
    if (!g) {
        return 4 + extra_px;
    }
    int dst_h = sg700_dest_height(g, extra_px);
    if (dst_h == 0) {
        return (int)g->advance + extra_px;
    }
    return sg700_scaled_by_height((int)g->advance, (int)g->h, dst_h);
}

static void draw_sg700_glyph_bgi8(uint8_t *pixels, uint16_t width, uint16_t height,
                                  int x, int y,
                                  const sg700_7_glyph_t *g,
                                  int extra_px, int size_mul, uint8_t color_idx) {
    if (!pixels || !g || g->w == 0u || g->h == 0u) {
        return;
    }

    if (size_mul < 1) {
        size_mul = 1;
    }
    int dst_h = sg700_dest_height(g, extra_px) * size_mul;
    int dst_w = sg700_scaled_by_height((int)g->w, (int)g->h, dst_h);
    if (dst_w <= 0 || dst_h <= 0) {
        return;
    }

    const uint16_t *rows = sg700_7_glyph_rows(g);
    for (int dy = 0; dy < dst_h; dy++) {
        int py = y + dy;
        if (py < 0 || py >= (int)height) {
            continue;
        }
        int sy = (dy * (int)g->h) / dst_h;
        uint16_t row = rows[sy];
        for (int dx = 0; dx < dst_w; dx++) {
            int px = x + dx;
            if (px < 0 || px >= (int)width) {
                continue;
            }
            int sx = (dx * (int)g->w) / dst_w;
            uint16_t mask = (uint16_t)(1u << ((int)g->w - 1 - sx));
            if (row & mask) {
                pixels[(uint32_t)py * width + (uint32_t)px] = color_idx;
            }
        }
    }
}

static int sg700_char_advance_scaled(char c, int extra_px, int size_mul) {
    int advance = sg700_char_advance(c, extra_px);
    return advance * (size_mul < 1 ? 1 : size_mul);
}

static int sg700_text_width_scaled(const char *text, int extra_px, int size_mul) {
    int width = 0;
    if (!text) {
        return 0;
    }
    while (*text) {
        width += sg700_char_advance_scaled(*text++, extra_px, size_mul);
    }
    return width;
}

static void draw_sg700_text_bgi8(uint8_t *pixels, uint16_t width, uint16_t height,
                                 int x, int y,
                                 const char *text, uint8_t color_idx,
                                 int extra_px, int size_mul) {
    if (!text) {
        return;
    }
    while (*text) {
        const sg700_7_glyph_t *g = sg700_7_get_glyph(*text);
        if (g) {
            draw_sg700_glyph_bgi8(pixels, width, height, x, y, g, extra_px, size_mul, color_idx);
        }
        x += sg700_char_advance_scaled(*text, extra_px, size_mul);
        text++;
    }
}

static void draw_sg700_text_center_bgi8(uint8_t *pixels, uint16_t width, uint16_t height,
                                        int cx, int y,
                                        const char *text, uint8_t color_idx,
                                        int extra_px, int size_mul) {
    int x = cx - sg700_text_width_scaled(text, extra_px, size_mul) / 2;
    draw_sg700_text_bgi8(pixels, width, height, x, y, text, color_idx, extra_px, size_mul);
}

static char rank_letter_from_score(uint32_t score) {
    uint32_t first_two = score / 100000u;
    if (first_two > 100u) {
        first_two = 100u;
    }

    if (first_two >= 85u) {
        return 'A';
    }
    if (first_two >= 72u) {
        return 'B';
    }
    if (first_two >= 60u) {
        return 'C';
    }
    if (first_two >= 40u) {
        return 'D';
    }
    return 'F';
}

static int score_page_prepare_text_overlay(uint8_t *bg, uint32_t bg_size,
                                           const game_result_stats_t *stats) {
    if (!stats) {
        return -1;
    }

    uint16_t bg_width = 0u;
    uint16_t bg_height = 0u;
    uint8_t *pixels = NULL;
    int rc = bgi_get_layout(bg, bg_size, &bg_width, &bg_height, NULL, NULL, NULL, &pixels);
    if (rc != 0) {
        return rc;
    }

    (void)bgi_set_palette_rgb(bg, bg_size, PAL_IDX_RANK_LETTER, 255u, 0u, 0u);
    (void)bgi_set_palette_rgb(bg, bg_size, PAL_IDX_GRADE, 239u, 23u, 116u);
    (void)bgi_set_palette_rgb(bg, bg_size, PAL_IDX_RANK, 137u, 75u, 16u);
    (void)bgi_set_palette_rgb(bg, bg_size, PAL_IDX_STAT, 184u, 212u, 248u);

    char score_text[16];
    char rank_text[2];
    char recall_text[16];
    char pure_text[16];
    char good_text[16];
    char bad_text[16];

    snprintf(score_text, sizeof(score_text), "%lu", (unsigned long)stats->score);
    rank_text[0] = rank_letter_from_score(stats->score);
    rank_text[1] = '\0';
    snprintf(recall_text, sizeof(recall_text), "%lu.%02lu%%",
             (unsigned long)(stats->accuracy_x100 / 100u),
             (unsigned long)(stats->accuracy_x100 % 100u));
    snprintf(pure_text, sizeof(pure_text), "%lu", (unsigned long)stats->pure);
    snprintf(good_text, sizeof(good_text), "%lu", (unsigned long)stats->good);
    snprintf(bad_text, sizeof(bad_text), "%lu", (unsigned long)stats->bad);

    int coord_scale = (bg_width >= VGA_SCENE_BG_WIDTH) ? 2 : 1;

    // Score is drawn 3 source px higher and 5 source px taller than the other values.
    draw_sg700_text_center_bgi8(pixels, bg_width, bg_height,
                                160 * coord_scale, 159 * coord_scale,
                                score_text, PAL_IDX_GRADE, 5, coord_scale);
    // Rank is based on the first two score digits and intentionally oversized.
    draw_sg700_text_center_bgi8(pixels, bg_width, bg_height,
                                96 * coord_scale, 160 * coord_scale,
                                rank_text, PAL_IDX_RANK_LETTER, 0, coord_scale * 7);
    draw_sg700_text_bgi8(pixels, bg_width, bg_height,
                         68 * coord_scale, 203 * coord_scale,
                         recall_text, PAL_IDX_RANK, 0, coord_scale);
    draw_sg700_text_bgi8(pixels, bg_width, bg_height,
                         250 * coord_scale, 178 * coord_scale,
                         pure_text, PAL_IDX_STAT, 0, coord_scale);
    draw_sg700_text_bgi8(pixels, bg_width, bg_height,
                         250 * coord_scale, 193 * coord_scale,
                         good_text, PAL_IDX_STAT, 0, coord_scale);
    draw_sg700_text_bgi8(pixels, bg_width, bg_height,
                         250 * coord_scale, 208 * coord_scale,
                         bad_text, PAL_IDX_STAT, 0, coord_scale);
    return 0;
}

static void update_score_display(const score_state_t *score) {
    uint32_t score_value = calc_arcaea_score(score);
    uint32_t combo_value = score->combo > 9999u ? 9999u : score->combo;
    uint32_t accuracy_value = calc_accuracy_x100(score) / 100u;
    if (accuracy_value > 9999u) {
        accuracy_value = 9999u;
    }

    vga_scene_set_numbers(bin_to_bcd32(score_value),
                          (uint16_t)bin_to_bcd32(combo_value),
                          (uint16_t)bin_to_bcd32(accuracy_value));
}

static int note_y_for_time(uint32_t note_ms, uint32_t now_ms, int judge_y) {
    int64_t delta_ms = (int64_t)note_ms - (int64_t)now_ms;
    return judge_y - (int)((delta_ms * NOTE_SCROLL_PX_PER_SEC) / 1000);
}

static void upload_visible_notes(const chart16_note_t *notes,
                                 const uint8_t *note_state,
                                 uint32_t note_count,
                                 uint32_t now_ms,
                                 uint32_t *scan_start) {
    uint32_t ground_words[VGA_SCENE_NOTE_SLOTS];
    uint32_t sky_words[VGA_SCENE_NOTE_SLOTS];
    uint32_t ground_count = 0u;
    uint32_t sky_count = 0u;
    uint32_t start = scan_start ? *scan_start : 0u;
    uint32_t visible_before_ms = 800u;
    uint32_t visible_after_ms = 2000u;

    for (uint32_t i = 0; i < VGA_SCENE_NOTE_SLOTS; i++) {
        ground_words[i] = 0u;
        sky_words[i] = 0u;
    }

    while (start < note_count &&
           notes[start].time_ms + (uint32_t)notes[start].duration_ms + visible_before_ms < now_ms) {
        start++;
    }
    if (scan_start) {
        *scan_start = start;
    }

    for (uint32_t i = start; i < note_count; i++) {
        if (notes[i].time_ms > now_ms + visible_after_ms) {
            break;
        }

        uint8_t state = note_state[i];
        if (state == NOTE_STATE_JUDGED || state == NOTE_STATE_LOST) {
            continue;
        }

        const chart16_note_t *note = &notes[i];
        uint8_t is_sky = chart_note_is_sky(note);
        uint8_t is_hold = chart_note_is_hold(note);
        uint8_t lane = chart_note_lane0(note);
        int top_y = is_sky ? SKY_TOP_Y : GROUND_TOP_Y;
        int bottom_y = is_sky ? SKY_BOTTOM_Y : GROUND_BOTTOM_Y;
        int judge_y = is_sky ? SKY_JUDGE_Y : GROUND_JUDGE_Y;
        int y = note_y_for_time(note->time_ms, now_ms, judge_y);
        int hold_height = 0;
        int visible = (y >= top_y - 32) && (y <= bottom_y + 32);

        if (is_hold) {
            uint32_t end_ms = note->time_ms + (uint32_t)note->duration_ms;
            int head_y = note_y_for_time(note->time_ms, now_ms, judge_y);
            int tail_y = note_y_for_time(end_ms, now_ms, judge_y);
            int body_bottom = (state == NOTE_STATE_HOLDING) ? judge_y : head_y;
            int body_top = tail_y;

            y = body_bottom;
            hold_height = body_bottom - body_top;
            if (hold_height < 0) {
                hold_height = 0;
            }
            visible = (body_bottom >= top_y - 32) && (body_top <= bottom_y + 32);
        }

        if (!visible) {
            continue;
        }

        y = clamp_i(y, 0, 1023);
        hold_height = clamp_i(hold_height, 0, 1023);
        uint32_t word = vga_scene_pack_note(1u, is_hold, note->type, lane,
                                            (uint16_t)y, (uint16_t)hold_height);
        if (is_sky) {
            if (sky_count < VGA_SCENE_NOTE_SLOTS) {
                sky_words[sky_count++] = word;
            }
        } else {
            if (ground_count < VGA_SCENE_NOTE_SLOTS) {
                ground_words[ground_count++] = word;
            }
        }
    }

    vga_scene_begin_note_upload(0u);
    for (uint32_t i = 0; i < VGA_SCENE_NOTE_SLOTS; i++) {
        vga_scene_write_note_word(ground_words[i]);
    }
    vga_scene_begin_note_upload(1u);
    for (uint32_t i = 0; i < VGA_SCENE_NOTE_SLOTS; i++) {
        vga_scene_write_note_word(sky_words[i]);
    }
}

static int __attribute__((unused)) wait_for_space_or_key1(int usb_ok) {
    uint8_t last_usb_key = 0;
    int last_key1 = key1_pressed();

    printf("\nPress USB keyboard SPACE to start playback");
    if (!usb_ok) {
        printf(" (USB unavailable; press board KEY1 fallback)");
    }
    printf(".\n");

    while (1) {
        if (usb_ok) {
            usb_keyboard_report_t report;
            int rc = usb_keyboard_poll_report(&report);
            if (rc == 0) {
                uint8_t key = report_first_key(&report);
                uint8_t input_mask = report_to_input_mask(&report);
                vga_scene_set_keycode(key);
                vga_scene_set_input_mask(input_mask);
                if (report_has_key(&report, HID_KEY_SPACE)) {
                    leds_set(LED_SPACE);
                    if (last_usb_key != HID_KEY_SPACE) {
                        return 0;
                    }
                } else {
                    leds_clear(LED_SPACE);
                }
                last_usb_key = report_has_key(&report, HID_KEY_SPACE) ? HID_KEY_SPACE : key;
            } else if (rc == -3) {
                printf("USB poll stopped rc=%d: %s\n", rc, usb_keyboard_last_error());
                usb_ok = 0;
                leds_clear(LED_USB_OK);
                vga_scene_set_keycode(0u);
                vga_scene_set_input_mask(0u);
                printf("Use board KEY1 as fallback start.\n");
            }
        }

        int key1 = key1_pressed();
        if (!usb_ok && key1 && !last_key1) {
            return 0;
        }
        last_key1 = key1;
        usleep(1000);
    }
}

static void enter_score_page(const fat32_fs_t *fs, uint8_t selected_song_index,
                             pcm_stream_t *stream) {
    const char *result_bg_name = result_bg_name_for_song(selected_song_index);
    const game_result_stats_t *stats = storage_audio_last_result_stats();
    uint8_t *bg = NULL;
    uint32_t bg_size = 0;

    vga_scene_set_keycode(0u);
    vga_scene_set_input_mask(0u);
    vga_scene_clear_notes();

    int rc = load_file_alloc(fs, result_bg_name, &bg, &bg_size);
    if (rc != 0) {
        printf("%s not loaded rc=%d: %s; keeping current background for score page.\n",
               result_bg_name, rc, fat32_last_error());
        vga_scene_set_layers(1u, 0u);
    } else {
        rc = score_page_prepare_text_overlay(bg, bg_size, stats);
        if (rc != 0) {
            printf("%s result text draw skipped rc=%d.\n", result_bg_name, rc);
        }

        rc = vga_scene_load_bgi8(bg, bg_size);
        if (rc == 0) {
            printf("%s loaded into VGA scene buffer with result digits (%lu bytes).\n",
                   result_bg_name, (unsigned long)bg_size);
            vga_scene_set_layers(1u, 0u);
        } else {
            printf("%s rejected by VGA loader rc=%d; keeping current background for score page.\n",
                   result_bg_name, rc);
            vga_scene_set_layers(1u, 0u);
        }
        free(bg);
    }
    vga_scene_set_game_state(VGA_SCENE_GAME_RESULT);

    if (pcm_stream_has_audio(stream)) {
        piano_synth_fifo_reset();
        piano_synth_sample_reset();
        stream->offset = 0;
        prime_audio_fifo_looping(stream);
        piano_synth_stream_enable(1);
        printf("Score page ready: %s; looping %s from the beginning.\n",
               result_bg_name,
               stream->name ? stream->name : "selected BGM");
    } else {
        piano_synth_stream_enable(0);
        piano_synth_fifo_reset();
        printf("Score page ready: %s; no result-page BGM available.\n",
               result_bg_name);
    }

    while (1) {
        (void)service_audio_fifo_looping(stream);
        usleep(1000);
    }
}

static void play_chart(const chart16_note_t *notes, uint32_t note_count,
                       pcm_stream_t *stream, int usb_ok) {
    uint32_t note_off_ms = 0;
    int note_is_on = 0;
    uint32_t next_audio_note = 0;
    uint32_t next_miss_note = 0;
    uint32_t next_debug_ms = 0;
    uint32_t last_vga_upload_ms = 0;
    uint32_t last_hold_check_ms = UINT32_MAX;
    uint32_t next_usb_poll_ms = 0;
    uint32_t visible_scan_start = 0;
    uint32_t total_judgements = count_total_judgements(notes, note_count);
    uint32_t remaining_judgements = total_judgements;
    uint32_t holding_count = 0;
    uint8_t current_input_mask = 0u;
    uint8_t previous_input_mask = 0u;
    int first_vga_upload = 1;
    int score_dirty = 1;

    uint8_t *note_state = (uint8_t *)calloc(note_count ? note_count : 1u, sizeof(uint8_t));
    uint16_t *hold_tick_total = (uint16_t *)calloc(note_count ? note_count : 1u, sizeof(uint16_t));
    uint16_t *hold_tick_count = (uint16_t *)calloc(note_count ? note_count : 1u, sizeof(uint16_t));
    uint32_t *hold_next_tick_ms = (uint32_t *)calloc(note_count ? note_count : 1u, sizeof(uint32_t));
    uint32_t *holding_indices = (uint32_t *)calloc(note_count ? note_count : 1u, sizeof(uint32_t));
    if (!note_state || !hold_tick_total || !hold_tick_count || !hold_next_tick_ms || !holding_indices) {
        printf("Playback state allocation failed for %lu notes.\n", (unsigned long)note_count);
        free(note_state);
        free(hold_tick_total);
        free(hold_tick_count);
        free(hold_next_tick_ms);
        free(holding_indices);
        leds_set(LED_ERROR);
        return;
    }

    for (uint32_t i = 0; i < note_count; i++) {
        if (chart_note_is_hold(&notes[i])) {
            uint32_t ticks = hold_tick_count_for_note(&notes[i]);
            hold_tick_total[i] = (ticks > 0xFFFFu) ? 0xFFFFu : (uint16_t)ticks;
        }
    }

    score_state_t score;
    memset(&score, 0, sizeof(score));
    score.total_notes = total_judgements;
    memset(&g_last_result_stats, 0, sizeof(g_last_result_stats));

    leds_clear(LED_DONE | LED_ERROR | LED_SPACE);
    leds_set(LED_PLAYING);
    vga_scene_clear_notes();
    vga_scene_set_keycode(0u);
    vga_scene_set_input_mask(0u);
    update_score_display(&score);
    vga_scene_set_game_state(VGA_SCENE_GAME_PLAYING);
    printf("Playback started: %lu notes, timing from audio sample counter.\n",
           (unsigned long)note_count);
#if !ENABLE_CHART_PIANO_AUDIO
    printf("Chart piano audio is disabled in software; PCM BGM remains enabled.\n");
#endif

    while (remaining_judgements > 0u || note_is_on) {
        uint32_t fifo_space = service_audio_fifo(stream);
        uint32_t now_ms = sample_to_ms(piano_synth_sample_count());

        if (usb_ok && now_ms >= next_usb_poll_ms) {
            usb_keyboard_report_t report;
            int rc = usb_keyboard_poll_report_playback(&report);
            if (rc == 0) {
                uint8_t key = report_first_key(&report);
                current_input_mask = report_to_input_mask(&report);
                vga_scene_set_keycode(key);
                vga_scene_set_input_mask(current_input_mask);
            } else if (rc == -3) {
                printf("USB keyboard removed during playback: %s\n", usb_keyboard_last_error());
                usb_ok = 0;
                leds_clear(LED_USB_OK);
                current_input_mask = 0u;
                vga_scene_set_keycode(0u);
                vga_scene_set_input_mask(0u);
            }
            do {
                next_usb_poll_ms += USB_PLAYBACK_POLL_INTERVAL_MS;
            } while (now_ms >= next_usb_poll_ms);
            fifo_space = service_audio_fifo(stream);
        }

        uint8_t input_changed = (current_input_mask != previous_input_mask);
        uint8_t press_edges = current_input_mask & (uint8_t)~previous_input_mask;
        previous_input_mask = current_input_mask;

        if (now_ms >= next_debug_ms) {
            uint32_t status = IORD_32DIRECT(PIANO_SYNTH_BASE, PIANO_SYNTH_REG_STATUS);
            printf("audio t=%lu fifo_space=%lu offset=%lu status=0x%08lx\n",
                   (unsigned long)now_ms,
                   (unsigned long)fifo_space,
                   (unsigned long)(stream ? stream->offset : 0u),
                   (unsigned long)status);
            do {
                next_debug_ms += AUDIO_DEBUG_INTERVAL_MS;
            } while (now_ms >= next_debug_ms);
        }

        if (note_is_on && now_ms >= note_off_ms) {
            piano_synth_note_off();
            note_is_on = 0;
        }

        while (next_audio_note < note_count && notes[next_audio_note].time_ms <= now_ms) {
#if ENABLE_CHART_PIANO_AUDIO || ENABLE_CHART_NOTE_LOG
            uint8_t velocity = notes[next_audio_note].velocity ? notes[next_audio_note].velocity : 96u;
            uint32_t hold_ms = notes[next_audio_note].duration_ms ? notes[next_audio_note].duration_ms : DEFAULT_TAP_MS;
#endif

            if (notes[next_audio_note].instrument != 0u || notes[next_audio_note].midi_note != 0u) {
#if ENABLE_CHART_PIANO_AUDIO
                piano_synth_note_on(notes[next_audio_note].midi_note, velocity);
                note_is_on = 1;
                note_off_ms = now_ms + hold_ms;
#else
                note_is_on = 0;
#endif
            }

#if ENABLE_CHART_NOTE_LOG
            printf("note[%lu] t=%lu now=%lu midi=%u vel=%u hold=%lu lane=%u type=%u\n",
                   (unsigned long)next_audio_note,
                   (unsigned long)notes[next_audio_note].time_ms,
                   (unsigned long)now_ms,
                   (unsigned)notes[next_audio_note].midi_note,
                   (unsigned)velocity,
                   (unsigned long)hold_ms,
                   (unsigned)notes[next_audio_note].lane,
                   (unsigned)notes[next_audio_note].type);
#endif
            next_audio_note++;
        }

        for (uint8_t bit = 0; bit < 8u; bit++) {
            if ((press_edges & (1u << bit)) == 0u) {
                continue;
            }

            uint32_t best_index = note_count;
            uint32_t best_delta = JUDGE_FAR_MS + 1u;
            for (uint32_t i = next_miss_note; i < note_count; i++) {
                if (notes[i].time_ms > now_ms + JUDGE_FAR_MS) {
                    break;
                }
                if (note_state[i] != NOTE_STATE_PENDING ||
                    note_input_bit(&notes[i]) != bit) {
                    continue;
                }

                uint32_t delta = abs_delta_ms(now_ms, notes[i].time_ms);
                if (delta <= JUDGE_FAR_MS && delta < best_delta) {
                    best_delta = delta;
                    best_index = i;
                }
            }

            if (best_index != note_count) {
                uint8_t grade = grade_for_delta(best_delta);
                uint8_t lane_mask = (uint8_t)(1u << bit);
                if (chart_note_is_hold(&notes[best_index])) {
                    note_state[best_index] = NOTE_STATE_HOLDING;
                    hold_tick_count[best_index] = 0u;
                    hold_next_tick_ms[best_index] = notes[best_index].time_ms;
                    holding_indices[holding_count++] = best_index;
                    vga_scene_trigger_judgement(lane_mask, VGA_SCENE_JUDGE_FX_HIT,
                                                VGA_SCENE_JUDGEMENT_NONE);
                } else {
                    note_state[best_index] = NOTE_STATE_JUDGED;
                    apply_score_grade(&score, grade);
                    if (remaining_judgements != 0u) {
                        remaining_judgements--;
                    }
                    trigger_grade_judgement(lane_mask, grade);
                    score_dirty = 1;
                }
                first_vga_upload = 1;
            }
        }

        while (next_miss_note < note_count &&
               now_ms > notes[next_miss_note].time_ms + JUDGE_FAR_MS) {
            if (note_state[next_miss_note] == NOTE_STATE_PENDING) {
                uint8_t lane_mask = (uint8_t)(1u << note_input_bit(&notes[next_miss_note]));
                uint32_t missed = chart_note_judgement_count(&notes[next_miss_note]);
                note_state[next_miss_note] = NOTE_STATE_LOST;
                apply_lost_ticks(&score, missed);
                if (remaining_judgements >= missed) {
                    remaining_judgements -= missed;
                } else {
                    remaining_judgements = 0u;
                }
                vga_scene_trigger_judgement(lane_mask, VGA_SCENE_JUDGE_FX_MISS,
                                            VGA_SCENE_JUDGEMENT_MISS);
                score_dirty = 1;
                first_vga_upload = 1;
            }
            next_miss_note++;
        }

        if (now_ms != last_hold_check_ms) {
            last_hold_check_ms = now_ms;
            uint32_t hold_pos = 0u;
            while (hold_pos < holding_count) {
                uint32_t i = holding_indices[hold_pos];
                if (i >= note_count || note_state[i] != NOTE_STATE_HOLDING) {
                    holding_indices[hold_pos] = holding_indices[--holding_count];
                    continue;
                }

                uint8_t bit = note_input_bit(&notes[i]);
                uint16_t total_ticks = hold_tick_total[i] ? hold_tick_total[i] : 1u;
                while (hold_tick_count[i] < total_ticks && now_ms >= hold_next_tick_ms[i]) {
                    uint8_t lane_mask = (uint8_t)(1u << bit);
                    if ((current_input_mask & lane_mask) != 0u) {
                        apply_score_grade(&score, JUDGE_GRADE_MAX);
                        vga_scene_trigger_judgement(lane_mask, VGA_SCENE_JUDGE_FX_HIT,
                                                    VGA_SCENE_JUDGEMENT_PURE);
                    } else {
                        apply_lost(&score);
                        vga_scene_trigger_judgement(lane_mask, VGA_SCENE_JUDGE_FX_MISS,
                                                    VGA_SCENE_JUDGEMENT_MISS);
                    }
                    if (remaining_judgements != 0u) {
                        remaining_judgements--;
                    }
                    hold_tick_count[i]++;
                    hold_next_tick_ms[i] += HOLD_TICK_MS;
                    score_dirty = 1;
                    first_vga_upload = 1;
                }

                if (hold_tick_count[i] >= total_ticks) {
                    note_state[i] = NOTE_STATE_JUDGED;
                    first_vga_upload = 1;
                    holding_indices[hold_pos] = holding_indices[--holding_count];
                    continue;
                }
                hold_pos++;
            }
        }

        if (score_dirty) {
            update_score_display(&score);
            score_dirty = 0;
        }

        if (first_vga_upload || input_changed ||
            (now_ms - last_vga_upload_ms) >= VGA_REFRESH_INTERVAL_MS) {
            (void)service_audio_fifo(stream);
            upload_visible_notes(notes, note_state, note_count, now_ms, &visible_scan_start);
            (void)service_audio_fifo(stream);
            last_vga_upload_ms = now_ms;
            first_vga_upload = 0;
        }
    }

    piano_synth_note_off();
    piano_synth_stream_enable(0);
    vga_scene_set_keycode(0u);
    vga_scene_set_input_mask(0u);
    vga_scene_clear_notes();
    leds_clear(LED_PLAYING);
    leds_set(LED_DONE);
    uint32_t final_status = IORD_32DIRECT(PIANO_SYNTH_BASE, PIANO_SYNTH_REG_STATUS);
    capture_result_stats(&score);
    printf("Playback done at %lu ms.\n",
           (unsigned long)sample_to_ms(piano_synth_sample_count()));
    printf("score=%lu max_pure=%lu pure=%lu far=%lu lost=%lu max_combo=%lu accuracy_x100=%lu\n",
           (unsigned long)calc_arcaea_score(&score),
           (unsigned long)score.max_pure,
           (unsigned long)score.pure,
           (unsigned long)score.far,
           (unsigned long)score.lost,
           (unsigned long)score.max_combo,
           (unsigned long)calc_accuracy_x100(&score));
    printf("underflow=%lu\n",
           (unsigned long)((final_status & PIANO_SYNTH_STATUS_UNDERFLOW) ? 1u : 0u));

    free(note_state);
    free(hold_tick_total);
    free(hold_tick_count);
    free(hold_next_tick_ms);
    free(holding_indices);
}

int main(void) {
    printf("\n=== storage_audio_advanced SD BG + PCM BGM + chart ===\n");

    IOWR_32DIRECT(LED_BASE, 0, 0u);
    vga_scene_init();
    piano_synth_init();
    printf("Audio engine version: 0x%08lx\n",
           (unsigned long)piano_synth_read(PIANO_SYNTH_REG_VERSION));
    printf("VGA scene version: 0x%08lx\n",
           (unsigned long)vga_scene_read(VGA_SCENE_REG_VERSION));
    printf("SD SPI version: 0x%08lx\n",
           (unsigned long)sd_spi_reg_read(SD_SPI_REG_VERSION));

    if (piano_synth_wait_codec_ready(5000000u) == 0) {
        leds_set(LED_CODEC_READY);
        printf("WM8731 codec ready.\n");
    } else {
        printf("WARNING: codec not ready yet; audio may stay silent.\n");
    }

    (void)memtest_malloc_bytes(1024u * 1024u);

    printf("\nInitializing SD card...\n");
    int rc = sd_card_init();
    if (rc != 0) {
        printf("SD init failed rc=%d: %s\n", rc, sd_last_error());
        leds_set(LED_ERROR);
        piano_synth_mute(1);
        while (1) {}
    }
    leds_set(LED_SD_OK);
    printf("SD init OK. Card type: %s\n",
           sd_card_is_sdhc() ? "SDHC/SDXC block-addressed" : "SDSC byte-addressed");

    fat32_fs_t fs;
    rc = fat32_mount(&fs);
    if (rc != 0) {
        printf("FAT32 mount failed rc=%d: %s\n", rc, fat32_last_error());
        leds_set(LED_ERROR);
        piano_synth_mute(1);
        while (1) {}
    }
    printf("FAT32 mount OK. part_lba=%lu data_lba=%lu spc=%u root_cluster=%lu\n",
           (unsigned long)fs.partition_lba,
           (unsigned long)fs.cluster_begin_lba,
           (unsigned)fs.sectors_per_cluster,
           (unsigned long)fs.root_cluster);

    songdb_t songdb;
    int songdb_ok = (load_songdb(&fs, &songdb) == 0);
    pcm_stream_t menu_stream;
    memset(&menu_stream, 0, sizeof(menu_stream));
    if (load_bgm_named(&fs, MENU_FILE_NAME, &menu_stream) == 0) {
        start_menu_audio(&menu_stream);
    } else {
        printf("%s unavailable; Opening 2 and song-select menu will stay silent.\n",
               MENU_FILE_NAME);
    }
    pcm_stream_t *menu_audio = pcm_stream_has_audio(&menu_stream) ? &menu_stream : NULL;

    pcm_stream_t stream;
    memset(&stream, 0, sizeof(stream));
    uint8_t *chart_bytes = NULL;
    uint32_t note_count = 0;
    uint8_t selected_song_index = 0u;
    int usb_ok = 0;

    wait_for_key1_press_release("\nOpening 2 ready. Press KEY1 to continue.", menu_audio);

    if (songdb_ok) {
        (void)load_select_background(&fs);
        uint8_t selected = wait_for_song_select((uint8_t)songdb.count, menu_audio);
        selected_song_index = selected;
        stop_menu_audio(menu_audio);
        free_pcm_stream(&menu_stream);
        menu_audio = NULL;

        char selected_bgm[SONGDB_NAME_LEN];
        char selected_chart[SONGDB_NAME_LEN];
        songdb_copy_name(selected_bgm, songdb.entries[selected].bgm_name);
        songdb_copy_name(selected_chart, songdb.entries[selected].chart_name);
        printf("Confirmed song %u: bgm=%s chart=%s\n",
               (unsigned)(selected + 1u), selected_bgm, selected_chart);
        leds_clear(LED_SELECT_MASK);

        rc = load_bgm_named(&fs, selected_bgm, &stream);
        if (rc != 0) {
            fatal_idle();
        }
        rc = load_chart_named(&fs, selected_chart, &chart_bytes, &note_count);
        if (rc != 0) {
            free(stream.data);
            fatal_idle();
        }
        (void)load_optional_background(&fs);
    } else {
        stop_menu_audio(menu_audio);
        free_pcm_stream(&menu_stream);
        menu_audio = NULL;

        printf("Single-song fallback: %s + %s + %s.\n",
               BGM_FILE_NAME, CHART_FILE_NAME, BG_FILE_NAME);
        leds_clear(LED_SELECT_MASK);
        (void)load_optional_background(&fs);
        (void)load_bgm_or_song(&fs, &stream);
        rc = load_chart_named(&fs, CHART_FILE_NAME, &chart_bytes, &note_count);
        if (rc != 0) {
            free(stream.data);
            fatal_idle();
        }
    }

    chart16_note_t *notes = (chart16_note_t *)chart_bytes;
    leds_set(LED_CHART_OK);

    printf("\nInitializing USB keyboard...\n");
    usb_ok = (usb_keyboard_init() == 0);
    if (usb_ok) {
        leds_set(LED_USB_OK);
        printf("USB keyboard ready. Space HID usage is 0x%02x.\n", HID_KEY_SPACE);
    } else {
        printf("USB keyboard init failed: %s\n", usb_keyboard_last_error());
        printf("Audio/VGA are ready; gameplay will run without USB keyboard input.\n");
    }

    piano_synth_fifo_reset();
    piano_synth_sample_reset();
    stream.offset = 0;
    prime_audio_fifo(&stream);
    piano_synth_stream_enable(1);
    play_chart(notes, note_count, &stream, usb_ok);
    enter_score_page(&fs, selected_song_index, &stream);

    free(chart_bytes);
    free(stream.data);
    printf("\nIdle. Reset or rerun ELF to play again.\n");
    while (1) {}
    return 0;
}
