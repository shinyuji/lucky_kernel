#include "device.h"
#include "protocol.h"
#include "include/logiccap_uapi.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
/* Check the driver ABI in every production build. */
_Static_assert(FRAME_BYTES==LA_FRAME_BYTES,"Server/driver frame size mismatch");
_Static_assert(LA_SAMPLE_HZ==10000000U && LA_CHANNEL_MASK_ALL==0xffU && LA_CAPTURE_KIB==1024U,
    "Supported capture contract mismatch");
_Static_assert(sizeof(struct la_config)==12,"UAPI config ABI");
_Static_assert(offsetof(struct la_config,sample_rate_hz)==4,"UAPI config field offset");
_Static_assert(sizeof(struct la_status)==56,"UAPI status ABI");
_Static_assert(LA_IOC_CONFIG==0x400c4c01,"CONFIG ioctl ABI");
_Static_assert(LA_IOC_START==0x4c02 && LA_IOC_STOP==0x4c03,"START/STOP ioctl ABI");
_Static_assert(LA_IOC_GET_STATUS==0x80384c04,"STATUS ioctl ABI");
int device_open(Device *d, const ServerOptions *options) {
    memset(d,0,sizeof(*d));
    d->fd=open(options->device_path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    return d->fd<0 ? -errno : 0;
}
int device_config(Device *d, uint32_t rate, uint32_t mask) {
    if (rate!=LA_SAMPLE_HZ || mask!=LA_CHANNEL_MASK_ALL) return -EINVAL;
    struct la_config config={.channel_mask=(__u8)mask, .reserved={0,0,0},
        .sample_rate_hz=rate, .capture_size_kib=LA_CAPTURE_KIB};
    return ioctl(d->fd,LA_IOC_CONFIG,&config)<0 ? -errno : 0;
}
int device_start(Device *d) {
    if (ioctl(d->fd,LA_IOC_START)<0) {
        if (errno==ENODEV) d->removed=true;
        return -errno;
    }
    d->running=d->session=true;
    return 0;
}
int device_stop(Device *d) {
    if (d->removed) return -ENODEV;
    if (ioctl(d->fd,LA_IOC_STOP)<0) return -errno;
    d->running=false; return 0;
}
int device_stop_retry(Device *d) {
    int rc=device_stop(d);
    if (rc==-ETIMEDOUT) {
        fprintf(stderr,"STOP timeout; retrying once\n"); rc=device_stop(d);
    }
    return rc;
}
int device_read_verdict(Device *d) {
    uint8_t dummy;
    ssize_t n=read(d->fd,&dummy,1);
    return n<0 ? -errno : -EPROTO;
}
void device_latch_error(Device *d, int error_no) {
    if (error_no==ENODEV || error_no==EBADF) d->removed=true;
}
ssize_t device_read(Device *d, void *data, size_t count) {
    ssize_t n=read(d->fd,data,count);
    return n<0 ? -errno : n;
}
void device_close(Device *d) {
    if (d->fd>=0) close(d->fd);
    d->fd=-1;
}
