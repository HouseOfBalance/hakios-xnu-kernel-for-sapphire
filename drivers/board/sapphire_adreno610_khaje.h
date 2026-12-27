/*
 * Qualcomm Adreno 610v2 (0x06010001, SM6225 / Khaje) GPU profile & host-verifiable ring logic.
 * Enforces exact P12 sapphire_gpu.h geometry (8192 dwords = 32 KiB matching RB_CNTL 0x0800020c),
 * non-overlapping VA ranges, RPTR validation, preserved pre-existing GDSC ownership, and odd-parity PM4.
 *
 * IMPORTANT: Real hardware startup MUST go through P12 drivers/board/sapphire_cp.h:69-91 (which owns
 * lease, clocks, SMMU, authenticated SQE, CP_ME_INIT). This module provides host-verifiable checks only.
 */
#ifndef SAPPHIRE_ADRENO610_KHAJE_H
#define SAPPHIRE_ADRENO610_KHAJE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	A610_CHIP_ID          = 0x06010001u,
	A610_KGSL_BASE        = 0x05900000u,
	A610_KGSL_SIZE        = 0x00090000u,
	A610_CX_DBGC_BASE     = 0x05961000u,
	A610_GPUCC_BASE       = 0x05990000u,
	A610_GDSC_VDD         = 0x0599100cu,
	A610_GDSC_VDDCX       = 0x0599106cu,
	A610_SMMU_BASE        = 0x059a0000u,
	A610_SMMU_TCU_BASE    = 0x059c2000u,
	A610_IRQ_SPI          = 177u,
	A610_VA_BITS          = 32u,
	A610_GMEM_BYTES       = 132u * 1024u,
	A610_RB_CNTL_VAL      = 0x0800020cu, /* fixed 8192-dword (32 KiB) ring */
	A610_RING_DWORDS      = 8192u,
	A610_RING_BYTES       = 32768u,
};

/* Verified A6xx register DWORD indices (e4364809 a6xx_reg.h:109-111,437), multiplied by 4 ONCE */
enum {
	A610_REG_RBBM_SW_RESET_CMD  = 0x0043u * 4u,
	A610_REG_RBBM_INT_0_STATUS  = 0x0201u * 4u,
	A610_REG_RBBM_STATUS        = 0x0210u * 4u,
	A610_REG_CP_RB_BASE         = 0x0800u * 4u,
	A610_REG_CP_RB_BASE_HI      = 0x0801u * 4u,
	A610_REG_CP_RB_CNTL         = 0x0802u * 4u,
	A610_REG_CP_RB_RPTR_ADDR    = 0x0804u * 4u,
	A610_REG_CP_RB_RPTR_ADDR_HI = 0x0805u * 4u,
	A610_REG_CP_RB_RPTR         = 0x0806u * 4u,
	A610_REG_CP_RB_WPTR         = 0x0807u * 4u,
	A610_REG_CP_SQE_CNTL        = 0x0808u * 4u,
	A610_REG_CP_SQE_INSTR_BASE  = 0x0830u * 4u,
	A610_REG_CP_SQE_INSTR_HI    = 0x0831u * 4u,
	A610_REG_CP_IB1_BASE        = 0x0928u * 4u,
	A610_REG_CP_IB1_BASE_HI     = 0x0929u * 4u,
	A610_REG_CP_IB1_REM_SIZE    = 0x092au * 4u,
};

#define CP_NOP                 0x10u
#define CP_WAIT_FOR_IDLE       0x12u
#define CP_MEM_WRITE           0x3du
#define CP_INDIRECT_BUFFER_PFE 0x3fu

static inline uint32_t a610_pm4_type7(uint32_t op, uint32_t count) {
	return 0x70000000u | ((op & 0x7fu) << 16) | (count & 0x7fffu) |
	       ((uint32_t)(!__builtin_parity(op & 0x7fu)) << 23) |
	       ((uint32_t)(!__builtin_parity(count & 0x7fffu)) << 15);
}

struct a610_arcturus_profile {
	uint32_t chip_id;
	uint8_t  va_bits;
	bool     has_gmu_full;
	bool     skip_init;
	uint32_t gmem_bytes;
	const char *sqe_fw;
	const char *zap_fw;
};

struct a610_ops {
	uint32_t (*mmio_read)(void *ctx, uint32_t phys);
	void     (*mmio_write)(void *ctx, uint32_t phys, uint32_t val);
	void     (*delay_us)(void *ctx, uint32_t us);
};

struct a610_state {
	const struct a610_ops *ops;
	void     *ctx;
	bool      host_ring_sim_ready;
	bool      we_enabled_vddcx, we_enabled_vdd; /* never collapse a rail that was already on! */
	uint32_t  ring_gpu_va, sqe_gpu_va, sqe_bytes, rptr_gpu_va;
	uint32_t  wptr;
	uint32_t  last_seq;
};

const struct a610_arcturus_profile *sapphire_a610_profile(void);
int sapphire_a610_host_init(struct a610_state *st, const struct a610_ops *ops, void *ctx,
                            uint32_t ring_va, uint32_t ring_dwords, uint32_t sqe_va, uint32_t sqe_bytes, uint32_t rptr_va);
int sapphire_a610_host_stop(struct a610_state *st, bool force_quiesce);
int sapphire_a610_submit_ib1(struct a610_state *st, uint32_t *ring_cpu, uint32_t ib_va,
                             uint32_t ib_dwords, uint32_t cp_progress_va, uint32_t seq);

#endif
