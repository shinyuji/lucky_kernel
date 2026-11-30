#include "server.h"
#include "capture.h"
#include "device.h"
#include "protocol.h"
#include "queues.h"
#include "sender.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct { ServerShared *shared; const ServerOptions *options; } WorkerArgs;
static void post_result(ServerShared *s, enum ResultType type, int error_no, int id, uint64_t gen) {
    pthread_mutex_lock(&s->mutex);
    if (!result_push_locked(s,(Result){type,error_no,id,gen})) {
        fprintf(stderr,"INVARIANT: result queue overflow; shutting down\n");
        s->unusable=s->shutdown=true;
    }
    pthread_mutex_unlock(&s->mutex); event_notify(s->result_eventfd);
}
static void report_error(ServerShared *s, Device *d, bool *reported, int e, uint64_t gen) {
    device_latch_error(d,e); request_stop(s);
    if (!*reported) {
        *reported=true;
        fprintf(stderr,"CAPTURE_ERROR generation=%llu errno=%d\n",(unsigned long long)gen,e);
        post_result(s,RES_ERROR,e,-1,gen);
    }
}
static int worker_stop(ServerShared *s, Device *d, int *filling, bool *reported, uint64_t gen) {
    pthread_mutex_lock(&s->mutex);
    s->stop_phase=STOP_PROGRESS; s->busy=true;
    if (*filling>=0) { buffer_release_locked(s,*filling); *filling=-1; }
    Command canceled[COMMAND_COUNT]; unsigned count=0;
    while (command_pop_locked(s,&canceled[count])) ++count;
    pthread_mutex_unlock(&s->mutex);
    for (unsigned i=0;i<count;++i) post_result(s,
        canceled[i].wire.type==MSG_CONFIG?RES_CONFIG:RES_START, EBUSY,-1,canceled[i].generation);
    int rc=d->removed ? -ENODEV : device_stop_retry(d);
    d->running=false;
    if (!rc && d->session) {
        int verdict=device_read_verdict(d);
        if (verdict==-EOVERFLOW || verdict==-EIO) {
            if (!*reported) { *reported=true; post_result(s,RES_ERROR,-verdict,-1,gen); }
        } else if (verdict!=-EPIPE) {
            fprintf(stderr,"Unexpected STOP verdict: %d\n",verdict);
            rc=verdict<0 ? verdict : -EPROTO;
        }
    }
    // A final failure quarantines the device. Never issue another explicit STOP
    // for that failed session during shutdown (close/release remains driver-owned).
    d->session=false;
    pthread_mutex_lock(&s->mutex);
    s->stop_phase=STOP_DONE; s->stop_errno=rc<0?-rc:0;
    s->active=false; s->busy=false;
    if (rc) s->unusable=true;
    pthread_mutex_unlock(&s->mutex);
    fprintf(stderr,"STOP_DONE generation=%llu errno=%d\n",(unsigned long long)gen,rc<0?-rc:0);
    post_result(s,RES_STOP,rc<0?-rc:0,-1,gen);
    return rc;
}
static void *device_worker(void *opaque) {
    WorkerArgs *args=opaque; ServerShared *s=args->shared;
    Device d; int filling=-1; bool reported=false;
    uint64_t gen=0; uint32_t sequence=0;
    int rc=device_open(&d,args->options);
    if (!rc) rc=device_stop_retry(&d); // Initial STOP has no verdict read.
    pthread_mutex_lock(&s->mutex);
    s->startup_done=true; s->startup_errno=rc<0?-rc:0;
    if (rc) s->unusable=true;
    pthread_mutex_unlock(&s->mutex); event_notify(s->result_eventfd);
    if (rc) goto finish;
    for (;;) {
        Command command; bool have_command=false, stopping=false, shutdown=false;
        pthread_mutex_lock(&s->mutex);
        shutdown=s->shutdown;
        if (s->stop_phase==STOP_REQUESTED) { s->stop_phase=STOP_PROGRESS; stopping=true; gen=s->generation; }
        else if (shutdown) {
            if (d.session || s->cmd_count || s->busy) { s->stop_phase=STOP_PROGRESS; stopping=true; gen=s->generation; }
        } else if (command_pop_locked(s,&command)) { s->busy=true; have_command=true; }
        pthread_mutex_unlock(&s->mutex);
        if (stopping) { worker_stop(s,&d,&filling,&reported,gen); continue; }
        if (shutdown) break;
        if (have_command) {
            gen=command.generation;
            fprintf(stderr,"CONTROL_BEGIN type=%u generation=%llu\n",command.wire.type,(unsigned long long)gen);
            if (command.wire.type==MSG_CONFIG)
                rc=device_config(&d,command.wire.sample_rate_hz,command.wire.channel_mask);
            else {
                rc=device_start(&d);
                if (!rc) {
                    reported=false; sequence=args->options->mock?args->options->mock_sequence_start:0;
                    pthread_mutex_lock(&s->mutex); s->active=true; pthread_mutex_unlock(&s->mutex);
                } else if (rc==-EIO) {
                    // Failed START is never a public session: cleanup STOP, no verdict read.
                    int stop_rc=worker_stop(s,&d,&filling,&reported,gen);
                    if (stop_rc) rc=stop_rc;
                    post_result(s,RES_START,-rc,-1,gen);
                    // The STOP context matters for the final START failure code.
                    // Network maps a failed cleanup using the stored final STOP errno.
                    continue;
                }
            }
            pthread_mutex_lock(&s->mutex);
            s->busy=false;
            if (rc==-ENODEV) { s->unusable=true; d.removed=true; }
            pthread_mutex_unlock(&s->mutex);
            post_result(s,command.wire.type==MSG_CONFIG?RES_CONFIG:RES_START,rc<0?-rc:0,-1,gen);
            continue;
        }
        if (d.running && filling<0) {
            pthread_mutex_lock(&s->mutex);
            if (s->stop_phase==STOP_NONE) filling=buffer_take_locked(s);
            bool gate=s->stop_phase!=STOP_NONE;
            pthread_mutex_unlock(&s->mutex);
            if (gate) continue;
            if (filling<0) { report_error(s,&d,&reported,EOVERFLOW,gen); continue; }
        }
        struct pollfd fds[2]={{s->command_eventfd,POLLIN,0},{d.running?d.fd:-1,POLLIN,0}};
        int ready=poll(fds,2,device_has_pending(&d)?0:-1);
        if (ready<0) { if (errno==EINTR) continue; report_error(s,&d,&reported,errno,gen); continue; }
        if (fds[0].revents) { event_drain(s->command_eventfd); continue; }
        pthread_mutex_lock(&s->mutex);
        bool gate=s->stop_phase!=STOP_NONE || s->shutdown;
        pthread_mutex_unlock(&s->mutex);
        if (gate || !d.running) continue;
        if (fds[1].revents&(POLLNVAL|POLLERR|POLLHUP)) {
            uint8_t dummy; ssize_t error_read=device_read(&d,&dummy,1);
            int e=error_read<0 ? (int)-error_read : EIO;
            if (e==EAGAIN || e==EINTR || e==EPIPE) e=EIO;
            report_error(s,&d,&reported,e,gen); continue;
        }
        if (!(fds[1].revents&POLLIN) && !device_has_pending(&d)) continue;
        rc=capture_read_frame(&d,&s->buffers[filling]);
        if (rc<0) { report_error(s,&d,&reported,rc==-EPIPE?EIO:-rc,gen); continue; }
        if (rc==1) {
            bool posted=false;
            pthread_mutex_lock(&s->mutex);
            if (s->stop_phase==STOP_NONE && !s->shutdown) {
                FrameBuffer *frame=&s->buffers[filling];
                frame->sequence=sequence; frame->generation=gen;
                posted=result_push_locked(s,(Result){RES_DATA,0,filling,gen});
                if (posted) { frame->state=BUF_QUEUED; ++sequence; ++s->frames_ready; filling=-1; }
            }
            bool gate_now=s->stop_phase!=STOP_NONE || s->shutdown;
            pthread_mutex_unlock(&s->mutex);
            if (posted) event_notify(s->result_eventfd);
            else if (!gate_now) report_error(s,&d,&reported,EOVERFLOW,gen);
        }
    }
finish:
    if (filling>=0) {
        pthread_mutex_lock(&s->mutex); buffer_release_locked(s,filling); pthread_mutex_unlock(&s->mutex);
    }
    device_close(&d);
    pthread_mutex_lock(&s->mutex); s->worker_exited=true; pthread_mutex_unlock(&s->mutex);
    event_notify(s->result_eventfd); return NULL;
}

enum NetState { NET_IDLE, NET_CONFIG, NET_START, NET_RUNNING, NET_STOPPING, NET_ERROR };
typedef struct { uint32_t type; int32_t result; bool completes_command; } ControlReply;
typedef struct {
    int fd;
    enum NetState state;
    bool configured, stop_owed, stop_queued, stop_sent, error_queued, stop_done_seen;
    uint32_t outstanding;
    uint64_t generation;
    ProtocolRx rx;
    Sender sender;
    ControlReply controls[8]; unsigned ctrl_head, ctrl_count;
    int data[BUFFER_COUNT]; unsigned data_count;
} Network;
static bool reply(Network *n, uint32_t type, int32_t result) {
    if (n->ctrl_count==8) return false;
    n->controls[(n->ctrl_head+n->ctrl_count)%8]=(ControlReply){type,result,false}; ++n->ctrl_count; return true;
}
static bool final_reply(Network *n, uint32_t type, int32_t result) {
    if (!reply(n,type,result)) return false;
    n->controls[(n->ctrl_head+n->ctrl_count-1)%8].completes_command=true;
    return true;
}
static void release_buffer(ServerShared *s, int id) {
    pthread_mutex_lock(&s->mutex); buffer_release_locked(s,id); pthread_mutex_unlock(&s->mutex);
}
static void purge_unsent(Network *n, ServerShared *s) {
    pthread_mutex_lock(&s->mutex);
    discard_data_locked(s);
    for (unsigned i=0;i<n->data_count;++i) buffer_release_locked(s,n->data[i]);
    n->data_count=0;
    if (n->sender.active && n->sender.type==MSG_DATA && !sender_started(&n->sender)) {
        buffer_release_locked(s,n->sender.buffer_id); sender_reset(&n->sender);
    }
    pthread_mutex_unlock(&s->mutex);
}
static void detach_client(Network *n, ServerShared *s) {
    if (n->fd>=0) { close(n->fd); n->fd=-1; fprintf(stderr,"CLIENT_DISCONNECTED\n"); }
    if (n->sender.active && n->sender.type==MSG_DATA) release_buffer(s,n->sender.buffer_id);
    sender_reset(&n->sender); purge_unsent(n,s);
    n->ctrl_count=0; n->ctrl_head=0; n->outstanding=0;
    n->configured=n->stop_owed=n->stop_queued=false; n->state=NET_IDLE;
    pthread_mutex_lock(&s->mutex);
    bool cleanup=s->active || s->busy || s->cmd_count;
    pthread_mutex_unlock(&s->mutex);
    if (cleanup) request_stop(s);
}
static bool handle_command(Network *n, ServerShared *s, const WireCommand *wire, uint64_t *next_gen) {
    if (wire->type==MSG_STOP) {
        if (n->state==NET_IDLE || n->state==NET_ERROR) return reply(n,MSG_STOP_ACK,-2);
        if (n->stop_owed || n->stop_queued || n->stop_sent) return true; // Coalesce duplicates.
        n->stop_owed=true; n->state=NET_STOPPING; n->configured=false;
        request_stop(s); purge_unsent(n,s); return true;
    }
    pthread_mutex_lock(&s->mutex); bool unavailable=s->unusable; pthread_mutex_unlock(&s->mutex);
    if (unavailable || n->state!=NET_IDLE || n->outstanding ||
        (wire->type==MSG_START && !n->configured)) return reply(n,wire->type+0x10,-2);
    pthread_mutex_lock(&s->mutex);
    if (wire->type==MSG_CONFIG) {
        n->generation=++*next_gen; s->generation=n->generation;
        s->stop_phase=STOP_NONE; s->stop_errno=0;
        n->stop_owed=n->stop_queued=n->stop_sent=n->error_queued=n->stop_done_seen=false;
    }
    bool ok=command_push_locked(s,(Command){*wire,n->generation});
    pthread_mutex_unlock(&s->mutex);
    if (!ok) return reply(n,wire->type+0x10,-2);
    n->outstanding=wire->type;
    n->state=wire->type==MSG_CONFIG?NET_CONFIG:NET_START;
    if (wire->type==MSG_CONFIG) n->configured=false;
    event_notify(s->command_eventfd); return true;
}
static bool receive_commands(Network *n, ServerShared *s, uint64_t *next_gen) {
    uint8_t bytes[1024];
    // Bound each iteration so a command flood cannot starve STOP/results/send.
    ssize_t size=recv(n->fd,bytes,sizeof(bytes),0);
    if (size==0) return false;
    if (size<0) return errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR;
    for (ssize_t i=0;i<size;++i) {
        WireCommand cmd; int rc=protocol_rx_byte(&n->rx,bytes[i],&cmd);
        if (rc<0) { fprintf(stderr,"PROTOCOL_ERROR invalid type/length/sequence\n"); return false; }
        if (rc==1 && !handle_command(n,s,&cmd,next_gen)) return false;
    }
    return true;
}
static bool consume_results(Network *n, ServerShared *s) {
    for (;;) {
        Result r;
        pthread_mutex_lock(&s->mutex); bool have=result_pop_locked(s,&r); pthread_mutex_unlock(&s->mutex);
        if (!have) break;
        if (r.type==RES_DATA) {
            pthread_mutex_lock(&s->mutex);
            bool use=n->fd>=0 && r.generation==n->generation && s->stop_phase==STOP_NONE;
            if (use && n->data_count<BUFFER_COUNT) n->data[n->data_count++]=r.buffer_id;
            else buffer_release_locked(s,r.buffer_id);
            pthread_mutex_unlock(&s->mutex);
            continue;
        }
        if (n->fd<0 || r.generation!=n->generation) continue;
        if (r.type==RES_ERROR) {
            n->state=NET_STOPPING; n->configured=false;
            if (!n->error_queued) {
                n->error_queued=true;
                if (!reply(n,MSG_ERROR,protocol_error(0,r.error_no))) return false;
            }
        } else if (r.type==RES_CONFIG || r.type==RES_START) {
            uint32_t type=r.type==RES_CONFIG?MSG_CONFIG_ACK:MSG_START_ACK;
            int32_t result=protocol_error(type-0x10,r.error_no);
            if (r.type==RES_START && r.error_no) {
                pthread_mutex_lock(&s->mutex);
                if (s->stop_phase==STOP_DONE && s->stop_errno)
                    result=protocol_error(MSG_STOP,s->stop_errno);
                pthread_mutex_unlock(&s->mutex);
            }
            if (!final_reply(n,type,result)) return false;
        } else if (r.type==RES_STOP) n->stop_done_seen=true;
    }
    return true;
}
static void sent_reply(Network *n, ServerShared *s, uint32_t type, int32_t result) {
    pthread_mutex_lock(&s->mutex); bool unavailable=s->unusable; pthread_mutex_unlock(&s->mutex);
    if (type==MSG_CONFIG_ACK && n->outstanding==MSG_CONFIG) {
        n->outstanding=0;
        if (n->state!=NET_STOPPING) {
            n->configured=result==0; n->state=unavailable?NET_ERROR:NET_IDLE;
        }
    } else if (type==MSG_START_ACK && n->outstanding==MSG_START) {
        n->outstanding=0;
        if (n->state!=NET_STOPPING) {
            n->state=result==0?NET_RUNNING:(unavailable?NET_ERROR:NET_IDLE);
            if (result) n->configured=false;
        }
    } else if (type==MSG_STOP_ACK && n->stop_queued) {
        n->stop_owed=false; n->stop_queued=false; n->stop_sent=true; n->configured=false;
        n->state=result==0?NET_IDLE:NET_ERROR;
    }
}
static bool service_sender(Network *n, ServerShared *s) {
    pthread_mutex_lock(&s->mutex);
    enum StopPhase phase=s->stop_phase; int final_error=s->stop_errno;
    pthread_mutex_unlock(&s->mutex);
    if (phase!=STOP_NONE) purge_unsent(n,s);
    if (phase==STOP_DONE && n->stop_done_seen && n->stop_owed && !n->stop_queued && !n->outstanding &&
        !(n->sender.active && n->sender.type==MSG_DATA)) {
        if (!final_reply(n,MSG_STOP_ACK,protocol_error(MSG_STOP,final_error))) return false;
        n->stop_queued=true;
    }
    if (!n->sender.active) {
        if (n->ctrl_count) {
            ControlReply r=n->controls[n->ctrl_head]; n->ctrl_head=(n->ctrl_head+1)%8; --n->ctrl_count;
            sender_begin_result(&n->sender,r.type,r.result);
            n->sender.completes_command=r.completes_command;
        } else if (n->data_count && n->state==NET_RUNNING) {
            pthread_mutex_lock(&s->mutex);
            if (s->stop_phase==STOP_NONE) {
                int id=n->data[0]; memmove(n->data,n->data+1,(--n->data_count)*sizeof(int));
                FrameBuffer *f=&s->buffers[id]; f->state=BUF_SENDING;
                sender_begin_data(&n->sender,f->data,f->sequence,id);
            }
            pthread_mutex_unlock(&s->mutex);
        }
    }
    if (!n->sender.active) return true;
    if (monotonic_ms()-n->sender.last_progress_ms>=3000) {
        fprintf(stderr,"SEND_TIMEOUT no progress for 3 seconds\n"); return false;
    }
    int rc=sender_flush(&n->sender,n->fd,256*1024);
    if (rc<0) return false;
    if (rc==1) {
        if (n->sender.type==MSG_DATA) {
            pthread_mutex_lock(&s->mutex);
            ++s->frames_sent; buffer_release_locked(s,n->sender.buffer_id);
            pthread_mutex_unlock(&s->mutex);
        }
        else if (n->sender.completes_command) sent_reply(n,s,n->sender.type,n->sender.result);
        sender_reset(&n->sender);
    }
    return true;
}
static int make_listener(const ServerOptions *options) {
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if (fd<0) return -errno;
    int one=1; setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
    struct sockaddr_in address={.sin_family=AF_INET,.sin_port=htons(options->port)};
    if (inet_pton(AF_INET,options->bind_address,&address.sin_addr)!=1) { close(fd); return -EINVAL; }
    if (bind(fd,(struct sockaddr *)&address,sizeof(address))<0 || listen(fd,8)<0) {
        int e=errno; close(fd); return -e;
    }
    return fd;
}
static void accept_client(int listener, Network *n, ServerShared *s, const ServerOptions *options) {
    for (int budget=0;budget<4;++budget) {
        int fd=accept4(listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
        if (fd<0) break;
        pthread_mutex_lock(&s->mutex);
        bool ready=!s->unusable && !s->active && !s->busy && !s->cmd_count && !s->res_count &&
            s->stop_phase!=STOP_REQUESTED && s->stop_phase!=STOP_PROGRESS;
        for (int i=0;i<BUFFER_COUNT;++i) if (s->buffers[i].state!=BUF_FREE) ready=false;
        pthread_mutex_unlock(&s->mutex);
        if (n->fd>=0 || !ready) { close(fd); continue; }
        memset(n,0,sizeof(*n)); n->fd=fd; n->state=NET_IDLE;
        protocol_rx_init(&n->rx); sender_reset(&n->sender);
        int one=1; setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
        if (options->send_buffer) setsockopt(fd,SOL_SOCKET,SO_SNDBUF,&options->send_buffer,sizeof(int));
        fprintf(stderr,"CLIENT_CONNECTED\n");
    }
}
int server_run(const ServerOptions *options) {
    ServerShared shared; int rc=shared_init(&shared); if (rc) return rc;
    sigset_t mask, previous_mask; sigemptyset(&mask); sigaddset(&mask,SIGINT); sigaddset(&mask,SIGTERM);
    int signal_error=pthread_sigmask(SIG_BLOCK,&mask,&previous_mask);
    if (signal_error) { shared_destroy(&shared); return -signal_error; }
    int signals=signalfd(-1,&mask,SFD_NONBLOCK|SFD_CLOEXEC);
    if (signals<0) { rc=-errno; pthread_sigmask(SIG_SETMASK,&previous_mask,NULL); shared_destroy(&shared); return rc; }
    WorkerArgs args={&shared,options}; pthread_t worker;
    int e=pthread_create(&worker,NULL,device_worker,&args);
    if (e) { close(signals); pthread_sigmask(SIG_SETMASK,&previous_mask,NULL); shared_destroy(&shared); return -e; }
    for (;;) {
        pthread_mutex_lock(&shared.mutex); bool ready=shared.startup_done; pthread_mutex_unlock(&shared.mutex);
        if (ready) break;
        struct pollfd p={shared.result_eventfd,POLLIN,0}; poll(&p,1,100);
        if (p.revents) event_drain(shared.result_eventfd);
    }
    rc=shared.startup_errno ? -shared.startup_errno : 0;
    int listener=rc? -1 : make_listener(options);
    if (listener<0 && !rc) rc=listener;
    bool shutting_down=rc!=0;
    Network net={.fd=-1}; sender_reset(&net.sender);
    uint64_t next_gen=0;
    if (!rc) {
        struct sockaddr_in address; socklen_t length=sizeof(address);
        getsockname(listener,(struct sockaddr *)&address,&length);
        printf("LISTEN %s %u %s\n",options->bind_address,ntohs(address.sin_port),options->mock?"mock":"device");
        fflush(stdout);
    } else fprintf(stderr,"Startup failed before listen: %s\n",strerror(-rc));
    for (;;) {
        pthread_mutex_lock(&shared.mutex);
        bool exited=shared.worker_exited, fatal_shutdown=shared.shutdown;
        pthread_mutex_unlock(&shared.mutex);
        if (fatal_shutdown) shutting_down=true;
        if (shutting_down) {
            if (listener>=0) { close(listener); listener=-1; }
            if (net.fd>=0) detach_client(&net,&shared);
            pthread_mutex_lock(&shared.mutex); shared.shutdown=true; pthread_mutex_unlock(&shared.mutex);
            event_notify(shared.command_eventfd);
            if (exited) break;
        }
        short tx_events=(net.sender.active || net.ctrl_count || net.data_count)?POLLOUT:0;
        struct pollfd fds[4]={{listener,POLLIN,0},{shared.result_eventfd,POLLIN,0},
            {net.fd,(short)(POLLIN|POLLRDHUP|tx_events),0},{signals,POLLIN,0}};
        int result=poll(fds,4,100);
        if (result<0) { if (errno==EINTR) continue; rc=-errno; shutting_down=true; continue; }
        if (fds[3].revents) {
            struct signalfd_siginfo signal_info;
            while (read(signals,&signal_info,sizeof(signal_info))>0) {}
            shutting_down=true; continue;
        }
        if (fds[2].revents&(POLLERR|POLLHUP|POLLRDHUP|POLLNVAL)) detach_client(&net,&shared);
        else if (net.fd>=0 && (fds[2].revents&POLLIN) && !receive_commands(&net,&shared,&next_gen))
            detach_client(&net,&shared);
        if (fds[1].revents) event_drain(shared.result_eventfd);
        if (!consume_results(&net,&shared)) detach_client(&net,&shared);
        if (net.fd>=0 && !service_sender(&net,&shared)) detach_client(&net,&shared);
        if (!shutting_down && fds[0].revents) accept_client(listener,&net,&shared,options);
    }
    pthread_join(worker,NULL);
    fprintf(stderr,"DATA_SUMMARY frames_ready=%llu frames_sent=%llu\n",
        (unsigned long long)shared.frames_ready,(unsigned long long)shared.frames_sent);
    if (listener>=0) close(listener);
    close(signals); pthread_sigmask(SIG_SETMASK,&previous_mask,NULL);
    shared_destroy(&shared); return rc;
}
