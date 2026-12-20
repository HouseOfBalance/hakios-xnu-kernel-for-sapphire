/* Part of the loader (included by run.c, not compiled alone): CPU 0 owns the watchdog. The split VM must hand off the same MPIDRs as Khaje. */
static int
sapphire_topology_valid(const uint64_t *ids, int count, int requested, int split)
{
	if (count != requested || (count != 3 && count != 4 && count != 7)) return 0;
	for (int i = 0; i < count; i++) {
		uint64_t expected = split && i >= 3 ? 0x100 + i - 3 : i + 1;
		if (ids[i] != expected) return 0;
	}
	return 1;
}
