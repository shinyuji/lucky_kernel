#include "sender.h"
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
int64_t monotonic_ms(void) {
    struct timespec now; clock_gettime(CLOCK_MONOTONIC,&now);
    return (int64_t)now.tv_sec*1000+now.tv_nsec/1000000;
}
void sender_reset(Sender *s) { memset(s,0,sizeof(*s)); s->buffer_id=-1; }
void sender_begin_data(Sender *s, const uint8_t *data, uint32_t seq, int id) {
    sender_reset(s); s->active=true; s->type=MSG_DATA; s->buffer_id=id;
    protocol_encode_header(s->header,MSG_DATA,FRAME_BYTES,seq);
    s->payload=data; s->payload_length=FRAME_BYTES; s->last_progress_ms=monotonic_ms();
}
void sender_begin_result(Sender *s, uint32_t type, int32_t result) {
    sender_reset(s); s->active=true; s->type=type; s->result=result;
    protocol_encode_header(s->header,type,4,0); wire_put_u32(s->result_bytes,(uint32_t)result);
    s->payload=s->result_bytes; s->payload_length=4; s->last_progress_ms=monotonic_ms();
}
bool sender_started(const Sender *s) { return s->header_offset+s->payload_offset>0; }
int sender_flush(Sender *s, int fd, size_t budget) {
    while (budget) {
        bool header=s->header_offset<12;
        const uint8_t *p=header?s->header+s->header_offset:s->payload+s->payload_offset;
        size_t left=header?12-s->header_offset:s->payload_length-s->payload_offset;
        if (!left) return 1;
        if (left>budget) left=budget;
        ssize_t n=send(fd,p,left,MSG_NOSIGNAL);
        if (n<0) {
            if (errno==EINTR) return 0;
            if (errno==EAGAIN || errno==EWOULDBLOCK) return 0;
            return -errno;
        }
        if (!n) return -EPIPE;
        if (header) s->header_offset+=(size_t)n; else s->payload_offset+=(size_t)n;
        budget-=(size_t)n; s->last_progress_ms=monotonic_ms();
    }
    return s->header_offset==12 && s->payload_offset==s->payload_length ? 1 : 0;
}
