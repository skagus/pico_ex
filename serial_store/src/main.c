#include "nor_protocol.h"
#include "sched.h"

#include "hardware/flash.h"
#include "hardware/regs/addressmap.h"
#include "hardware/sync.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "tusb.h"

#include <stdio.h>
#include <string.h>

enum { DATA_CDC = 0, DEBUG_CDC = 1 };
extern const char __fs_partition_start;
static fs_t fs;
static proto_session_t usb_session = { .fs = &fs };
static uint32_t usb_stack[1024], usb_pump_stack[1024], debug_stack[1024];
static uint32_t fs_offset;
static uint32_t flash_bytes;
static uint8_t jedec[3];
static void probe_flash(void);
static bool debug_reset_input;

static const uint8_t *xip_addr(uint32_t offset)
{
    return (const uint8_t *)(XIP_BASE + fs_offset + offset);
}

static bool flash_read(void *user, uint32_t addr, void *out, size_t len)
{
    (void)user;
    memcpy(out, xip_addr(addr), len);
    return true;
}

static bool flash_program(void *user, uint32_t addr, const uint8_t mask[FS_PAGE])
{
    (void)user;
    uint8_t expected[FS_PAGE];
    const uint8_t *current = xip_addr(addr);
    for (size_t i = 0; i < FS_PAGE; ++i)
        expected[i] = current[i] & mask[i];
    if (memcmp(expected, current, sizeof expected) == 0)
        return true;

    uint32_t irq = save_and_disable_interrupts();
    flash_range_program(fs_offset + addr, mask, FS_PAGE);
    restore_interrupts(irq);
    return memcmp(expected, current, sizeof expected) == 0;
}

static bool flash_erase_sector(void *user, uint32_t addr)
{
    (void)user;
    uint32_t irq = save_and_disable_interrupts();
    flash_range_erase(fs_offset + addr, FS_SECTOR);
    restore_interrupts(irq);

    const uint8_t *sector = xip_addr(addr);
    for (size_t i = 0; i < FS_SECTOR; ++i)
        if (sector[i] != 0xff)
            return false;

    /* The caller keeps the filesystem locked while the transports continue to run. */
    yield();
    return true;
}

static void data_port_poll(proto_session_t *s)
{
    proto_tick(s, time_us_64());
    if (s->tx_len) {
        size_t left = s->tx_len - s->tx_sent;
        const uint8_t *data = s->tx + s->tx_sent;
        s->tx_sent += tud_cdc_n_write(DATA_CDC, data, left);
        tud_cdc_n_write_flush(DATA_CDC);
        if (s->tx_sent == s->tx_len) {
            s->tx_len = 0;
            s->last_request = time_us_64();
        }
        return;
    }

    for (unsigned i = 0; i < 64 && !s->tx_len; ++i) {
        int byte = tud_cdc_n_read_char(DATA_CDC);
        if (byte < 0)
            break;
        proto_feed(s, (uint8_t)byte, time_us_64());
        if (s->tx_len)
            s->last_request = time_us_64();
    }
}

static void usb_pump_task(void)
{
    while (true) {
        tud_task_ext(0, false);
        yield();
    }
}

static void data_port_task(void)
{
    /* Serve enumeration before probing the filesystem. */
    while (!tud_mounted())
        yield();
    probe_flash();

    while (true) {
        if (tud_cdc_n_connected(DATA_CDC))
            data_port_poll(&usb_session);
        else {
            proto_reset(&usb_session);
            if (tud_mounted())
                tud_cdc_n_read_flush(DATA_CDC);
        }
        yield();
    }
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    (void)rts;
    if (itf == DEBUG_CDC && !dtr) {
        debug_reset_input = true;
        tud_cdc_n_read_flush(DEBUG_CDC);
        tud_cdc_n_write_clear(DEBUG_CDC);
    }
}

static bool debug_write(const void *data, size_t remaining)
{
    const uint8_t *bytes = data;
    uint64_t deadline = time_us_64() + 500000;
    while (remaining && !debug_reset_input && tud_cdc_n_connected(DEBUG_CDC) &&
           time_us_64() < deadline) {
        size_t sent = tud_cdc_n_write(DEBUG_CDC, bytes, remaining);
        tud_cdc_n_write_flush(DEBUG_CDC);
        bytes += sent;
        remaining -= sent;
        if (remaining)
            yield();
    }
    return remaining == 0;
}

static void debug_print(const char *text)
{
    debug_write(text, strlen(text));
}

static void debug_status(fs_status_t status)
{
    debug_print(fs_status_name(status));
    debug_print("\r\n");
}

/* Called with the filesystem locked. Keep the read handle open across CDC writes. */
static fs_status_t debug_cat(const char *name)
{
    fs_file_t file;
    fs_status_t status = fs_fopen_read(&fs, &file, name);
    if (status != FS_OK)
        return status;

    uint8_t buffer[FS_PAGE];
    while (status == FS_OK && file.offset < file.info.size) {
        size_t read;
        status = fs_fread(&file, buffer, sizeof buffer, &read);
        if (!read)
            break;
        fs_unlock(&fs);
        bool sent = debug_write(buffer, read);
        while (!fs_lock(&fs))
            yield();
        if (!sent)
            status = FS_ERR_IO;
    }
    fs_status_t close_status = fs_fclose_read(&file);
    if (file.offset)
        debug_print("\r\n");
    return status == FS_OK ? close_status : status;
}

static void debug_command(const char *line)
{
    if (strcmp(line, "help") == 0) {
        debug_print("help | stat [name] | list | cat <name> | mount <key> | format DEADBEEF <new_key> | bootsel\r\n");
        return;
    }
    if (!fs_lock(&fs)) {
        debug_print("BUSY\r\n");
        return;
    }

    char msg[192];
    fs_status_t result = FS_OK;
    if (strcmp(line, "stat") == 0) {
        snprintf(msg, sizeof msg, "JEDEC=%02X%02X%02X mounted=%u flash_bytes=%lu files=%u slots=%u "
                 "used=%lu free=%lu writer=%u readers=%u\r\n",
                 jedec[0], jedec[1], jedec[2],
                 fs.mounted, (unsigned long)flash_bytes, fs.file_count, fs.next_slot,
                 (unsigned long)(fs.mounted ? fs.next_data_addr - FS_SECTOR : 0),
                 (unsigned long)(fs.mounted ? fs.flash.size - fs.next_data_addr : 0),
                 fs.write_busy, fs.readers);
        debug_print(msg);
    } else if (strcmp(line, "list") == 0) {
        if (!fs.mounted)
            result = FS_ERR_NOT_MOUNTED;
        for (unsigned i = 0; result == FS_OK && i < fs.file_count; ++i) {
            const fs_info_t *file = &fs.files[i];
            snprintf(msg, sizeof msg, "%s  %lu  %08lX\r\n", file->name,
                     (unsigned long)file->size, (unsigned long)file->crc32);
            debug_print(msg);
        }
    } else if (strncmp(line, "stat ", 5) == 0) {
        fs_info_t file;
        result = fs_stat(&fs, line + 5, &file);
        if (result == FS_OK) {
            snprintf(msg, sizeof msg, "%s size=%lu crc=%08lX flash=%08lX\r\n", file.name,
                     (unsigned long)file.size, (unsigned long)file.crc32,
                     (unsigned long)(fs_offset + file.address));
            debug_print(msg);
        }
    } else if (strncmp(line, "cat ", 4) == 0) {
        result = debug_cat(line + 4);
    } else {
        result = FS_ERR_ARG;
    }
    fs_unlock(&fs);
    debug_status(result);
}

static void debug_handle_line(const char *line, bool *unlocked)
{
    if (strcmp(line, "bootsel") == 0) {
        if (fs_lock(&fs)) {
            bool idle = !fs.write_busy && !fs.readers;
            fs_unlock(&fs);
            if (idle) {
                reset_usb_boot(0, 0);
                return;
            }
        }
        if (*unlocked)
            debug_status(FS_ERR_BUSY);
    } else if (strncmp(line, "mount ", sizeof("mount ") - 1) == 0) {
        fs_status_t status = FS_ERR_BUSY;
        if (fs_lock(&fs)) {
            status = fs_mount(&fs, line + sizeof("mount ") - 1);
            fs_unlock(&fs);
        }
        if (status == FS_OK)
            *unlocked = true;
        if (*unlocked)
            debug_status(status);
    } else if (strcmp(line, "format") == 0 || strcmp(line, "format DEADBEEF") == 0 ||
               strcmp(line, "format DEADBEEF ") == 0) {
        debug_status(FS_ERR_ARG);
    } else if (strncmp(line, "format DEADBEEF ", sizeof("format DEADBEEF ") - 1) == 0) {
        const char *new_key = line + sizeof("format DEADBEEF ") - 1;
        fs_status_t status = FS_ERR_BUSY;
        if (fs_lock(&fs)) {
            status = fs_format(&fs, new_key);
            if (status == FS_OK || !fs.mounted)
                usb_session.previous_len = 0;
            fs_unlock(&fs);
        }
        debug_status(status);
    } else if (*unlocked) {
        debug_command(line);
    }
    if (*unlocked)
        debug_print("> ");
}

static void debug_task(void)
{
    char line[96];
    size_t len = 0;
    bool unlocked = false, overflow = false;
    while (true) {
        bool open = tud_cdc_n_connected(DEBUG_CDC);
        if (!open || debug_reset_input) {
            len = 0;
            overflow = false;
            debug_reset_input = false;
        }
        for (unsigned i = 0; open && !debug_reset_input && i < 64 &&
             tud_cdc_n_available(DEBUG_CDC); ++i) {
            int ch = tud_cdc_n_read_char(DEBUG_CDC);
            if (ch == '\r' || ch == '\n') {
                if (overflow) {
                    if (unlocked)
                        debug_print("ARG\r\n> ");
                } else if (len) {
                    line[len] = 0;
                    debug_handle_line(line, &unlocked);
                }
                len = 0;
                overflow = false;
            } else if (ch == 8 || ch == 127) {
                if (len)
                    --len;
            } else if (ch >= 0x20) {
                if (len < sizeof line - 1)
                    line[len++] = (char)ch;
                else
                    overflow = true;
            } else if (ch >= 0) {
                overflow = true;
            }
        }
        yield();
    }
}

static void probe_flash(void)
{
    const uint8_t tx[] = { 0x9f, 0, 0, 0 };
    uint8_t rx[sizeof tx];
    uint32_t irq = save_and_disable_interrupts();
    flash_do_cmd(tx, rx, sizeof tx);
    restore_interrupts(irq);
    memcpy(jedec, rx + 1, sizeof jedec);

    fs_offset = (uint32_t)(uintptr_t)&__fs_partition_start - XIP_BASE;
    if (jedec[0] != 0 && jedec[0] != 0xff && jedec[2] >= 0x14 && jedec[2] < 0x20)
        flash_bytes = UINT32_C(1) << jedec[2];

    uint32_t usable_end = flash_bytes;
    if (usable_end > PICO_FLASH_SIZE_BYTES)
        usable_end = PICO_FLASH_SIZE_BYTES;
    if (usable_end > fs_offset + FS_SECTOR) {
        fs.flash = (fs_flash_t){ .size = usable_end - fs_offset,
            .read = flash_read, .program = flash_program, .erase = flash_erase_sector };
    }
}

int main(void)
{
    fs_crc_init(&fs);
    if (!tud_init(0))
        panic("USB device initialization failed");
    task_add(usb_pump_task, usb_pump_stack, sizeof usb_pump_stack / sizeof *usb_pump_stack);
    task_add(data_port_task, usb_stack, sizeof usb_stack / sizeof *usb_stack);
    task_add(debug_task, debug_stack, sizeof debug_stack / sizeof *debug_stack);
    scheduler_run();
}



