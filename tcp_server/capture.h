#ifndef LK_CAPTURE_H
#define LK_CAPTURE_H
#include "device.h"
#include "queues.h"
/* One nonblocking read. 1=frame complete, 0=partial/wait, negative errno=failure. */
int capture_read_frame(Device *device, FrameBuffer *frame);
#endif
