/* The CoGS card (a2cogs.com): a network co-processor for the Apple II.
 *
 * Written from the public CoGS Technical Reference (firmware 1.53) and from
 * nothing else. "CoGS" is Rob Perissi's card; he agreed to this emulation.
 * The plan and what is still missing: docs/COGS_PLAN.md.
 *
 * The card has 16 registers and no memory of its own on the bus. The Apple
 * writes command frames into one FIFO and reads replies from another:
 *	opcode, length low, length high, payload
 * A reply has the opcode with bit 7 set. $90-$9F are events.
 *
 * This is phase 1: registers, FIFOs, frames and the commands that need no
 * network. All of it runs in the emulator's thread. The frame parser runs
 * when the Apple writes a byte or looks at STATUS or the byte count, never
 * inside a read of DATA: a store with an index register reads DATA first,
 * and that byte must go back before anything else happens (cogs_io_write).
 *
 * This file knows nothing of the emulator but slotcard.h and
 * cfg_file_update_ptr(), so that tests/test_cogs.c can use it alone. */

#ifdef _WIN32
# define _CRT_RAND_S			/* rand_s(), before stdlib.h */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "slotcard.h"
#include "cogs.h"

typedef unsigned char		byte;
typedef unsigned int		word32;
typedef unsigned long long	dword64;

void	cfg_file_update_ptr(char **strptr, const char *str, int need_update);

int	g_cogs_slot = 0;
char	*g_cogs_prefs = "";
char	*g_cogs_cardcfg = "";

#define COGS_ID		0xa2
#define COGS_PROTO	0x05	/* the register map and protocol version */
#define COGS_FW_MAJOR	1	/* the firmware whose documents this follows */
#define COGS_FW_MINOR	53
/* What works here, for PING: hash and random. A bit is added when its
 * commands are. */
#define COGS_CAPS	(0x08 | 0x10)

#define TX_SIZE		4096	/* Apple to card */
#define RX_SIZE		16384	/* card to Apple */
#define MAX_PAYLOAD	2048	/* of a command */
#define REPLY_ROOM	512	/* no reply so far is longer */
#define PREFS_MAX	32
#define CARDCFG_LEN	22

/* CONTROL */
#define CTL_RESET	0x01
#define CTL_FLUSH_RX	0x04
#define CTL_FLUSH_TX	0x08

/* Error codes, appendix A */
#define E_SOCKET_STATE	8
#define E_BAD_FRAME	10
#define E_UNSUPPORTED	11

#define ONE_CYCLE	(1ULL << 16)	/* 1 MHz cycle in dfcyc units */

static int	g_slot;			/* where the card is now */
static int	g_log;			/* EMUBUDDY_COGS_LOG: print the frames */
static time_t	g_power_on;

/* The FIFOs. The counters only go up; the difference is what is queued. */
static byte	g_tx[TX_SIZE], g_rx[RX_SIZE];
static word32	g_tx_rd, g_tx_wr, g_rx_rd, g_rx_wr;
static word32	g_rx_error_end;		/* g_rx_wr after the last ERROR event */
static int	g_rx_error;		/* that event has not been read yet */

static byte	g_rxhi, g_cda, g_sync;
static int	g_wide_reg;		/* 0xb or 0xc: where the last byte was popped */
static byte	g_wide_val;
static int	g_popped;		/* the last access popped a byte from DATA, */
static dword64	g_popped_dfcyc;		/*  at this time */

/* ---- FIFOs ---- */

static word32
rx_count(void)
{
	return g_rx_wr - g_rx_rd;
}

static byte
rx_pop(void)
{
	byte	val = g_rx[g_rx_rd % RX_SIZE];

	g_rx_rd++;
	return val;
}

static void
rx_flush(void)
{
	g_rx_rd = g_rx_wr;
	g_rx_error = 0;
	g_wide_reg = 0;
	g_popped = 0;
}

static void
tx_flush(void)		/* also starts the frame parser again */
{
	g_tx_rd = g_tx_wr;
	g_sync++;
}

static byte
tx_peek(word32 i)
{
	return g_tx[(g_tx_rd + i) % TX_SIZE];
}

static void
log_frame(const char *dir, int op, const byte *p, int n)
{
	int	i;

	if(!g_log) {
		return;
	}
	printf("cogs: %s %02x len %d:", dir, op, n);
	for(i = 0; i < n && i < 40; i++) {
		printf(" %02x", p[i]);
	}
	printf("%s\n", n > 40 ? " ..." : "");
	fflush(stdout);
}

/* Queues one frame for the Apple. There is always room: see run_commands() */
static void
send_frame(int op, const byte *p, int n)
{
	int	i;

	log_frame("->", op, p, n);
	g_rx[g_rx_wr++ % RX_SIZE] = (byte)op;
	g_rx[g_rx_wr++ % RX_SIZE] = (byte)n;
	g_rx[g_rx_wr++ % RX_SIZE] = (byte)(n >> 8);
	for(i = 0; i < n; i++) {
		g_rx[g_rx_wr++ % RX_SIZE] = p[i];
	}
}

/* The ERROR event for a command that can't be accepted */
static void
send_error(int code, const char *msg)
{
	byte	buf[3 + 64];
	int	n = (int)strlen(msg);

	buf[0] = 0xff;			/* no socket */
	buf[1] = (byte)code;
	buf[2] = (byte)n;
	memcpy(buf + 3, msg, n);
	send_frame(0x93, buf, 3 + n);
	g_rx_error_end = g_rx_wr;
	g_rx_error = 1;
}

/* ---- helpers ---- */

static void
put32(byte *p, word32 v)
{
	p[0] = (byte)v;
	p[1] = (byte)(v >> 8);
	p[2] = (byte)(v >> 16);
	p[3] = (byte)(v >> 24);
}

/* Link state for STATUS, NETINFO and the STATUS register: 0 down, 2 up. Down
 * until there are network commands (phase 2). */
static int
link_state(void)
{
	return 0;
}

static int
hex_digit(int c)
{
	return (c >= '0' && c <= '9') ? c - '0' :
		(c >= 'a' && c <= 'f') ? c - 'a' + 10 :
		(c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
}

/* Hex digits from the config to bytes; returns their number, 0 if damaged */
static int
from_hex(const char *s, byte *out, int max)
{
	int	n, hi, lo;

	for(n = 0; s && s[0]; n++, s += 2) {
		hi = hex_digit(s[0]);
		lo = hex_digit(s[1]);
		if(n >= max || hi < 0 || lo < 0) {
			return 0;
		}
		out[n] = (byte)(hi * 16 + lo);
	}
	return n;
}

static void
store_hex(char **setting, const byte *p, int n)
{
	char	buf[2 * PREFS_MAX + 1];
	int	i;

	buf[0] = 0;
	for(i = 0; i < n && i < PREFS_MAX; i++) {
		snprintf(buf + 2 * i, 3, "%02x", p[i]);
	}
	cfg_file_update_ptr(setting, buf, 1);
}

static void
random_bytes(byte *p, int n)
{
#if defined(_WIN32)
	unsigned int	v;
	int	i;

	for(i = 0; i < n; i++) {
		v = 0;
		rand_s(&v);
		p[i] = (byte)(v >> 8);
	}
#elif defined(__APPLE__)
	arc4random_buf(p, n);
#else
	FILE	*f = fopen("/dev/urandom", "rb");

	if(!f || fread(p, 1, n, f) != (size_t)n) {
		printf("cogs: no random numbers from the system\n");
		memset(p, 0, n);
	}
	if(f) {
		fclose(f);
	}
#endif
}

/* ---- SHA-256 (FIPS 180-4) ---- */

static const word32 g_sha_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
	0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
	0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
	0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
	0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
	0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
	0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
	0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
	0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROR(x, n)	(((x) >> (n)) | ((x) << (32 - (n))))

static void
sha256_block(word32 *h, const byte *p)
{
	word32	w[64], v[8], t1, t2;
	int	i;

	for(i = 0; i < 16; i++) {
		w[i] = ((word32)p[4*i] << 24) | (p[4*i + 1] << 16) |
					(p[4*i + 2] << 8) | p[4*i + 3];
	}
	for(; i < 64; i++) {
		w[i] = w[i-16] + w[i-7] +
			(ROR(w[i-15], 7) ^ ROR(w[i-15], 18) ^ (w[i-15] >> 3)) +
			(ROR(w[i-2], 17) ^ ROR(w[i-2], 19) ^ (w[i-2] >> 10));
	}
	memcpy(v, h, sizeof(v));
	for(i = 0; i < 64; i++) {
		t1 = v[7] + (ROR(v[4], 6) ^ ROR(v[4], 11) ^ ROR(v[4], 25)) +
			((v[4] & v[5]) ^ (~v[4] & v[6])) + g_sha_k[i] + w[i];
		t2 = (ROR(v[0], 2) ^ ROR(v[0], 13) ^ ROR(v[0], 22)) +
			((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
		memmove(&v[1], &v[0], 7 * sizeof(v[0]));
		v[4] += t1;
		v[0] = t1 + t2;
	}
	for(i = 0; i < 8; i++) {
		h[i] += v[i];
	}
}

static void
sha256(const byte *p, word32 n, byte *out)
{
	word32	h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
			0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	byte	last[128];
	word32	left = n, len;
	int	i;

	for(; left >= 64; left -= 64, p += 64) {
		sha256_block(h, p);
	}
	memset(last, 0, sizeof(last));
	memcpy(last, p, left);
	last[left] = 0x80;
	len = (left < 56) ? 64 : 128;
	for(i = 0; i < 4; i++) {		/* n is far below 2^29 */
		last[len - 1 - i] = (byte)((n * 8) >> (8 * i));
	}
	sha256_block(h, last);
	if(len == 128) {
		sha256_block(h, last + 64);
	}
	for(i = 0; i < 32; i++) {
		out[i] = (byte)(h[i / 4] >> (24 - 8 * (i % 4)));
	}
}

/* ---- commands ---- */

/* The commands without a payload: they must come without one */
static int
takes_no_payload(int op)
{
	switch(op) {
	case 0x00: case 0x01: case 0x02: case 0x05: case 0x06: case 0x08:
	case 0x09: case 0x0a: case 0x0f: case 0x34: case 0x44: case 0x54:
	case 0x5a: case 0x68:
		return 1;
	}
	return 0;
}

static void
command(int op, const byte *p, int n)
{
	byte	r[REPLY_ROOM], prefs[PREFS_MAX];
	word32	now = (word32)time(0);
	int	len = 0, i;

	log_frame("<-", op, p, n);
	memset(r, 0, sizeof(r));
	if(takes_no_payload(op) && n != 0) {
		send_error(E_BAD_FRAME, "bad length");
		return;
	}
	switch(op) {
	case 0x00:	/* PING */
		r[0] = COGS_FW_MAJOR;
		r[1] = COGS_FW_MINOR;
		r[2] = COGS_PROTO;
		r[3] = COGS_CAPS;
		len = 4;
		break;
	case 0x01:	/* STATUS */
		r[0] = (byte)link_state();
		r[6] = 256 & 0xff;		/* free memory in KB, 9 temperature */
		r[7] = 256 >> 8;		/*  in 0.1 C, 11 slot millivolts: */
		r[9] = 250;			/*  there is no board to measure */
		r[11] = 5000 & 0xff;
		r[12] = 5000 >> 8;
		put32(r + 13, now - (word32)g_power_on);
		len = 17;
		break;
	case 0x02:	/* WIFI_SCAN: the computer has the network, no radio here */
		len = 1;			/* 0 networks */
		break;
	case 0x03:	/* WIFI_JOIN */
	case 0x04:	/* WIFI_SAVE. A name and password are never kept */
		if(n < 2 || p[0] < 1 || p[0] > 32 || n < 2 + p[0] ||
				p[1 + p[0]] > 63 || n != 2 + p[0] + p[1 + p[0]]) {
			send_error(E_BAD_FRAME, "bad length");
			return;
		}
		r[0] = E_UNSUPPORTED;
		len = 1;
		break;
	case 0x05:	/* TIME */
		put32(r, now);
		len = 4;
		break;
	case 0x06:	/* PREFS_GET */
		len = 1 + from_hex(g_cogs_prefs, r + 1, PREFS_MAX);
		break;
	case 0x07:	/* PREFS_SET */
		if(n > PREFS_MAX) {
			send_error(E_BAD_FRAME, "bad length");
			return;
		}
		store_hex(&g_cogs_prefs, p, n);
		len = 1;
		break;
	case 0x08:	/* NETINFO: without a link all of it is 0, and no name */
		r[0] = (byte)link_state();
		len = 29 + 6;
		break;
	case 0x09:	/* TLS_INFO: no TLS session yet, three empty strings */
		len = 5;
		break;
	case 0x0a:	/* CARD_INFO: serial number 0, there is no board */
		put32(r + 9, 150000000);
		len = 13;
		break;
	case 0x0f:	/* LOCALTIME: seconds since 1904, with the zone from the
			 * settings (minutes, signed) */
		memset(prefs, 0, sizeof(prefs));
		from_hex(g_cogs_prefs, prefs, PREFS_MAX);
		r[0] = 1;
		r[1] = prefs[1];
		put32(r + 2, now + 2082844800u +
			(word32)((short)(prefs[2] | (prefs[3] << 8)) * 60));
		len = 6;
		break;
	case 0x30:	/* HASH */
		if(n < 3 || p[0] > 1 || (p[1] | (p[2] << 8)) != n - 3) {
			send_error(E_BAD_FRAME, "bad length");
			return;
		}
		sha256(p + 3, n - 3, r);
		if(p[0]) {
			byte	first[32];

			memcpy(first, r, 32);
			sha256(first, 32, r);
		}
		len = 32;
		break;
	case 0x31:	/* RANDOM */
		if(n != 1 || p[0] == 0) {
			send_error(E_BAD_FRAME, "bad count");
			return;
		}
		random_bytes(r, p[0]);
		len = p[0];
		break;
	case 0x34:	/* NONCE_CANCEL: no scan ever runs */
		send_error(E_SOCKET_STATE, "no scan");
		return;
	case 0x41:	/* LINK_FRAME */
	case 0x6a:	/* SP_SCAN: these two never get an answer */
		return;
	case 0x44:	/* LINK_POLL: nothing queued */
		break;
	/* $50-$5B always answer with their own opcode, so that a disk driver
	 * never waits in vain. No disks yet. */
	case 0x50:	/* VOL_OPEN: handle, result, blocks */
	case 0x51:	/* VOL_READ: handle, result, block */
	case 0x57:	/* VOL_WRITE */
	case 0x52:	/* VOL_CLOSE: handle, result */
	case 0x5b:	/* VOL_STAT: handle, result, blocks, flags */
		r[0] = n ? p[0] : 0;
		r[1] = E_UNSUPPORTED;
		if((op == 0x51 || op == 0x57) && n >= 5) {
			memcpy(r + 2, p + 1, 4);
		}
		len = (op == 0x52) ? 2 : (op == 0x5b) ? 7 : 6;
		break;
	case 0x54:	/* VOL_URL_GET: no address stored */
	case 0x5a:	/* CAT_URL_GET */
		len = 1;
		break;
	case 0x56:	/* VOL_MOUNT_GET: result, unit, no address */
	case 0x58:	/* VOL_SWITCHED: result, unit, not switched */
		r[0] = E_UNSUPPORTED;
		r[1] = n ? p[0] : 0;
		len = 3;
		break;
	case 0x53: case 0x55: case 0x59:	/* setting such an address */
		r[0] = E_UNSUPPORTED;
		len = 1;
		break;
	case 0x67:	/* CARDCFG_SET: kept, but the computer has the network */
		if(n != CARDCFG_LEN) {
			send_error(E_BAD_FRAME, "bad length");
			return;
		}
		store_hex(&g_cogs_cardcfg, p, n);
		len = 1;
		break;
	case 0x68:	/* CARDCFG_GET */
		i = from_hex(g_cogs_cardcfg, r + 1, CARDCFG_LEN);
		if(i != CARDCFG_LEN) {
			memset(r + 1, 0, CARDCFG_LEN);
		}
		len = 1 + CARDCFG_LEN;
		break;
	default:
		send_error(E_UNSUPPORTED, "not in EmuBuddy");
		return;
	}
	send_frame(op | 0x80, r, len);
}

/* Carries out every complete command in the FIFO. One that finds no room for
 * its reply waits there until the Apple has read some. */
static void
run_commands(void)
{
	static byte	payload[MAX_PAYLOAD];
	word32	have, len, i;
	int	op;

	while((have = g_tx_wr - g_tx_rd) != 0 &&
				RX_SIZE - rx_count() >= REPLY_ROOM + 3) {
		op = tx_peek(0);
		if(op == 0x76) {		/* PRN_CH: one byte, no length */
			if(have < 2) {
				return;
			}
			g_tx_rd += 2;		/* there is no printer */
			continue;
		}
		if(have < 3) {
			return;
		}
		len = tx_peek(1) | (tx_peek(2) << 8);
		if(len > MAX_PAYLOAD) {		/* only the header is dropped */
			g_tx_rd += 3;
			send_error(E_BAD_FRAME, "too long");
			continue;
		}
		if(have < 3 + len) {
			return;
		}
		for(i = 0; i < len; i++) {
			payload[i] = tx_peek(3 + i);
		}
		g_tx_rd += 3 + len;
		command(op, payload, (int)len);
	}
}

/* ---- registers ---- */

static unsigned
cogs_status(void)
{
	unsigned	val = 0;

	if(rx_count()) {
		val |= 0x80;
	}
	if(g_tx_wr - g_tx_rd < TX_SIZE) {
		val |= 0x40;
	}
	if(link_state() == 2) {
		val |= 0x10;
	}
	/* until the Apple has read the last ERROR event to its end */
	if(g_rx_error && (int)(g_rx_error_end - g_rx_rd) > 0) {
		val |= 0x08;
	}
	return val;
}

static unsigned
cogs_io_read(int reg, unsigned long long dfcyc)
{
	g_popped = 0;
	switch(reg) {
	case 0x0:	/* DATA */
		g_wide_reg = 0;
		if(rx_count() == 0) {
			return 0;
		}
		g_popped = 1;
		g_popped_dfcyc = dfcyc;
		return rx_pop();
	case 0x1:	/* STATUS */
		run_commands();
		return cogs_status();
	case 0x2:	/* RXLO, and RXHI is held for the next read */
		run_commands();
		g_rxhi = (byte)(rx_count() >> 8);
		return rx_count() & 0xff;
	case 0x3:
		return g_rxhi;
	case 0x4:	/* LINKQ: no frames from the network */
		return 0;
	case 0x5:
		return COGS_ID;
	case 0x6:
		return COGS_PROTO;
	case 0x7:	/* BULK */
		return (rx_count() >= 512) ? 0xff : 0;
	case 0x8:	/* CDA */
		return g_cda;
	case 0x9:	/* VOLIO: no disk has been read */
		return 0;
	case 0xa:
		return g_sync;
	case 0xb:	/* the wide window: +B and +C take turns. The same one */
	case 0xc:	/*  twice is an accelerator repeating itself */
		if(g_wide_reg == reg) {
			return g_wide_val;
		}
		if(rx_count() == 0) {
			g_wide_reg = 0;
			return 0;
		}
		g_wide_reg = reg;
		g_wide_val = rx_pop();
		return g_wide_val;
	default:	/* +D-+F: no unit is mounted, no stream is active
			 * (what is written to +D matters from phase 3 on) */
		return 0;
	}
}

static void
cogs_io_write(int reg, unsigned val, unsigned long long dfcyc)
{
	/* A store with an index register, sta DATA,x, reads DATA in the cycle
	 * before it writes. The byte that took goes back. A program's own read
	 * and write are 3 or more cycles apart at the IIgs's speed. */
	int	put_back = g_popped && dfcyc - g_popped_dfcyc < 2 * ONE_CYCLE;

	g_popped = 0;
	switch(reg) {
	case 0x0:
		if(put_back) {
			g_rx_rd--;
		}
		if(g_tx_wr - g_tx_rd < TX_SIZE) {
			g_tx[g_tx_wr++ % TX_SIZE] = (byte)val;
		}
		run_commands();
		break;
	case 0x4:	/* CONTROL. The $C800 bits have nothing to switch yet */
		if(val & CTL_RESET) {
			val |= CTL_FLUSH_RX | CTL_FLUSH_TX;
			g_cda = 0;
		}
		if(val & CTL_FLUSH_TX) {
			tx_flush();
		}
		if(val & CTL_FLUSH_RX) {
			rx_flush();
		}
		break;
	case 0x8:
		g_cda = (val == 0xa5) ? 0xa5 : 0;
		break;
	}
}

/* No slot ROM: the IIgs must not take the card for a disk (phase 3) */
static unsigned
cogs_rom_read(int off, unsigned long long dfcyc)
{
	(void)off;
	(void)dfcyc;
	return 0xff;
}

/* The slot's RESET line. The settings stay. */
static void
cogs_reset(void)
{
	tx_flush();
	rx_flush();
	g_cda = 0;
	g_rxhi = 0;
}

static Slot_card g_cogs_card = {
	"CoGS",
	cogs_io_read, cogs_io_write, cogs_rom_read, 0, 0, cogs_reset
};

void
cogs_attach(int slot)
{
	if(slot < 1 || slot > 7) {
		slot = 0;
	}
	if(g_slot == slot && (!slot || slot_card_get(slot) == &g_cogs_card)) {
		return;
	}
	if(g_slot && slot_card_get(g_slot) == &g_cogs_card) {
		slot_card_set(g_slot, 0);
	}
	g_slot = slot;
	if(slot) {
		g_log = getenv("EMUBUDDY_COGS_LOG") != 0;
		g_power_on = time(0);
		slot_card_set(slot, &g_cogs_card);	/* calls cogs_reset() */
		printf("cogs: in slot %d\n", slot);
	}
}
