#ifndef SIMPLE_NOR_FS_H
#define SIMPLE_NOR_FS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { FS_SECTOR = 4096, FS_PAGE = 256, FS_MAX_FILES = 32, FS_NAME = 20 };
enum { FS_KEY_SIZE = 32 };

typedef enum {
    FS_OK, FS_ERR_IO, FS_ERR_ARG, FS_ERR_NOT_MOUNTED, FS_ERR_BUSY,
    FS_ERR_EXISTS, FS_ERR_NOT_FOUND, FS_ERR_FULL, FS_ERR_CRC, FS_ERR_SIZE,
    FS_ERR_SEQUENCE, FS_ERR_FRAME
} fs_status_t;

typedef struct {
    void *user;
    uint32_t size;
    bool (*read)(void *, uint32_t, void *, size_t);
    /* Clear bits according to the supplied page mask. FF preserves existing bits. */
    bool (*program)(void *, uint32_t, const uint8_t [FS_PAGE]);
    bool (*erase)(void *, uint32_t);
} fs_flash_t;

typedef struct {
    char name[FS_NAME];
    uint32_t address, size, crc32;
} fs_info_t;

typedef struct {
    fs_flash_t flash;
    fs_info_t files[FS_MAX_FILES];
    uint32_t crc_table[256];
    uint32_t next_data_addr;
    unsigned file_count, next_slot, readers;
    bool mounted, write_busy, locked;
} fs_t;

typedef struct {
    fs_t *fs;
    fs_info_t info;
    uint32_t offset, crc, programmed_end;
    uint8_t stage_buf[FS_PAGE];
    uint16_t staged;
} fs_file_t;

/* Lock across each filesystem operation when sharing a cooperatively scheduled context. */
bool fs_lock(fs_t *fs);
void fs_unlock(fs_t *fs);
/* Keys are NUL-terminated strings of 1 to FS_KEY_SIZE visible ASCII characters. */
fs_status_t fs_mount(fs_t *fs, const char *key);
fs_status_t fs_format(fs_t *fs, const char *new_key);
fs_status_t fs_stat(const fs_t *fs, const char *name, fs_info_t *out);
fs_status_t fs_fopen_write(fs_t *fs, fs_file_t *fp, const char *name);
fs_status_t fs_fwrite(fs_file_t *fp, const void *buf, size_t len);
fs_status_t fs_fclose(fs_file_t *fp);
void fs_abort_write(fs_file_t *fp);
fs_status_t fs_fopen_read(fs_t *fs, fs_file_t *fp, const char *name);
fs_status_t fs_fread(fs_file_t *fp, void *buf, size_t len, size_t *out_read);
fs_status_t fs_fclose_read(fs_file_t *fp);
fs_status_t fs_read_file(fs_t *fs, const char *name, void *buf, size_t capacity, size_t *out_read);

void fs_crc_init(fs_t *fs);
uint32_t fs_crc_update(const fs_t *fs, uint32_t crc, const void *data, size_t len);
uint32_t fs_crc32(const fs_t *fs, const void *data, size_t len);
const char *fs_status_name(fs_status_t status);

#endif
