#ifndef LK_QUEUES_H
#define LK_QUEUES_H
#include "protocol.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#define BUFFER_COUNT 4
#define COMMAND_COUNT 4
#define RESULT_COUNT 8
enum BufferState { BUF_FREE, BUF_FILLING, BUF_QUEUED, BUF_SENDING };
typedef struct { uint8_t *data; size_t used; uint32_t sequence; uint64_t generation; enum BufferState state; } FrameBuffer;
typedef struct { WireCommand wire; uint64_t generation; } Command;
enum ResultType { RES_CONFIG, RES_START, RES_DATA, RES_ERROR, RES_STOP };
typedef struct { enum ResultType type; int error_no, buffer_id; uint64_t generation; } Result;
enum StopPhase { STOP_NONE, STOP_REQUESTED, STOP_PROGRESS, STOP_DONE };
typedef struct {
    pthread_mutex_t mutex;
    Command commands[COMMAND_COUNT]; unsigned cmd_head, cmd_count;
    Result results[RESULT_COUNT]; unsigned res_head, res_count, data_count;
    FrameBuffer buffers[BUFFER_COUNT];
    int command_eventfd, result_eventfd;
    bool startup_done, worker_exited, shutdown, active, busy, unusable;
    int startup_errno;
    enum StopPhase stop_phase;
    int stop_errno;
    uint64_t generation;
    uint64_t frames_ready, frames_sent;
} ServerShared;
int shared_init(ServerShared *s);
void shared_destroy(ServerShared *s);
void event_notify(int fd);
void event_drain(int fd);
bool command_push_locked(ServerShared *s, Command c);
bool command_pop_locked(ServerShared *s, Command *c);
bool result_push_locked(ServerShared *s, Result r);
bool result_pop_locked(ServerShared *s, Result *r);
int buffer_take_locked(ServerShared *s);
void buffer_release_locked(ServerShared *s, int id);
void discard_data_locked(ServerShared *s);
void request_stop(ServerShared *s);
#endif
