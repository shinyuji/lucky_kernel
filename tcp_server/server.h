#ifndef LK_SERVER_H
#define LK_SERVER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
    bool mock;
    const char *bind_address, *device_path, *pattern;
    uint16_t port;
    size_t mock_chunk;
    int mock_error_after, mock_error, mock_start_error;
    int mock_stop_mode; /* 0=normal, 1=timeout once, 2=timeout always, 3=EIO */
    unsigned mock_control_delay_ms, mock_stop_delay_ms;
    unsigned mock_interval_us; /* 0=real 10MHz frame interval */
    uint32_t mock_sequence_start; /* wraparound test hook; default 0 */
    int send_buffer;
} ServerOptions;
int server_run(const ServerOptions *options);
#endif
