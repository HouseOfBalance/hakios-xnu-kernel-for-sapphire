#ifndef SAPPHIRE_GENI_H
#define SAPPHIRE_GENI_H
static unsigned
sapphire_geni_read(void *bus, unsigned addr, uint8_t reg, uint8_t *buf, unsigned len)
{
	if (addr != 0x38 || !((reg == 1 && len == 62) ||
	    ((reg == 0xa3 || reg == 0x9f) && len == 1))) return 0;
	return darwin_geni_i2c_read_reg(bus, 0x38, reg, buf, len) ? 0 : len;
}

#endif
