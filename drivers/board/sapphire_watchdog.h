/*
 * Dual-Condition Safe Boot & Runtime Watchdog State Machine for Redmi Note 13 (sapphire).
 *
 * ARCHITECTURAL NOTE (honesty boundary):
 *   - On Phase 12/13 RAM-only diagnostic boots, the active safety auto-reboot is the sealed P12
 *     loader's 45s CPU0 independent polling timer (outside XNU's CPU4-7 mask, NOT a PMIC HW WDT).
 *   - This module implements the dual-condition boot/runtime watchdog state machine verified in
 *     P13 ARMv8.0-A userspace and prepared for future full-iOS loader integration.
 *
 * SAFETY CONTRACT:
 *   - Hard deadline (now_s >= boot_deadline_s) is enforced BEFORE any disarm check so an expired
 *     timer can NEVER be disarmed.
 *   - Disarm requires BOTH conditions simultaneously fresh (age <= 15s) with matching boot_id:
 *       (A) SpringBoard Home unlocked (isUILocked == 0) across >= 2 DISTINCT timestamps
 *           (home_first_s < home_last_s) where BOTH timestamps are fresh (now_s - t <= 15s).
 *       (B) Host-verified live SSH authenticated challenge-response ACK (age <= 15s).
 *   - Post-disarm runtime heartbeat watchdog (60s) remains active forever.
 */
#ifndef SAPPHIRE_WATCHDOG_H
#define SAPPHIRE_WATCHDOG_H

#include <stdbool.h>
#include <stdint.h>

enum {
	WDT_DEFAULT_BOOT_DEADLINE_S = 210u,
	WDT_WARN_S                  = 180u,
	WDT_MAX_BOOT_DEADLINE_S     = 240u,
	WDT_MIN_BOOT_DEADLINE_S     = 45u,
	WDT_MAX_SIGNAL_AGE_S        = 15u,
	WDT_RUNTIME_HEARTBEAT_S     = 60u,
	WDT_MIN_HOME_SAMPLES        = 2u,
};

enum wdt_action {
	WDT_ACT_CONTINUE = 0,
	WDT_ACT_WARN     = 1,
	WDT_ACT_DISARMED = 2,
	WDT_ACT_RESET    = 3,
};

struct sapphire_wdt_state {
	uint64_t boot_id;
	uint32_t boot_deadline_s;
	uint32_t warn_s;
	bool     boot_disarmed;
	bool     warned;
	bool     reset_triggered;

	/* Condition A: SpringBoard Home screen (isUILocked == 0) with 2 distinct fresh timestamps */
	uint32_t home_steady_samples;
	uint32_t home_prev_s;
	uint32_t home_last_s;

	/* Condition B: Host-verified live SSH challenge-response ACK */
	bool     ssh_host_acked;
	uint32_t ssh_last_s;

	/* Post-disarm runtime heartbeat */
	uint32_t runtime_hb_last_s;
};

int sapphire_wdt_init(struct sapphire_wdt_state *st, uint64_t boot_id, uint32_t boot_deadline_s);
int sapphire_wdt_report_ui(struct sapphire_wdt_state *st, uint64_t boot_id, int is_ui_locked, uint32_t now_s);
int sapphire_wdt_report_ssh_ack(struct sapphire_wdt_state *st, uint64_t boot_id, bool auth_ok, uint32_t now_s);
int sapphire_wdt_heartbeat(struct sapphire_wdt_state *st, uint64_t boot_id, uint32_t now_s);
enum wdt_action sapphire_wdt_tick(struct sapphire_wdt_state *st, uint32_t now_s);

#endif
