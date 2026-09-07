#include "lfs_pico.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "hardware/flash.h"
#include "hardware/sync.h"

// LittleFS 정적 버퍼 (힙 할당 없이 안정적으로 구동)
static uint8_t s_read_buffer[LFS_PICO_PAGE_SIZE];
static uint8_t s_prog_buffer[LFS_PICO_PAGE_SIZE];
static uint8_t s_lookahead_buffer[32]; // 256 블록 / 8 비트 = 32 바이트

static lfs_t s_lfs;
static bool s_mounted = false;

// 1. Flash 블록 읽기
static int pico_flash_read(const struct lfs_config *c, lfs_block_t block,
                           lfs_off_t off, void *buffer, lfs_size_t size) {
    uint32_t flash_offset = LFS_PICO_FLASH_OFFSET + (block * c->block_size) + off;
    const uint8_t *src = (const uint8_t *)(XIP_BASE + flash_offset);
    memcpy(buffer, src, size);
    return LFS_ERR_OK;
}

// 2. Flash 블록 쓰기 (프로그래밍)
static int pico_flash_prog(const struct lfs_config *c, lfs_block_t block,
                           lfs_off_t off, const void *buffer, lfs_size_t size) {
    uint32_t flash_offset = LFS_PICO_FLASH_OFFSET + (block * c->block_size) + off;

    // XIP 인터럽트 충돌 방지
    uint32_t ints = save_and_disable_interrupts();
    flash_range_program(flash_offset, (const uint8_t *)buffer, size);
    restore_interrupts(ints);

    return LFS_ERR_OK;
}

// 3. Flash 블록 지우기 (Erase)
static int pico_flash_erase(const struct lfs_config *c, lfs_block_t block) {
    uint32_t flash_offset = LFS_PICO_FLASH_OFFSET + (block * c->block_size);

    // XIP 인터럽트 충돌 방지
    uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(flash_offset, c->block_size);
    restore_interrupts(ints);

    return LFS_ERR_OK;
}

// 4. Flash 동기화
static int pico_flash_sync(const struct lfs_config *c) {
    (void)c;
    return LFS_ERR_OK;
}

// LittleFS 설정 구조체
static const struct lfs_config s_lfs_cfg = {
    // 블록 디바이스 I/O 콜백
    .read  = pico_flash_read,
    .prog  = pico_flash_prog,
    .erase = pico_flash_erase,
    .sync  = pico_flash_sync,

    // 블록 디바이스 구성
    .read_size      = 1,
    .prog_size      = LFS_PICO_PAGE_SIZE,
    .block_size     = LFS_PICO_BLOCK_SIZE,
    .block_count    = LFS_PICO_BLOCK_COUNT,
    .block_cycles   = 500,
    .cache_size     = LFS_PICO_PAGE_SIZE,
    .lookahead_size = sizeof(s_lookahead_buffer),

    // 정적 버퍼 지정
    .read_buffer      = s_read_buffer,
    .prog_buffer      = s_prog_buffer,
    .lookahead_buffer = s_lookahead_buffer,
};

int lfs_pico_init(void) {
    if (s_mounted) {
        return LFS_ERR_OK;
    }

    printf("[LittleFS] Mounting at flash offset 0x%06X (Size: %u KB)...\n",
           LFS_PICO_FLASH_OFFSET, LFS_PICO_FLASH_SIZE / 1024);

    int err = lfs_mount(&s_lfs, &s_lfs_cfg);
    if (err) {
        printf("[LittleFS] Mount failed (err: %d). Formatting flash...\n", err);
        err = lfs_format(&s_lfs, &s_lfs_cfg);
        if (err) {
            printf("[LittleFS] Format failed! (err: %d)\n", err);
            return err;
        }
        err = lfs_mount(&s_lfs, &s_lfs_cfg);
        if (err) {
            printf("[LittleFS] Remount after format failed! (err: %d)\n", err);
            return err;
        }
        printf("[LittleFS] Format & Mount successful!\n");
    } else {
        printf("[LittleFS] Mount successful!\n");
    }

    s_mounted = true;
    return LFS_ERR_OK;
}

int lfs_pico_format(void) {
    if (s_mounted) {
        lfs_unmount(&s_lfs);
        s_mounted = false;
    }

    printf("[LittleFS] Formatting filesystem...\n");
    int err = lfs_format(&s_lfs, &s_lfs_cfg);
    if (err) {
        printf("[LittleFS] Format error: %d\n", err);
        return err;
    }

    err = lfs_mount(&s_lfs, &s_lfs_cfg);
    if (err) {
        printf("[LittleFS] Mount after format error: %d\n", err);
        return err;
    }

    s_mounted = true;
    printf("[LittleFS] Format complete and re-mounted.\n");
    return LFS_ERR_OK;
}

int lfs_pico_unmount(void) {
    if (!s_mounted) return LFS_ERR_OK;
    int err = lfs_unmount(&s_lfs);
    s_mounted = false;
    return err;
}

lfs_t* lfs_pico_get_fs(void) {
    return s_mounted ? &s_lfs : NULL;
}

// 블록 사용량 순회용 콜백
static int traverse_cb(void *data, lfs_block_t block) {
    uint8_t *bitmap = (uint8_t *)data;
    if (block < LFS_PICO_BLOCK_COUNT) {
        bitmap[block / 8] |= (1 << (block % 8));
    }
    return LFS_ERR_OK;
}

int lfs_pico_get_usage(uint32_t *total_bytes, uint32_t *used_bytes) {
    if (!s_mounted) return LFS_ERR_INVAL;

    if (total_bytes) {
        *total_bytes = LFS_PICO_FLASH_SIZE;
    }

    if (used_bytes) {
        // 256 블록 = 32 바이트 비트맵
        uint8_t bitmap[LFS_PICO_BLOCK_COUNT / 8];
        memset(bitmap, 0, sizeof(bitmap));

        int err = lfs_fs_traverse(&s_lfs, traverse_cb, bitmap);
        if (err < 0) {
            *used_bytes = 0;
            return err;
        }

        uint32_t used_blocks = 0;
        for (int i = 0; i < LFS_PICO_BLOCK_COUNT; i++) {
            if (bitmap[i / 8] & (1 << (i % 8))) {
                used_blocks++;
            }
        }
        *used_bytes = used_blocks * LFS_PICO_BLOCK_SIZE;
    }

    return LFS_ERR_OK;
}
