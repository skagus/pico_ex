#ifndef NOR_PROTOCOL_H
#define NOR_PROTOCOL_H

#include "simple_nor_fs.h"

enum { PROTO_CHUNK = 1024, PROTO_PAYLOAD = PROTO_CHUNK + 2,
       PROTO_RESPONSE = PROTO_CHUNK + 4, PROTO_OVERHEAD = 9 };

typedef struct {
    fs_t *fs;
    fs_file_t file;
    enum { PROTO_IDLE, PROTO_PUT, PROTO_GET } transfer;
    uint32_t total;
    uint16_t next_seq;
    uint64_t last_byte, last_request;
    uint8_t rx[PROTO_PAYLOAD + PROTO_OVERHEAD];
    size_t rx_len;
    uint8_t tx[PROTO_RESPONSE + PROTO_OVERHEAD];
    size_t tx_len, tx_sent;
    uint8_t previous[PROTO_PAYLOAD + 3];
    uint8_t previous_reply[PROTO_RESPONSE + PROTO_OVERHEAD];
    size_t previous_len, response_len;
} proto_session_t;

void proto_feed(proto_session_t *session, uint8_t byte, uint64_t now);
void proto_tick(proto_session_t *session, uint64_t now);
void proto_reset(proto_session_t *session);

#endif

