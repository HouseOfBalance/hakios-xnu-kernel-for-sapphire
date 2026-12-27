/*
 * /dev/darwin-touch: a queue of touch samples (see sys/board/input.h).
 *
 * The node is open to every user, as the window server reading it (inject26.c, in backboardd) is
 * not root; but what goes through it is every touch on the screen, a passcode's among them, and
 * what is written to it is taken for touches. So:
 *   - only root writes (rwtouch, from the run's jobs or a shell): any other program's samples
 *     would be taps on whatever the screen shows -- an "Allow", a purchase -- refused with EPERM;
 *   - one program reads, the first to open the node for reading (the window server, at its
 *     start): a second gets EBUSY while the first is alive. Two readers would share the queue,
 *     each taking samples from the other -- touches lost to the screen -- and a second could be
 *     any application, watching the passcode typed. Root is let through (a look with rwtouch
 *     read, knowing that it takes them).
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/kauth.h>
#include <sys/proc.h>
#include <sys/board/input.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <pexpert/pexpert.h>

#include "kernel.h"

#define TOUCH_QUEUE     512             /* records; a power of two */

/*
 * Boot-arg touch_lat=1: for measuring how long a touch takes to reach the panel, a line for every
 * sample posted ("tl: p TYPE FINGER X Y at US", the time in microseconds of mach_absolute_time),
 * to be matched with the window server's lines about reading it (userland/src/inject.c), drawing
 * (eagl.c) and the display driver's about the frame (MiniIOMobileFramebuffer.cpp): see
 * tools/latency.py.
 */
static uint32_t touch_lat = 2;          /* 2: not yet looked up */

extern void loader_log_line(const char *line);

/*
 * A "tl:" line, for the kernel's drivers: into the loader's log as it is written -- the kernel's own
 * log keeps only the last of a run, and a live look at the loader's (BENCH_FOLLOW) then misses nothing.
 *
 * Boot-arg tl_console=1: into the kernel's console as well. In QEMU the loader's log is read only when the kernel
 * returns to it, and the shell's runs do not: the profiler's lines (darwin_prof=, "dprof:") are then on the serial port
 * as they come. Not for a phone, whose console is slow.
 */
void darwin_tl(const char *format, ...) __printflike(1, 2);

static uint32_t tl_console = 2;         /* 2: not yet looked up */

void
darwin_tl(const char *format, ...)
{
	char line[192];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	loader_log_line(line);
	if (tl_console == 2) {
		uint32_t on = 0;

		tl_console = PE_parse_boot_argn("tl_console", &on, sizeof(on)) && on != 0;
	}
	if (tl_console) {
		printf("%s", line);
	}
}

static bool
latency_lines(void)
{
	if (touch_lat == 2) {
		uint32_t on = 0;

		touch_lat = PE_parse_boot_argn("touch_lat", &on, sizeof(on)) && on != 0;
	}
	return touch_lat != 0;
}

static LCK_GRP_DECLARE(touch_lck_grp, "darwin-touch");
static LCK_MTX_DECLARE(touch_lock, &touch_lck_grp);

/*
 * the application processor's RPMh command slots (DRV2, TCS0): the touch driver's, the Wi-Fi's, the memory vote's -- and the
 * modem's rails (mpss.c), which take the SoC's lock for the same slots: one lock for all of them, soc.c's (two locks let
 * the modem and the others write one slot at once)
 */
extern lck_mtx_t darwin_rsc_lock;
void darwin_rpmh_lock(void) { lck_mtx_lock(&darwin_rsc_lock); }
void darwin_rpmh_unlock(void) { lck_mtx_unlock(&darwin_rsc_lock); }
static struct darwin_touch touch_queue[TOUCH_QUEUE];
static uint32_t touch_head, touch_tail;        /* read from head, add at tail */

/*
 * The way out when nothing else is at hand: five fingers held on the screen for a second and a
 * half end the run -- control goes back to the loader, as when loader_return_after expires.
 * Only a driver's fingers count, not samples a program writes to the device.
 */
#define EXIT_FINGERS    5
#define EXIT_HOLD_MS    1500

static thread_call_t exit_call;
static uint32_t fingers_down;           /* one bit for each finger a driver says is down */

static void
exit_hold_elapsed(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	printf("\n--- %d fingers held on the screen for %d ms: back to the loader ---\n", EXIT_FINGERS, EXIT_HOLD_MS);
	darwin_adreno_stop();
	loader_return();
}

/*
 * And when there is no loader to go back to -- its USB gone while the kernel runs on, which a modem run on
 * seven cores once did --: sysctl kern.darwin.restart_phone=1 (root) restarts the whole phone through
 * PSCI SYSTEM_RESET, into Android, where `reboot` would hand control to a loader that no longer answers.
 * The modem is shut down first, as at the end of a run.
 */
extern void psci_system_reset(void);
extern void darwin_mpss_stop(void);

static int
sysctl_restart_phone SYSCTL_HANDLER_ARGS
{
	int value = 0, error;

#pragma unused(oidp, arg1, arg2)
	error = sysctl_handle_int(oidp, &value, 0, req);
	if (error != 0 || req->newptr == USER_ADDR_NULL || value != 1) {
		return error;
	}
	printf("\n--- kern.darwin.restart_phone: the whole phone restarts (PSCI SYSTEM_RESET), into Android ---\n");
	darwin_mpss_stop();
	darwin_adreno_stop();
	psci_system_reset();
	return EIO;
}

SYSCTL_DECL(_kern_darwin);
#ifdef XNU_ARMV80
#include "mmio.h"
#include "spmi.h"
#include <vm/memory_types.h>
#include <pexpert/device_tree.h>
#include "board.h"
#include "kconfig.h"
#include "geni_i2c.h"
#include "sapphire_hw.h"

static bool
sapphire_resources(const char *name, void *out, unsigned len)
{
	DTEntry chosen;
	const void *value;
	unsigned size;
	if (SecureDTLookupEntry(NULL, "/chosen", &chosen) != kSuccess ||
	    SecureDTGetProperty(chosen, name, &value, &size) != kSuccess || size != len) return false;
	memcpy(out, value, len);
	return true;
}

static bool
sapphire_physical(void)
{
	const struct darwin_board *board = darwin_board();
	return board && !strcmp(board->name, "sapphire") && !darwin_board_has(DARWIN_HAS_VIRTIO);
}

int
darwin_sapphire_cp_open(struct a610_device *device, const struct sapphire_cp_lease *l)
{
	struct khaje_gpu_profile p;
	struct a610_supplies supplies;
	if (!sapphire_physical() || !device || !l ||
	    !sapphire_resources("sapphire-gpu-power", &supplies, sizeof(supplies)) ||
	    !sapphire_resources("sapphire-a610", &p, sizeof(p)) ||
	    l->physical != p.gpu || l->reg_bytes != p.gpu_bytes) return ENODEV;
	if (!a610_begin(device, &p, &supplies, &l->owner)) return device->held ? EBUSY : ENODEV;
	enum a610_result result = a610_attach(&device->queue, &p, true, l->regs, l->reg_bytes,
	    l->ring, l->ring_bytes, l->ring_va, l->scratch, l->scratch_bytes, l->scratch_va);
	if (result != A610_OK && !a610_end(device)) return EBUSY;
	return result == A610_OK ? 0 : result == A610_BUSY ? EBUSY : EINVAL;
}

int
darwin_sapphire_cp_close(struct a610_device *device)
{
	if (!device || !sapphire_physical()) return ENODEV;
	return a610_end(device) ? 0 : EBUSY;
}

int
darwin_sapphire_cp_write(struct a610_queue *q, const uint32_t *data, unsigned n, uint32_t seq)
{
	if (!q || !q->regs || !sapphire_physical()) return ENODEV;
	enum a610_result result = a610_submit(q, data, n, seq);
	return result == A610_OK ? 0 : result == A610_BUSY ? EBUSY : result == A610_LOST ? EIO : EINVAL;
}

int
darwin_sapphire_cp_finish(struct a610_queue *q, unsigned budget)
{
	if (!q || !q->regs || !sapphire_physical()) return ENODEV;
	if (!budget || budget > 100000) return EINVAL;
	enum a610_result result = a610_wait(q, budget);
	return result == A610_OK ? 0 : result == A610_TIMEOUT ? ETIMEDOUT : EIO;
}

#include "sapphire_geni.h"

static void
sapphire_post(void *sink, unsigned type, unsigned id, unsigned x, unsigned y)
{
	(void)sink;
	_Static_assert(N7_DOWN == DARWIN_TOUCH_DOWN && N7_MOVE == DARWIN_TOUCH_MOVE &&
	    N7_UP == DARWIN_TOUCH_UP, "Darwin touch ABI");
	darwin_touch_post(type, id, x, y);
}

#include "sapphire_panel.h"

/* Private, opt-in only. The caller owns the powered I/O rail, the
 * shared vote register and all five pads for the entire transaction. */
static uintptr_t
khaje_map(void *ctx, unsigned pa)
{
	(void)ctx;
	/* ml_io_map creates a permanent kernel entry. These temporary
	 * device windows are released by khaje_unmap after sampling. */
	return ml_io_map_unmappable(pa, K7_PAGE, VM_WIMG_IO);
}

static void
khaje_unmap(void *ctx, uintptr_t va)
{
	(void)ctx;
	ml_io_unmap(va, K7_PAGE);
}

static unsigned
khaje_read(void *ctx, uintptr_t va)
{
	(void)ctx;
	return rd(va);
}

static void
khaje_write(void *ctx, uintptr_t va, unsigned value)
{
	(void)ctx;
	wr(va, value);
	__asm__ volatile("dsb sy" ::: "memory");
}

static void
khaje_delay(void *ctx, unsigned us)
{
	(void)ctx;
	if (us >= 1000) sleep_us(us);
	else spin_us(us);
}

static const struct k7_ops khaje_io = { khaje_map, khaje_unmap, khaje_read, khaje_write, khaje_delay };

int
darwin_sapphire_a610_start(struct a610_engine *engine, struct a610_dma *dma,
    const struct a610_images *images)
{
	struct khaje_gpu_profile profile;
	struct a610_supplies supplies;
	struct a610_layout layout;
	struct a610_smmu policy;
	if (!sapphire_physical() || !engine ||
	    !sapphire_resources("sapphire-smmu", &policy, sizeof(policy)) ||
	    !sapphire_resources("sapphire-a610", &profile, sizeof(profile)) ||
	    !sapphire_resources("sapphire-gpu-power", &supplies, sizeof(supplies)) ||
	    !sapphire_resources("sapphire-gpu-mmio", &layout, sizeof(layout))) return ENODEV;
	if (a610_dma_start(engine, &profile, &supplies, &layout, &policy, &khaje_io, NULL, dma, images)) return 0;
	return engine->device.held ? EBUSY : ENXIO;
}

int
darwin_sapphire_fts_start(struct sapphire_panel *panel, bool exclusive, bool vio_ready)
{
	struct n7_resources p;
	struct n7_wiring w;
	struct k7_layout layout;
	if (!sapphire_physical() || !panel || !exclusive || !vio_ready ||
	    !sapphire_resources("sapphire-fts", &p, sizeof(p)) ||
	    !sapphire_resources("sapphire-se2", &w, sizeof(w)) ||
	    !sapphire_resources("sapphire-touch-mmio", &layout, sizeof(layout))) return ENODEV;
	if (sapphire_panel_start(panel, &p, &w, &layout, &khaje_io, NULL, exclusive, vio_ready,
	    sapphire_post, NULL)) return 0;
	return panel->worker.held || panel->hw.mapped ? EBUSY : ENXIO;
}

int
darwin_sapphire_fts_stop(struct sapphire_panel *panel)
{
	if (!panel) return ENODEV;
	return n7_suspend(&panel->worker) && k7_stop(&panel->hw) ? 0 : EBUSY;
}
unsigned
darwin_sapphire_fts_irq(struct sapphire_panel *panel, unsigned gpio)
{
	return panel ? n7_edge(&panel->worker, gpio) : 0;
}

int
darwin_sapphire_fts_poll(struct sapphire_panel *panel, unsigned ticket)
{
	if (!panel || !panel->worker.held) return ENODEV;
	if (!ticket && k7_pending(&panel->hw)) ticket = n7_edge(&panel->worker, 80);
	if (!ticket) return EAGAIN;
	if (n7_service(&panel->worker, ticket)) return 0;
	return panel->worker.held ? EAGAIN : EIO;
}
#if CONFIG_VIRTIO_INPUT
#include "sapphire_gpu_test.h"
#include "sapphire_bus_test.h"
#include "sapphire_cp_test.h"
#include "sapphire_fw_test.h"
#include "sapphire_dma_test.h"
#include "sapphire_power_test.h"
#include "sapphire_touch_test.h"
#include "sapphire_irq_test.h"
#include "sapphire_khaje_test.h"

static int
sysctl_sapphire_fts SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	struct n7_resources p;
	static unsigned started;
	if (proc_selfpid() != 1 || !darwin_board_has(DARWIN_HAS_VIRTIO)) return EPERM;
	if (!sapphire_resources("sapphire-fts", &p, sizeof(p)) || !n7_match(&p)) return ENODEV;
	uint32_t events = 7;
	if (!req->oldptr) return SYSCTL_OUT(req, &events, sizeof(events));
	if (__atomic_exchange_n(&started, 1, __ATOMIC_ACQUIRE)) return EBUSY;
	struct n7_wiring w;
	if (!sapphire_resources("sapphire-se2", &w, sizeof(w))) return ENODEV;
	struct k7_layout layout;
	if (!sapphire_resources("sapphire-touch-mmio", &layout, sizeof(layout))) return ENODEV;
	int failed = k7_run(&layout);
	if (!failed) {
		printf("PASS KHAJE GPIO WEST EAST GCC XO DFS AVDD reset restore\n");
		failed = n7_irq_run(&p, &w);
	}
	if (!failed) {
		printf("PASS SE2 IRQ80 sleep wake stale 10 contacts 9 rollbacks\n");
		failed = sapphire_fts_run(&p, sapphire_post);
	}
	if (failed) {
		printf("N7 fixture failed at %d\n", failed);
		return EIO;
	}
	return SYSCTL_OUT(req, &events, sizeof(events));
}
SYSCTL_PROC(_kern_darwin, OID_AUTO, sapphire_fts, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, sysctl_sapphire_fts, "I", "N7 report replay on virt only");

static int
sysctl_sapphire_a610 SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	static unsigned running;
	struct khaje_gpu_profile profile;
	uint32_t pixels[16];
	if (proc_selfpid() != 1 || !darwin_board_has(DARWIN_HAS_VIRTIO)) return EPERM;
	if (!sapphire_resources("sapphire-a610", &profile, sizeof(profile))) return ENODEV;
	if (__atomic_exchange_n(&running, 1, __ATOMIC_ACQUIRE)) return EBUSY;
	struct a610_supplies supplies;
	int failed = !sapphire_resources("sapphire-gpu-power", &supplies, sizeof(supplies));
	struct a610_layout layout;
	if (!failed) failed = !sapphire_resources("sapphire-gpu-mmio", &layout, sizeof(layout));
	if (!failed) failed = a610_bus_run(&layout);
	if (!failed) printf("PASS A610 GPUCC GCC 256 masks 8 votes rollback\n");
	if (!failed) failed = a610_power_run(&profile, &supplies);
	if (!failed) {
		printf("PASS CP A610 19 rollbacks 288 mutations reset TLBI epoch\n");
		failed = sapphire_gpu_run(&profile, pixels);
	}
	if (!failed) failed = a610_cp_run(&profile, &supplies, &layout, pixels);
	if (!failed) printf("PASS A610 SQE CP_ME_INIT PM4 fence reset TLBI\n");
	if (!failed) failed = sapphire_fw_test(pixels);
	if (!failed) printf("PASS A610 SQE and MDT staging bounds BSS overlap\n");
	struct a610_smmu policy;
	if (!failed) failed = !sapphire_resources("sapphire-smmu", &policy, sizeof(policy));
	if (!failed) failed = a610_dma_run(&profile, &supplies, &layout, &policy, pixels);
	if (!failed) printf("PASS A610 SMMU LPAE RO RW epoch reset TLBI rebind\n");
	__atomic_store_n(&running, 0, __ATOMIC_RELEASE);
	if (failed) {
		printf("A610 fixture failed at %d\n", failed);
		return EIO;
	}
	return SYSCTL_OUT(req, pixels, sizeof(pixels));
}
SYSCTL_PROC(_kern_darwin, OID_AUTO, sapphire_a610, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, sysctl_sapphire_a610, "S", "A610 RAM test on virt only");
#endif


#include "sapphire_observe.h"

static uintptr_t sapphire_ro_map(unsigned page) { return khaje_map(NULL, page); }
static void sapphire_ro_unmap(uintptr_t va) { khaje_unmap(NULL, va); }
static unsigned sapphire_ro_load(uintptr_t va) { return khaje_read(NULL, va); }
static uintptr_t sapphire_vm_page(unsigned page) { return page; }
static void sapphire_vm_put(uintptr_t page) { (void)page; }
static unsigned sapphire_vm_load(uintptr_t va) { return (unsigned)va ^ 0x12340000u; }

/* Exercise XNU's real device-map lifetime on QEMU's PL011 peripheral ID.
 * No Khaje address is mapped on virt. No UART data or control register. */
static bool
sapphire_vm_mapping_test(void)
{
	for (unsigned n = 0; n < 7; ++n) {
		uintptr_t va = sapphire_ro_map(0x09000000);
		if (!va) return false;
		unsigned id = sapphire_ro_load(va + 0xfe0);
		sapphire_ro_unmap(va);
		if ((id & 0xff) != 0x11) return false;
	}
	printf("P12 virt PL011 ID 0x11 map/unmap x7\n");
	return true;
}

/* Only init can request one bounded sample. No address, count or write
 * command comes from userspace. Both the board and loader have to agree. */
static int
sysctl_sapphire_observe SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	static const struct sapphire_ro board_io = { sapphire_ro_map, sapphire_ro_unmap, sapphire_ro_load };
	static const struct sapphire_ro vm_io = { sapphire_vm_page, sapphire_vm_put, sapphire_vm_load };
	static unsigned sampled;
	unsigned result[1 + SAPPHIRE_SAMPLES] = {0};
	struct n7_resources panel;
	struct n7_wiring wires;
	struct k7_layout pads;
	struct khaje_gpu_profile gpu;
	struct a610_layout clocks;
	char psci[4];
	if (proc_selfpid() != 1 || req->newptr) return EPERM;
	if (!req->oldptr) return SYSCTL_OUT(req, result, sizeof(result));
	if (req->oldlen != sizeof(result)) return EINVAL;
	if (!sapphire_resources("sapphire-observe", result, sizeof(unsigned)) ||
	    !sapphire_resources("psci-method", psci, sizeof(psci)) ||
	    !sapphire_resources("sapphire-fts", &panel, sizeof(panel)) || !n7_match(&panel) ||
	    !sapphire_resources("sapphire-se2", &wires, sizeof(wires)) || !n7_wired(&wires) ||
	    !sapphire_resources("sapphire-touch-mmio", &pads, sizeof(pads)) ||
	    pads.gcc != 0x1400000 || pads.gcc_size != 0x1f0000 || pads.tlmm != 0x400000 ||
	    pads.tlmm_size != 0xc00000 || pads.parent_spi != 227 || pads.trigger != 4 ||
	    pads.wrapper_size != 0x2000 ||
	    !sapphire_resources("sapphire-a610", &gpu, sizeof(gpu)) || !khaje_matches(&gpu) ||
	    !sapphire_resources("sapphire-gpu-mmio", &clocks, sizeof(clocks)) ||
	    clocks.gcc != pads.gcc || clocks.gcc_bytes != pads.gcc_size ||
	    clocks.gpucc != 0x5990000 || clocks.gpucc_bytes != 0x9000) return ENODEV;
	const struct sapphire_ro *io;
	if (result[0] == 2 && darwin_board_has(DARWIN_HAS_VIRTIO)) {
		io = &vm_io;
	} else if (result[0] == 1 && sapphire_physical() && !memcmp(psci, "smc", 4) &&
	    CONFIG_SAPPHIRE_RAM_ONLY && !CONFIG_TOUCH_FTS && !CONFIG_ADRENO_A6XX &&
	    !CONFIG_QCOM_UFS && !CONFIG_VIRTIO_BLK && !CONFIG_IOKIT_GPU) {
		io = &board_io;
	} else return ENODEV;
	if (__atomic_exchange_n(&sampled, 1, __ATOMIC_ACQUIRE)) return EBUSY;
	if (io == &vm_io && !sapphire_vm_mapping_test()) return EIO;
	if (!sapphire_observe(io, result + 1)) return EIO;
	return SYSCTL_OUT(req, result, sizeof(result));
}
SYSCTL_PROC(_kern_darwin, OID_AUTO, sapphire_observe, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, sysctl_sapphire_observe, "S", "One read-only Khaje GCC and TLMM sample");

extern uint32_t gic_v3_sapphire_status(void);

static int
sysctl_sapphire_smp SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	if (proc_selfpid() != 1) {
		return EPERM;
	}
	uint32_t status = gic_v3_sapphire_status();
	return SYSCTL_OUT(req, &status, sizeof(status));
}
SYSCTL_PROC(_kern_darwin, OID_AUTO, sapphire_smp, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, sysctl_sapphire_smp, "I", "Khaje GICR, timer and SGI masks by MPIDR, then PPI");

/* PM7250B on SPMI SID 2, peripheral 0x48. Read LAST_ADC_V only.
 * This is a voltage sample, not state of charge or a charging policy. */
static int
sysctl_sapphire_voltage SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	static struct darwin_spmi gauge;
	static int channel = -2;
	const struct darwin_board *board = darwin_board();
	if (proc_selfpid() != 1 || !board || strcmp(board->name, "sapphire") ||
	    board->spmi.core != 0x1c40000 || board->spmi.observer != 0x3e00000 ||
	    board->spmi.channels != 0) return ENODEV;
	if (channel == -2) {
		channel = -1;
		if (darwin_spmi_map(&gauge) && gauge.version >= ARB_VERSION_5 && gauge.version < ARB_VERSION_7)
			channel = darwin_spmi_find(&gauge, 0x248, NULL);
	}
	if (channel < 0) return ENXIO;
	uint8_t bytes[2];
	darwin_spmi_lock();
	const char *error = darwin_spmi_read(darwin_spmi_observer(&gauge, channel), 0xc0, bytes, 2);
	darwin_spmi_unlock();
	if (error) return EIO;
	uint32_t raw = bytes[0] | ((uint32_t)bytes[1] << 8);
	uint32_t mv = (uint32_t)((raw * 194637ull + 500000) / 1000000);
	if (mv < 2000 || mv > 5000) return ERANGE;
	return SYSCTL_OUT(req, &mv, sizeof(mv));
}
SYSCTL_PROC(_kern_darwin, OID_AUTO, sapphire_voltage, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, sysctl_sapphire_voltage, "I", "PM7250B last ADC battery voltage in mV");

/* Single consumer (PID 1), single producer (loader on CPU0). Publish each
 * completed transfer with a release store, including the initial ready flag. */
static struct {
	char magic[16];
	uint32_t state, length;
	char command[256], reply[16384];
} __attribute__((aligned(64))) sapphire_box = { .magic = "SAPPADBXCONSOLE1" };

static int
sysctl_sapphire_console SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	if (proc_selfpid() != 1) return EPERM;
	uint32_t state = __atomic_load_n(&sapphire_box.state, __ATOMIC_ACQUIRE);
	int error;
	if (req->newptr != USER_ADDR_NULL) {
		if (state != 3 || !req->newlen || req->newlen > sizeof(sapphire_box.reply)) return EINVAL;
		error = SYSCTL_IN(req, sapphire_box.reply, req->newlen);
		if (!error) {
			sapphire_box.length = (uint32_t)req->newlen;
			__atomic_store_n(&sapphire_box.state, 4, __ATOMIC_RELEASE);
		}
		return error;
	}
	if (req->oldptr == USER_ADDR_NULL || req->oldlen < sizeof(sapphire_box.command)) return EINVAL;
	extern void sapphire_timer_report(void);
	if (!state || state == 2) sapphire_timer_report();
	if (!state) {
		__atomic_store_n(&sapphire_box.state, 1, __ATOMIC_RELEASE);
	}
	if (state != 2) return EBUSY;
	error = SYSCTL_OUT(req, sapphire_box.command, sizeof(sapphire_box.command));
	if (!error) __atomic_store_n(&sapphire_box.state, 3, __ATOMIC_RELEASE);
	return error;
}
SYSCTL_PROC(_kern_darwin, OID_AUTO, sapphire_console, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, sysctl_sapphire_console, "S,sapphire_console", "RAM console for PID 1");
#endif
SYSCTL_PROC(_kern_darwin, OID_AUTO, restart_phone, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_restart_phone, "I", "1: restart the whole phone (PSCI SYSTEM_RESET), into Android");

/* With touch_lock held. */
static void
count_fingers(uint32_t type, uint32_t finger)
{
	int before = __builtin_popcount(fingers_down), now;
	uint64_t deadline;

	if (finger >= 32 || exit_call == NULL || (type != DARWIN_TOUCH_DOWN && type != DARWIN_TOUCH_UP)) {
		return;
	}
	if (type == DARWIN_TOUCH_DOWN) {
		fingers_down |= 1u << finger;
	} else {
		fingers_down &= ~(1u << finger);
	}
	now = __builtin_popcount(fingers_down);
	if (now >= EXIT_FINGERS && before < EXIT_FINGERS) {
		clock_interval_to_deadline(EXIT_HOLD_MS, NSEC_PER_MSEC, &deadline);
		thread_call_enter_delayed(exit_call, deadline);
	} else if (now < EXIT_FINGERS && before >= EXIT_FINGERS) {
		thread_call_cancel(exit_call);
	}
}

extern void darwin_cpufreq_hint(void);         /* board/cpufreq.c */

static void
touch_post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y, bool from_driver)
{
	struct darwin_touch *t;

	darwin_cpufreq_hint();          /* (the interface is about to move: board/cpufreq.c GOV_HINT_MS) */

	lck_mtx_lock(&touch_lock);
	if (touch_tail - touch_head == TOUCH_QUEUE) {
		touch_head++;                   /* nobody reads: drop the oldest */
	}
	t = &touch_queue[touch_tail++ % TOUCH_QUEUE];
	t->time = mach_absolute_time();
	if (latency_lines()) {
		uint64_t ns;

		absolutetime_to_nanoseconds(t->time, &ns);
		darwin_tl("tl: p %u %u %u %u at %llu\n", type, finger, x, y, ns / 1000);
	}
	t->type = type;
	t->finger = finger;
	t->x = x > 65535 ? 65535 : x;
	t->y = y > 65535 ? 65535 : y;
	if (from_driver) {
		count_fingers(type, finger);
	}
	lck_mtx_unlock(&touch_lock);
	wakeup(&touch_queue);
}

/* when a finger last touched the screen, in absolute time */
uint64_t darwin_touch_last;

void
darwin_touch_post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	darwin_touch_last = mach_absolute_time();
	touch_post(type, finger, x, y, true);
}

/* the program reading the queue (its process ID), 0: none yet; with touch_lock held */
static int touch_reader;

static bool
touch_root(void)
{
	return suser(kauth_cred_get(), NULL) == 0;
}

static int
touch_open(__unused dev_t dev, int flags, __unused int devtype, __unused struct proc *p)
{
	int me = proc_selfpid(), held = 0, error = 0;

	if ((flags & FWRITE) != 0 && !touch_root()) {
		return EPERM;
	}
	if ((flags & FREAD) == 0 || touch_root()) {
		return 0;
	}
	lck_mtx_lock(&touch_lock);
	if (touch_reader != 0 && touch_reader != me) {
		proc_t reader = proc_find(touch_reader);

		if (reader != NULL) {
			proc_rele(reader);
			held = touch_reader;
			error = EBUSY;
		}
	}
	if (error == 0) {
		touch_reader = me;      /* (the one before gone: its process ended without the node's last close) */
	}
	lck_mtx_unlock(&touch_lock);
	if (error != 0) {
		printf("darwin-touch: pid %d may not read the touches: pid %d does\n", me, held);
	}
	return error;
}

/* (the node's last close: nobody has it open any more) */
static int
touch_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	lck_mtx_lock(&touch_lock);
	touch_reader = 0;
	lck_mtx_unlock(&touch_lock);
	return 0;
}

static int
touch_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct darwin_touch t;
	int error = 0, moved = 0;

	if (uio_resid(uio) < (user_ssize_t)sizeof(t)) {
		/* (room for no record: refused at once, not slept on until a touch and then answered as the end of the file) */
		return EINVAL;
	}
	lck_mtx_lock(&touch_lock);
	while (touch_head == touch_tail) {
		error = msleep(&touch_queue, &touch_lock, PZERO | PCATCH, "darwin-touch", NULL);
		if (error) {
			lck_mtx_unlock(&touch_lock);
			return error;
		}
	}
	while (touch_head != touch_tail && uio_resid(uio) >= (user_ssize_t)sizeof(t)) {
		t = touch_queue[touch_head++ % TOUCH_QUEUE];
		lck_mtx_unlock(&touch_lock);
		error = uiomove((caddr_t)&t, sizeof(t), uio);
		lck_mtx_lock(&touch_lock);
		if (error) {
			break;
		}
		moved++;
	}
	lck_mtx_unlock(&touch_lock);
	return moved ? 0 : error;
}

static int
touch_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct darwin_touch t;
	int error = 0;

	if (!touch_root()) {
		return EPERM;           /* (also for a descriptor root opened and handed on) */
	}
	while (uio_resid(uio) >= (user_ssize_t)sizeof(t)) {
		error = uiomove((caddr_t)&t, sizeof(t), uio);
		if (error) {
			break;
		}
		if (t.type < DARWIN_TOUCH_DOWN || t.type > DARWIN_BUTTON_UP) {
			return EINVAL;
		}
		touch_post(t.type, t.finger, t.x, t.y, false);
	}
	return error;
}

static const struct cdevsw touch_cdevsw = {
	.d_open = touch_open, .d_close = touch_close, .d_read = touch_read, .d_write = touch_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

void
darwin_input_init(void)
{
	int major = cdevsw_add(-1, &touch_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "darwin-touch") == NULL) {
		printf("darwin-touch: cannot create the device\n");
	}
	exit_call = thread_call_allocate(exit_hold_elapsed, NULL);
}
