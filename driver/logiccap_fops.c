// SPDX-License-Identifier: GPL-2.0
/*
 * open/release/ioctl/read/poll와 상태 전이
 * 잠금 순서: ctrl_lock -> read_lock -> lock
 */
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/poll.h>
#include <linux/sched/signal.h>
#include <linux/uaccess.h>

#include "logiccap.h"

/* 오류 발생. lock을 잡고 호출. 수집 중이면 ERROR로, START 중이면 start_err만 기록 */
void lc_enter_error(struct logiccap_dev *lc, int e, enum lc_cause cause)
{
	if (cause == LC_CAUSE_DMA)
		lc->dma_errors++;
	else if (cause == LC_CAUSE_OVERRUN)
		lc->overruns++;

	if (lc->starting) {
		if (!lc->start_err)
			lc->start_err = e;
		lc->dma_active = false;
		return;
	}
	if (lc->state == LC_RUNNING) {
		lc->state = LC_ERROR;
		lc->err = e;
		lc->dma_active = false;
		lc_wake(lc);
	}
}

static void lc_stop_log(struct logiccap_dev *lc, const char *what,
			const struct lc_stop_diag *d, u32 bits, int idle, int ret)
{
	unsigned long flags;
	u32 i;

	if (!lc_param_stop_debug)
		return;

	dev_info(lc->dev,
		 "%s: gen=%u attempt=%u ret=%d bits=0x%x prehalt=%lldus reset=%d term=%lldus dmacr=0x%08x dmasr=0x%08x halted=%lldus fpga_idle=%d\n",
		 what, lc->session_gen, lc->start_attempt, ret, bits,
		 d->prehalt_us, d->soft_reset, d->terminate_us, d->dmacr_first, d->dmasr_first, d->halted_us, idle);

	spin_lock_irqsave(&lc->lock, flags);
	dev_info(lc->dev, "%s: dma_done=%llu frames_ready=%llu frames_read=%llu discarded_complete=%u\n",
		 what, lc->dma_done, lc->frames_ready, lc->frames_read,
		 lc->discarded_complete);
	for (i = 0; i < lc->nslots; i++)
		dev_info(lc->dev, "%s: slot%u state=%d blocks=%u\n", what, i,
			 lc->slots[i].state, lc->slots[i].blocks_done);
	spin_unlock_irqrestore(&lc->lock, flags);
}

/*
 * DMA 정지 직전 상태 기록 (stop_debug). 정지가 커널 안에서 멈춰도
 * 멈추기 전 DMA·FPGA 상태가 남도록 lc_dma_stop 앞에서 찍음
 */
static void lc_stop_pre_log(struct logiccap_dev *lc, const char *what)
{
	unsigned long flags;
	u64 done;
	u32 inflight;
	int state, err;

	if (!lc_param_stop_debug)
		return;

	spin_lock_irqsave(&lc->lock, flags);
	state = lc->state;
	err = lc->err;
	inflight = lc->inflight;
	done = lc->dma_done;
	spin_unlock_irqrestore(&lc->lock, flags);

	dev_info(lc->dev,
		 "%s pre: gen=%u state=%d err=%d inflight=%u dma_done=%llu | dmacr=0x%08x dmasr=0x%08x cur=0x%08x tail=0x%08x | fpga state=0x%08x err=0x%08x chunks=%u\n",
		 what, lc->session_gen, state, err, inflight, done,
		 readl(lc->dma_regs + LC_S2MM_DMACR), readl(lc->dma_regs + LC_S2MM_DMASR),
		 readl(lc->dma_regs + LC_S2MM_CURDESC), readl(lc->dma_regs + LC_S2MM_TAILDESC),
		 readl(lc->regs + LC_REG_STATE), readl(lc->regs + LC_REG_ERR_FLAGS),
		 readl(lc->regs + LC_REG_CHUNKS_SENT));
}

/* ------------------------------------------------------------------ STOP */

/* STOP 재시도: DMA 결과는 그대로 두고 FPGA IDLE만 다시 확인 */
static int lc_stop_retry(struct logiccap_dev *lc)
{
	unsigned long flags;
	int ret;

	ret = lc_hw_wait_idle(lc, LC_FPGA_IDLE_MS);

	spin_lock_irqsave(&lc->lock, flags);
	if (ret) {
		lc->stop_timeouts++;
		spin_unlock_irqrestore(&lc->lock, flags);
		return -ETIMEDOUT;
	}
	lc->err = 0;
	lc->stop_failed = false;
	if (lc->stop_origin == LC_ORIGIN_SESSION)
		lc->stopped_once = true;
	lc->stop_origin = LC_ORIGIN_NONE;
	lc->state = LC_IDLE;
	spin_unlock_irqrestore(&lc->lock, flags);
	lc_wake(lc);
	return 0;
}

/* STOP 결과 판정. lock을 잡고 호출 */
static int lc_stop_judge(struct logiccap_dev *lc, u32 bits, int idle,
			 int saved_err, bool *put_ref)
{
	int ret;

	if (bits == LC_DMA_ALL)
		lc->inflight = 0;

	if (bits == LC_DMA_ALL && idle == 0) {
		ret = 0;
		if (!lc->result_set) {
			lc->result = saved_err ? saved_err : -EPIPE;
			lc->result_set = true;
		}
		lc->err = 0;
		lc->stop_failed = false;
		lc->stopped_once = true;
		lc->stop_origin = LC_ORIGIN_NONE;
		lc->state = LC_IDLE;
	} else {
		ret = bits == LC_DMA_ALL ? -ETIMEDOUT : -EIO;
		lc->state = LC_ERROR;
		lc->stop_failed = true;
		lc->stop_origin = LC_ORIGIN_SESSION;
		if (ret == -EIO)
			lc->dma_broken = true;
		else
			lc->stop_timeouts++;
		if (!lc->err)
			lc->err = -EIO;
		if (!lc->result_set) {
			lc->result = saved_err ? saved_err : lc->err;
			lc->result_set = true;
		}
	}

	/* DMA 정지가 모두 확인됐을 때만 슬롯 반환 */
	if (bits == LC_DMA_ALL)
		lc_buf_reset(lc);

	*put_ref = lc->session_ref && (bits & LC_DMA_CB_STOPPED);
	if (*put_ref)
		lc->session_ref = false;
	return ret;
}

/* STOP (ioctl, close, remove 공통). ctrl_lock을 잡고 호출 */
int lc_do_stop(struct logiccap_dev *lc)
{
	struct lc_stop_diag diag = { 0 };
	unsigned long flags;
	int saved_err, idle, ret;
	bool put_ref;
	u32 bits;

	spin_lock_irqsave(&lc->lock, flags);
	if (lc->dma_broken) {
		spin_unlock_irqrestore(&lc->lock, flags);
		return -EIO;
	}
	if (lc->stop_failed) {
		spin_unlock_irqrestore(&lc->lock, flags);
		return lc_stop_retry(lc);
	}
	if (lc->state == LC_IDLE) {
		spin_unlock_irqrestore(&lc->lock, flags);
		return 0;
	}

	if (lc->state == LC_RUNNING && lc_dma_hw_fault(lc))
		lc_enter_error(lc, -EIO, LC_CAUSE_DMA);
	saved_err = lc->err;
	lc->state = LC_STOPPING;
	lc->dma_active = false;
	spin_unlock_irqrestore(&lc->lock, flags);
	lc_wake(lc);

	/* DMA 먼저 멈춤 */
	timer_delete_sync(&lc->fault_timer);
	lc_stop_pre_log(lc, "stop");
	bits = lc_dma_stop(lc, &diag);

	/* 그다음 FPGA STOP */
	lc_hw_stop(lc);
	idle = lc_hw_wait_idle(lc, LC_FPGA_IDLE_MS);

	/* 진행 중인 read 복사가 끝난 뒤 판정 */
	mutex_lock(&lc->read_lock);
	spin_lock_irqsave(&lc->lock, flags);
	ret = lc_stop_judge(lc, bits, idle, saved_err, &put_ref);
	spin_unlock_irqrestore(&lc->lock, flags);
	mutex_unlock(&lc->read_lock);

	if (put_ref)
		lc_put_session_ref(lc);
	lc_wake(lc);

	if (ret == -EIO)
		dev_err(lc->dev, "STOP: DMA stop not confirmed (bits 0x%x), isolated until reboot\n", bits);
	else if (ret == -ETIMEDOUT)
		dev_err(lc->dev, "STOP: FPGA did not return to IDLE\n");
	lc_stop_log(lc, "stop", &diag, bits, idle, ret);
	return ret;
}

/* ----------------------------------------------------------------- START */

/* START 실패 정리. 세션 결과·stopped_once는 바꾸지 않음 */
static int lc_start_fail(struct logiccap_dev *lc, bool fpga_started)
{
	struct lc_stop_diag diag = { 0 };
	unsigned long flags;
	bool put_ref;
	int idle = 0;
	u32 bits;

	spin_lock_irqsave(&lc->lock, flags);
	lc->dma_active = false;
	spin_unlock_irqrestore(&lc->lock, flags);

	lc_stop_pre_log(lc, "startfail");
	bits = lc_dma_stop(lc, &diag);
	if (fpga_started) {
		lc_hw_stop(lc);
		idle = lc_hw_wait_idle(lc, LC_FPGA_IDLE_MS);
	}

	spin_lock_irqsave(&lc->lock, flags);
	if (bits == LC_DMA_ALL) {
		lc->inflight = 0;
		lc_buf_reset(lc);
	}
	if (bits != LC_DMA_ALL || idle) {
		lc->state = LC_ERROR;
		lc->stop_failed = true;
		lc->stop_origin = LC_ORIGIN_START;
		if (bits != LC_DMA_ALL)
			lc->dma_broken = true;
		else
			lc->stop_timeouts++;
		lc->err = lc->start_err ? lc->start_err : -EIO;
	}
	put_ref = lc->session_ref && (bits & LC_DMA_CB_STOPPED);
	if (put_ref)
		lc->session_ref = false;
	lc->starting = false;
	spin_unlock_irqrestore(&lc->lock, flags);

	if (put_ref)
		lc_put_session_ref(lc);
	lc_wake(lc);
	dev_warn(lc->dev, "START failed (bits 0x%x, fpga_idle %d)\n", bits, idle);
	lc_stop_log(lc, "start-fail", &diag, bits, idle, -EIO);
	return -EIO;
}

/* START 정리 실패: 재부팅까지 격리 (DMA 미제출이라 세션 참조 없음) */
static int lc_start_isolate(struct logiccap_dev *lc)
{
	unsigned long flags;

	spin_lock_irqsave(&lc->lock, flags);
	lc->state = LC_ERROR;
	lc->stop_failed = true;
	lc->dma_broken = true;
	lc->stop_origin = LC_ORIGIN_START;
	lc->err = -EIO;
	lc->starting = false;
	spin_unlock_irqrestore(&lc->lock, flags);
	lc_wake(lc);
	return -EIO;
}

static int lc_do_start(struct logiccap_dev *lc)
{
	unsigned long flags;
	bool fpga_started = false;
	u32 st, ef, bits;
	int ret;

	spin_lock_irqsave(&lc->lock, flags);
	if (lc->state != LC_IDLE || lc->stop_failed || lc->dma_broken || lc->waiters) {
		spin_unlock_irqrestore(&lc->lock, flags);
		return -EBUSY;
	}
	if (!lc->configured) {
		spin_unlock_irqrestore(&lc->lock, flags);
		return -EINVAL;
	}
	lc->starting = true;
	lc->start_err = 0;
	spin_unlock_irqrestore(&lc->lock, flags);

	/* 이전 상태 정리: FPGA를 멈춘 뒤 DMA 리셋 (외부 도구가 DMA FIFO에 남긴 데이터 제거) */
	lc_hw_stop(lc);
	if (lc_hw_wait_idle(lc, LC_FPGA_IDLE_MS)) {
		spin_lock_irqsave(&lc->lock, flags);
		lc->starting = false;
		spin_unlock_irqrestore(&lc->lock, flags);
		dev_err(lc->dev, "START: FPGA did not reach IDLE\n");
		return -EIO;
	}
	lc_stop_pre_log(lc, "start");
	bits = lc_dma_stop(lc, NULL);
	if (bits != LC_DMA_ALL) {
		dev_err(lc->dev, "START: DMA reset not confirmed (bits 0x%x), isolated until reboot\n", bits);
		return lc_start_isolate(lc);
	}

	/* 채널을 다시 받아 디스크립터 링 초기화 (커널 6.8 xilinx_dma 반납 순서 문제) */
	ret = lc_dma_rechan(lc);
	if (ret) {
		dev_err(lc->dev, "START: DMA channel re-request failed (%d), isolated until reboot\n", ret);
		return lc_start_isolate(lc);
	}

	if (lc_hw_prepare_errdet(lc)) {
		spin_lock_irqsave(&lc->lock, flags);
		lc->starting = false;
		spin_unlock_irqrestore(&lc->lock, flags);
		return -EIO;
	}

	spin_lock_irqsave(&lc->lock, flags);
	lc_buf_reset(lc);
	spin_unlock_irqrestore(&lc->lock, flags);

	if (!try_module_get(THIS_MODULE)) {
		spin_lock_irqsave(&lc->lock, flags);
		lc->starting = false;
		spin_unlock_irqrestore(&lc->lock, flags);
		return -EIO;
	}
	kref_get(&lc->ref);

	/* DMA 요청 2건을 1건씩 제출 */
	spin_lock_irqsave(&lc->lock, flags);
	lc->session_ref = true;
	lc->start_attempt++;
	lc->dma_done = 0;
	lc->frames_ready = 0;
	lc->frames_read = 0;
	lc->discarded_complete = 0;
	lc->dma_active = true;
	ret = lc_dma_submit_one(lc);
	if (!ret) {
		dma_async_issue_pending(lc->rx_chan);
		if (lc_dma_hw_fault(lc)) {
			ret = -EIO;
		} else {
			ret = lc_dma_submit_one(lc);
			if (!ret)
				dma_async_issue_pending(lc->rx_chan);
		}
	}
	if (ret) {
		if (!lc->start_err)
			lc->start_err = -EIO;
		spin_unlock_irqrestore(&lc->lock, flags);
		return lc_start_fail(lc, false);
	}

	/* 오류 확인과 같은 lock 안에서 FPGA START */
	if (lc_dma_hw_fault(lc) && !lc->start_err)
		lc->start_err = -EIO;
	if (!lc->start_err && lc->dma_active) {
		lc_hw_start(lc);
		fpga_started = true;
	}
	spin_unlock_irqrestore(&lc->lock, flags);
	if (!fpga_started)
		return lc_start_fail(lc, false);

	st = readl(lc->regs + LC_REG_STATE) & LC_STATE_MASK;
	ef = readl(lc->regs + LC_REG_ERR_FLAGS);
	if (st == LC_FPGA_IDLE || (ef & (LC_ERR_BAD_CONFIG | LC_ERR_BAD_COMMAND))) {
		spin_lock_irqsave(&lc->lock, flags);
		if (!lc->start_err)
			lc->start_err = -EIO;
		spin_unlock_irqrestore(&lc->lock, flags);
		dev_err(lc->dev, "FPGA did not start (STATE %u, ERR_FLAGS 0x%x)\n", st, ef);
		return lc_start_fail(lc, true);
	}

	/* RUNNING 공개 */
	spin_lock_irqsave(&lc->lock, flags);
	if (lc_dma_hw_fault(lc) && !lc->start_err)
		lc->start_err = -EIO;
	if (lc->start_err || lc->waiters) {
		spin_unlock_irqrestore(&lc->lock, flags);
		return lc_start_fail(lc, true);
	}
	lc->session_gen++;
	lc->result_set = false;
	lc->result = 0;
	lc->stopped_once = false;
	lc_buf_publish_complete(lc);
	lc->state = LC_RUNNING;
	lc->starting = false;
	mod_timer(&lc->fault_timer, jiffies + msecs_to_jiffies(lc_param_fault_poll_ms));
	spin_unlock_irqrestore(&lc->lock, flags);
	lc_wake(lc);
	return 0;
}

/* ---------------------------------------------------------------- CONFIG */

static int lc_do_config(struct logiccap_dev *lc, void __user *argp)
{
	struct la_config c;
	unsigned long flags;
	bool busy;
	int ret;

	if (copy_from_user(&c, argp, sizeof(c)))
		return -EFAULT;

	spin_lock_irqsave(&lc->lock, flags);
	busy = lc->state != LC_IDLE || lc->stop_failed || lc->dma_broken;
	spin_unlock_irqrestore(&lc->lock, flags);
	if (busy)
		return -EBUSY;

	if (c.channel_mask != LA_CHANNEL_MASK_ALL ||
	    c.reserved[0] || c.reserved[1] || c.reserved[2] ||
	    (c.sample_rate_hz != LA_SAMPLE_HZ &&
	     c.sample_rate_hz != LA_SAMPLE_HZ_100M) ||
	    c.capture_size_kib != LA_CAPTURE_KIB)
		return -EINVAL;

	ret = lc_hw_config(lc, &c);
	if (ret)
		return ret;

	spin_lock_irqsave(&lc->lock, flags);
	lc->cfg = c;
	lc->configured = true;
	spin_unlock_irqrestore(&lc->lock, flags);
	return 0;
}

/* ------------------------------------------------------------ GET_STATUS */

static int lc_do_get_status(struct logiccap_dev *lc, void __user *argp)
{
	struct la_status st;
	unsigned long flags;

	memset(&st, 0, sizeof(st));
	spin_lock_irqsave(&lc->lock, flags);
	st.state = lc->state;
	st.fpga_state = readl(lc->regs + LC_REG_STATE) & LC_STATE_MASK;
	st.fpga_err_flags = readl(lc->regs + LC_REG_ERR_FLAGS) & LC_ERR_ALL;
	st.chunks_sent = readl(lc->regs + LC_REG_CHUNKS_SENT);
	st.dma_done = lc->dma_done;
	st.frames_ready = lc->frames_ready;
	st.frames_read = lc->frames_read;
	st.overruns = lc_sat32(lc->overruns);
	st.dma_errors = lc_sat32(lc->dma_errors);
	st.err_irqs = lc_sat32(lc->err_irqs);
	st.stop_timeouts = lc_sat32(lc->stop_timeouts);
	spin_unlock_irqrestore(&lc->lock, flags);

	if (copy_to_user(argp, &st, sizeof(st)))
		return -EFAULT;
	return 0;
}

/* ------------------------------------------------------------------ fops */

static int lc_open(struct inode *inode, struct file *file)
{
	struct miscdevice *misc = file->private_data;
	struct logiccap_dev *lc = container_of(misc, struct logiccap_dev, misc);
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&lc->lock, flags);
	if (lc->removing) {
		ret = -ENODEV;
	} else if (lc->opened) {
		ret = -EBUSY;
	} else {
		lc->opened = true;
		kref_get(&lc->ref);
	}
	spin_unlock_irqrestore(&lc->lock, flags);
	if (ret)
		return ret;

	file->private_data = lc;
	return stream_open(inode, file);
}

static int lc_release(struct inode *inode, struct file *file)
{
	struct logiccap_dev *lc = file->private_data;
	unsigned long flags;
	bool removing;

	mutex_lock(&lc->ctrl_lock);
	spin_lock_irqsave(&lc->lock, flags);
	removing = lc->removing;
	spin_unlock_irqrestore(&lc->lock, flags);
	if (!removing)
		lc_do_stop(lc);
	mutex_unlock(&lc->ctrl_lock);

	spin_lock_irqsave(&lc->lock, flags);
	lc->opened = false;
	spin_unlock_irqrestore(&lc->lock, flags);

	kref_put(&lc->ref, lc_dev_release);
	return 0;
}

static long lc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct logiccap_dev *lc = file->private_data;
	void __user *argp = (void __user *)arg;
	unsigned long flags;
	bool removing;
	long ret;

	switch (cmd) {
	case LA_IOC_CONFIG:
	case LA_IOC_START:
	case LA_IOC_STOP:
	case LA_IOC_GET_STATUS:
		break;
	default:
		return -ENOTTY;
	}

	mutex_lock(&lc->ctrl_lock);
	spin_lock_irqsave(&lc->lock, flags);
	removing = lc->removing;
	spin_unlock_irqrestore(&lc->lock, flags);

	if (removing) {
		ret = -ENODEV;
	} else {
		switch (cmd) {
		case LA_IOC_CONFIG:
			ret = lc_do_config(lc, argp);
			break;
		case LA_IOC_START:
			ret = lc_do_start(lc);
			break;
		case LA_IOC_STOP:
			ret = lc_do_stop(lc);
			break;
		default:
			ret = lc_do_get_status(lc, argp);
			break;
		}
	}
	mutex_unlock(&lc->ctrl_lock);
	return ret;
}

/* 차단 read를 깨울 조건 */
static bool lc_read_wake(struct logiccap_dev *lc)
{
	unsigned long flags;
	bool r;

	spin_lock_irqsave(&lc->lock, flags);
	r = lc->removing || lc->err || lc->state == LC_IDLE ||
	    lc->state == LC_ERROR ||
	    (lc->state == LC_RUNNING && lc_buf_readable(lc));
	spin_unlock_irqrestore(&lc->lock, flags);
	return r;
}

static ssize_t lc_read(struct file *file, char __user *buf, size_t count,
		       loff_t *ppos)
{
	struct logiccap_dev *lc = file->private_data;
	bool registered = false, interrupted = false;
	unsigned long flags;
	struct lc_slot *s;
	ssize_t ret;
	dma_addr_t dma;
	size_t n;
	void *src;
	u32 idx;

	if (!count)
		return 0;

	mutex_lock(&lc->read_lock);
	spin_lock_irqsave(&lc->lock, flags);
	for (;;) {
		if (lc->removing) {
			ret = -ENODEV;
			break;
		}
		if (lc->err) {
			ret = lc->err;
			break;
		}
		if (lc->state == LC_IDLE) {
			if (!lc->stopped_once)
				ret = -EINVAL;
			else
				ret = lc->result_set ? lc->result : -EPIPE;
			break;
		}
		if (lc->state == LC_ERROR) {
			ret = -EIO;
			break;
		}
		if (lc->state == LC_RUNNING && lc_buf_readable(lc)) {
			s = &lc->slots[lc->read_idx];
			if (s->state == LC_SLOT_READY) {
				s->state = LC_SLOT_READING;
				lc->read_off = 0;
			}
			idx = lc->read_idx;
			n = min_t(size_t, count, LC_FRAME_BYTES - lc->read_off);
			src = s->cpu + lc->read_off;
			dma = s->dma + lc->read_off;
			spin_unlock_irqrestore(&lc->lock, flags);

			/* READING 슬롯은 DMA와 STOP이 건드리지 않음. 읽기 전에 낡은 캐시 줄 버림 */
			dma_sync_single_for_cpu(lc->dma_dev, dma, n, DMA_FROM_DEVICE);
			if (copy_to_user(buf, src, n)) {
				spin_lock_irqsave(&lc->lock, flags);
				ret = -EFAULT;
				break;
			}

			spin_lock_irqsave(&lc->lock, flags);
			lc->read_off += n;
			if (lc->read_off == LC_FRAME_BYTES) {
				s->state = LC_SLOT_FREE;
				s->blocks_done = 0;
				lc->read_off = 0;
				lc->read_idx = (idx + 1) % lc->nslots;
				lc->frames_read++;
			}
			ret = n;
			break;
		}

		/* 읽을 데이터 없음 */
		if (file->f_flags & O_NONBLOCK) {
			ret = -EAGAIN;
			break;
		}
		if (interrupted) {
			ret = -EINTR;
			break;
		}
		if (!registered) {
			lc->waiters++;
			registered = true;
		}
		spin_unlock_irqrestore(&lc->lock, flags);
		mutex_unlock(&lc->read_lock);

		if (wait_event_interruptible(lc->wq, lc_read_wake(lc)))
			interrupted = true;

		mutex_lock(&lc->read_lock);
		spin_lock_irqsave(&lc->lock, flags);
	}
	if (registered)
		lc->waiters--;
	spin_unlock_irqrestore(&lc->lock, flags);
	mutex_unlock(&lc->read_lock);
	return ret;
}

static __poll_t lc_poll(struct file *file, poll_table *wait)
{
	struct logiccap_dev *lc = file->private_data;
	unsigned long flags;
	__poll_t mask = 0;

	poll_wait(file, &lc->wq, wait);

	spin_lock_irqsave(&lc->lock, flags);
	if (lc->removing)
		mask = EPOLLHUP | EPOLLERR;
	else if (lc->err)
		mask = EPOLLERR;
	else if (lc->state == LC_RUNNING && lc_buf_readable(lc))
		mask = EPOLLIN | EPOLLRDNORM;
	else if (lc->state == LC_IDLE && lc->stopped_once)
		mask = EPOLLHUP;
	spin_unlock_irqrestore(&lc->lock, flags);
	return mask;
}

const struct file_operations lc_fops = {
	.owner		= THIS_MODULE,
	.open		= lc_open,
	.release	= lc_release,
	.read		= lc_read,
	.poll		= lc_poll,
	.unlocked_ioctl	= lc_ioctl,
	.llseek		= no_llseek,
};
