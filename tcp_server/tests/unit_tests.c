#include "protocol.h"
#include "queues.h"
#include "sender.h"
#include "include/logiccap_uapi.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>
#include <sys/socket.h>
#include <unistd.h>
#define CHECK(condition) do { if (!(condition)) { fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); exit(1); } } while (0)
_Static_assert(sizeof(struct la_config)==12,"UAPI config ABI");
_Static_assert(offsetof(struct la_config,sample_rate_hz)==4,"UAPI field offset");
_Static_assert(sizeof(struct la_status)==56,"UAPI status ABI");
_Static_assert(LA_IOC_CONFIG==0x400c4c01,"CONFIG ioctl ABI");
_Static_assert(LA_IOC_START==0x4c02 && LA_IOC_STOP==0x4c03,"START/STOP ioctl ABI");
_Static_assert(LA_IOC_GET_STATUS==0x80384c04,"STATUS ioctl ABI");
static void protocol_tests(void) {
    uint8_t bytes[32]; protocol_encode_header(bytes,MSG_CONFIG,8,0);
    wire_put_u32(bytes+12,10000000); wire_put_u32(bytes+16,0xff);
    protocol_encode_header(bytes+20,MSG_START,0,0);
    CHECK(bytes[0]==1 && bytes[4]==8 && bytes[12]==0x80 && bytes[13]==0x96 && bytes[14]==0x98);
    ProtocolRx rx; protocol_rx_init(&rx); int completed=0;
    for (unsigned i=0;i<sizeof(bytes);++i) {
        WireCommand command; int rc=protocol_rx_byte(&rx,bytes[i],&command); CHECK(rc>=0);
        if (rc==1) {
            ++completed;
            if (completed==1) CHECK(command.type==MSG_CONFIG && command.sample_rate_hz==10000000 && command.channel_mask==0xff);
            else CHECK(command.type==MSG_START);
        }
    }
    CHECK(completed==2);
    for (int bad=0;bad<3;++bad) {
        protocol_encode_header(bytes,bad==0?MSG_DATA:MSG_STOP,bad==1?0xffffffff:0,bad==2?1:0);
        protocol_rx_init(&rx); int rc=0;
        for (int i=0;i<12;++i) { WireCommand cmd; rc=protocol_rx_byte(&rx,bytes[i],&cmd); }
        CHECK(rc==-EPROTO);
    }
    CHECK(protocol_error(MSG_CONFIG,EINVAL)==-1 && protocol_error(MSG_START,EINVAL)==-2);
    CHECK(protocol_error(MSG_START,EIO)==-3 && protocol_error(MSG_STOP,EIO)==-4);
    CHECK(protocol_error(0,EOVERFLOW)==-5 && protocol_error(MSG_STOP,ETIMEDOUT)==-6);
    wire_put_u32(bytes,(uint32_t)-4); CHECK(wire_u32(bytes)==0xfffffffcU);
}
static void queue_tests(void) {
    ServerShared shared; CHECK(shared_init(&shared)==0);
    for (unsigned round=0;round<100;++round) {
        for (unsigned i=0;i<4;++i) CHECK(command_push_locked(&shared,(Command){.generation=i}));
        CHECK(!command_push_locked(&shared,(Command){0}));
        for (unsigned i=0;i<4;++i) { Command c; CHECK(command_pop_locked(&shared,&c)); CHECK(c.generation==i); }
    }
    for (int i=0;i<4;++i) {
        int id=buffer_take_locked(&shared); CHECK(id==i);
        shared.buffers[id].state=BUF_QUEUED;
        CHECK(result_push_locked(&shared,(Result){RES_DATA,0,id,1}));
    }
    CHECK(buffer_take_locked(&shared)==-1);
    CHECK(!result_push_locked(&shared,(Result){RES_DATA,0,0,1}));
    for (int i=0;i<4;++i) CHECK(result_push_locked(&shared,(Result){RES_STOP,i,-1,1}));
    CHECK(!result_push_locked(&shared,(Result){RES_ERROR,0,-1,1}));
    discard_data_locked(&shared);
    CHECK(shared.res_count==4 && shared.data_count==0);
    for (int i=0;i<4;++i) { Result r; CHECK(result_pop_locked(&shared,&r)); CHECK(r.type==RES_STOP && r.error_no==i); CHECK(shared.buffers[i].state==BUF_FREE); }
    request_stop(&shared); request_stop(&shared); CHECK(shared.stop_phase==STOP_REQUESTED);
    event_drain(shared.command_eventfd); // Coalesced notifications are not queue entries.
    shared_destroy(&shared);
}
static void sender_tests(void) {
    int sockets[2]; CHECK(socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,sockets)==0);
    int size=4096; CHECK(setsockopt(sockets[0],SOL_SOCKET,SO_SNDBUF,&size,sizeof(size))==0);
    uint8_t *payload=malloc(FRAME_BYTES), *received=malloc(FRAME_BYTES+12); CHECK(payload && received);
    for (size_t i=0;i<FRAME_BYTES;++i) payload[i]=(uint8_t)i;
    Sender sender; sender_begin_data(&sender,payload,UINT32_MAX,2);
    int rc=sender_flush(&sender,sockets[0],FRAME_BYTES+12); CHECK(rc==0 && sender_started(&sender));
    size_t count=0;
    for (unsigned tries=0;tries<100000 && count<FRAME_BYTES+12;++tries) {
        ssize_t n=recv(sockets[1],received+count,FRAME_BYTES+12-count,0);
        if (n>0) count+=(size_t)n;
        else CHECK(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK));
        rc=sender_flush(&sender,sockets[0],8192); CHECK(rc>=0);
    }
    CHECK(count==FRAME_BYTES+12 && rc==1);
    CHECK(wire_u32(received)==MSG_DATA && wire_u32(received+4)==FRAME_BYTES && wire_u32(received+8)==UINT32_MAX);
    CHECK(memcmp(received+12,payload,FRAME_BYTES)==0);
    sender_begin_result(&sender,MSG_STOP_ACK,-4); CHECK(sender_flush(&sender,sockets[0],16)==1);
    CHECK(recv(sockets[1],received,16,0)==16 && wire_u32(received+12)==0xfffffffcU);
    close(sockets[1]); sender_begin_result(&sender,MSG_START_ACK,0);
    CHECK(sender_flush(&sender,sockets[0],16)==-EPIPE); // MSG_NOSIGNAL keeps process alive.
    close(sockets[0]); free(payload); free(received);
}
static void *producer(void *opaque) {
    ServerShared *s=opaque;
    for (unsigned item=0;item<2000;++item) {
        int id;
        do {
            pthread_mutex_lock(&s->mutex); id=buffer_take_locked(s); pthread_mutex_unlock(&s->mutex);
            if (id<0) sched_yield();
        } while (id<0);
        s->buffers[id].data[0]=(uint8_t)item;
        pthread_mutex_lock(&s->mutex);
        CHECK(s->buffers[id].state==BUF_FILLING);
        s->buffers[id].state=BUF_QUEUED;
        CHECK(result_push_locked(s,(Result){RES_DATA,0,id,item}));
        pthread_mutex_unlock(&s->mutex);
    }
    return NULL;
}
static void *consumer(void *opaque) {
    ServerShared *s=opaque;
    for (unsigned item=0;item<2000;++item) {
        Result r; bool have;
        do {
            pthread_mutex_lock(&s->mutex); have=result_pop_locked(s,&r);
            if (have) {
                CHECK(s->buffers[r.buffer_id].state==BUF_QUEUED);
                s->buffers[r.buffer_id].state=BUF_SENDING;
            }
            pthread_mutex_unlock(&s->mutex);
            if (!have) sched_yield();
        } while (!have);
        CHECK(r.generation==item && s->buffers[r.buffer_id].data[0]==(uint8_t)item);
        pthread_mutex_lock(&s->mutex); buffer_release_locked(s,r.buffer_id); pthread_mutex_unlock(&s->mutex);
    }
    return NULL;
}
static void concurrent_ownership_test(void) {
    ServerShared s; CHECK(shared_init(&s)==0); pthread_t p,c;
    CHECK(pthread_create(&p,NULL,producer,&s)==0 && pthread_create(&c,NULL,consumer,&s)==0);
    CHECK(pthread_join(p,NULL)==0 && pthread_join(c,NULL)==0);
    CHECK(s.res_count==0);
    for (int i=0;i<4;++i) CHECK(s.buffers[i].state==BUF_FREE);
    shared_destroy(&s);
}
int main(void) {
    protocol_tests(); queue_tests(); sender_tests(); concurrent_ownership_test();
    puts("Protocol, UAPI, concurrent bounded queue/buffer and partial-send tests passed"); return 0;
}
