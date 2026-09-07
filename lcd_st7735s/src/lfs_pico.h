#ifndef LFS_PICO_H
#define LFS_PICO_H

#include <stdint.h>
#include <stdbool.h>
#include "littlefs/lfs.h"

#ifdef __cplusplus
extern "C" {
#endif

// Flash 메모리 내 LittleFS 할당 정보 (총 2MB 중 1MB 할당)
#define LFS_PICO_FLASH_OFFSET   (1024 * 1024)        // 0x100000 (1MB 오프셋)
#define LFS_PICO_FLASH_SIZE     (1024 * 1024)        // 1MB 크기
#define LFS_PICO_BLOCK_SIZE     (4096)               // FLASH_SECTOR_SIZE (4KB)
#define LFS_PICO_PAGE_SIZE      (256)                // FLASH_PAGE_SIZE (256B)
#define LFS_PICO_BLOCK_COUNT    (LFS_PICO_FLASH_SIZE / LFS_PICO_BLOCK_SIZE) // 256 블록

// LittleFS 초기화 및 마운트 (실패 시 자동 포맷 후 재시도)
// 반환: 0 (성공), 음수 (실패 에러코드)
int lfs_pico_init(void);

// LittleFS 명시적 포맷
int lfs_pico_format(void);

// 마운트 해제
int lfs_pico_unmount(void);

// 전역 lfs 인스턴스 반환
lfs_t* lfs_pico_get_fs(void);

// 파일시스템 사용 용량 정보 (총 바이트, 사용 바이트)
int lfs_pico_get_usage(uint32_t *total_bytes, uint32_t *used_bytes);

#ifdef __cplusplus
}
#endif

#endif // LFS_PICO_H
