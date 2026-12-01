// SPDX-License-Identifier: GPL-2.0
/* DDR 슬롯 상태 관리. 모두 lock을 잡고 호출 */
#include "logiccap.h"

/* 모든 슬롯 FREE, 위치 0 */
void lc_buf_reset(struct logiccap_dev *lc)
{
	u32 i;

	for (i = 0; i < lc->nslots; i++) {
		if (lc->slots[i].state == LC_SLOT_COMPLETE)
			lc->discarded_complete++;
		lc->slots[i].state = LC_SLOT_FREE;
		lc->slots[i].blocks_done = 0;
	}
	lc->fill_idx = 0;
	lc->fill_blk = 0;
	lc->read_idx = 0;
	lc->read_off = 0;
}

/* 다음 요청의 슬롯·블록. 새 프레임이면 FREE 슬롯이 있어야 함 */
int lc_buf_next_fill(struct logiccap_dev *lc, u32 *slot, u32 *blk)
{
	struct lc_slot *s = &lc->slots[lc->fill_idx];

	if (lc->fill_blk == 0) {
		if (s->state != LC_SLOT_FREE)
			return -ENOSPC;
		s->state = LC_SLOT_FILLING;
		s->blocks_done = 0;
		s->seq = lc->fill_seq++;
	}
	*slot = lc->fill_idx;
	*blk = lc->fill_blk;
	return 0;
}

/* START 마지막 단계: 다 찬 슬롯을 순서대로 공개 */
void lc_buf_publish_complete(struct logiccap_dev *lc)
{
	u32 i, idx;

	for (i = 0; i < lc->nslots; i++) {
		idx = (lc->read_idx + i) % lc->nslots;
		if (lc->slots[idx].state != LC_SLOT_COMPLETE)
			break;
		lc->slots[idx].state = LC_SLOT_READY;
		lc->frames_ready++;
	}
}

bool lc_buf_readable(struct logiccap_dev *lc)
{
	enum lc_slot_state st = lc->slots[lc->read_idx].state;

	return st == LC_SLOT_READING || st == LC_SLOT_READY;
}
