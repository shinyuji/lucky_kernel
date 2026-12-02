#ifndef LOGICCAP_UAPI_H
#define LOGICCAP_UAPI_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define LA_DEVICE_PATH      "/dev/logiccap0"

#define LA_FRAME_BYTES      (1024U * 1024U)   /* DDR 프레임 1MiB 고정 */
#define LA_READ_BYTES       LA_FRAME_BYTES    /* 권장 read() 크기. 다른 값도 허용 */
#define LA_SAMPLE_HZ        10000000U         /* 10MHz (기본) */
#define LA_SAMPLE_HZ_100M   100000000U        /* 100MHz */
#define LA_CAPTURE_KIB      1024U             /* CONFIG 캡처 크기(KiB) */
#define LA_CHANNEL_MASK_ALL 0xFFU             /* CH0~CH7 */

struct la_config {
    __u8  channel_mask;      /* 0xFF만 허용 */
    __u8  reserved[3];       /* 모두 0 */
    __u32 sample_rate_hz;    /* LA_SAMPLE_HZ 또는 LA_SAMPLE_HZ_100M만 허용 */
    __u32 capture_size_kib;  /* 1024만 허용 */
};                           /* 12바이트 */

#define LA_IOC_MAGIC   'L'
#define LA_IOC_CONFIG  _IOW(LA_IOC_MAGIC, 1, struct la_config)
#define LA_IOC_START   _IO(LA_IOC_MAGIC, 2)
#define LA_IOC_STOP    _IO(LA_IOC_MAGIC, 3)

/* la_status.state 값 */
#define LA_STATE_IDLE      0U
#define LA_STATE_RUNNING   1U
#define LA_STATE_STOPPING  2U
#define LA_STATE_ERROR     3U

/* 상태 조회 (진단용, 어느 상태에서나 호출 가능) */
struct la_status {
    __u32 state;          /* LA_STATE_* */
    __u32 fpga_state;     /* FPGA STATE 레지스터 (0 IDLE ~ 5 ERROR) */
    __u32 fpga_err_flags; /* OVERRUN / BAD_CONFIG / BAD_COMMAND */
    __u32 chunks_sent;    /* FPGA가 보낸 64KiB 수 */
    __u64 dma_done;       /* 드라이버가 받은 64KiB 수 */
    __u64 frames_ready;   /* 공개한 1MiB 수 */
    __u64 frames_read;    /* 서버가 다 읽은 1MiB 수 */
                          /* 위 3개: 가장 최근 DMA 제출 단계에 진입한 START 시도 기준. 첫 제출 직전에 0으로 초기화 */
    __u32 overruns;       /* 아래 4개는 드라이버 로드 후 누적, UINT32_MAX에서 포화 */
    __u32 dma_errors;
    __u32 err_irqs;
    __u32 stop_timeouts;
};                        /* 56바이트 */

#define LA_IOC_GET_STATUS _IOR(LA_IOC_MAGIC, 4, struct la_status)

#endif /* LOGICCAP_UAPI_H */
