/* SPDX-License-Identifier: GPL-2.0 */
/* logiccap 내부 헤더: 구조체·레지스터·상수 */
#ifndef LOGICCAP_H
#define LOGICCAP_H

#include <linux/types.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/dmaengine.h>
#include <linux/irqreturn.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/wait.h>

#include "logiccap_uapi.h"

#define LC_DRV_NAME		"logiccap"
#define LC_MISC_NAME		"logiccap0"

/* FPGA logiccap_ip 레지스터 */
#define LC_REG_IP_ID		0x000	/* 0x4C4B4C41 "LKLA" */
#define LC_REG_CONTROL		0x014	/* bit0 START, bit1 STOP */
#define LC_REG_SAMPLE_DIV	0x018
#define LC_REG_CHANNEL_MASK	0x01C
#define LC_REG_SRC_SEL		0x020	/* 0 din, 1 counter8 */
#define LC_REG_STATE		0x024	/* [2:0] 상태, 상위 비트는 뱅크 정보 */
#define LC_REG_ERR_FLAGS	0x028	/* W1C */
#define LC_REG_IRQ_STATUS	0x02C	/* W1C */
#define LC_REG_IRQ_ENABLE	0x030
#define LC_REG_CHUNKS_SENT	0x034

#define LC_IP_ID_VAL		0x4C4B4C41u
#define LC_CTRL_START		BIT(0)
#define LC_CTRL_STOP		BIT(1)
#define LC_STATE_MASK		0x7u
#define LC_FPGA_IDLE		0u
#define LC_ERR_OVERRUN		BIT(0)
#define LC_ERR_BAD_CONFIG	BIT(1)
#define LC_ERR_BAD_COMMAND	BIT(2)
#define LC_ERR_ALL		0x7u
#define LC_IRQ_ERR		BIT(0)

#define LC_FPGA_IDLE_MS		10

/* AXI DMA S2MM 레지스터. 정지할 때 RS 끄기·소프트 리셋만 쓰고 나머지는 읽기만 함 */
#define LC_S2MM_DMACR		0x30
#define LC_S2MM_DMASR		0x34
#define LC_S2MM_CURDESC		0x38
#define LC_S2MM_TAILDESC	0x40
#define LC_DMACR_RS		BIT(0)
#define LC_DMACR_RESET		BIT(2)
#define LC_DMA_HALT_US		10000	/* 1블록(10MHz 6.5 ms, 100MHz 0.65 ms)보다 길게 */
#define LC_DMA_DRAIN_US		20000	/* 제출한 2블록(10MHz 13 ms)이 끝날 때까지 */
#define LC_DMASR_HALTED		BIT(0)
#define LC_DMASR_ERR_MASK	(BIT(4) | BIT(5) | BIT(6) | BIT(8) | BIT(9) | BIT(10))

#define LC_BLK_BYTES		(64u * 1024u)
#define LC_FRAME_BYTES		LA_FRAME_BYTES
#define LC_BLKS_PER_FRAME	(LC_FRAME_BYTES / LC_BLK_BYTES)
#define LC_NSLOTS_MIN		2
#define LC_NSLOTS_MAX		8

/* DMA 정지 확인 비트 */
#define LC_DMA_WRITES_STOPPED	BIT(0)	/* Halted 확인 */
#define LC_DMA_CB_STOPPED	BIT(1)	/* 콜백 종료 확인 */
#define LC_DMA_RESET_DONE	BIT(2)	/* 리셋 완료 확인 */
#define LC_DMA_ALL		(LC_DMA_WRITES_STOPPED | LC_DMA_CB_STOPPED | LC_DMA_RESET_DONE)

enum lc_state { LC_IDLE, LC_RUNNING, LC_STOPPING, LC_ERROR };

enum lc_slot_state {
	LC_SLOT_FREE,
	LC_SLOT_FILLING,
	LC_SLOT_COMPLETE,	/* 다 찼지만 아직 공개 안 함 */
	LC_SLOT_READY,
	LC_SLOT_READING,
};

enum lc_stop_origin {
	LC_ORIGIN_NONE,
	LC_ORIGIN_SESSION,
	LC_ORIGIN_START,
};

enum lc_cause { LC_CAUSE_DMA, LC_CAUSE_OVERRUN, LC_CAUSE_FPGA };

struct logiccap_dev;

struct lc_slot {
	void			*cpu;
	dma_addr_t		dma;
	enum lc_slot_state	state;
	u32			blocks_done;
	u64			seq;
};

/* DMA 콜백 인자: 제출할 때 정한 슬롯·블록 */
struct lc_req {
	struct logiccap_dev	*lc;
	u16			slot;
	u16			blk;
};

struct lc_stop_diag {
	s64	prehalt_us;	/* terminate 전 정지 대기 */
	bool	soft_reset;	/* 정지가 안 돼 소프트 리셋함 */
	s64	terminate_us;
	u32	dmacr_first;
	u32	dmasr_first;
	s64	halted_us;
	int	ret;
};

struct logiccap_dev {
	struct device		*dev;
	void __iomem		*regs;
	void __iomem		*dma_regs;
	int			err_irq;
	struct dma_chan		*rx_chan;
	struct device		*dma_dev;
	struct miscdevice	misc;

	struct mutex		ctrl_lock;	/* release, ioctl, remove */
	struct mutex		read_lock;
	spinlock_t		lock;		/* 아래 필드 전부 */
	wait_queue_head_t	wq;

	enum lc_state		state;
	bool			opened, configured, stopped_once, stop_failed;
	int			err;
	struct la_config	cfg;

	bool			starting;
	int			start_err;
	bool			dma_active;
	bool			dma_broken;
	enum lc_stop_origin	stop_origin;
	bool			irq_masked;
	struct timer_list	fault_timer;
	bool			removing;
	bool			session_ref;
	struct kref		ref;

	u32			session_gen;
	u32			start_attempt;
	bool			result_set;
	int			result;
	u32			waiters;

	struct lc_slot		*slots;
	struct lc_req		*reqs;
	u32			nslots;
	u32			fill_idx;
	u32			fill_blk;
	u32			read_idx;
	u32			read_off;
	u32			inflight;
	u64			fill_seq;

	u64			dma_done, frames_ready, frames_read;
	u64			dma_errors, overruns, err_irqs;
	u64			stop_timeouts;
	u32			last_fpga_err;
	u32			discarded_complete;
};

extern unsigned int lc_param_nslots;
extern unsigned int lc_param_fault_poll_ms;
extern unsigned int lc_param_test_src;
extern unsigned int lc_param_test_div;
extern bool lc_param_stop_debug;

/* logiccap_main.c */
void lc_dev_release(struct kref *ref);
void lc_put_session_ref(struct logiccap_dev *lc);

/* logiccap_fops.c */
extern const struct file_operations lc_fops;
int lc_do_stop(struct logiccap_dev *lc);
void lc_enter_error(struct logiccap_dev *lc, int e, enum lc_cause cause);

/* logiccap_buf.c: lock을 잡고 호출 */
void lc_buf_reset(struct logiccap_dev *lc);
int lc_buf_next_fill(struct logiccap_dev *lc, u32 *slot, u32 *blk);
void lc_buf_publish_complete(struct logiccap_dev *lc);
bool lc_buf_readable(struct logiccap_dev *lc);

/* logiccap_dma.c */
int lc_dma_submit_one(struct logiccap_dev *lc);
bool lc_dma_hw_fault(struct logiccap_dev *lc);
u32 lc_dma_stop(struct logiccap_dev *lc, struct lc_stop_diag *diag);
int lc_dma_rechan(struct logiccap_dev *lc);
void lc_fault_timer(struct timer_list *t);

/* logiccap_hw.c */
int lc_hw_prepare_errdet(struct logiccap_dev *lc);
int lc_hw_config(struct logiccap_dev *lc, const struct la_config *cfg);
void lc_hw_start(struct logiccap_dev *lc);
void lc_hw_stop(struct logiccap_dev *lc);
int lc_hw_wait_idle(struct logiccap_dev *lc, unsigned int ms);
irqreturn_t lc_err_irq(int irq, void *data);

static inline void lc_wake(struct logiccap_dev *lc)
{
	wake_up_all(&lc->wq);
}

static inline u32 lc_sat32(u64 v)
{
	return v > U32_MAX ? U32_MAX : (u32)v;
}

#endif /* LOGICCAP_H */
