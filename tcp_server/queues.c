#include "queues.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>
int shared_init(ServerShared *s) {
    memset(s,0,sizeof(*s)); s->command_eventfd=s->result_eventfd=-1;
    int e=pthread_mutex_init(&s->mutex,NULL); if (e) return -e;
    s->command_eventfd=eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC);
    s->result_eventfd=eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC);
    if (s->command_eventfd<0 || s->result_eventfd<0) { e=errno; shared_destroy(s); return -e; }
    for (int i=0;i<BUFFER_COUNT;++i) {
        s->buffers[i].data=malloc(FRAME_BYTES);
        if (!s->buffers[i].data) { shared_destroy(s); return -ENOMEM; }
    }
    return 0;
}
void shared_destroy(ServerShared *s) {
    for (int i=0;i<BUFFER_COUNT;++i) free(s->buffers[i].data);
    if (s->command_eventfd>=0) close(s->command_eventfd);
    if (s->result_eventfd>=0) close(s->result_eventfd);
    pthread_mutex_destroy(&s->mutex);
}
void event_notify(int fd) {
    const uint64_t one=1; ssize_t n;
    do { n=write(fd,&one,sizeof(one)); } while (n<0 && errno==EINTR);
    if (n<0 && errno!=EAGAIN) { perror("eventfd write invariant failure"); abort(); }
}
void event_drain(int fd) {
    uint64_t value; ssize_t n;
    do { n=read(fd,&value,sizeof(value)); } while (n==(ssize_t)sizeof(value) || (n<0 && errno==EINTR));
    if (n<0 && errno!=EAGAIN) { perror("eventfd read invariant failure"); abort(); }
}
bool command_push_locked(ServerShared *s, Command c) {
    if (s->cmd_count==COMMAND_COUNT) return false;
    s->commands[(s->cmd_head+s->cmd_count)%COMMAND_COUNT]=c; ++s->cmd_count; return true;
}
bool command_pop_locked(ServerShared *s, Command *c) {
    if (!s->cmd_count) return false;
    *c=s->commands[s->cmd_head]; s->cmd_head=(s->cmd_head+1)%COMMAND_COUNT; --s->cmd_count; return true;
}
bool result_push_locked(ServerShared *s, Result r) {
    if (s->res_count==RESULT_COUNT ||
        (r.type==RES_DATA ? s->data_count==BUFFER_COUNT : s->res_count-s->data_count==4)) return false;
    s->results[(s->res_head+s->res_count)%RESULT_COUNT]=r; ++s->res_count;
    if (r.type==RES_DATA) ++s->data_count;
    return true;
}
bool result_pop_locked(ServerShared *s, Result *r) {
    if (!s->res_count) return false;
    *r=s->results[s->res_head]; s->res_head=(s->res_head+1)%RESULT_COUNT; --s->res_count;
    if (r->type==RES_DATA) --s->data_count;
    return true;
}
int buffer_take_locked(ServerShared *s) {
    for (int i=0;i<BUFFER_COUNT;++i) if (s->buffers[i].state==BUF_FREE) {
        s->buffers[i].state=BUF_FILLING; s->buffers[i].used=0; return i;
    }
    return -1;
}
void buffer_release_locked(ServerShared *s, int id) {
    assert(id>=0 && id<BUFFER_COUNT);
    s->buffers[id].state=BUF_FREE; s->buffers[id].used=0;
}
void discard_data_locked(ServerShared *s) {
    Result kept[RESULT_COUNT], r; unsigned count=0;
    while (result_pop_locked(s,&r)) {
        if (r.type==RES_DATA) {
            assert(s->buffers[r.buffer_id].state==BUF_QUEUED);
            buffer_release_locked(s,r.buffer_id);
        } else kept[count++]=r;
    }
    for (unsigned i=0;i<count;++i) { bool ok=result_push_locked(s,kept[i]); assert(ok); (void)ok; }
}
void request_stop(ServerShared *s) {
    pthread_mutex_lock(&s->mutex);
    if (s->stop_phase==STOP_NONE) s->stop_phase=STOP_REQUESTED;
    pthread_mutex_unlock(&s->mutex);
    event_notify(s->command_eventfd);
}
