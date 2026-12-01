#ifndef LK_SENDER_H
#define LK_SENDER_H
#include "protocol.h"
#include <stdbool.h>
typedef struct {
    bool active;
    bool completes_command;
    uint32_t type;
    int32_t result;
    int buffer_id;
    uint8_t header[12], result_bytes[4];
    const uint8_t *payload;
    size_t header_offset, payload_offset, payload_length;
    int64_t last_progress_ms;
} Sender;
int64_t monotonic_ms(void);
void sender_reset(Sender *sender);
void sender_begin_data(Sender *sender, const uint8_t *data, uint32_t sequence, int buffer_id);
void sender_begin_result(Sender *sender, uint32_t type, int32_t result);
/* Bounded nonblocking send: 1=complete, 0=would block/budget used, -errno=failure. */
int sender_flush(Sender *sender, int socket_fd, size_t budget);
bool sender_started(const Sender *sender);
#endif
