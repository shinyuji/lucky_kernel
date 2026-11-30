#include "device.h"
#include "protocol.h"
#include "include/logiccap_uapi.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
static void delay_ms(unsigned ms) {
    struct timespec t={ms/1000,(long)(ms%1000)*1000000L};
    while (nanosleep(&t,&t)<0 && errno==EINTR) {}
}
int device_open(Device *d, const ServerOptions *options) {
    memset(d,0,sizeof(*d)); d->fd=-1; d->options=options;
    if (options->mock) {
        int rc=pattern_init(&d->pattern,options->pattern); if (rc) return rc;
        d->fd=timerfd_create(CLOCK_MONOTONIC,TFD_NONBLOCK|TFD_CLOEXEC);
    } else d->fd=open(options->device_path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    return d->fd<0 ? -errno : 0;
}
int device_config(Device *d, uint32_t rate, uint32_t mask) {
    if (rate!=LA_SAMPLE_HZ || mask!=LA_CHANNEL_MASK_ALL) return -EINVAL;
    if (d->options->mock) { delay_ms(d->options->mock_control_delay_ms); return 0; }
    struct la_config config={.channel_mask=(__u8)mask, .reserved={0,0,0},
        .sample_rate_hz=rate, .capture_size_kib=LA_CAPTURE_KIB};
    return ioctl(d->fd,LA_IOC_CONFIG,&config)<0 ? -errno : 0;
}
int device_start(Device *d) {
    d->start_attempted=true; d->stop_attempts=0;
    if (d->options->mock) {
        delay_ms(d->options->mock_control_delay_ms);
        if (d->options->mock_start_error) return -d->options->mock_start_error;
        uint64_t ns=d->options->mock_interval_us ? (uint64_t)d->options->mock_interval_us*1000
                                                : (uint64_t)FRAME_BYTES*1000000000/LA_SAMPLE_HZ;
        struct itimerspec spec={0};
        spec.it_value.tv_sec=(time_t)(ns/1000000000);
        spec.it_value.tv_nsec=(long)(ns%1000000000); spec.it_interval=spec.it_value;
        if (timerfd_settime(d->fd,0,&spec,NULL)<0) return -errno;
    } else if (ioctl(d->fd,LA_IOC_START)<0) {
        if (errno==ENODEV) d->removed=true;
        return -errno;
    }
    d->running=d->session=true; d->saved_error=0; d->pending_frames=0;
    d->sample_position=0; d->frame_offset=0; d->completed_frames=0;
    return 0;
}
int device_stop(Device *d) {
    ++d->stop_calls;
    if (d->removed) return -ENODEV;
    if (!d->options->mock) {
        if (ioctl(d->fd,LA_IOC_STOP)<0) return -errno;
        d->running=false; return 0;
    }
    struct itimerspec spec={0};
    if (timerfd_settime(d->fd,0,&spec,NULL)<0) return -errno;
    d->running=false; d->pending_frames=0; d->frame_offset=0;
    if (!d->start_attempted) return 0; // Initial STOP never consumes test fault injections.
    delay_ms(d->options->mock_stop_delay_ms);
    ++d->stop_attempts;
    int mode=d->options->mock_stop_mode;
    if (mode==3) return -EIO;
    if (mode==2 || (mode==1 && d->stop_attempts==1)) return -ETIMEDOUT;
    return 0;
}
int device_stop_retry(Device *d) {
    int rc=device_stop(d);
    if (rc==-ETIMEDOUT) {
        fprintf(stderr,"STOP timeout; retrying once\n"); rc=device_stop(d);
    }
    return rc;
}
int device_read_verdict(Device *d) {
    ++d->verdict_calls;
    if (d->options->mock) return -(d->saved_error ? d->saved_error : EPIPE);
    uint8_t dummy;
    ssize_t n=read(d->fd,&dummy,1);
    return n<0 ? -errno : -EPROTO;
}
bool device_has_pending(const Device *d) { return d->options->mock && d->pending_frames>0; }
void device_latch_error(Device *d, int error_no) {
    if (error_no==ENODEV || error_no==EBADF) d->removed=true;
    if (!d->saved_error) d->saved_error=error_no;
}
ssize_t device_read(Device *d, void *data, size_t count) {
    if (!d->options->mock) { ssize_t n=read(d->fd,data,count); return n<0 ? -errno : n; }
    if (d->saved_error) return -d->saved_error;
    if (!d->running) return -EPIPE;
    uint64_t expirations;
    ssize_t n=read(d->fd,&expirations,sizeof(expirations));
    if (n==(ssize_t)sizeof(expirations)) {
        d->pending_frames+=expirations;
        // Match the driver's two-frame backlog rather than silently skipping time.
        if (d->pending_frames>2) { device_latch_error(d,EOVERFLOW); return -EOVERFLOW; }
    } else if (n<0 && errno!=EAGAIN && errno!=EINTR) return -errno;
    if (!d->pending_frames) return -EAGAIN;
    if (d->options->mock_error_after>=0 &&
        d->completed_frames>=(uint64_t)d->options->mock_error_after) {
        device_latch_error(d,d->options->mock_error); return -d->saved_error;
    }
    size_t left=FRAME_BYTES-d->frame_offset;
    if (count>left) count=left;
    if (count>d->options->mock_chunk) count=d->options->mock_chunk;
    pattern_fill(&d->pattern,d->sample_position,data,count);
    d->sample_position+=count; d->frame_offset+=count;
    if (d->frame_offset==FRAME_BYTES) {
        d->frame_offset=0; --d->pending_frames; ++d->completed_frames;
    }
    return (ssize_t)count;
}
void device_close(Device *d) {
    fprintf(stderr,"DEVICE_SUMMARY stop_calls=%lu verdict_calls=%lu\n",d->stop_calls,d->verdict_calls);
    if (d->fd>=0) close(d->fd);
    d->fd=-1;
}
