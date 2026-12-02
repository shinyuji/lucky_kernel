#ifndef LK_DEVICE_H
#define LK_DEVICE_H
#include "server.h"
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
typedef struct {
    int fd;
    bool running, session, removed;
} Device;
int device_open(Device *d, const ServerOptions *options);
int device_config(Device *d, uint32_t rate, uint32_t mask);
int device_start(Device *d);
int device_stop(Device *d);
int device_stop_retry(Device *d);
int device_read_verdict(Device *d);
ssize_t device_read(Device *d, void *data, size_t count);
void device_latch_error(Device *d, int error_no);
void device_close(Device *d);
#endif
