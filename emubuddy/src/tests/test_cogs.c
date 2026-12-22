/* Host test for the CoGS card (cogs.c), driven through its registers. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../slotcard.h"
#include "../cogs.h"

typedef unsigned char byte;

static Slot_card *g_card;
static unsigned long long g_now = 1000ULL << 16;
static int	g_checks, g_failed;

/* what cogs.c needs from the emulator */
void
slot_card_set(int slot, Slot_card *card)
{
	(void)slot;
	g_card = card;
	if(card) {
		card->reset();
	}
}

Slot_card *
slot_card_get(int slot)
{
	(void)slot;
	return g_card;
}

void
cfg_file_update_ptr(char **strptr, const char *str, int need_update)
{
	(void)need_update;
	*strptr = strdup(str);
}

#define CHECK(c)	check((c) != 0, #c, __LINE__)
static void
check(int ok, const char *what, int line)
{
	g_checks++;
	if(!ok) {
		g_failed++;
		printf("line %d FAILED: %s\n", line, what);
	}
}

static int
rd(int reg)
{
	g_now += 5ULL << 16;
	return (int)g_card->io_read(reg, g_now);
}

static void
wr(int reg, int val)
{
	g_now += 5ULL << 16;
	g_card->io_write(reg, val, g_now);
}

/* sta DATA,x: reads DATA one cycle before it writes */
static void
wr_indexed(int val)
{
	rd(0);
	g_now += 1ULL << 16;
	g_card->io_write(0, val, g_now);
}

static void
frame(int op, const void *payload, int n)
{
	const byte	*p = payload;
	int	i;

	wr(0, op);
	wr(0, n & 0xff);
	wr(0, n >> 8);
	for(i = 0; i < n; i++) {
		wr(0, p[i]);
	}
}

static byte	g_buf[20000];
static int	g_len;

/* Reads one frame into g_buf, g_len; returns its opcode, -1 if there is none */
static int
get(void)
{
	int	op, i;

	if(!(rd(1) & 0x80)) {
		return -1;
	}
	op = rd(0);
	g_len = rd(0);
	g_len |= rd(0) << 8;
	for(i = 0; i < g_len; i++) {
		if(!(rd(1) & 0x80)) {
			return -2;
		}
		g_buf[i] = (byte)rd(0);
	}
	return op;
}

static int
error_code(void)	/* the next frame is an ERROR event: its code */
{
	return (get() == 0x93 && g_buf[0] == 0xff && g_len == 3 + g_buf[2]) ?
							g_buf[1] : -1;
}

static unsigned
get32(const byte *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24);
}

static void
hex(const char *s, byte *out)
{
	unsigned	v;

	for(; *s; s += 2) {
		sscanf(s, "%2x", &v);
		*out++ = (byte)v;
	}
}

static int
is_ping(void)		/* the next frame is the answer to a PING */
{
	return get() == 0x80 && g_len == 4 && g_buf[0] == 1 &&
			g_buf[1] == 53 && g_buf[2] == 5 && g_buf[3] == 0x18;
}

static void
test_registers(void)
{
	int	i, n, sync;

	CHECK(rd(5) == 0xa2);
	CHECK(rd(6) == 5);
	CHECK(rd(1) == 0x40);
	CHECK(rd(0) == 0);
	wr(0xd, 8);			/* the card's state: no stream */
	CHECK(rd(0xf) == 0);
	wr(8, 0xa5);
	CHECK(rd(8) == 0xa5);
	wr(8, 1);
	CHECK(rd(8) == 0);
	CHECK(g_card->rom_read(1, g_now) != 0x20);	/* not a disk */

	/* the count, the wide window and its guard */
	frame(0, 0, 0);
	CHECK(rd(2) == 7);
	CHECK(rd(3) == 0);
	CHECK(rd(0xb) == 0x80);
	CHECK(rd(0xb) == 0x80);		/* repeated: the same byte again */
	CHECK(rd(0xc) == 4);
	CHECK(rd(0xc) == 4);
	CHECK(rd(0xb) == 0);
	CHECK(rd(2) == 4);
	for(i = 0; i < 4; i++) {
		rd(0);
	}
	CHECK(rd(1) == 0x40);

	/* BULK, and RXHI stays as it was at the last RXLO */
	for(i = 0; i < 74; i++) {	/* 74 * 7 = 518 bytes */
		CHECK(rd(7) == ((i * 7 >= 512) ? 0xff : 0));
		frame(0, 0, 0);
	}
	CHECK(rd(7) == 0xff);
	CHECK(rd(2) == (518 & 0xff));
	for(i = 0; i < 100; i++) {
		rd(0);
	}
	CHECK(rd(3) == 2);
	CHECK(rd(2) == 418 - 256 && rd(3) == 1);

	/* flushes and reset */
	sync = rd(0xa);
	wr(4, 4);
	CHECK(rd(1) == 0x40);
	CHECK(rd(0xa) == sync);
	wr(0, 0x31);			/* half a command, then start again */
	wr(4, 8);
	CHECK(rd(0xa) == ((sync + 1) & 0xff));
	frame(0, 0, 0);
	CHECK(is_ping());
	frame(0, 0, 0);
	wr(0, 0x31);
	wr(4, 1);
	CHECK(rd(1) == 0x40);
	frame(0, 0, 0);
	CHECK(is_ping());
	wr(8, 0xa5);
	frame(0, 0, 0);
	g_card->reset();
	CHECK(rd(8) == 0 && rd(1) == 0x40);

	/* the answers fill their FIFO: later commands wait, none is lost */
	n = 0;
	for(i = 0; i < 5000 && (rd(1) & 0x40); i++) {
		frame(0, 0, 0);
		n++;
	}
	CHECK(n > 3500 && n < 3700);	/* both FIFOs full: TX_READY went off */
	for(i = 0; i < n; i++) {
		if(!is_ping()) {
			break;
		}
	}
	CHECK(i >= n - 1);		/* the last may have lacked room */
	wr(4, 1);
}

static void
test_indexed_store(void)
{
	/* nothing queued: nothing goes back */
	wr_indexed(0);
	wr_indexed(0);
	wr_indexed(0);
	/* now an answer is queued, and each byte of the next command reads */
	wr_indexed(0x31);
	wr_indexed(1);
	wr_indexed(0);
	wr_indexed(9);
	CHECK(is_ping());
	CHECK(get() == 0xb1 && g_len == 9);
	CHECK(rd(1) == 0x40);

	/* a program's own read and write, 3 cycles apart: the byte is gone */
	frame(0, 0, 0);
	CHECK(rd(0) == 0x80);
	g_now += 3ULL << 16;
	g_card->io_write(0, 0, g_now);
	CHECK(rd(0) == 4);
	wr(4, 1);

	/* another register in between: no store does that */
	frame(0, 0, 0);
	CHECK(rd(0) == 0x80);
	g_card->io_read(1, g_now);
	g_card->io_write(0, 0, g_now + (1ULL << 16));
	CHECK(rd(0) == 4);
	wr(4, 1);
}

static void
test_frames(void)
{
	byte	b[2100];
	int	i;

	memset(b, 0, sizeof(b));
	/* too long: only the header is dropped */
	wr(0, 0x30);
	wr(0, 0x01);
	wr(0, 0x08);			/* 2049 */
	CHECK(rd(1) & 0x08);
	frame(0, 0, 0);
	CHECK(error_code() == 10);
	CHECK((rd(1) & 0x08) == 0);	/* read, so the error bit is off */
	CHECK(is_ping());
	/* a full-size command */
	b[1] = 2045 & 0xff;
	b[2] = 2045 >> 8;
	frame(0x30, b, 2048);
	CHECK(get() == 0xb0 && g_len == 32);
	/* an error waiting behind an answer */
	frame(0, 0, 0);
	frame(0x7f, 0, 0);
	CHECK(rd(1) & 0x08);
	CHECK(is_ping());
	CHECK(rd(1) & 0x08);
	CHECK(error_code() == 11);
	CHECK(rd(1) == 0x40);
	frame(0x7f, 0, 0);
	wr(4, 4);
	CHECK(rd(1) == 0x40);
	/* PRN_CH has no length and no answer */
	wr(0, 0x76);
	wr(0, 'A');
	frame(0, 0, 0);
	CHECK(is_ping());
	/* a wrong length */
	frame(0, b, 1);
	CHECK(error_code() == 10);
	/* no answer to these two */
	frame(0x41, b, 60);
	frame(0x6a, b, 1);
	CHECK(rd(1) == 0x40);
	/* every other command gets exactly one, and the parser stays in step */
	for(i = 0; i < 0x80; i++) {
		if(i == 0x41 || i == 0x6a || i == 0x76) {
			continue;
		}
		frame(i, 0, 0);
		if(i >= 0x50 && i <= 0x5b) {
			CHECK(get() == (i | 0x80));
		} else {
			CHECK(get() >= 0x80);
		}
		CHECK(rd(1) == 0x40);
	}
	/* a disk command says which handle and block it was */
	hex("0302010000", b);
	frame(0x51, b, 5);
	CHECK(get() == 0xd1 && g_len == 6 && g_buf[0] == 3 && g_buf[1] == 11 &&
						get32(g_buf + 2) == 0x102);
}

static void
test_commands(void)
{
	static const char *abc =
	    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
	static const char *twice =
	    "4f8b42c22dd3729b519ba6f68d2da7cc5b2d606d05daed5ad5128cc03e6c6358";
	static const char *empty =
	    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
	static const char *fips =	/* 56 bytes: the padding needs a block */
	    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
	const char *text =
	    "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	byte	b[64], want[32];
	int	i;

	hex(abc, want);
	frame(0x30, "\0\3\0abc", 6);
	CHECK(get() == 0xb0 && g_len == 32 && !memcmp(g_buf, want, 32));
	hex(twice, want);
	frame(0x30, "\1\3\0abc", 6);
	CHECK(get() == 0xb0 && g_len == 32 && !memcmp(g_buf, want, 32));
	hex(empty, want);
	frame(0x30, "\0\0\0", 3);
	CHECK(get() == 0xb0 && !memcmp(g_buf, want, 32));
	hex(fips, want);
	memcpy(b, "\0\70\0", 3);
	memcpy(b + 3, text, 56);
	frame(0x30, b, 59);
	CHECK(get() == 0xb0 && !memcmp(g_buf, want, 32));
	frame(0x30, "\0\4\0abc", 6);
	CHECK(error_code() == 10);

	b[0] = 255;
	frame(0x31, b, 1);
	CHECK(get() == 0xb1 && g_len == 255);
	for(i = 1; i < 255 && g_buf[i] == g_buf[0]; i++) {
	}
	CHECK(i < 255);
	b[0] = 0;
	frame(0x31, b, 1);
	CHECK(error_code() == 10);

	frame(1, 0, 0);
	CHECK(get() == 0x81 && g_len == 17 && g_buf[0] == 0);
	CHECK(get32(g_buf + 13) < 60);
	frame(5, 0, 0);
	CHECK(get() == 0x85 && g_len == 4);
	CHECK((unsigned)time(0) - get32(g_buf) < 3);
	frame(8, 0, 0);
	CHECK(get() == 0x88 && g_len == 35 && g_buf[28] == 0);
	frame(9, 0, 0);
	CHECK(get() == 0x89 && g_len == 5);
	frame(0xa, 0, 0);
	CHECK(get() == 0x8a && g_len == 13);

	/* settings: none, then kept through a reset */
	frame(6, 0, 0);
	CHECK(get() == 0x86 && g_len == 1 && g_buf[0] == 0);
	frame(0xf, 0, 0);
	CHECK(get() == 0x8f && g_len == 6 && g_buf[0] == 1 && g_buf[1] == 0);
	CHECK((unsigned)time(0) + 2082844800u - get32(g_buf + 2) < 3);
	for(i = 0; i < 33; i++) {
		b[i] = (byte)(i * 7);
	}
	b[1] = 1;
	b[2] = (byte)(-210);		/* 3.5 hours west */
	b[3] = 0xff;
	frame(7, b, 33);
	CHECK(error_code() == 10);
	frame(7, b, 32);
	CHECK(get() == 0x87 && g_len == 1 && g_buf[0] == 0);
	g_card->reset();
	frame(6, 0, 0);
	CHECK(get() == 0x86 && g_len == 33 && !memcmp(g_buf + 1, b, 32));
	frame(0xf, 0, 0);
	CHECK(get() == 0x8f && g_buf[1] == 1);
	CHECK((unsigned)time(0) + 2082844800u - 12600 - get32(g_buf + 2) < 3);

	frame(0x68, 0, 0);
	CHECK(get() == 0xe8 && g_len == 23 && g_buf[1] == 0);
	frame(0x67, b, 22);
	CHECK(get() == 0xe7 && g_len == 1 && g_buf[0] == 0);
	frame(0x68, 0, 0);
	CHECK(get() == 0xe8 && g_len == 23 && !memcmp(g_buf + 1, b, 22));
	frame(0x67, b, 21);
	CHECK(error_code() == 10);

	frame(3, "\3abc\2xy", 7);
	CHECK(get() == 0x83 && g_len == 1 && g_buf[0] == 11);
	frame(3, "\3abc\3xy", 7);
	CHECK(error_code() == 10);
	CHECK(rd(1) == 0x40);
}

int
main(void)
{
	cogs_attach(4);
	if(!g_card) {
		printf("the card is not there\n");
		return 1;
	}
	test_registers();
	test_indexed_store();
	test_frames();
	test_commands();
	cogs_attach(0);
	CHECK(g_card == 0);
	printf("test_cogs: %d checks, %d failed\n", g_checks, g_failed);
	return g_failed != 0;
}
