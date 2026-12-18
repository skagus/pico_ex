#include "nor_protocol.h"
#include "wire_bytes.h"

#include <string.h>

enum {
    PING = 1, LIST, PUT_BEGIN, PUT_DATA, PUT_END, GET_BEGIN, GET_DATA, GET_END, FORMAT, MOUNT,
    RSP = 0x7f, SOF_A = 0xaa, SOF_B = 0x55
};
enum { FRAME_TIMEOUT_US = 500000, SESSION_TIMEOUT_US = 30000000 };

static void end_transfer(proto_session_t *s)
{
    if (s->transfer == PROTO_PUT)
        fs_abort_write(&s->file);
    if (s->transfer == PROTO_GET)
        fs_fclose_read(&s->file);
    s->transfer = PROTO_IDLE;
}

void proto_reset(proto_session_t *s)
{
    if (!fs_lock(s->fs))
        return;
    end_transfer(s);
    fs_unlock(s->fs);
    s->rx_len = s->tx_len = s->previous_len = 0;
}

void proto_tick(proto_session_t *s, uint64_t now)
{
    if (s->rx_len && now - s->last_byte >= FRAME_TIMEOUT_US)
        s->rx_len = 0;
    if ((s->tx_len || s->transfer != PROTO_IDLE || s->previous_len) &&
        now - s->last_request >= SESSION_TIMEOUT_US)
        proto_reset(s);
}

static fs_status_t command(proto_session_t *s, uint8_t cmd, const uint8_t *p, size_t len,
                           uint8_t *out, size_t *out_len)
{
    fs_t *fs = s->fs;
    fs_status_t status;
    size_t read;
    switch (cmd) {
    case PING:
        return len == 0 ? FS_OK : FS_ERR_ARG;

    case LIST:
        if (len)
            return FS_ERR_ARG;
        if (!fs->mounted)
            return FS_ERR_NOT_MOUNTED;
        *out++ = (uint8_t)fs->file_count;
        for (unsigned i = 0; i < fs->file_count; ++i) {
            const fs_info_t *info = &fs->files[i];
            memcpy(out, info->name, FS_NAME);
            put32(out + 20, info->size);
            put32(out + 24, info->crc32);
            out += 28;
        }
        *out_len = 1 + fs->file_count * 28;
        return FS_OK;

    case PUT_BEGIN:
        if (len != FS_NAME + 4)
            return FS_ERR_ARG;
        if (s->transfer != PROTO_IDLE)
            return FS_ERR_BUSY;
        if (!fs->mounted)
            return FS_ERR_NOT_MOUNTED;
        s->total = get32(p + FS_NAME);
        if (s->total > fs->flash.size - fs->next_data_addr)
            return FS_ERR_FULL;
        status = fs_fopen_write(fs, &s->file, (const char *)p);
        if (status == FS_OK) {
            s->transfer = PROTO_PUT;
            s->next_seq = 0;
        }
        return status;

    case PUT_DATA:
        if (len < 3 || len > PROTO_PAYLOAD || s->transfer != PROTO_PUT)
            return FS_ERR_ARG;
        if (get16(p) != s->next_seq)
            return FS_ERR_SEQUENCE;
        if (len - 2 > s->total - s->file.offset)
            return FS_ERR_SIZE;
        status = fs_fwrite(&s->file, p + 2, len - 2);
        if (status == FS_OK) {
            put16(out, s->next_seq++);
            *out_len = 2;
        } else {
            end_transfer(s);
        }
        return status;

    case PUT_END:
        if (len || s->transfer != PROTO_PUT)
            return FS_ERR_ARG;
        if (s->file.offset != s->total)
            return FS_ERR_SIZE;
        status = fs_fclose(&s->file);
        s->transfer = PROTO_IDLE;
        if (status == FS_OK) {
            put32(out, s->file.info.size);
            put32(out + 4, s->file.info.crc32);
            *out_len = 8;
        }
        return status;

    case GET_BEGIN:
        if (len != FS_NAME)
            return FS_ERR_ARG;
        if (s->transfer != PROTO_IDLE)
            return FS_ERR_BUSY;
        status = fs_fopen_read(fs, &s->file, (const char *)p);
        if (status == FS_OK) {
            s->transfer = PROTO_GET;
            s->next_seq = 0;
            put32(out, s->file.info.size);
            put32(out + 4, s->file.info.crc32);
            *out_len = 8;
        }
        return status;

    case GET_DATA:
        if (len != 4 || s->transfer != PROTO_GET || !get16(p + 2) || get16(p + 2) > PROTO_CHUNK)
            return FS_ERR_ARG;
        if (get16(p) != s->next_seq)
            return FS_ERR_SEQUENCE;
        status = fs_fread(&s->file, out + 2, get16(p + 2), &read);
        if (status == FS_OK) {
            put16(out, s->next_seq++);
            *out_len = 2 + read;
        } else {
            end_transfer(s);
        }
        return status;

    case GET_END:
        if (len || s->transfer != PROTO_GET)
            return FS_ERR_ARG;
        put32(out, s->file.offset);
        put32(out + 4, ~s->file.crc);
        *out_len = 8;
        status = fs_fclose_read(&s->file);
        s->transfer = PROTO_IDLE;
        if (status == FS_OK && s->file.offset != s->file.info.size)
            return FS_ERR_SIZE;
        return status;

    case FORMAT:
    case MOUNT: {
        size_t key_offset = cmd == FORMAT ? sizeof(uint32_t) : 0;
        if (len <= key_offset || len > key_offset + FS_KEY_SIZE ||
            (cmd == FORMAT && get32(p) != UINT32_C(0xdeadbeef)))
            return FS_ERR_ARG;
        size_t key_len = len - key_offset;
        if (memchr(p + key_offset, '\0', key_len))
            return FS_ERR_ARG;
        char key[FS_KEY_SIZE + 1] = { 0 };
        memcpy(key, p + key_offset, key_len);
        if (cmd == MOUNT)
            return fs_mount(fs, key);
        return fs_format(fs, key);
    }

    default:
        return FS_ERR_ARG;
    }
}

/* Keep the successful transfer reply independently from errors and control replies. */
static void reply(proto_session_t *s, uint8_t cmd, fs_status_t status,
                  const uint8_t *data, size_t len)
{
    s->tx[0] = SOF_A;
    s->tx[1] = SOF_B;
    s->tx[2] = RSP;
    put16(s->tx + 3, (uint16_t)(len + 2));
    s->tx[5] = cmd;
    s->tx[6] = (uint8_t)status;
    if (len)
        memcpy(s->tx + 7, data, len);
    put32(s->tx + 7 + len, fs_crc32(s->fs, s->tx + 2, len + 5));
    s->tx_len = len + 11;
    s->tx_sent = 0;
}

static void dispatch(proto_session_t *s, uint64_t now)
{
    const uint8_t cmd = s->rx[2];
    size_t len = get16(s->rx + 3);
    if (get32(s->rx + 5 + len) != fs_crc32(s->fs, s->rx + 2, len + 3)) {
        reply(s, cmd, FS_ERR_FRAME, NULL, 0);
        return;
    }

    if (s->previous_len == len + 3 && !memcmp(s->previous, s->rx + 2, len + 3)) {
        s->last_request = now;
        s->tx_len = s->response_len;
        memcpy(s->tx, s->previous_reply, s->tx_len);
        s->tx_sent = 0;
        return;
    }

    uint8_t data[PROTO_RESPONSE - 2];
    size_t out_len = 0;
    if (!fs_lock(s->fs)) {
        reply(s, cmd, FS_ERR_BUSY, NULL, 0);
        return;
    }
    fs_status_t status = command(s, cmd, s->rx + 5, len, data, &out_len);
    fs_unlock(s->fs);
    s->last_request = now;
    reply(s, cmd, status, data, out_len);

    if (s->transfer == PROTO_IDLE || (status == FS_OK && cmd >= PUT_BEGIN && cmd <= FORMAT))
        s->previous_len = 0;
    if (status == FS_OK && cmd >= PUT_BEGIN && cmd <= FORMAT) {
        memcpy(s->previous, s->rx + 2, len + 3);
        s->previous_len = len + 3;
        s->response_len = s->tx_len;
        memcpy(s->previous_reply, s->tx, s->tx_len);
    }
}

void proto_feed(proto_session_t *s, uint8_t byte, uint64_t now)
{
    s->last_byte = now;
    if (s->rx_len == 0 && byte != SOF_A)
        return;
    if (s->rx_len == 1 && byte != SOF_B) {
        s->rx_len = byte == SOF_A;
        return;
    }
    s->rx[s->rx_len++] = byte;
    if (s->rx_len < 5)
        return;

    size_t len = get16(s->rx + 3);
    if (len > PROTO_PAYLOAD) {
        s->rx_len = byte == SOF_A;
        return;
    }
    if (s->rx_len == len + PROTO_OVERHEAD) {
        dispatch(s, now);
        s->rx_len = 0;
    }
}


