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
 * Here are the registers, FIFOs, frames and commands, all in the emulator's
 * thread. The network is in cogs_net.c, with threads of its own, the disks are
 * in cogs_vol.c and the calls of the slot ROM in cogs_sp.c. Commands are
 * carried out and events of the network fetched when the Apple writes a byte
 * or looks at STATUS, BULK or the byte count (card_work), never inside a read
 * of DATA: a store with an index register reads DATA first, and that byte
 * must go back before anything else happens (cogs_io_write).
 *
 * cogs_link.c carries the frames of the Apple's own TCP/IP.
 *
 * These files know nothing of the emulator but slotcard.h, the network of
 * uthernet2.h and cfg_file_update_ptr(), so that tests/test_cogs.c can use
 * them alone. */

#ifdef _WIN32
# define _CRT_RAND_S			/* rand_s(), before stdlib.h */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "slotcard.h"
#include "cogs.h"
#include "cogs_link.h"
#include "cogs_net.h"
#include "cogs_vol.h"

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
/* What works here, for PING: hash and random always; with a network also
 * sockets, TLS, HTTP and JSON. Bit 7, the network tools, stays off: it
 * promises ICMP_PING and TRACEROUTE as well. */
#define CAPS_ALWAYS	(0x08 | 0x10)
#define CAPS_NET	(0x01 | 0x02 | 0x04 | 0x20)

#define TX_SIZE		4096	/* Apple to card */
#define RX_SIZE		16384	/* card to Apple */
#define MAX_PAYLOAD	2048	/* of a command */
#define REPLY_ROOM	512	/* no reply is longer, see also room_for() */
#define JSON_CHUNK	1024
#define PREFS_MAX	32
#define CARDCFG_LEN	22

/* CONTROL */
#define CTL_RESET	0x01
#define CTL_FLUSH_RX	0x04
#define CTL_FLUSH_TX	0x08
#define CTL_VIEWS	0x70	/* another view of $C800, or back to none */
#define CTL_WINDOW	0x80	/* the block window at $C800-$C9FF */

#define NO_SOCKET	0xff	/* in an ERROR event */

#define ONE_CYCLE	(1ULL << 16)	/* 1 MHz cycle in dfcyc units */

static int	g_slot;			/* where the card is now */
static int	g_log;			/* EMUBUDDY_COGS_LOG: print the frames */
static time_t	g_power_on;
static int	g_net;			/* this computer has libcurl */
static byte	*g_json;		/* a value for JSON_GET, going out */
static int	g_json_len, g_json_pos;
static int	g_no_room;		/* a command waits for room */

/* The disk commands that wait for the network, one for each unit */
static struct {
	int	op;			/* 0 = none */
	int	window, result;
	Vol_req	req;
} g_vol[COGS_UNITS];
static byte	g_window[512];		/* the block window */
static int	g_window_on, g_window_stores;
static int	g_unit;			/* what +D selected, 8 = the card */

/* The FIFOs. The counters only go up; the difference is what is queued. */
static byte	g_tx[TX_SIZE], g_rx[RX_SIZE];
static word32	g_tx_rd, g_tx_wr, g_rx_rd, g_rx_wr;
static word32	g_rx_error_end;		/* g_rx_wr after the last ERROR event */
static int	g_rx_error;		/* that event has not been read yet */
static word32	g_closed_end[COGS_SOCKETS];	/* after the CLOSED event */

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
	int	i;

	g_rx_rd = g_rx_wr;
	for(i = 0; i < COGS_SOCKETS; i++) {
		g_closed_end[i] = g_rx_wr;
	}
	free(g_json);
	g_json = 0;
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
	if(op == 0x03 || op == 0x04) {		/* a Wi-Fi password */
		n = 0;
	}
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

/* The ERROR event, for a command that can't be accepted (NO_SOCKET) or for a
 * web request that failed */
static void
send_error(int sock, int code, const char *msg)
{
	byte	buf[3 + 64];
	int	n = (int)strlen(msg);

	buf[0] = (byte)sock;
	buf[1] = (byte)code;
	buf[2] = (byte)n;
	memcpy(buf + 3, msg, n);
	send_frame(0x93, buf, 3 + n);
	g_rx_error_end = g_rx_wr;
	g_rx_error = 1;
}

static void
bad_frame(void)
{
	send_error(NO_SOCKET, E_BAD_FRAME, "bad length");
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

static word32
get32(const byte *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((word32)p[3] << 24);
}

/* The card has no radio: it is always joined to one network, the computer's
 * own, which it calls EmuBuddy. The addresses are those that the Uthernet II
 * and Marinetti see too (net_slirp.c); the card's is in cogs_link.c. */
#define NET_NAME	"EmuBuddy"
#define NET_RSSI	0xd8		/* -40 dBm */
static const byte g_net_mask[4] = { 255, 255, 255, 0 };

/* Link state for STATUS, NETINFO and the STATUS register: 0 down, 2 up */
static int
link_state(void)
{
	return g_net ? 2 : 0;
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

void
cogs_random(byte *p, int n)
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
	case 0x09: case 0x0a: case 0x0f: case 0x34: case 0x42: case 0x44:
	case 0x54:
	case 0x5a: case 0x68:
		return 1;
	}
	return 0;
}

/* HTTP: socket, flags, then the method and address with a length of one byte
 * and the header lines and body with a length of two */
static void
http_command(const byte *p, int n)
{
	Cogs_http	h;
	int	at = 2, code;

	memset(&h, 0, sizeof(h));
	if(n < 8 || p[0] >= COGS_SOCKETS) {
		bad_frame();
		return;
	}
	h.sock = p[0];
	h.flags = p[1];
	h.method_len = p[at++];
	h.method = p + at;
	at += h.method_len;
	if(at < n) {
		h.url_len = p[at++];
		h.url = p + at;
		at += h.url_len;
	}
	if(at + 2 <= n) {
		h.hdrs_len = p[at] | (p[at + 1] << 8);
		at += 2;
		h.hdrs = p + at;
		at += h.hdrs_len;
	}
	if(at + 2 <= n) {
		h.body_len = p[at] | (p[at + 1] << 8);
		at += 2;
		h.body = p + at;
		at += h.body_len;
	}
	if(at != n || !h.body || !h.method_len || !h.url_len) {
		bad_frame();
		return;
	}
	code = cogs_net_http(&h);
	if(code == E_SOCKET_STATE) {
		send_error(NO_SOCKET, code, "socket in use");
	} else if(code) {
		send_error(h.sock, code, cogs_error_text(code));
	}
}

/* JSON_GET. The value may be longer than the FIFO: json_work() sends it. */
static void
json_command(int sock, const byte *path, int n)
{
	const byte	*doc;
	byte	r[3];
	int	len;

	doc = cogs_net_retained(sock, &len);
	if(doc && cogs_json_find(doc, len, path, n, &g_json, &g_json_len)) {
		g_json_pos = 0;
		return;
	}
	r[0] = doc ? E_JSON_NOPATH : E_NO_RETAINED;
	r[1] = r[2] = 0;
	send_frame(0xb2, r, 3);
}

/* Sends what there is room for. 0 = there is more to come */
static int
json_work(void)
{
	byte	buf[3 + JSON_CHUNK];
	int	n;

	while(g_json) {
		if(RX_SIZE - rx_count() < 3 + sizeof(buf)) {
			return 0;
		}
		n = g_json_len - g_json_pos;
		if(n > JSON_CHUNK) {
			n = JSON_CHUNK;		/* not inside a character */
			while(n > JSON_CHUNK - 4 &&
				(g_json[g_json_pos + n] & 0xc0) == 0x80) {
				n--;
			}
		}
		buf[0] = 0;
		buf[1] = (byte)g_json_len;
		buf[2] = (byte)(g_json_len >> 8);
		memcpy(buf + 3, g_json + g_json_pos, n);
		send_frame(0xb2, buf, 3 + n);
		g_json_pos += n;
		if(g_json_pos >= g_json_len) {
			free(g_json);
			g_json = 0;
		}
	}
	return 1;
}

static int
unit_ok(int unit)
{
	return unit >= 1 && unit <= COGS_UNITS;
}

static int
put_url(byte *p, int unit)	/* its length, then the address */
{
	const char *url = cogs_vol_stored(unit);
	int	n = (int)strlen(url);

	n = (n > 255) ? 255 : n;
	p[0] = (byte)n;
	memcpy(p + 1, url, (size_t)n);
	return 1 + n;
}

/* VOL_OPEN, VOL_READ, VOL_WRITE, VOL_STAT. The reply is handle and result,
 * then the blocks (open), blocks and flags (status) or the block number and,
 * for a read, the data. volume_work() sends it when it is there. */
static void
volume_command(int op, const byte *p, int n)
{
	byte	r[7];
	int	unit = n ? p[0] : 0, ok, window = 0;
	word32	block = 0;

	memset(r, 0, sizeof(r));
	r[0] = (byte)unit;
	if(op == 0x50) {
		ok = n >= 3 && n == 3 + p[2];
	} else if(op == 0x5b) {
		ok = n == 1;
	} else {
		ok = n == 5 || n == 6 || (op == 0x57 && n == 5 + 512);
		if(op == 0x57 && n == 5) {
			ok = 0;
		}
		if(ok) {
			block = p[1] | (p[2] << 8) | (p[3] << 16) |
							((word32)p[4] << 24);
			memcpy(r + 2, p + 1, 4);
			window = n == 6 && (p[5] & 1);
			ok = op == 0x51 || n != 6 || window;
		}
	}
	r[1] = (!ok || unit >= COGS_UNITS) ? E_BAD_FRAME :
						g_vol[unit].op ? E_BUSY : 0;
	if(op == 0x57 && !r[1] && window && g_window_stores < 512) {
		r[1] = E_WIN_SHORT;
	}
	if(r[1]) {
		send_frame(op | 0x80, r, (op == 0x5b) ? 7 : 6);
		return;
	}
	g_vol[unit].op = op;
	g_vol[unit].window = window;
	if(op == 0x57) {
		memcpy(g_vol[unit].req.data, window ? g_window : p + 5, 512);
		g_window_stores = 0;
	}
	g_vol[unit].result = (op == 0x50) ?
			cogs_vol_open(&g_vol[unit].req, unit, p + 3, p[2]) :
			cogs_vol_begin(&g_vol[unit].req, op, unit, block);
}

/* Goes on with the disk commands and answers those that are done */
static void
volume_work(void)
{
	byte	r[6 + 512];
	word32	blocks;
	int	i, op, view, len;

	for(i = 0; i < COGS_UNITS; i++) {
		op = g_vol[i].op;
		if(op && g_vol[i].result == VOL_PENDING) {
			g_vol[i].result = cogs_vol_step(&g_vol[i].req);
		}
		if(!op || g_vol[i].result == VOL_PENDING || g_json ||
				RX_SIZE - rx_count() < 3 + sizeof(r) +
						2 * (REPLY_ROOM + 3)) {
			continue;
		}
		memset(r, 0, sizeof(r));
		r[0] = (byte)i;
		r[1] = (byte)g_vol[i].result;
		len = 6;
		if(op == 0x50 || op == 0x5b) {
			view = cogs_vol_view(i, &blocks);
			if(r[1] == 0) {
				put32(r + 2, blocks);
				r[6] = view & VIEW_READONLY;
			}
			len = (op == 0x5b) ? 7 : 6;
		} else {
			put32(r + 2, g_vol[i].req.block);
			if(op == 0x51 && r[1] == 0 && g_vol[i].window) {
				memcpy(g_window, g_vol[i].req.data, 512);
			} else if(op == 0x51 && r[1] == 0) {
				memcpy(r + 6, g_vol[i].req.data, 512);
				len = 6 + 512;
			}
		}
		g_vol[i].op = 0;
		send_frame(op | 0x80, r, len);
	}
}

static void
volumes_abort(void)		/* the commands, not the disks */
{
	int	i;

	for(i = 0; i < COGS_UNITS; i++) {
		g_vol[i].op = 0;
	}
	g_window_on = 0;
	g_window_stores = 0;
}

/* Byte streams. Every reply begins with the handle and the result. */
static void
stream_command(int op, const byte *p, int n, byte *r)
{
	Cogs_stream	st;
	word32	offset = 0;
	int	len = 2, wire = 0, max, flags = 0, level = 0, url;

	url = (op == 0x70 && n) ? p[0] : 0;
	if((op == 0x70) ? !url || (n != 1 + url && n != 5 + url && n != 6 + url) :
			n != ((op == 0x71) ? 3 : (op == 0x74) ? 5 : 1)) {
		bad_frame();
		return;
	}
	memset(r, 0, 12);
	r[0] = p[0];
	switch(op) {
	case 0x70:
		if(n > 1 + url) {
			offset = get32(p + 1 + url);
			wire = (n == 6 + url) ? p[5 + url] : 0;
		}
		/* The tool sets and pages of the real card are its own */
		r[0] = (url > 7 && !memcmp(p + 1, "tool://", 7)) ? 1 :
			(url > 6 && !memcmp(p + 1, "card:/", 6)) ? 3 : 0;
		r[1] = (byte)(r[0] ? E_UNSUPPORTED :
			cogs_net_stream_open(p + 1, url, offset, wire));
		if(r[1] == 0) {
			return;			/* the reply comes later */
		}
		break;
	case 0x71:
		max = p[1] | (p[2] << 8);
		if(max > COGS_STREAM_MAX) {
			max = COGS_STREAM_MAX;
		}
		n = 0;
		r[1] = (byte)cogs_net_stream_read(p[0], r + 6, max, &n, &flags,
								&level);
		r[2] = (byte)flags;
		r[3] = (byte)level;
		r[4] = (byte)n;
		r[5] = (byte)(n >> 8);
		len = 6 + n;
		break;
	case 0x72:
		r[1] = (byte)cogs_net_stream_close(p[0]);
		break;
	case 0x73:
		r[1] = (byte)cogs_net_stream_stat(p[0], &st);
		r[2] = (byte)st.state;
		r[3] = (byte)st.level;
		put32(r + 4, st.buffered);
		put32(r + 8, st.total);
		len = 12;
		break;
	case 0x74:
		r[1] = (byte)cogs_net_stream_seek(p[0], get32(p + 1));
		if(r[1] == 0) {
			return;
		}
		break;
	}
	send_frame(op | 0x80, r, len);
}

static void
command(int op, const byte *p, int n)
{
	static byte	big[6 + COGS_STREAM_MAX];
	byte	r[REPLY_ROOM], prefs[PREFS_MAX];
	word32	now = (word32)time(0);
	int	len = 0, i;

	log_frame("<-", op, p, n);
	if(op != 0x69) {
		cogs_vol_host((op == 0x6a && n == 1 && p[0] == 0) ? HOST_BOOT :
								HOST_CALL);
	}
	memset(r, 0, sizeof(r));
	if(takes_no_payload(op) && n != 0) {
		bad_frame();
		return;
	}
	switch(op) {
	case 0x00:	/* PING */
		r[0] = COGS_FW_MAJOR;
		r[1] = COGS_FW_MINOR;
		r[2] = COGS_PROTO;
		r[3] = CAPS_ALWAYS | (g_net ? CAPS_NET : 0);
		len = 4;
		break;
	case 0x01:	/* STATUS */
		r[0] = (byte)link_state();
		if(g_net) {
			memcpy(r + 1, g_cogs_ip, 4);
			r[5] = NET_RSSI;
		}
		r[8] = (byte)cogs_net_active();
		r[6] = 256 & 0xff;		/* free memory in KB, 9 temperature */
		r[7] = 256 >> 8;		/*  in 0.1 C, 11 slot millivolts: */
		r[9] = 250;			/*  there is no board to measure */
		r[11] = 5000 & 0xff;
		r[12] = 5000 >> 8;
		put32(r + 13, now - (word32)g_power_on);
		len = 17;
		break;
	case 0x02:	/* WIFI_SCAN: the one network, open */
		len = 1;
		if(g_net) {
			r[0] = 1;
			r[1] = NET_RSSI;
			r[3] = (byte)strlen(NET_NAME);
			memcpy(r + 4, NET_NAME, strlen(NET_NAME));
			len = 4 + r[3];
		}
		break;
	case 0x03:	/* WIFI_JOIN */
	case 0x04:	/* WIFI_SAVE. Every name will do, and a name or password
			 * is never kept. The Game Room joins without a name. */
		if(n < 2 || p[0] > 32 || n < 2 + p[0] ||
				p[1 + p[0]] > 63 || n != 2 + p[0] + p[1 + p[0]]) {
			bad_frame();
			return;
		}
		r[0] = g_net ? 0 : E_UNSUPPORTED;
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
			bad_frame();
			return;
		}
		store_hex(&g_cogs_prefs, p, n);
		len = 1;
		break;
	case 0x08:	/* NETINFO: without a link all of it is 0, and no name */
		r[0] = (byte)link_state();
		len = 29;
		if(g_net) {
			memcpy(r + 1, g_cogs_ip, 4);
			memcpy(r + 5, g_net_mask, 4);
			memcpy(r + 9, g_cogs_gate, 4);
			memcpy(r + 13, g_cogs_gate, 4);
			memcpy(r + 21, g_cogs_mac, 6);
			r[27] = NET_RSSI;
			r[28] = (byte)strlen(NET_NAME);
			memcpy(r + 29, NET_NAME, r[28]);
			len += r[28];
		}
		cogs_link_info(r + len);
		len += 6;
		break;
	case 0x09:	/* TLS_INFO */
		len = cogs_net_tls_info(r);
		break;
	case 0x0b:	/* RESOLVE */
	case 0x0c:	/* TCP_PING: the port comes first */
		i = (op == 0x0c) ? 2 : 0;
		if(n <= i || n - i > 255) {
			bad_frame();
			return;
		}
		r[0] = (byte)cogs_net_tool(op, i ? p[0] | (p[1] << 8) : 0,
								p + i, n - i);
		if(r[0] == 0) {
			return;			/* the reply comes later */
		}
		if(r[0] == E_BUSY) {
			send_error(NO_SOCKET, E_BUSY, "one at a time");
			return;
		}
		len = i ? 7 : 2;
		break;
	case 0x10:	/* CONNECT */
		if(n < 6 || p[0] >= COGS_SOCKETS || n != 5 + p[4]) {
			bad_frame();
			return;
		}
		i = cogs_net_connect(p[0], p[1], p[2] | (p[3] << 8), p + 5,
									p[4]);
		if(i == E_SOCKET_STATE) {
			send_error(NO_SOCKET, i, "socket in use");
		} else if(i) {
			r[0] = p[0];
			r[1] = (byte)i;
			send_frame(0x90, r, 2);
		}
		return;
	case 0x11:	/* SEND */
		if(n < 2 || p[0] >= COGS_SOCKETS) {
			bad_frame();
			return;
		}
		i = cogs_net_send(p[0], p + 1, n - 1);
		if(i == E_SOCKET_STATE) {
			send_error(NO_SOCKET, i, "socket not open");
		} else if(i) {
			r[0] = p[0];
			r[1] = (byte)i;
			send_frame(0x9a, r, 2);
		}
		return;
	case 0x12:	/* CLOSE */
		if(n != 1 || p[0] >= COGS_SOCKETS) {
			bad_frame();
			return;
		}
		if(cogs_net_close(p[0]) == 0) {
			r[0] = p[0];
			send_frame(0x92, r, 2);
			g_closed_end[p[0]] = g_rx_wr;
		} else if((int)(g_closed_end[p[0]] - g_rx_rd) <= 0) {
			send_error(NO_SOCKET, E_SOCKET_STATE,
							"socket not open");
		}
		/* else the server closed it just now, and the Apple finds that
		 * event. A second one would confuse its next connection. */
		return;
	case 0x20:	/* HTTP */
		http_command(p, n);
		return;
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
			bad_frame();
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
			send_error(NO_SOCKET, E_BAD_FRAME, "bad count");
			return;
		}
		cogs_random(r, p[0]);
		len = p[0];
		break;
	case 0x32:	/* JSON_GET */
		if(n < 2 || p[0] >= COGS_SOCKETS || n != 2 + p[1]) {
			bad_frame();
			return;
		}
		json_command(p[0], p + 2, p[1]);
		return;
	case 0x34:	/* NONCE_CANCEL: no scan ever runs */
		send_error(NO_SOCKET, E_SOCKET_STATE, "no scan");
		return;
	case 0x40:	/* LINK_OPEN */
		if(n != 1) {
			bad_frame();
			return;
		}
		r[0] = (byte)(g_net ? cogs_link_open(p[0]) : E_NOT_JOINED);
		len = 1;
		break;
	case 0x41:	/* LINK_FRAME */
		cogs_link_send(p, n);
		return;
	case 0x42:	/* LINK_CLOSE */
		cogs_link_close();
		len = 1;
		break;
	case 0x43:	/* LINK_IP */
		if(n != 4) {
			bad_frame();
			return;
		}
		r[0] = (byte)cogs_link_ip(p);
		len = 1;
		break;
	case 0x44:	/* LINK_POLL: a frame, or nothing */
		len = cogs_link_take(big, 1);
		send_frame(0xc4, big, len);
		return;
	case 0x6a:	/* SP_SCAN: no answer either. It is for the real card's
			 * ROM, see cogs_vol_host() above */
		return;
	case 0x70:	/* STREAM_OPEN */
	case 0x71:	/* STREAM_READ */
	case 0x72:	/* STREAM_CLOSE */
	case 0x73:	/* STREAM_STAT */
	case 0x74:	/* STREAM_SEEK */
		stream_command(op, p, n, big);
		return;
	/* $50-$5B always answer with their own opcode, so that a disk driver
	 * never waits in vain. */
	case 0x50:	/* VOL_OPEN */
	case 0x51:	/* VOL_READ */
	case 0x57:	/* VOL_WRITE */
	case 0x5b:	/* VOL_STAT */
		volume_command(op, p, n);
		return;
	case 0x52:	/* VOL_CLOSE: handle, result */
		r[0] = n ? p[0] : 0;
		r[1] = (n != 1 || p[0] >= COGS_UNITS) ? E_BAD_FRAME :
							cogs_vol_close(p[0]);
		len = 2;
		break;
	case 0x53:	/* VOL_URL_SET: for unit 1 */
		r[0] = (n < 1 || n != 1 + p[0]) ? E_BAD_FRAME :
					cogs_vol_mount_set(0, p + 1, p[0]);
		len = 1;
		break;
	case 0x54:	/* VOL_URL_GET */
		len = put_url(r, 0);
		break;
	case 0x55:	/* VOL_MOUNT_SET: unit from 1 */
		r[0] = (n < 2 || n != 2 + p[1] || !unit_ok(p[0])) ?
				E_BAD_FRAME :
				cogs_vol_mount_set(p[0] - 1, p + 2, p[1]);
		len = 1;
		break;
	case 0x56:	/* VOL_MOUNT_GET: result, unit, address */
	case 0x58:	/* VOL_SWITCHED: result, unit, switched */
	case 0x69:	/* VOL_EJECT: result, unit */
		r[1] = n ? p[0] : 0;
		len = (op == 0x69) ? 2 : 3;
		if(n != 1 || !unit_ok(p[0])) {
			r[0] = E_BAD_FRAME;
		} else if(op == 0x56) {
			len = 2 + put_url(r + 2, p[0] - 1);
		} else if(op == 0x58) {
			r[2] = (byte)cogs_vol_take_switched(p[0] - 1);
		} else {
			r[0] = (byte)cogs_vol_eject(p[0] - 1);
		}
		break;
	case 0x5a:	/* CAT_URL_GET: no address stored */
		len = 1;
		break;
	case 0x59:	/* CAT_URL_SET: there is no catalogue */
		r[0] = E_UNSUPPORTED;
		len = 1;
		break;
	case 0x67:	/* CARDCFG_SET: kept, but the computer has the network */
		if(n != CARDCFG_LEN) {
			bad_frame();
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
		send_error(NO_SOCKET, E_UNSUPPORTED, "not in EmuBuddy");
		return;
	}
	send_frame(op | 0x80, r, len);
}

/* The room that a command's reply may need, without its header */
static word32
room_for(int op)
{
	return (op == 0x71) ? 6 + COGS_STREAM_MAX :
		(op == 0x44) ? COGS_FRAME_MAX : REPLY_ROOM;
}

/* Carries out every complete command in the FIFO. One that finds no room for
 * its reply waits there until the Apple has read some; until then nothing else
 * goes into the FIFO either (g_no_room), or a fast server could fill it again
 * and again. */
static void
run_commands(void)
{
	static byte	payload[MAX_PAYLOAD];
	word32	have, len, i;
	int	op;

	g_no_room = 0;
	while(json_work() && (have = g_tx_wr - g_tx_rd) != 0 &&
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
			send_error(NO_SOCKET, E_BAD_FRAME, "too long");
			continue;
		}
		if(have < 3 + len) {
			return;
		}
		for(i = 0; i < len; i++) {
			payload[i] = tx_peek(3 + i);
		}
		if(RX_SIZE - rx_count() < room_for(op) + 3) {
			g_no_room = 1;
			return;
		}
		g_tx_rd += 3 + len;
		command(op, payload, (int)len);
	}
}

/* What the network has for the Apple. Room for two replies always stays free,
 * so that a fast server can't keep the Apple from closing its socket. */
static void
net_work(void)
{
	byte	buf[COGS_EVENT_MAX > COGS_FRAME_MAX ? COGS_EVENT_MAX :
							COGS_FRAME_MAX];
	int	op, len;

	/* frames of a link that is not polled */
	while(!g_json && !g_no_room && RX_SIZE - rx_count() >=
			3 + COGS_FRAME_MAX + 2 * (REPLY_ROOM + 3) &&
			(len = cogs_link_take(buf, 0)) != 0) {
		send_frame(0x96, buf, len);
	}
	while(!g_no_room && !g_json && RX_SIZE - rx_count() >=
				3 + COGS_EVENT_MAX + 2 * (REPLY_ROOM + 3)) {
		op = cogs_net_event(buf, &len);
		if(op < 0) {
			break;
		}
		if(op == 0x93) {
			send_error(buf[0], buf[1], cogs_error_text(buf[1]));
			continue;
		}
		send_frame(op, buf, len);
		if(op == 0x92) {
			g_closed_end[buf[0]] = g_rx_wr;
		}
	}
}

static void
card_work(void)
{
	run_commands();
	volume_work();
	net_work();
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
	word32	blocks;
	int	view;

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
		card_work();
		return cogs_status();
	case 0x2:	/* RXLO, and RXHI is held for the next read */
		card_work();
		g_rxhi = (byte)(rx_count() >> 8);
		return rx_count() & 0xff;
	case 0x3:
		return g_rxhi;
	case 0x4:	/* LINKQ: frames waiting for LINK_POLL */
		return (unsigned)cogs_link_queued();
	case 0x5:
		return COGS_ID;
	case 0x6:
		return COGS_PROTO;
	case 0x7:	/* BULK */
		card_work();
		return (rx_count() >= 512) ? 0xff : 0;
	case 0x8:	/* CDA */
		return g_cda;
	case 0x9:	/* VOLIO */
		return cogs_vol_count() & 0xff;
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
	default:	/* +D-+F: the unit that was selected. For the card
			 * itself bit 7 means a stream */
		view = (g_unit == 8 && cogs_net_streaming()) ? 0x80 : 0;
		blocks = 0;
		if(g_unit < COGS_UNITS) {
			view = cogs_vol_view(g_unit, &blocks);
		}
		return (reg == 0xf) ? (unsigned)view :
			(reg == 0xe) ? (blocks >> 8) & 0xff : blocks & 0xff;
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
		card_work();
		break;
	case 0x4:	/* CONTROL */
		if(val & CTL_RESET) {
			val |= CTL_FLUSH_RX | CTL_FLUSH_TX;
			g_cda = 0;
			cogs_net_reset();	/* a link stays open */
			volumes_abort();
		}
		if(val & (CTL_VIEWS | CTL_WINDOW)) {
			g_window_on = (val & CTL_WINDOW) != 0;
			g_window_stores = 0;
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
	case 0xd:
		g_unit = (int)(val & 0xff);
		break;
	case 0xe:	/* the program has seen that the disk is another one */
		if(g_unit < COGS_UNITS) {
			cogs_vol_take_switched(g_unit);
		}
		break;
	}
}

/* The slot ROM, our own. All it does is WDM $C7,$00, which EmuBuddy takes as a
 * call to smartport.c, and from there to cogs_sp.c: with V set for a start-up,
 * else with C clear for the ProDOS entry ($Cn0A) and C set for the SmartPort
 * entry ($Cn0D). The code is that of the hard disk card (config.c). As on the
 * real card, $Cn80 and $Cn83 are the entries that the last byte points to. */
static const byte g_rom[0x18] = {
	0xa2, 0x20, 0xa2, 0x00, 0xa2, 0x03, 0xc9, 0x00,	/* $Cn00 */
	0x80, 0x0c,			/* $Cn08: BRA $Cn16 */
	0x18, 0xb8, 0x70,		/* $Cn0A: CLC, CLV, BVS never */
	0x38, 0xb8,			/* $Cn0D: SEC, CLV */
	0x42, 0xc7, 0x00, 0x60,		/* $Cn0F: WDM, RTS */
	0x00, 0x00, 0xea,
	0xe2, 0x41			/* $Cn16: SEP #$41, V and C set */
};

static unsigned
cogs_rom_read(int off, unsigned long long dfcyc)
{
	(void)dfcyc;
	if(off < (int)sizeof(g_rom)) {
		return g_rom[off];
	}
	switch(off) {
	case 0x18:	return 0x70;	/* BVS $Cn0F */
	case 0x19:	return 0xf5;
	case 0x80:	return 0x80;	/* BRA $Cn0A */
	case 0x81:	return 0x88;
	case 0x83:	return 0x80;	/* BRA $Cn0D */
	case 0x84:	return 0x88;
	case 0xfb:	return 0x80;	/* takes extended SmartPort calls */
	case 0xfe:	return 0x17;	/* two drives; status, read, write */
	case 0xff:	return 0x80;	/* the ProDOS entry */
	}
	return 0;
}

/* $C800-$CFFF: the block window, when a program has switched it on */
static unsigned
cogs_exp_read(int off, unsigned long long dfcyc)
{
	(void)dfcyc;
	return (g_window_on && off < 512) ? g_window[off] : 0xff;
}

static void
cogs_exp_write(int off, unsigned val, unsigned long long dfcyc)
{
	(void)dfcyc;
	if(g_window_on && off < 512) {
		g_window[off] = (byte)val;
		g_window_stores++;
	}
}

/* The slot's RESET line. The settings and the disks stay. */
static void
cogs_reset(void)
{
	cogs_net_reset();
	cogs_link_close();
	volumes_abort();
	cogs_sp_reset();
	g_unit = 0;
	if(g_slot) {
		cogs_vol_host(HOST_BOOT);
	}
	tx_flush();
	rx_flush();
	g_cda = 0;
	g_rxhi = 0;
}

static Slot_card g_cogs_card = {
	"CoGS",
	cogs_io_read, cogs_io_write, cogs_rom_read,
	cogs_exp_read, cogs_exp_write, cogs_reset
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
	cogs_net_reset();
	cogs_link_close();
	cogs_vol_drop_all();
	if(slot) {
		g_net = cogs_net_start();
		g_log = getenv("EMUBUDDY_COGS_LOG") != 0;
		g_power_on = time(0);
		slot_card_set(slot, &g_cogs_card);	/* calls cogs_reset() */
		printf("cogs: in slot %d%s\n", slot,
				g_net ? "" : ", no network (no libcurl)");
	}
}

int
cogs_here(int slot)
{
	return slot && slot == g_slot;
}
