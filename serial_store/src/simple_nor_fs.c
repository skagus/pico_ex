#include "simple_nor_fs.h"
#include "wire_bytes.h"

#include <string.h>

enum { ENTRY = 40, META_CRC = 32, STATE = 39, COMMIT = 0x5a };
static const uint8_t header_magic[] = { 'S', 'N', 'F', 'S' };
enum {
    HEADER_ADDR = FS_SECTOR - FS_PAGE,
    HEADER_VERSION = 1,
    HEADER_VERSION_OFFSET = sizeof header_magic,
    HEADER_VOLUME_OFFSET = HEADER_VERSION_OFFSET + 2,
    HEADER_KEY_OFFSET = HEADER_VOLUME_OFFSET + 4,
    HEADER_CRC_OFFSET = HEADER_KEY_OFFSET + FS_KEY_SIZE,
    HEADER_SIZE = HEADER_CRC_OFFSET + 4,
    LEGACY_KEY_SIZE = 4,
    LEGACY_RECORD_SIZE = LEGACY_KEY_SIZE + 4
};
_Static_assert(ENTRY * FS_MAX_FILES <= HEADER_ADDR, "metadata sector overflow");
_Static_assert(HEADER_ADDR + HEADER_SIZE <= FS_SECTOR, "volume header exceeds one page");

static bool program(fs_t *fs, uint32_t address, const uint8_t *data, size_t len);

static uint32_t page_up(uint32_t addr)
{
    return (addr + FS_PAGE - 1) & ~(uint32_t)(FS_PAGE - 1);
}

static bool erased(const uint8_t *data, size_t len)
{
    while (len--)
        if (*data++ != 0xff)
            return false;
    return true;
}

static bool valid_name(const char *name)
{
    if (!name || !*name)
        return false;
    for (size_t i = 0; i < FS_NAME; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (!ch)
            return true;
        if (ch < 0x20 || ch == 0x7f || ch == '/' || ch == '\\')
            return false;
    }
    return false;
}

void fs_crc_init(fs_t *fs)
{
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t crc = i;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
        fs->crc_table[i] = crc;
    }
}

uint32_t fs_crc_update(const fs_t *fs, uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    while (len--)
        crc = (crc >> 8) ^ fs->crc_table[(crc ^ *p++) & 0xff];
    return crc;
}

uint32_t fs_crc32(const fs_t *fs, const void *data, size_t len)
{
    return ~fs_crc_update(fs, UINT32_MAX, data, len);
}

bool fs_lock(fs_t *fs)
{
    if (fs->locked)
        return false;
    fs->locked = true;
    return true;
}

void fs_unlock(fs_t *fs)
{
    fs->locked = false;
}

static bool valid_flash(const fs_t *fs)
{
    return fs->flash.size > FS_SECTOR && fs->flash.size % FS_SECTOR == 0 &&
           fs->flash.read && fs->flash.program && fs->flash.erase;
}

static size_t key_length(const char *key)
{
    size_t len = key ? strlen(key) : 0;
    if (len > FS_KEY_SIZE)
        return 0;
    for (size_t i = 0; i < len; ++i)
        if ((unsigned char)key[i] < 0x21 || (unsigned char)key[i] > 0x7e)
            return 0;
    return len;
}

static fs_status_t check_mount_key(fs_t *fs, const char *key, size_t key_len)
{
    uint8_t header[HEADER_SIZE];
    if (!fs->flash.read(fs->flash.user, HEADER_ADDR, header, sizeof header))
        return FS_ERR_IO;
    if (erased(header, sizeof header))
        return strcmp(key, "0615") == 0 ? FS_OK : FS_ERR_ARG;

    /* An older volume stores just a four-byte key and its CRC32. */
    if (erased(header + LEGACY_RECORD_SIZE, sizeof header - LEGACY_RECORD_SIZE) &&
        get32(header + LEGACY_KEY_SIZE) == fs_crc32(fs, header, LEGACY_KEY_SIZE))
        return key_len == LEGACY_KEY_SIZE && !memcmp(key, header, LEGACY_KEY_SIZE)
               ? FS_OK : FS_ERR_ARG;

    if (memcmp(header, header_magic, sizeof header_magic) ||
        get16(header + HEADER_VERSION_OFFSET) != HEADER_VERSION ||
        get32(header + HEADER_VOLUME_OFFSET) != fs->flash.size ||
        get32(header + HEADER_CRC_OFFSET) != fs_crc32(fs, header, HEADER_CRC_OFFSET))
        return FS_ERR_IO;

    uint8_t padded_key[FS_KEY_SIZE] = { 0 };
    memcpy(padded_key, key, key_len);
    return memcmp(header + HEADER_KEY_OFFSET, padded_key, sizeof padded_key)
           ? FS_ERR_ARG : FS_OK;
}

fs_status_t fs_mount(fs_t *fs, const char *key)
{
    size_t len = key_length(key);
    if (!len)
        return FS_ERR_ARG;
    if (fs->write_busy || fs->readers)
        return FS_ERR_BUSY;
    if (!valid_flash(fs))
        return FS_ERR_IO;
    fs_crc_init(fs);
    fs_status_t status = check_mount_key(fs, key, len);
    if (status != FS_OK || fs->mounted)
        return status;

    fs->file_count = 0;
    fs->next_slot = 0;
    uint32_t committed_end = FS_SECTOR;
    for (unsigned slot = 0; slot < FS_MAX_FILES; ++slot) {
        uint8_t raw[ENTRY];
        if (!fs->flash.read(fs->flash.user, slot * ENTRY, raw, sizeof raw))
            return FS_ERR_IO;
        if (!erased(raw, sizeof raw))
            fs->next_slot = slot + 1;

        fs_info_t info = {
            .address = get32(raw + 20), .size = get32(raw + 24), .crc32 = get32(raw + 28)
        };
        memcpy(info.name, raw, FS_NAME);
        if (raw[STATE] != COMMIT || get32(raw + META_CRC) != fs_crc32(fs, raw, META_CRC) ||
            !valid_name(info.name) || info.address < committed_end ||
            info.address > fs->flash.size || info.size > fs->flash.size - info.address)
            continue;

        fs->files[fs->file_count++] = info;
        committed_end = info.address + info.size;
    }

    fs->next_data_addr = committed_end;
    /* Search from the end to stop as soon as the highest programmed page is found. */
    uint8_t block[FS_PAGE];
    for (uint32_t end = fs->flash.size; end > committed_end;) {
        uint32_t start = end - sizeof block;
        if (start < committed_end)
            start = committed_end;
        if (!fs->flash.read(fs->flash.user, start, block, end - start))
            return FS_ERR_IO;
        if (!erased(block, end - start)) {
            while (block[end - start - 1] == 0xff)
                --end;
            fs->next_data_addr = page_up(end);
            break;
        }
        end = start;
    }
    fs->mounted = true;
    return FS_OK;
}

fs_status_t fs_format(fs_t *fs, const char *new_key)
{
    size_t len = key_length(new_key);
    if (!len)
        return FS_ERR_ARG;
    if (fs->write_busy || fs->readers)
        return FS_ERR_BUSY;
    fs->mounted = false;
    if (!valid_flash(fs))
        return FS_ERR_IO;
    for (uint32_t address = 0; address < fs->flash.size; address += FS_SECTOR)
        if (!fs->flash.erase(fs->flash.user, address))
            return FS_ERR_IO;

    fs_crc_init(fs);
    uint8_t header[HEADER_SIZE] = { 0 };
    memcpy(header, header_magic, sizeof header_magic);
    put16(header + HEADER_VERSION_OFFSET, HEADER_VERSION);
    put32(header + HEADER_VOLUME_OFFSET, fs->flash.size);
    memcpy(header + HEADER_KEY_OFFSET, new_key, len);
    put32(header + HEADER_CRC_OFFSET, fs_crc32(fs, header, HEADER_CRC_OFFSET));
    if (!program(fs, HEADER_ADDR, header, sizeof header))
        return FS_ERR_IO;

    fs->next_slot = 0;
    fs->file_count = 0;
    fs->next_data_addr = FS_SECTOR;
    fs->mounted = true;
    return FS_OK;
}

fs_status_t fs_stat(const fs_t *fs, const char *name, fs_info_t *out)
{
    if (!fs->mounted)
        return FS_ERR_NOT_MOUNTED;
    if (!valid_name(name))
        return FS_ERR_ARG;
    for (unsigned i = 0; i < fs->file_count; ++i) {
        if (strcmp(name, fs->files[i].name) == 0) {
            if (out)
                *out = fs->files[i];
            return FS_OK;
        }
    }
    return FS_ERR_NOT_FOUND;
}

/* The driver receives only aligned full pages, including for the commit byte. */
static bool program(fs_t *fs, uint32_t address, const uint8_t *data, size_t len)
{
    uint8_t page[FS_PAGE];
    while (len) {
        size_t offset = address % FS_PAGE;
        size_t chunk = FS_PAGE - offset;
        if (chunk > len)
            chunk = len;
        memset(page, 0xff, sizeof page);
        memcpy(page + offset, data, chunk);
        if (!fs->flash.program(fs->flash.user, address - offset, page)) {
            fs->mounted = false;
            return false;
        }
        address += (uint32_t)chunk;
        data += chunk;
        len -= chunk;
    }
    return true;
}

fs_status_t fs_fopen_write(fs_t *fs, fs_file_t *fp, const char *name)
{
    fs_status_t status = fs_stat(fs, name, NULL);
    if (status != FS_ERR_NOT_FOUND)
        return status == FS_OK ? FS_ERR_EXISTS : status;
    if (fs->write_busy)
        return FS_ERR_BUSY;
    if (fs->next_slot == FS_MAX_FILES)
        return FS_ERR_FULL;
    *fp = (fs_file_t){ .fs = fs, .info.address = fs->next_data_addr,
                      .programmed_end = fs->next_data_addr, .crc = UINT32_MAX };
    memcpy(fp->info.name, name, strlen(name));
    fs->write_busy = true;
    return FS_OK;
}

void fs_abort_write(fs_file_t *fp)
{
    fs_t *fs = fp->fs;
    if (!fs)
        return;
    if (fp->programmed_end > fp->info.address)
        fs->next_data_addr = page_up(fp->programmed_end);
    fs->write_busy = false;
    fp->fs = NULL;
}

static fs_status_t flush(fs_file_t *fp)
{
    if (!fp->staged)
        return FS_OK;
    uint32_t address = fp->info.address + fp->offset - fp->staged;
    fp->programmed_end = address + fp->staged;
    if (!program(fp->fs, address, fp->stage_buf, fp->staged)) {
        fs_abort_write(fp);
        return FS_ERR_IO;
    }
    fp->staged = 0;
    return FS_OK;
}

fs_status_t fs_fwrite(fs_file_t *fp, const void *buf, size_t len)
{
    fs_t *fs = fp->fs;
    if (!fs || (!buf && len))
        return FS_ERR_ARG;
    if (len > fs->flash.size - fp->info.address - fp->offset)
        return FS_ERR_FULL;
    const uint8_t *data = buf;
    fp->crc = fs_crc_update(fs, fp->crc, data, len);
    while (len) {
        size_t chunk = FS_PAGE - (fp->info.address + fp->offset) % FS_PAGE;
        if (chunk > len)
            chunk = len;
        memcpy(fp->stage_buf + fp->staged, data, chunk);
        fp->staged += (uint16_t)chunk;
        fp->offset += (uint32_t)chunk;
        data += chunk;
        len -= chunk;
        if ((fp->info.address + fp->offset) % FS_PAGE == 0 && flush(fp) != FS_OK)
            return FS_ERR_IO;
    }
    return FS_OK;
}

fs_status_t fs_fclose(fs_file_t *fp)
{
    fs_t *fs = fp->fs;
    if (!fs)
        return FS_ERR_ARG;
    if (flush(fp) != FS_OK)
        return FS_ERR_IO;

    fp->info.size = fp->offset;
    fp->info.crc32 = ~fp->crc;
    uint8_t raw[STATE];
    memset(raw, 0xff, sizeof raw);
    memcpy(raw, fp->info.name, FS_NAME);
    put32(raw + 20, fp->info.address);
    put32(raw + 24, fp->info.size);
    put32(raw + 28, fp->info.crc32);
    put32(raw + META_CRC, fs_crc32(fs, raw, META_CRC));
    uint32_t address = fs->next_slot++ * ENTRY;
    const uint8_t state = COMMIT;
    if (!program(fs, address, raw, sizeof raw) ||
        !program(fs, address + STATE, &state, 1)) {
        fs_abort_write(fp);
        return FS_ERR_IO;
    }

    fs->files[fs->file_count++] = fp->info;
    fs->next_data_addr = fp->info.address + fp->info.size;
    fs->write_busy = false;
    fp->fs = NULL;
    return FS_OK;
}

fs_status_t fs_fopen_read(fs_t *fs, fs_file_t *fp, const char *name)
{
    fs_info_t info;
    fs_status_t status = fs_stat(fs, name, &info);
    if (status != FS_OK)
        return status;
    *fp = (fs_file_t){ .fs = fs, .info = info, .crc = UINT32_MAX };
    ++fs->readers;
    return FS_OK;
}

fs_status_t fs_fread(fs_file_t *fp, void *buf, size_t len, size_t *out_read)
{
    if (!out_read)
        return FS_ERR_ARG;
    *out_read = 0;
    if (!fp->fs || (!buf && len))
        return FS_ERR_ARG;
    uint32_t remaining = fp->info.size - fp->offset;
    if (len > remaining)
        len = remaining;
    if (len && !fp->fs->flash.read(fp->fs->flash.user, fp->info.address + fp->offset, buf, len))
        return FS_ERR_IO;
    fp->offset += (uint32_t)len;
    fp->crc = fs_crc_update(fp->fs, fp->crc, buf, len);
    *out_read = len;
    if (fp->offset == fp->info.size && ~fp->crc != fp->info.crc32)
        return FS_ERR_CRC;
    return FS_OK;
}

fs_status_t fs_fclose_read(fs_file_t *fp)
{
    if (!fp->fs)
        return FS_ERR_ARG;
    --fp->fs->readers;
    fp->fs = NULL;
    if (fp->offset == fp->info.size && ~fp->crc != fp->info.crc32)
        return FS_ERR_CRC;
    return FS_OK;
}

fs_status_t fs_read_file(fs_t *fs, const char *name, void *buf, size_t capacity, size_t *out_read)
{
    if (!out_read)
        return FS_ERR_ARG;
    *out_read = 0;
    fs_file_t fp;
    fs_status_t status = fs_fopen_read(fs, &fp, name);
    if (status != FS_OK)
        return status;
    status = capacity < fp.info.size ? FS_ERR_SIZE : fs_fread(&fp, buf, fp.info.size, out_read);
    fs_status_t close_status = fs_fclose_read(&fp);
    return status == FS_OK ? close_status : status;
}

const char *fs_status_name(fs_status_t status)
{
    static const char *const names[] = {
        "OK", "IO", "ARG", "NOT_MOUNTED", "BUSY", "EXISTS", "NOT_FOUND",
        "FULL", "CRC", "SIZE", "SEQUENCE", "FRAME"
    };
    return (unsigned)status < sizeof names / sizeof *names ? names[status] : "UNKNOWN";
}

