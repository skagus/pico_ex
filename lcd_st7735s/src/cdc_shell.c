#include "cdc_shell.h"
#include "lfs_pico.h"
#include "littlefs/lfs.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "pico/stdlib.h"

#define CMD_BUF_SIZE        256
#define MAX_ARGS            8
#define SHELL_PROMPT        "lfs:/> "
#define TRANSFER_CHUNK_SIZE 256

static char s_line_buf[CMD_BUF_SIZE];
static size_t s_line_len = 0;

// 프로토타입
static void shell_exec_command(char *cmd_line);
static void print_prompt(void);

void cdc_shell_init(void) {
    s_line_len = 0;
    memset(s_line_buf, 0, sizeof(s_line_buf));
    printf("\r\n=======================================================\r\n");
    printf(" LittleFS USB CDC Shell Ready. Type 'help' for commands.\r\n");
    printf("=======================================================\r\n");
    print_prompt();
}

static void print_prompt(void) {
    printf(SHELL_PROMPT);
}

// ---------------------------------------------------------------------------
// Shell 내장 명령어 구현
// ---------------------------------------------------------------------------

// 1. help
static void cmd_help(int argc, char **argv) {
    (void)argc; (void)argv;
    printf("\r\n--- Available LittleFS Commands ---\r\n");
    printf("  ls [path]             List directory contents\r\n");
    printf("  cat <file>            Display file contents\r\n");
    printf("  del <file> (or rm)    Delete a file or directory\r\n");
    printf("  cp <src> <dst>        Copy a file\r\n");
    printf("  mv <src> <dst>        Move/Rename a file\r\n");
    printf("  mkdir <path>          Create a directory\r\n");
    printf("  df                    Show filesystem usage & disk space\r\n");
    printf("  format                Format the LittleFS flash partition\r\n");
    printf("  put <file> <size>     Upload file from PC (binary transfer)\r\n");
    printf("  get <file>            Download file to PC (binary transfer)\r\n");
    printf("  help                  Show this help message\r\n\r\n");
}

// 2. ls [path]
static void cmd_ls(int argc, char **argv) {
    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("Error: Filesystem not mounted.\r\n");
        return;
    }

    const char *path = (argc > 1) ? argv[1] : "/";
    lfs_dir_t dir;
    int err = lfs_dir_open(lfs, &dir, path);
    if (err) {
        printf("Error opening directory '%s' (%d)\r\n", path, err);
        return;
    }

    printf("\r\n Directory of '%s':\r\n", path);
    printf(" %-8s  %-10s  %s\r\n", "TYPE", "SIZE", "NAME");
    printf("----------------------------------------\r\n");

    struct lfs_info info;
    uint32_t file_count = 0;
    uint32_t dir_count = 0;
    uint32_t total_size = 0;

    while (true) {
        err = lfs_dir_read(lfs, &dir, &info);
        if (err <= 0) break;

        if (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0) {
            continue;
        }

        if (info.type == LFS_TYPE_DIR) {
            printf(" [DIR]        -          %s\r\n", info.name);
            dir_count++;
        } else {
            printf(" [FILE]   %10lu B   %s\r\n", (unsigned long)info.size, info.name);
            file_count++;
            total_size += info.size;
        }
    }

    lfs_dir_close(lfs, &dir);
    printf("----------------------------------------\r\n");
    printf(" %lu File(s) (%lu Bytes), %lu Dir(s)\r\n\r\n", 
           (unsigned long)file_count, (unsigned long)total_size, (unsigned long)dir_count);
}

// 3. cat <file>
static void cmd_cat(int argc, char **argv) {
    if (argc < 2) {
        printf("Usage: cat <filename>\r\n");
        return;
    }

    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("Error: Filesystem not mounted.\r\n");
        return;
    }

    lfs_file_t file;
    int err = lfs_file_open(lfs, &file, argv[1], LFS_O_RDONLY);
    if (err) {
        printf("Error opening file '%s' (%d)\r\n", argv[1], err);
        return;
    }

    char buf[128];
    lfs_ssize_t read_bytes;
    while ((read_bytes = lfs_file_read(lfs, &file, buf, sizeof(buf) - 1)) > 0) {
        buf[read_bytes] = '\0';
        for (int i = 0; i < read_bytes; i++) {
            if (buf[i] == '\n') {
                putchar('\r');
            }
            putchar(buf[i]);
        }
    }

    lfs_file_close(lfs, &file);
    printf("\r\n");
}

// 4. del / rm <file>
static void cmd_del(int argc, char **argv) {
    if (argc < 2) {
        printf("Usage: del <path>\r\n");
        return;
    }

    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("Error: Filesystem not mounted.\r\n");
        return;
    }

    int err = lfs_remove(lfs, argv[1]);
    if (err) {
        printf("Error deleting '%s' (%d)\r\n", argv[1], err);
    } else {
        printf("Deleted: '%s'\r\n", argv[1]);
    }
}

// 5. cp <src> <dst>
static void cmd_cp(int argc, char **argv) {
    if (argc < 3) {
        printf("Usage: cp <src> <dst>\r\n");
        return;
    }

    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("Error: Filesystem not mounted.\r\n");
        return;
    }

    lfs_file_t src_file, dst_file;
    int err = lfs_file_open(lfs, &src_file, argv[1], LFS_O_RDONLY);
    if (err) {
        printf("Error opening source '%s' (%d)\r\n", argv[1], err);
        return;
    }

    err = lfs_file_open(lfs, &dst_file, argv[2], LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (err) {
        lfs_file_close(lfs, &src_file);
        printf("Error creating destination '%s' (%d)\r\n", argv[2], err);
        return;
    }

    uint8_t buf[TRANSFER_CHUNK_SIZE];
    lfs_ssize_t n_read;
    uint32_t copied = 0;

    while ((n_read = lfs_file_read(lfs, &src_file, buf, sizeof(buf))) > 0) {
        lfs_ssize_t n_written = lfs_file_write(lfs, &dst_file, buf, n_read);
        if (n_written != n_read) {
            printf("Error writing to '%s'\r\n", argv[2]);
            break;
        }
        copied += n_written;
    }

    lfs_file_close(lfs, &src_file);
    lfs_file_close(lfs, &dst_file);

    printf("Copied %lu bytes from '%s' to '%s'\r\n", (unsigned long)copied, argv[1], argv[2]);
}

// 6. mv <src> <dst>
static void cmd_mv(int argc, char **argv) {
    if (argc < 3) {
        printf("Usage: mv <src> <dst>\r\n");
        return;
    }

    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("Error: Filesystem not mounted.\r\n");
        return;
    }

    int err = lfs_rename(lfs, argv[1], argv[2]);
    if (err) {
        printf("Error moving '%s' to '%s' (%d)\r\n", argv[1], argv[2], err);
    } else {
        printf("Moved '%s' -> '%s'\r\n", argv[1], argv[2]);
    }
}

// 7. mkdir <path>
static void cmd_mkdir(int argc, char **argv) {
    if (argc < 2) {
        printf("Usage: mkdir <path>\r\n");
        return;
    }

    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("Error: Filesystem not mounted.\r\n");
        return;
    }

    int err = lfs_mkdir(lfs, argv[1]);
    if (err) {
        printf("Error creating directory '%s' (%d)\r\n", argv[1], err);
    } else {
        printf("Created directory: '%s'\r\n", argv[1]);
    }
}

// 8. df
static void cmd_df(int argc, char **argv) {
    (void)argc; (void)argv;
    uint32_t total = 0, used = 0;
    int err = lfs_pico_get_usage(&total, &used);
    if (err) {
        printf("Error getting filesystem info (%d)\r\n", err);
        return;
    }

    uint32_t free_bytes = (total >= used) ? (total - used) : 0;
    printf("\r\n Filesystem Disk Space Usage:\r\n");
    printf(" Total: %7lu KB (%lu Bytes)\r\n", (unsigned long)(total / 1024), (unsigned long)total);
    printf(" Used : %7lu KB (%lu Bytes, %2lu%%)\r\n", 
           (unsigned long)(used / 1024), (unsigned long)used, (unsigned long)((uint64_t)used * 100 / total));
    printf(" Free : %7lu KB (%lu Bytes)\r\n\r\n", (unsigned long)(free_bytes / 1024), (unsigned long)free_bytes);
}

// 9. format
static void cmd_format(int argc, char **argv) {
    (void)argc; (void)argv;
    printf("Formatting LittleFS filesystem...\r\n");
    int err = lfs_pico_format();
    if (err) {
        printf("Format failed! (%d)\r\n", err);
    } else {
        printf("Format completed successfully.\r\n");
    }
}

// 10. put <file> <size>
// PC/Python -> Pico 바이너리 파일 업로드
static void cmd_put(int argc, char **argv) {
    if (argc < 3) {
        printf("Usage: put <path> <size>\r\n");
        return;
    }

    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("ERROR Filesystem not mounted\r\n");
        return;
    }

    const char *path = argv[1];
    uint32_t expected_size = (uint32_t)strtoul(argv[2], NULL, 10);

    lfs_file_t file;
    int err = lfs_file_open(lfs, &file, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (err) {
        printf("ERROR Failed to open '%s' for writing (%d)\r\n", path, err);
        return;
    }

    // Python 스크립트에 준비 완료 신호 전송
    printf("READY\r\n");

    // 바이너리 데이터 수신 루프
    uint8_t buf[TRANSFER_CHUNK_SIZE];
    uint32_t received = 0;
    uint32_t chunk_pos = 0;
    bool timeout_occurred = false;

    while (received < expected_size) {
        // 2초 타임아웃
        int c = getchar_timeout_us(2000000);
        if (c == PICO_ERROR_TIMEOUT) {
            timeout_occurred = true;
            break;
        }

        buf[chunk_pos++] = (uint8_t)c;
        received++;

        if (chunk_pos == sizeof(buf) || received == expected_size) {
            lfs_ssize_t written = lfs_file_write(lfs, &file, buf, chunk_pos);
            if (written != (lfs_ssize_t)chunk_pos) {
                printf("ERROR Write failed to flash\r\n");
                lfs_file_close(lfs, &file);
                return;
            }
            chunk_pos = 0;
        }
    }

    lfs_file_close(lfs, &file);

    if (timeout_occurred) {
        printf("ERROR Timeout receiving file (got %lu / %lu)\r\n", 
               (unsigned long)received, (unsigned long)expected_size);
    } else {
        printf("OK %lu\r\n", (unsigned long)received);
    }
}

// 11. get <file>
// Pico -> PC/Python 바이너리 파일 다운로드
static void cmd_get(int argc, char **argv) {
    if (argc < 2) {
        printf("Usage: get <path>\r\n");
        return;
    }

    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("ERROR Filesystem not mounted\r\n");
        return;
    }

    const char *path = argv[1];
    lfs_file_t file;
    int err = lfs_file_open(lfs, &file, path, LFS_O_RDONLY);
    if (err) {
        printf("ERROR File not found (%d)\r\n", err);
        return;
    }

    lfs_soff_t size = lfs_file_size(lfs, &file);
    if (size < 0) {
        lfs_file_close(lfs, &file);
        printf("ERROR Failed to get file size\r\n");
        return;
    }

    // 파일 크기 헤더 전송
    printf("SIZE %ld\r\n", (long)size);

    // 바이너리 데이터 스트리밍 전송
    uint8_t buf[TRANSFER_CHUNK_SIZE];
    lfs_ssize_t read_bytes;
    while ((read_bytes = lfs_file_read(lfs, &file, buf, sizeof(buf))) > 0) {
        for (lfs_ssize_t i = 0; i < read_bytes; i++) {
            putchar(buf[i]);
        }
    }

    lfs_file_close(lfs, &file);
    printf("\r\nOK\r\n");
}


// 3. cat <file>
static void cmd_dump(int argc, char **argv) {
    if (argc < 2) {
        printf("Usage: cat <filename>\r\n");
        return;
    }

    lfs_t *lfs = lfs_pico_get_fs();
    if (!lfs) {
        printf("Error: Filesystem not mounted.\r\n");
        return;
    }

    lfs_file_t file;
    int err = lfs_file_open(lfs, &file, argv[1], LFS_O_RDONLY);
    if (err) {
        printf("Error opening file '%s' (%d)\r\n", argv[1], err);
        return;
    }

    char buf[16];
    lfs_ssize_t read_bytes;
    uint32_t x16 = 0;
    while ((read_bytes = lfs_file_read(lfs, &file, buf, sizeof(buf))) > 0) {
        printf("%4X : ", x16 * 16);
        for (int i = 0; i < read_bytes; i++) {
            printf("%2X ", buf[i]);
        }
        printf("\r\n");
        x16++;
    }

    lfs_file_close(lfs, &file);
    printf("\r\n");
}

// ---------------------------------------------------------------------------
// 명령어 파싱 및 실행
// ---------------------------------------------------------------------------
static void shell_exec_command(char *cmd_line) {
    // 앞뒤 공백 제거
    while (*cmd_line && isspace((unsigned char)*cmd_line)) cmd_line++;
    if (*cmd_line == '\0') {
        return;
    }

    char *argv[MAX_ARGS];
    int argc = 0;

    char *p = cmd_line;
    while (*p && argc < MAX_ARGS) {
        while (*p && isspace((unsigned char)*p)) {
            *p++ = '\0';
        }
        if (*p == '\0') break;

        argv[argc++] = p;
        while (*p && !isspace((unsigned char)*p)) {
            p++;
        }
    }

    if (argc == 0) return;

    if (strcmp(argv[0], "help") == 0) {
        cmd_help(argc, argv);
    } else if (strcmp(argv[0], "ls") == 0) {
        cmd_ls(argc, argv);
    } else if (strcmp(argv[0], "cat") == 0) {
        cmd_cat(argc, argv);
    } else if (strcmp(argv[0], "del") == 0 || strcmp(argv[0], "rm") == 0) {
        cmd_del(argc, argv);
    } else if (strcmp(argv[0], "cp") == 0) {
        cmd_cp(argc, argv);
    } else if (strcmp(argv[0], "mv") == 0) {
        cmd_mv(argc, argv);
    } else if (strcmp(argv[0], "mkdir") == 0) {
        cmd_mkdir(argc, argv);
    } else if (strcmp(argv[0], "df") == 0) {
        cmd_df(argc, argv);
    } else if (strcmp(argv[0], "format") == 0) {
        cmd_format(argc, argv);
    } else if (strcmp(argv[0], "put") == 0) {
        cmd_put(argc, argv);
    } else if (strcmp(argv[0], "get") == 0) {
        cmd_get(argc, argv);
    } else if (strcmp(argv[0], "dump") == 0) {
        cmd_dump(argc, argv);
    } else {
        printf("Unknown command: '%s'. Type 'help' for command list.\r\n", argv[0]);
    }
}

// ---------------------------------------------------------------------------
// 메인 루프 폴링 함수 (논블로킹 CDC 입력 처리)
// ---------------------------------------------------------------------------
void cdc_shell_poll(void) {
    while (true) {
        int c = getchar_timeout_us(0);
        if (c == PICO_ERROR_TIMEOUT) {
            break;
        }

        if (c == '\r' || c == '\n') {
            printf("\r\n");
            s_line_buf[s_line_len] = '\0';
            shell_exec_command(s_line_buf);
            s_line_len = 0;
            print_prompt();
        } else if (c == '\b' || c == 0x7F) {
            // 백스페이스 처리
            if (s_line_len > 0) {
                s_line_len--;
                printf("\b \b");
            }
        } else if (c >= 32 && c <= 126) {
            // 출력 가능한 ASCII 문자
            if (s_line_len < CMD_BUF_SIZE - 1) {
                s_line_buf[s_line_len++] = (char)c;
                putchar(c);
            }
        }
    }
}
