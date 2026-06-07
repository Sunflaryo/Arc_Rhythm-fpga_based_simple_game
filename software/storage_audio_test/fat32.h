#ifndef FAT32_H
#define FAT32_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t partition_lba;
    uint32_t fat_begin_lba;
    uint32_t cluster_begin_lba;
    uint32_t root_cluster;
    uint32_t fat_size_sectors;
    uint8_t  sectors_per_cluster;
    uint8_t  number_of_fats;
} fat32_fs_t;

typedef struct {
    char     name_83[12];
    uint32_t first_cluster;
    uint32_t size_bytes;
} fat32_file_t;

typedef void (*fat32_read_progress_cb_t)(uint32_t bytes_read, void *user);

#ifdef __cplusplus
extern "C" {
#endif

int fat32_mount(fat32_fs_t *fs);
int fat32_find_file(const fat32_fs_t *fs, const char *name, fat32_file_t *out_file);
int fat32_read_file(const fat32_fs_t *fs, const fat32_file_t *file, void *dst, uint32_t max_bytes, uint32_t *out_bytes_read);
int fat32_read_file_with_progress(const fat32_fs_t *fs, const fat32_file_t *file,
                                  void *dst, uint32_t max_bytes, uint32_t *out_bytes_read,
                                  fat32_read_progress_cb_t progress_cb, void *progress_user);
int fat32_load_file_by_name(const fat32_fs_t *fs, const char *name, void *dst, uint32_t max_bytes, uint32_t *out_bytes_read);
const char *fat32_last_error(void);

#ifdef __cplusplus
}
#endif

#endif
