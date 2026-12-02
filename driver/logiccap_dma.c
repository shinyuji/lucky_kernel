// SPDX-License-Identifier: GPL-2.0
/* DMA 제출·완료 콜백·정지 확인·주기 검사 */
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>

#include "logiccap.h"

static void lc_dma_done_cb(void *param, const struct dmaengine_result *res);

/* DMASR 오류 비트나 Halted면 참. lock을 잡고 호출 */
bool lc_dma_hw_fault(struct logiccap_dev *lc)
{
	u32 sr = readl(lc->dma_regs + LC_S2MM_DMASR);

	return (sr & LC_DMASR_ERR_MASK) || (sr & LC_DMASR_HALTED);
}

/* 64 KiB 요청 1건 제출. 성공하면 호출자가 같은 lock 안에서 issue_pending */
int lc_dma_submit_one(struct logiccap_dev *lc)
{
	struct dma_async_tx_descriptor *desc;
	struct lc_req *req;
	dma_cookie_t cookie;
	dma_addr_t addr;
	u32 slot, blk;
	int ret;

	ret = lc_buf_next_fill(lc, &slot, &blk);
	if (ret)
		return ret;

	req = &lc->reqs[slot * LC_BLKS_PER_FRAME + blk];
	addr = lc->slots[slot].dma + (dma_addr_t)blk * LC_BLK_BYTES;
	/* 쓰기 전에 장치 소유로 (캐시 줄 정리) */
	dma_sync_single_for_device(lc->dma_dev, addr, LC_BLK_BYTES, DMA_FROM_DEVICE);
	desc = dmaengine_prep_slave_single(lc->rx_chan, addr,
					   LC_BLK_BYTES, DMA_DEV_TO_MEM,
					   DMA_PREP_INTERRUPT);
	if (!desc)
		return -EIO;

	desc->callback_result = lc_dma_done_cb;
	desc->callback_param = req;
	cookie = dmaengine_submit(desc);
	if (dma_submit_error(cookie))
		return -EIO;

	lc->inflight++;
	if (++lc->fill_blk == LC_BLKS_PER_FRAME) {
		lc->fill_blk = 0;
		lc->fill_idx = (lc->fill_idx + 1) % lc->nslots;
	}
	return 0;
}

static void lc_dma_done_cb(void *param, const struct dmaengine_result *res)
{
	struct lc_req *req = param;
	struct logiccap_dev *lc = req->lc;
	struct lc_slot *s;
	unsigned long flags;
	bool fault;
	int ret;

	spin_lock_irqsave(&lc->lock, flags);

	if (lc->inflight)
		lc->inflight--;

	/* 전송 오류 또는 짧은 패킷 */
	if (res->result != DMA_TRANS_NOERROR || res->residue != 0) {
		lc_enter_error(lc, -EIO, LC_CAUSE_DMA);
		goto out;
	}

	/* STOP 실패 상태면 기록하지 않음 */
	if (lc->stop_failed || lc->dma_broken)
		goto out;

	lc->dma_done++;
	s = &lc->slots[req->slot];
	s->blocks_done++;

	fault = lc_dma_hw_fault(lc);
	if (fault)
		lc_enter_error(lc, -EIO, LC_CAUSE_DMA);

	/* 프레임 완성: 수집 중일 때만 공개 */
	if (s->blocks_done == LC_BLKS_PER_FRAME) {
		if (lc->state == LC_RUNNING && !lc->starting) {
			s->state = LC_SLOT_READY;
			lc->frames_ready++;
			lc_wake(lc);
		} else {
			s->state = LC_SLOT_COMPLETE;
		}
	}

	/* 다음 1건 제출 */
	if (!fault && lc->dma_active) {
		ret = lc_dma_submit_one(lc);
		if (ret == -ENOSPC)
			lc_enter_error(lc, -EOVERFLOW, LC_CAUSE_OVERRUN);
		else if (ret)
			lc_enter_error(lc, -EIO, LC_CAUSE_DMA);
		else
			dma_async_issue_pending(lc->rx_chan);
	}
out:
	spin_unlock_irqrestore(&lc->lock, flags);
}

static u32 lc_inflight(struct logiccap_dev *lc)
{
	unsigned long flags;
	u32 n;

	spin_lock_irqsave(&lc->lock, flags);
	n = lc->inflight;
	spin_unlock_irqrestore(&lc->lock, flags);
	return n;
}

/*
 * terminate 전 정지. dma_active = false 뒤 호출.
 * 커널 6.8 xilinx_dma는 완료 IRQ에서 pending 요청이 있으면 RS를 다시 켬
 * (xilinx_dma_irq_handler → start_transfer). stop_transfer가 RS를 끈 뒤
 * 이게 끼어들면 남은 요청을 마저 쓰고 Idle(RS=1)이 돼 Halted를 몇 분 기다림 (DMASR 0x1000a).
 * 1) 제출한 요청이 다 끝나길 기다림 (새 제출 없음, 최대 2블록)
 * 2) RS를 끄고 Halted 대기, 안 되면 소프트 리셋. 반환: 리셋했으면 true
 */
static bool lc_dma_halt(struct logiccap_dev *lc, s64 *wait_us)
{
	void __iomem *cr_reg = lc->dma_regs + LC_S2MM_DMACR;
	ktime_t t0 = ktime_get();
	bool reset = false;
	u32 cr, sr;

	/* FPGA가 멈췄거나 오버런이면 안 끝나므로 시간 제한 */
	while (lc_inflight(lc) &&
	       ktime_us_delta(ktime_get(), t0) < LC_DMA_DRAIN_US)
		usleep_range(50, 100);

	cr = readl(cr_reg);
	if (cr & LC_DMACR_RS)
		writel(cr & ~LC_DMACR_RS, cr_reg);

	if (readl_poll_timeout(lc->dma_regs + LC_S2MM_DMASR, sr,
			       sr & LC_DMASR_HALTED, 10, LC_DMA_HALT_US)) {
		dev_warn(lc->dev, "DMA did not halt in %u us (dmasr 0x%08x), soft reset\n",
			 LC_DMA_HALT_US, sr);
		writel(LC_DMACR_RESET, cr_reg);
		readl_poll_timeout(cr_reg, cr, !(cr & LC_DMACR_RESET), 10, 1000);
		reset = true;
	}
	*wait_us = ktime_us_delta(ktime_get(), t0);
	return reset;
}

/* DMA를 멈추고 확인 비트를 돌려줌. lock 없이 호출 */
u32 lc_dma_stop(struct logiccap_dev *lc, struct lc_stop_diag *diag)
{
	ktime_t t0, t1;
	u32 bits = 0, cr, sr;
	s64 term_us, prehalt_us;
	bool soft_reset;
	int ret;

	soft_reset = lc_dma_halt(lc, &prehalt_us);

	t0 = ktime_get();
	ret = dmaengine_terminate_sync(lc->rx_chan);
	t1 = ktime_get();
	term_us = ktime_us_delta(t1, t0);

	/* 반환 직후 첫 값 */
	cr = readl(lc->dma_regs + LC_S2MM_DMACR);
	sr = readl(lc->dma_regs + LC_S2MM_DMASR);

	if (ret == 0)
		bits |= LC_DMA_CB_STOPPED;
	if (!(cr & LC_DMACR_RESET) && term_us < USEC_PER_SEC)
		bits |= LC_DMA_RESET_DONE;

	/* 1 ms 안에 Halted */
	if (!readl_poll_timeout(lc->dma_regs + LC_S2MM_DMASR, sr,
				sr & LC_DMASR_HALTED, 10, 1000))
		bits |= LC_DMA_WRITES_STOPPED;

	if (diag) {
		diag->prehalt_us = prehalt_us;
		diag->soft_reset = soft_reset;
		diag->terminate_us = term_us;
		diag->dmacr_first = cr;
		diag->dmasr_first = readl(lc->dma_regs + LC_S2MM_DMASR);
		diag->halted_us = (bits & LC_DMA_WRITES_STOPPED) ?
				  ktime_us_delta(ktime_get(), t1) : -1;
		diag->ret = ret;
	}
	return bits;
}

/*
 * 채널을 놓고 다시 받아 디스크립터 링을 새로 만듦. ctrl_lock 아래, DMA 정지 확인 뒤 호출.
 * 커널 6.8 xilinx_dma는 STOP 때 디스크립터 반납 순서가 링과 어긋나
 * 링을 한 바퀴 돈 뒤 빈 디스크립터를 읽음 (mainline cee9c863ee68에서 수정).
 * 실패하면 rx_chan은 NULL
 */
int lc_dma_rechan(struct logiccap_dev *lc)
{
	struct dma_slave_config scfg = { .direction = DMA_DEV_TO_MEM };
	struct dma_chan *ch;

	dma_release_channel(lc->rx_chan);
	lc->rx_chan = NULL;

	ch = dma_request_chan(lc->dev, "rx");
	if (IS_ERR(ch))
		return PTR_ERR(ch);
	/* 슬롯 버퍼는 처음 받은 DMA 장치 기준으로 할당됨 */
	if (dmaengine_get_dma_device(ch) != lc->dma_dev) {
		dma_release_channel(ch);
		return -ENODEV;
	}
	dmaengine_slave_config(ch, &scfg);
	lc->rx_chan = ch;
	return 0;
}

/* 수집 중 DMA 상태 주기 검사 */
void lc_fault_timer(struct timer_list *t)
{
	struct logiccap_dev *lc = from_timer(lc, t, fault_timer);
	unsigned long flags;

	spin_lock_irqsave(&lc->lock, flags);
	if (lc->state == LC_RUNNING && !lc->starting) {
		if (lc_dma_hw_fault(lc))
			lc_enter_error(lc, -EIO, LC_CAUSE_DMA);
		else
			mod_timer(&lc->fault_timer,
				  jiffies + msecs_to_jiffies(lc_param_fault_poll_ms));
	}
	spin_unlock_irqrestore(&lc->lock, flags);
}
