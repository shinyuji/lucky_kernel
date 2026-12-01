#include "capture.h"
#include <errno.h>
int capture_read_frame(Device *device, FrameBuffer *frame) {
    ssize_t n=device_read(device,frame->data+frame->used,FRAME_BYTES-frame->used);
    if (n==-EAGAIN || n==-EINTR) return 0;
    if (n<0) return (int)n;
    if (n==0 || (size_t)n>FRAME_BYTES-frame->used) return -EIO;
    frame->used+=(size_t)n;
    return frame->used==FRAME_BYTES ? 1 : 0;
}
