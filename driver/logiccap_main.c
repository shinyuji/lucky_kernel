// SPDX-License-Identifier: GPL-2.0
/*
 * probe/remove, misc 장치, 모듈 파라미터
 * DMA 정지를 확인 못 하면 매핑·IRQ·채널을 재부팅까지 유지해야 해서 devm을 쓰지 않음
 */
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/slab.h>

#include "logiccap.h"

unsigned int lc_param_nslots = 2;
module_param_named(nslots, lc_param_nslots, uint, 0444);
MODULE_PARM_DESC(nslots, "DDR slots of 1 MiB (2..8, default 2)");

unsigned int lc_param_fault_poll_ms = 50;
module_param_named(fault_poll_ms, lc_param_fault_poll_ms, uint, 0444);
MODULE_PARM_DESC(fault_poll_ms, "DMA status check period while RUNNING (10..1000 ms, default 50)");

unsigned int lc_param_test_src;
module_param_named(test_src, lc_param_test_src, uint, 0444);
MODULE_PARM_DESC(test_src, "test only: 1 = FPGA counter8 pattern (SRC_SEL), default 0");

unsigned int lc_param_test_div;
module_param_named(test_div, lc_param_test_div, uint, 0444);
MODULE_PARM_DESC(test_div, "test only: force SAMPLE_DIV (1..65535), 0 = off");

bool lc_param_stop_debug;
module_param_named(stop_debug, lc_param_stop_debug, bool, 0644);
MODULE_PARM_DESC(stop_debug, "log STOP diagnostics");

/* 장치·fd·세션 참조가 모두 반환되면 해제 */
void lc_dev_release(struct kref *ref)
{
	struct logiccap_dev *lc = container_of(ref, struct logiccap_dev, ref);

	kfree(lc->reqs);
	kfree(lc->slots);
	kfree(lc);
}

void lc_put_session_ref(struct logiccap_dev *lc)
{
	kref_put(&lc->ref, lc_dev_release);
	module_put(THIS_MODULE);
}

static void lc_free_slots(struct logiccap_dev *lc)
{
	u32 i;

	for (i = 0; i < lc->nslots; i++) {
		if (lc->slots[i].cpu)
			dma_free_noncoherent(lc->dma_dev, LC_FRAME_BYTES,
					     lc->slots[i].cpu, lc->slots[i].dma,
					     DMA_FROM_DEVICE);
		lc->slots[i].cpu = NULL;
	}
}

/* "dmas"가 가리키는 AXI DMA 레지스터를 영역 점유 없이 매핑 */
static void __iomem *lc_map_dma_regs(struct device *dev)
{
	struct of_phandle_args args;
	struct resource res;
	void __iomem *base = NULL;

	if (of_parse_phandle_with_args(dev->of_node, "dmas", "#dma-cells", 0, &args))
		return NULL;
	if (!of_address_to_resource(args.np, 0, &res))
		base = ioremap(res.start, resource_size(&res));
	of_node_put(args.np);
	return base;
}

static int lc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct logiccap_dev *lc;
	struct dma_slave_config scfg = { .direction = DMA_DEV_TO_MEM };
	struct resource *res;
	u32 id, i;
	int ret;

	if (lc_param_nslots < LC_NSLOTS_MIN || lc_param_nslots > LC_NSLOTS_MAX) {
		dev_err(dev, "nslots %u out of range (%d..%d)\n",
			lc_param_nslots, LC_NSLOTS_MIN, LC_NSLOTS_MAX);
		return -EINVAL;
	}
	if (lc_param_fault_poll_ms < 10 || lc_param_fault_poll_ms > 1000) {
		dev_err(dev, "fault_poll_ms %u out of range (10..1000)\n",
			lc_param_fault_poll_ms);
		return -EINVAL;
	}
	if (lc_param_test_div > 0xFFFF || lc_param_test_src > 1) {
		dev_err(dev, "test_div (0..65535) or test_src (0..1) out of range\n");
		return -EINVAL;
	}

	lc = kzalloc(sizeof(*lc), GFP_KERNEL);
	if (!lc)
		return -ENOMEM;
	lc->dev = dev;
	lc->nslots = lc_param_nslots;
	kref_init(&lc->ref);
	mutex_init(&lc->ctrl_lock);
	mutex_init(&lc->read_lock);
	spin_lock_init(&lc->lock);
	init_waitqueue_head(&lc->wq);
	lc->state = LC_IDLE;
	timer_setup(&lc->fault_timer, lc_fault_timer, 0);

	lc->slots = kcalloc(lc->nslots, sizeof(*lc->slots), GFP_KERNEL);
	lc->reqs = kcalloc(lc->nslots * LC_BLKS_PER_FRAME, sizeof(*lc->reqs), GFP_KERNEL);
	if (!lc->slots || !lc->reqs) {
		ret = -ENOMEM;
		goto err_free;
	}
	for (i = 0; i < lc->nslots * LC_BLKS_PER_FRAME; i++) {
		lc->reqs[i].lc = lc;
		lc->reqs[i].slot = i / LC_BLKS_PER_FRAME;
		lc->reqs[i].blk = i % LC_BLKS_PER_FRAME;
	}

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res) {
		ret = -ENODEV;
		goto err_free;
	}
	lc->regs = ioremap(res->start, resource_size(res));
	if (!lc->regs) {
		ret = -ENOMEM;
		goto err_free;
	}
	lc->dma_regs = lc_map_dma_regs(dev);
	if (!lc->dma_regs) {
		dev_err(dev, "cannot map AXI DMA registers from \"dmas\"\n");
		ret = -ENODEV;
		goto err_unmap;
	}

	id = readl(lc->regs + LC_REG_IP_ID);
	if (id != LC_IP_ID_VAL) {
		dev_err(dev, "IP_ID 0x%08x, expected 0x%08x\n", id, LC_IP_ID_VAL);
		ret = -ENODEV;
		goto err_unmap;
	}

	/* 모듈을 다시 올려도 남는 IRQ 기록을 먼저 지우고 IRQ 요청 */
	lc->err_irq = platform_get_irq(pdev, 0);
	if (lc->err_irq < 0) {
		ret = lc->err_irq;
		goto err_unmap;
	}
	writel(0, lc->regs + LC_REG_IRQ_ENABLE);
	writel(LC_ERR_ALL, lc->regs + LC_REG_ERR_FLAGS);
	writel(LC_IRQ_ERR, lc->regs + LC_REG_IRQ_STATUS);
	ret = request_irq(lc->err_irq, lc_err_irq, 0, LC_DRV_NAME, lc);
	if (ret) {
		dev_err(dev, "request_irq %d failed: %d\n", lc->err_irq, ret);
		goto err_unmap;
	}
	writel(LC_IRQ_ERR, lc->regs + LC_REG_IRQ_ENABLE);

	lc->rx_chan = dma_request_chan(dev, "rx");
	if (IS_ERR(lc->rx_chan)) {
		ret = PTR_ERR(lc->rx_chan);
		lc->rx_chan = NULL;
		if (ret != -EPROBE_DEFER)
			dev_err(dev, "DMA channel unavailable (%d): possible earlier fault, reboot needed\n", ret);
		goto err_irq;
	}
	ret = dmaengine_slave_config(lc->rx_chan, &scfg);
	if (ret)
		dev_dbg(dev, "dmaengine_slave_config: %d (ignored)\n", ret);
	lc->dma_dev = dmaengine_get_dma_device(lc->rx_chan);

	for (i = 0; i < lc->nslots; i++) {
		/* 캐시되는 메모리. 비일관 포트라 제출·읽기 때 sync로 캐시 정리 */
		lc->slots[i].cpu = dma_alloc_noncoherent(lc->dma_dev, LC_FRAME_BYTES,
							 &lc->slots[i].dma,
							 DMA_FROM_DEVICE, GFP_KERNEL);
		if (!lc->slots[i].cpu) {
			dev_err(dev, "slot %u: 1 MiB DMA buffer allocation failed (CMA?)\n", i);
			ret = -ENOMEM;
			goto err_slots;
		}
	}

	/* FPGA를 IDLE로 (IDLE에서 STOP은 무시됨) */
	writel(LC_CTRL_STOP, lc->regs + LC_REG_CONTROL);
	ret = lc_hw_wait_idle(lc, LC_FPGA_IDLE_MS);
	if (ret) {
		dev_err(dev, "FPGA did not reach IDLE\n");
		ret = -EIO;
		goto err_slots;
	}

	platform_set_drvdata(pdev, lc);

	/* /dev/logiccap0은 마지막에 등록 */
	lc->misc.minor = MISC_DYNAMIC_MINOR;
	lc->misc.name = LC_MISC_NAME;
	lc->misc.fops = &lc_fops;
	lc->misc.parent = dev;
	ret = misc_register(&lc->misc);
	if (ret)
		goto err_slots;

	dev_info(dev, "probed: nslots=%u irq=%d fault_poll_ms=%u%s%s\n",
		 lc->nslots, lc->err_irq, lc_param_fault_poll_ms,
		 lc_param_test_src ? " test_src=1" : "",
		 lc_param_test_div ? " test_div" : "");
	return 0;

err_slots:
	lc_free_slots(lc);
	dma_release_channel(lc->rx_chan);
err_irq:
	writel(0, lc->regs + LC_REG_IRQ_ENABLE);
	free_irq(lc->err_irq, lc);
err_unmap:
	if (lc->dma_regs)
		iounmap(lc->dma_regs);
	iounmap(lc->regs);
err_free:
	kfree(lc->reqs);
	kfree(lc->slots);
	kfree(lc);
	return ret;
}

static void lc_remove(struct platform_device *pdev)
{
	struct logiccap_dev *lc = platform_get_drvdata(pdev);
	unsigned long flags;
	bool broken;

	/* 새 DMA 제출·open 차단, 대기 중인 read 깨움 */
	mutex_lock(&lc->ctrl_lock);
	spin_lock_irqsave(&lc->lock, flags);
	lc->removing = true;
	lc->dma_active = false;
	spin_unlock_irqrestore(&lc->lock, flags);
	lc_wake(lc);
	mutex_unlock(&lc->ctrl_lock);
	misc_deregister(&lc->misc);

	/* STOP 대행 후 IRQ 끔 */
	mutex_lock(&lc->ctrl_lock);
	lc_do_stop(lc);
	writel(0, lc->regs + LC_REG_IRQ_ENABLE);
	mutex_unlock(&lc->ctrl_lock);

	mutex_lock(&lc->read_lock);
	mutex_unlock(&lc->read_lock);
	free_irq(lc->err_irq, lc);
	timer_shutdown_sync(&lc->fault_timer);

	/* DMA 정지가 확인됐을 때만 자원 해제 */
	spin_lock_irqsave(&lc->lock, flags);
	broken = lc->dma_broken;
	spin_unlock_irqrestore(&lc->lock, flags);
	if (!broken) {
		lc_free_slots(lc);
		dma_release_channel(lc->rx_chan);
		iounmap(lc->dma_regs);
	} else {
		dev_err(lc->dev, "DMA isolated: slots, mappings and channel kept until reboot\n");
	}
	iounmap(lc->regs);
	lc->regs = NULL;

	kref_put(&lc->ref, lc_dev_release);
}

static const struct of_device_id lc_of_match[] = {
	{ .compatible = "luckykernel,logiccap-1.0" },
	{ }
};
MODULE_DEVICE_TABLE(of, lc_of_match);

static struct platform_driver lc_driver = {
	.probe		= lc_probe,
	.remove_new	= lc_remove,
	.driver		= {
		.name		= LC_DRV_NAME,
		.of_match_table	= lc_of_match,
	},
};
module_platform_driver(lc_driver);

MODULE_DESCRIPTION("KR260 logic analyzer capture driver (logiccap)");
MODULE_LICENSE("GPL");
