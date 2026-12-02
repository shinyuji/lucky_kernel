#ifndef LK_SERVER_H
#define LK_SERVER_H
#include <stdint.h>
typedef struct {
    const char *bind_address, *device_path;
    uint16_t port;
} ServerOptions;
int server_run(const ServerOptions *options);
#endif
