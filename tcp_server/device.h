#ifndef LK_DEVICE_H
#define LK_DEVICE_H
#include "server.h"
#include "patterns.h"
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
typedef struct {
    const ServerOptions *options;
    int fd, saved_error;
    bool running, session, start_attempted, removed;
    uint64_t pending_frames, sample_position, completed_frames;
    size_t frame_offset;
    unsigned stop_attempts;
    unsigned long stop_calls, verdict_calls;
    SamplePattern pattern;
} Device;
int device_open(Device *d, const ServerOptions *options);
int device_config(Device *d, uint32_t rate, uint32_t mask);
int device_start(Device *d);
int device_stop(Device *d);
int device_stop_retry(Device *d);
int device_read_verdict(Device *d);
ssize_t device_read(Device *d, void *data, size_t count);
bool device_has_pending(const Device *d);
void device_latch_error(Device *d, int error_no);
void device_close(Device *d);
#endif
