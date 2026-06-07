#include "fat32.h"
#include "sd_spi.h"
#include <string.h>
#include <ctype.h>
#include <stdio.h>

static uint8_t g_sector[512];
static const char *g_fat_error = "none";

static void fat_error(const char *msg) {
    g_fat_error = msg;
}

const char *fat32_last_error(void) {
    return g_fat_error;
}

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int is_eoc(uint32_t cluster) {
    return cluster >= 0x0FFFFFF8u;
}

static uint32_t cluster_to_lba(const fat32_fs_t *fs, uint32_t cluster) {
    return fs->cluster_begin_lba + (cluster - 2u) * fs->sectors_per_cluster;
}

static int read_sector(uint32_t lba) {
    int rc = sd_read_block(lba, g_sector);
    if (rc != 0) {
        fat_error(sd_last_error());
        return rc;
    }
    return 0;
}

static int make_83_name(const char *in, char out[11]) {
    memset(out, ' ', 11);
    int name_i = 0;
    int ext_i = 8;
    int in_ext = 0;

    for (const char *p = in; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '.') {
            in_ext = 1;
            continue;
        }
        c = (unsigned char)toupper(c);
        if (c == '/' || c == '\\' || c == ' ') {
            fat_error("filename must be simple 8.3 without path/spaces");
            return -1;
        }
        if (!in_ext) {
            if (name_i >= 8) {
                fat_error("filename base part longer than 8 chars");
                return -2;
            }
            out[name_i++] = (char)c;
        } else {
            if (ext_i >= 11) {
                fat_error("filename extension longer than 3 chars");
                return -3;
            }
            out[ext_i++] = (char)c;
        }
    }
    return 0;
}

int fat32_mount(fat32_fs_t *fs) {
    if (!fs) {
        fat_error("fat32_mount NULL fs");
        return -1;
    }
    memset(fs, 0, sizeof(*fs));

    if (read_sector(0) != 0) {
        return -2;
    }
    if (g_sector[510] != 0x55 || g_sector[511] != 0xAA) {
        fat_error("sector 0 has no 0x55AA boot signature");
        return -3;
    }

    uint32_t part_lba = 0;
    // If sector 0 looks like a FAT boot sector, use it directly. Otherwise parse MBR partition 0.
    if (memcmp(&g_sector[82], "FAT32   ", 8) == 0 || memcmp(&g_sector[54], "FAT", 3) == 0) {
        part_lba = 0;
    } else {
        uint8_t part_type = g_sector[446 + 4];
        part_lba = rd32(&g_sector[446 + 8]);
        if (part_lba == 0 || !(part_type == 0x0B || part_type == 0x0C || part_type == 0x0E || part_type == 0x07)) {
            fat_error("MBR partition 0 is not a recognized FAT partition");
            return -4;
        }
        if (read_sector(part_lba) != 0) {
            return -5;
        }
        if (g_sector[510] != 0x55 || g_sector[511] != 0xAA) {
            fat_error("partition boot sector has no 0x55AA signature");
            return -6;
        }
    }

    uint16_t bytes_per_sector = rd16(&g_sector[11]);
    uint8_t sectors_per_cluster = g_sector[13];
    uint16_t reserved_sectors = rd16(&g_sector[14]);
    uint8_t number_of_fats = g_sector[16];
    uint32_t fat_size_32 = rd32(&g_sector[36]);
    uint32_t root_cluster = rd32(&g_sector[44]);

    if (bytes_per_sector != 512) {
        fat_error("only 512-byte sectors are supported");
        return -7;
    }
    if (sectors_per_cluster == 0 || number_of_fats == 0 || fat_size_32 == 0 || root_cluster < 2) {
        fat_error("invalid FAT32 BPB fields");
        return -8;
    }

    fs->partition_lba       = part_lba;
    fs->fat_begin_lba       = part_lba + reserved_sectors;
    fs->fat_size_sectors    = fat_size_32;
    fs->number_of_fats      = number_of_fats;
    fs->root_cluster        = root_cluster;
    fs->sectors_per_cluster = sectors_per_cluster;
    fs->cluster_begin_lba   = fs->fat_begin_lba + ((uint32_t)number_of_fats * fat_size_32);

    fat_error("none");
    return 0;
}

static int fat32_next_cluster(const fat32_fs_t *fs, uint32_t cluster, uint32_t *next_cluster) {
    uint32_t fat_offset = cluster * 4u;
    uint32_t sector_lba = fs->fat_begin_lba + (fat_offset / 512u);
    uint32_t byte_offset = fat_offset % 512u;

    if (read_sector(sector_lba) != 0) {
        return -1;
    }
    *next_cluster = rd32(&g_sector[byte_offset]) & 0x0FFFFFFFu;
    return 0;
}

int fat32_find_file(const fat32_fs_t *fs, const char *name, fat32_file_t *out_file) {
    if (!fs || !name || !out_file) {
        fat_error("fat32_find_file NULL argument");
        return -1;
    }

    char target[11];
    if (make_83_name(name, target) != 0) {
        return -2;
    }

    uint32_t cluster = fs->root_cluster;
    while (!is_eoc(cluster)) {
        uint32_t base_lba = cluster_to_lba(fs, cluster);
        for (uint8_t sec = 0; sec < fs->sectors_per_cluster; sec++) {
            if (read_sector(base_lba + sec) != 0) {
                return -3;
            }
            for (int off = 0; off < 512; off += 32) {
                const uint8_t *entry = &g_sector[off];
                if (entry[0] == 0x00) {
                    fat_error("file not found before end of directory");
                    return -4;
                }
                if (entry[0] == 0xE5) continue;          // deleted
                uint8_t attr = entry[11];
                if (attr == 0x0F) continue;              // long filename entry
                if (attr & 0x08) continue;               // volume label
                if (attr & 0x10) continue;               // directory

                if (memcmp(entry, target, 11) == 0) {
                    memset(out_file, 0, sizeof(*out_file));
                    memcpy(out_file->name_83, target, 11);
                    out_file->name_83[11] = '\0';
                    uint32_t high = rd16(&entry[20]);
                    uint32_t low  = rd16(&entry[26]);
                    out_file->first_cluster = (high << 16) | low;
                    out_file->size_bytes = rd32(&entry[28]);
                    fat_error("none");
                    return 0;
                }
            }
        }

        uint32_t next = 0;
        if (fat32_next_cluster(fs, cluster, &next) != 0) {
            return -5;
        }
        if (next < 2 || next == 0x0FFFFFF7u) {
            fat_error("bad root directory cluster chain");
            return -6;
        }
        cluster = next;
    }

    fat_error("file not found");
    return -7;
}

int fat32_read_file_with_progress(const fat32_fs_t *fs, const fat32_file_t *file,
                                  void *dst, uint32_t max_bytes, uint32_t *out_bytes_read,
                                  fat32_read_progress_cb_t progress_cb, void *progress_user) {
    if (out_bytes_read) *out_bytes_read = 0;
    if (!fs || !file || !dst) {
        fat_error("fat32_read_file NULL argument");
        return -1;
    }

    uint8_t *out = (uint8_t *)dst;
    uint32_t remaining = file->size_bytes;
    if (remaining > max_bytes) {
        remaining = max_bytes;
    }

    uint32_t total = 0;
    uint32_t cluster = file->first_cluster;

    while (remaining > 0 && !is_eoc(cluster)) {
        if (cluster < 2 || cluster == 0x0FFFFFF7u) {
            fat_error("bad file cluster chain");
            return -2;
        }

        uint32_t base_lba = cluster_to_lba(fs, cluster);
        for (uint8_t sec = 0; sec < fs->sectors_per_cluster && remaining > 0; sec++) {
            uint32_t take = (remaining >= 512u) ? 512u : remaining;
            if (take == 512u) {
                int rc = sd_read_block(base_lba + sec, &out[total]);
                if (rc != 0) {
                    fat_error(sd_last_error());
                    return -3;
                }
            } else {
                if (read_sector(base_lba + sec) != 0) {
                    return -4;
                }
                memcpy(&out[total], g_sector, take);
            }
            total += take;
            remaining -= take;
            if (progress_cb) {
                progress_cb(total, progress_user);
            }
        }

        if (remaining > 0) {
            uint32_t next = 0;
            if (fat32_next_cluster(fs, cluster, &next) != 0) {
                return -5;
            }
            cluster = next;
        }
    }

    if (out_bytes_read) *out_bytes_read = total;
    fat_error("none");
    return 0;
}

int fat32_read_file(const fat32_fs_t *fs, const fat32_file_t *file, void *dst, uint32_t max_bytes, uint32_t *out_bytes_read) {
    return fat32_read_file_with_progress(fs, file, dst, max_bytes, out_bytes_read, NULL, NULL);
}

int fat32_load_file_by_name(const fat32_fs_t *fs, const char *name, void *dst, uint32_t max_bytes, uint32_t *out_bytes_read) {
    fat32_file_t file;
    int rc = fat32_find_file(fs, name, &file);
    if (rc != 0) {
        return rc;
    }
    return fat32_read_file(fs, &file, dst, max_bytes, out_bytes_read);
}
