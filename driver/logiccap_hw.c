// SPDX-License-Identifier: GPL-2.0
/* FPGA 레지스터 접근, START/STOP, ERROR IRQ */
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>

#include "logiccap.h"

static inline u32 lc_rd(struct logiccap_dev *lc, u32 off)
{
	return readl(lc->regs + off);
}

static inline void lc_wr(struct logiccap_dev *lc, u32 off, u32 val)
{
	writel(val, lc->regs + off);
}

/* START 전: 오류 기록 지우고 IRQ_ENABLE 확인. 마스킹돼 있으면 한 번만 다시 켬 */
int lc_hw_prepare_errdet(struct logiccap_dev *lc)
{
	unsigned long flags;
	bool unmask = false;

	lc_wr(lc, LC_REG_ERR_FLAGS, LC_ERR_ALL);
	lc_wr(lc, LC_REG_IRQ_STATUS, LC_IRQ_ERR);	/* INIT에서 안 지워짐 */

	if (!(lc_rd(lc, LC_REG_IRQ_ENABLE) & LC_IRQ_ERR)) {
		dev_err(lc->dev, "IRQ_ENABLE is off\n");
		return -EIO;
	}

	spin_lock_irqsave(&lc->lock, flags);
	if (lc->irq_masked) {
		if (lc_rd(lc, LC_REG_IRQ_STATUS) & LC_IRQ_ERR) {
			spin_unlock_irqrestore(&lc->lock, flags);
			dev_err(lc->dev, "ERROR IRQ cause still set, keep masked\n");
			return -EIO;
		}
		lc->irq_masked = false;
		unmask = true;
	}
	spin_unlock_irqrestore(&lc->lock, flags);

	if (unmask)
		enable_irq(lc->err_irq);
	return 0;
}

/* 채널 마스크·분주값·입력 선택을 쓰고 다시 읽어 확인 */
int lc_hw_config(struct logiccap_dev *lc, const struct la_config *cfg)
{
	u32 div, src;

	if (lc_param_test_div)
		div = lc_param_test_div;
	else
		div = cfg->sample_rate_hz == LA_SAMPLE_HZ_100M ? 1 : 10;	/* aclk 100MHz 분주 */
	src = lc_param_test_src ? 1 : 0;

	lc_wr(lc, LC_REG_CHANNEL_MASK, LA_CHANNEL_MASK_ALL);
	lc_wr(lc, LC_REG_SAMPLE_DIV, div);
	lc_wr(lc, LC_REG_SRC_SEL, src);

	if ((lc_rd(lc, LC_REG_CHANNEL_MASK) & 0xFF) != LA_CHANNEL_MASK_ALL ||
	    (lc_rd(lc, LC_REG_SAMPLE_DIV) & 0xFFFF) != div ||
	    (lc_rd(lc, LC_REG_SRC_SEL) & 0x1) != src) {
		dev_err(lc->dev, "CONFIG readback mismatch (FPGA not IDLE?)\n");
		return -EIO;
	}
	return 0;
}

void lc_hw_start(struct logiccap_dev *lc)
{
	lc_wr(lc, LC_REG_CONTROL, LC_CTRL_START);
}

void lc_hw_stop(struct logiccap_dev *lc)
{
	lc_wr(lc, LC_REG_CONTROL, LC_CTRL_STOP);
}

/* STATE[2:0]만 봄 */
int lc_hw_wait_idle(struct logiccap_dev *lc, unsigned int ms)
{
	u32 v;

	return readl_poll_timeout(lc->regs + LC_REG_STATE, v,
				  (v & LC_STATE_MASK) == LC_FPGA_IDLE,
				  10, ms * 1000);
}

/* ERROR IRQ: ERR_FLAGS와 IRQ_STATUS를 둘 다 지워야 IRQ가 내려감 */
irqreturn_t lc_err_irq(int irq, void *data)
{
	struct logiccap_dev *lc = data;
	unsigned long flags;
	u32 ef;
	int e;
	enum lc_cause cause;

	if (!(lc_rd(lc, LC_REG_IRQ_STATUS) & LC_IRQ_ERR))
		return IRQ_NONE;

	spin_lock_irqsave(&lc->lock, flags);
	ef = lc_rd(lc, LC_REG_ERR_FLAGS) & LC_ERR_ALL;
	lc->err_irqs++;
	lc->last_fpga_err = ef;

	if (lc->dma_active && lc_dma_hw_fault(lc)) {
		e = -EIO;
		cause = LC_CAUSE_DMA;
	} else if (ef & LC_ERR_OVERRUN) {
		e = -EOVERFLOW;
		cause = LC_CAUSE_OVERRUN;
	} else {
		e = -EIO;
		cause = LC_CAUSE_FPGA;
	}
	lc_enter_error(lc, e, cause);

	lc_wr(lc, LC_REG_ERR_FLAGS, ef);
	lc_wr(lc, LC_REG_IRQ_STATUS, LC_IRQ_ERR);

	/* 그래도 남아 있으면 마스킹 */
	if ((lc_rd(lc, LC_REG_IRQ_STATUS) & LC_IRQ_ERR) && !lc->irq_masked) {
		disable_irq_nosync(irq);
		lc->irq_masked = true;
	}
	spin_unlock_irqrestore(&lc->lock, flags);

	return IRQ_HANDLED;
}
