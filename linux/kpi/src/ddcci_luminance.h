/* SPDX-License-Identifier: MIT */
/* MCCS continuous VCP 0x10 only. The transport must serialize this sequence. */
#ifndef LUOS_DDCCI_LUMINANCE_H
#define LUOS_DDCCI_LUMINANCE_H

struct ddcci_io {
	void *ctx;
	int (*xfer)(void *ctx, int read, unsigned char *buf, unsigned int len);
	void (*wait_ms)(unsigned int ms);
};

static unsigned char ddcci_xor(unsigned char seed, const unsigned char *p, unsigned int n)
{
	while (n--) seed ^= *p++;
	return seed;
}

static int ddcci_get_luminance(struct ddcci_io *io, unsigned int *cur, unsigned int *max)
{
	unsigned char req[] = {0x51, 0x82, 0x01, 0x10, 0};
	unsigned char reply[11] = {0};

	req[4] = ddcci_xor(0x6e, req, 4);
	if (io->xfer(io->ctx, 0, req, sizeof(req))) return -1;
	io->wait_ms(50);
	if (io->xfer(io->ctx, 1, reply, sizeof(reply))) return -1;
	if (reply[0] != 0x6e || reply[1] != 0x88 || reply[2] != 0x02 ||
	    reply[4] != 0x10 || ddcci_xor(0x50, reply, sizeof(reply))) return -1;
	if (reply[3] == 1) return -2; /* monitor reports unsupported VCP */
	if (reply[3] || reply[5] != 0) return -1;
	*max = ((unsigned int)reply[6] << 8) | reply[7];
	*cur = ((unsigned int)reply[8] << 8) | reply[9];
	return *max && *cur <= *max ? 0 : -1;
}

static int ddcci_set_luminance(struct ddcci_io *io, unsigned int pct)
{
	unsigned int cur, max, target, verify_max;
	unsigned char req[] = {0x51, 0x84, 0x03, 0x10, 0, 0, 0};
	int r;

	if (pct > 100) return -1;
	r = ddcci_get_luminance(io, &cur, &max);
	if (r) return r;
	target = (max * pct + 50u) / 100u;
	if (cur == target) return 0;
	req[4] = (unsigned char)(target >> 8);
	req[5] = (unsigned char)target;
	req[6] = ddcci_xor(0x6e, req, 6);
	if (io->xfer(io->ctx, 0, req, sizeof(req))) return -1;
	/* An I2C ACK alone is not proof the monitor accepted the setting. */
	for (int i = 0; i < 3; i++) {
		io->wait_ms(60);
		if (!ddcci_get_luminance(io, &cur, &verify_max) &&
		    verify_max == max && cur == target) return 0;
	}
	return -1;
}
#endif
