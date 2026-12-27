#include "sapphire_watchdog.h"

int sapphire_wdt_init(struct sapphire_wdt_state *st, uint64_t boot_id, uint32_t boot_deadline_s) {
	if (!st || boot_id == 0ull) return -1;
	if (boot_deadline_s < WDT_MIN_BOOT_DEADLINE_S || boot_deadline_s > WDT_MAX_BOOT_DEADLINE_S) return -2;
	st->boot_id = boot_id;
	st->boot_deadline_s = boot_deadline_s;
	st->warn_s = (boot_deadline_s > WDT_WARN_S) ? WDT_WARN_S : (boot_deadline_s > 15u ? boot_deadline_s - 15u : boot_deadline_s);
	st->boot_disarmed = false;
	st->warned = false;
	st->reset_triggered = false;
	st->home_steady_samples = 0u;
	st->home_prev_s = 0u;
	st->home_last_s = 0u;
	st->ssh_host_acked = false;
	st->ssh_last_s = 0u;
	st->runtime_hb_last_s = 0u;
	return 0;
}

int sapphire_wdt_report_ui(struct sapphire_wdt_state *st, uint64_t boot_id, int is_ui_locked, uint32_t now_s) {
	if (!st || boot_id != st->boot_id) return -1;
	if (is_ui_locked == 0) {
		if (st->home_steady_samples == 0u) {
			st->home_steady_samples = 1u;
			st->home_prev_s = now_s;
			st->home_last_s = now_s;
		} else if (now_s > st->home_last_s) {
			/* Reject stale previous sample: if gap > WDT_MAX_SIGNAL_AGE_S, restart steady pair */
			if ((now_s - st->home_last_s) > WDT_MAX_SIGNAL_AGE_S) {
				st->home_steady_samples = 1u;
				st->home_prev_s = now_s;
				st->home_last_s = now_s;
			} else {
				st->home_prev_s = st->home_last_s;
				st->home_last_s = now_s;
				if (st->home_steady_samples < 0xffffffffu) st->home_steady_samples++;
			}
		} else {
			/* Duplicate same-second or out-of-order timestamp does NOT advance steady count */
			return -2;
		}
	} else {
		/* Locked or unknown (-1) resets steady Home counter */
		st->home_steady_samples = 0u;
		st->home_prev_s = 0u;
		st->home_last_s = 0u;
	}
	return 0;
}

int sapphire_wdt_report_ssh_ack(struct sapphire_wdt_state *st, uint64_t boot_id, bool auth_ok, uint32_t now_s) {
	if (!st || boot_id != st->boot_id) return -1;
	st->ssh_host_acked = auth_ok;
	if (auth_ok) st->ssh_last_s = now_s;
	return 0;
}

int sapphire_wdt_heartbeat(struct sapphire_wdt_state *st, uint64_t boot_id, uint32_t now_s) {
	if (!st || boot_id != st->boot_id || !st->boot_disarmed) return -1;
	if (now_s < st->runtime_hb_last_s) return -2;
	st->runtime_hb_last_s = now_s;
	return 0;
}

enum wdt_action sapphire_wdt_tick(struct sapphire_wdt_state *st, uint32_t now_s) {
	if (!st) return WDT_ACT_RESET;
	if (st->reset_triggered) return WDT_ACT_RESET;

	if (!st->boot_disarmed) {
		/* Hard deadline MUST be enforced BEFORE disarm check so expired timers NEVER disarm */
		if (now_s >= st->boot_deadline_s) {
			st->reset_triggered = true;
			return WDT_ACT_RESET;
		}
		/* Both Home samples must be distinct timestamps (home_prev_s < home_last_s) AND both fresh */
		bool home_fresh = (st->home_steady_samples >= WDT_MIN_HOME_SAMPLES) &&
		                  (st->home_last_s > st->home_prev_s) &&
		                  (now_s >= st->home_last_s) &&
		                  ((now_s - st->home_prev_s) <= WDT_MAX_SIGNAL_AGE_S) &&
		                  ((now_s - st->home_last_s) <= WDT_MAX_SIGNAL_AGE_S);
		bool ssh_fresh  = st->ssh_host_acked &&
		                  (now_s >= st->ssh_last_s) &&
		                  ((now_s - st->ssh_last_s) <= WDT_MAX_SIGNAL_AGE_S);
		if (home_fresh && ssh_fresh) {
			st->boot_disarmed = true;
			st->runtime_hb_last_s = now_s;
			return WDT_ACT_DISARMED;
		}
		if (!st->warned && now_s >= st->warn_s) {
			st->warned = true;
			return WDT_ACT_WARN;
		}
		return WDT_ACT_CONTINUE;
	}

	/* Post-disarm runtime watchdog: never fully unprotected */
	if (now_s < st->runtime_hb_last_s || (now_s - st->runtime_hb_last_s) >= WDT_RUNTIME_HEARTBEAT_S) {
		st->reset_triggered = true;
		return WDT_ACT_RESET;
	}
	return WDT_ACT_CONTINUE;
}
