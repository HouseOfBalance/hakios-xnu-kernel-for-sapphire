/*
 * Qualcomm Adreno 610v2 (0x06010001, SM6225 / Khaje) host-verifiable ringbuffer & GDSC logic.
 * Strictly enforces 8192-dword (32 KiB) ring geometry matching A610_RB_CNTL_VAL (0x0800020c),
 * rejects invalid RPTR >= 8192 or overlapping IOVAs, preserves pre-existing rail state, and
 * refuses teardown while ring entries remain pending unless force_quiesce=true.
 */
#include "sapphire_adreno610_khaje.h"

#define GDSC_SW_COLLAPSE (1u << 0)
#define GDSC_PWR_ON      (1u << 31)

static const struct a610_arcturus_profile k_a610_profile = {
	.chip_id      = A610_CHIP_ID,
	.va_bits      = A610_VA_BITS,
	.has_gmu_full = false,
	.skip_init    = true,
	.gmem_bytes   = A610_GMEM_BYTES,
	.sqe_fw       = "a630_sqe.fw",
	.zap_fw       = "a610_zap.mdt",
};

const struct a610_arcturus_profile *sapphire_a610_profile(void) {
	return &k_a610_profile;
}

static inline void a610_publish_barrier(void) {
#if defined(__aarch64__) || defined(__arm64__)
	__asm__ volatile("dsb oshst" ::: "memory");
#else
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static bool ranges_overlap(uint32_t a, uint32_t asz, uint32_t b, uint32_t bsz) {
	uint64_t a_end = (uint64_t)a + asz;
	uint64_t b_end = (uint64_t)b + bsz;
	if (a_end > 0x100000000ull || b_end > 0x100000000ull) return true;
	return !(a_end <= b || b_end <= a);
}

static int gdsc_acquire(const struct a610_ops *ops, void *ctx, uint32_t phys, bool *we_enabled) {
	uint32_t old = ops->mmio_read(ctx, phys);
	if ((old & GDSC_PWR_ON) && !(old & GDSC_SW_COLLAPSE)) {
		*we_enabled = false; /* rail already on: never collapse it on rollback/stop! */
		return 0;
	}
	ops->mmio_write(ctx, phys, old & ~GDSC_SW_COLLAPSE);
	for (int i = 0; i < 100; i++) {
		if (ops->mmio_read(ctx, phys) & GDSC_PWR_ON) {
			*we_enabled = true;
			return 0;
		}
		ops->delay_us(ctx, 50);
	}
	ops->mmio_write(ctx, phys, old); /* restore exact original state */
	*we_enabled = false;
	return -1;
}

int sapphire_a610_host_init(struct a610_state *st, const struct a610_ops *ops, void *ctx,
                            uint32_t ring_va, uint32_t ring_dwords, uint32_t sqe_va, uint32_t sqe_bytes, uint32_t rptr_va) {
	if (!st || !ops || !ops->mmio_read || !ops->mmio_write || !ops->delay_us) return -1;
	/* Force exact 8192-dword (32 KiB) ring matching RB_CNTL=0x0800020c + non-overlapping aligned IOVAs */
	if (ring_dwords != A610_RING_DWORDS || ring_va == 0u || (ring_va & 32767u) != 0u ||
	    sqe_va == 0u || sqe_bytes == 0u || (sqe_va & 4095u) != 0u || (sqe_bytes & 4095u) != 0u ||
	    rptr_va == 0u || (rptr_va & 4095u) != 0u) return -2;
	if (ranges_overlap(ring_va, A610_RING_BYTES, sqe_va, sqe_bytes) ||
	    ranges_overlap(ring_va, A610_RING_BYTES, rptr_va, 4096u) ||
	    ranges_overlap(sqe_va, sqe_bytes, rptr_va, 4096u)) return -2;

	for (size_t i = 0; i < sizeof(*st); i++) ((uint8_t *)st)[i] = 0;
	st->ops = ops;
	st->ctx = ctx;

	if (gdsc_acquire(ops, ctx, A610_GDSC_VDDCX, &st->we_enabled_vddcx) != 0) return -3;
	if (gdsc_acquire(ops, ctx, A610_GDSC_VDD, &st->we_enabled_vdd) != 0) {
		sapphire_a610_host_stop(st, true);
		return -4;
	}

	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_RBBM_SW_RESET_CMD, 1u);
	ops->delay_us(ctx, 100);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_RBBM_SW_RESET_CMD, 0u);

	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_RB_RPTR_ADDR, rptr_va);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_RB_RPTR_ADDR_HI, 0u);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_RB_CNTL, A610_RB_CNTL_VAL);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_RB_BASE, ring_va);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_RB_BASE_HI, 0u);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_SQE_INSTR_BASE, sqe_va);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_SQE_INSTR_HI, 0u);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_RB_WPTR, 0u);
	ops->mmio_write(ctx, A610_KGSL_BASE + A610_REG_CP_SQE_CNTL, 1u);

	st->ring_gpu_va = ring_va;
	st->sqe_gpu_va = sqe_va;
	st->sqe_bytes = sqe_bytes;
	st->rptr_gpu_va = rptr_va;
	st->wptr = 0u;
	st->last_seq = 0u;
	st->host_ring_sim_ready = true;
	return 0;
}

int sapphire_a610_host_stop(struct a610_state *st, bool force_quiesce) {
	if (!st || !st->ops) return -1;
	if (st->host_ring_sim_ready && !force_quiesce) {
		uint32_t rptr = st->ops->mmio_read(st->ctx, A610_KGSL_BASE + A610_REG_CP_RB_RPTR);
		if (rptr >= A610_RING_DWORDS || rptr != st->wptr) return -5; /* refuse stop while work pending */
	}
	if (st->host_ring_sim_ready) {
		st->ops->mmio_write(st->ctx, A610_KGSL_BASE + A610_REG_CP_SQE_CNTL, 0u);
		st->host_ring_sim_ready = false;
	}
	if (st->we_enabled_vdd) {
		uint32_t vdd = st->ops->mmio_read(st->ctx, A610_GDSC_VDD);
		st->ops->mmio_write(st->ctx, A610_GDSC_VDD, vdd | GDSC_SW_COLLAPSE);
		st->we_enabled_vdd = false;
	}
	if (st->we_enabled_vddcx) {
		uint32_t cx = st->ops->mmio_read(st->ctx, A610_GDSC_VDDCX);
		st->ops->mmio_write(st->ctx, A610_GDSC_VDDCX, cx | GDSC_SW_COLLAPSE);
		st->we_enabled_vddcx = false;
	}
	return 0;
}

static void rb_emit(struct a610_state *st, uint32_t *ring_cpu, uint32_t dw) {
	ring_cpu[st->wptr] = dw;
	st->wptr = (st->wptr + 1u) & (A610_RING_DWORDS - 1u);
}

int sapphire_a610_submit_ib1(struct a610_state *st, uint32_t *ring_cpu, uint32_t ib_va,
                             uint32_t ib_dwords, uint32_t cp_progress_va, uint32_t seq) {
	if (!st || !st->host_ring_sim_ready || !ring_cpu || ib_va == 0u || ib_dwords == 0u ||
	    cp_progress_va == 0u || seq <= st->last_seq) return -1;
	if ((ib_va & 3u) != 0u || (cp_progress_va & 3u) != 0u || ib_dwords > 0x3fffffffu) return -1;
	uint32_t ib_bytes = ib_dwords * 4u;
	if ((uint64_t)ib_va + ib_bytes > 0x100000000ull || (uint64_t)cp_progress_va + 4u > 0x100000000ull) return -1;
	/* Reject any overlap between IB, progress writeback, ring, SQE image, and RPTR writeback */
	if (ranges_overlap(ib_va, ib_bytes, cp_progress_va, 4u) ||
	    ranges_overlap(ib_va, ib_bytes, st->ring_gpu_va, A610_RING_BYTES) ||
	    ranges_overlap(ib_va, ib_bytes, st->sqe_gpu_va, st->sqe_bytes) ||
	    ranges_overlap(ib_va, ib_bytes, st->rptr_gpu_va, 4096u) ||
	    ranges_overlap(cp_progress_va, 4u, st->ring_gpu_va, A610_RING_BYTES) ||
	    ranges_overlap(cp_progress_va, 4u, st->sqe_gpu_va, st->sqe_bytes) ||
	    ranges_overlap(cp_progress_va, 4u, st->rptr_gpu_va, 4096u)) return -1;
	uint32_t rptr = st->ops->mmio_read(st->ctx, A610_KGSL_BASE + A610_REG_CP_RB_RPTR);
	if (rptr >= A610_RING_DWORDS) return -3; /* reject corrupt hardware RPTR BEFORE masking! */
	uint32_t used = (st->wptr - rptr) & (A610_RING_DWORDS - 1u);
	if (A610_RING_DWORDS - 1u - used < 9u) return -2;

	rb_emit(st, ring_cpu, a610_pm4_type7(CP_INDIRECT_BUFFER_PFE, 3u));
	rb_emit(st, ring_cpu, ib_va);
	rb_emit(st, ring_cpu, 0u);
	rb_emit(st, ring_cpu, ib_dwords);
	rb_emit(st, ring_cpu, a610_pm4_type7(CP_WAIT_FOR_IDLE, 0u));
	rb_emit(st, ring_cpu, a610_pm4_type7(CP_MEM_WRITE, 3u));
	rb_emit(st, ring_cpu, cp_progress_va);
	rb_emit(st, ring_cpu, 0u);
	rb_emit(st, ring_cpu, seq);

	a610_publish_barrier();
	st->ops->mmio_write(st->ctx, A610_KGSL_BASE + A610_REG_CP_RB_WPTR, st->wptr);
	st->last_seq = seq;
	return 0;
}
