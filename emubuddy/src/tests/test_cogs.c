/* Host test for the CoGS card (cogs.c, cogs_net.c, cogs_json.c), driven through
 * its registers. Without arguments it uses no network; run_cogs.py starts
 * servers on this computer and gives their ports. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
# include <windows.h>
# define SLEEP_MS(n)	Sleep(n)
#else
# include <unistd.h>
# define SLEEP_MS(n)	usleep((n) * 1000)
#endif
#include "../slotcard.h"
#include "../cogs.h"
#include "../cogs_vol.h"
#include "../cogs_net.h"
#include "../cogs_link.h"
#include "../uthernet2.h"

typedef unsigned char byte;

static Slot_card *g_card;
static unsigned long long g_now = 1000ULL << 16;
static int	g_checks, g_failed;
static int	g_up;			/* STATUS bit 4: there is a network */
#define IDLE		(0x40 | g_up)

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

void
cogs_sp_reset(void)		/* cogs_sp.c needs the whole emulator */
{
}

/* a network that keeps what the card sends, for test_link() */
static void	(*g_to_card)(const uint8_t *frame, int len);
static byte	g_sent[2048];
static int	g_sent_len, g_sent_n;

int
net_init(void)
{
	return 0;
}

void
net_set_receiver(void (*fn)(const uint8_t *frame, int len))
{
	g_to_card = fn;
}

void
net_send(const uint8_t *f, int len)
{
	memcpy(g_sent, f, (size_t)len);
	g_sent_len = len;
	g_sent_n++;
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
			g_buf[1] == 53 && g_buf[2] == 5 &&
			g_buf[3] == (g_up ? 0x3f : 0x18);
}

static void
test_registers(void)
{
	int	i, n, sync;

	CHECK(rd(5) == 0xa2);
	CHECK(rd(6) == 5);
	CHECK(rd(1) == IDLE);
	CHECK(rd(0) == 0);
	wr(0xd, 8);			/* the card's state: no stream */
	CHECK(rd(0xf) == 0);
	wr(8, 0xa5);
	CHECK(rd(8) == 0xa5);
	wr(8, 1);
	CHECK(rd(8) == 0);
	/* the slot ROM: a disk with SmartPort */
	CHECK(g_card->rom_read(1, g_now) == 0x20 &&
		g_card->rom_read(3, g_now) == 0 &&
		g_card->rom_read(5, g_now) == 3 &&
		g_card->rom_read(7, g_now) == 0 &&
		g_card->rom_read(0xff, g_now) == 0x80 &&
		g_card->rom_read(0xfb, g_now) == 0x80);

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
	CHECK(rd(1) == IDLE);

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
	CHECK(rd(1) == IDLE);
	CHECK(rd(0xa) == sync);
	wr(0, 0x31);			/* half a command, then start again */
	wr(4, 8);
	CHECK(rd(0xa) == ((sync + 1) & 0xff));
	frame(0, 0, 0);
	CHECK(is_ping());
	frame(0, 0, 0);
	wr(0, 0x31);
	wr(4, 1);
	CHECK(rd(1) == IDLE);
	frame(0, 0, 0);
	CHECK(is_ping());
	wr(8, 0xa5);
	frame(0, 0, 0);
	g_card->reset();
	CHECK(rd(8) == 0 && rd(1) == IDLE);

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
	CHECK(rd(1) == IDLE);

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
	CHECK(rd(1) == IDLE);
	frame(0x7f, 0, 0);
	wr(4, 4);
	CHECK(rd(1) == IDLE);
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
	CHECK(rd(1) == IDLE);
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
		CHECK(rd(1) == IDLE);
	}
	/* a disk command says which handle and block it was */
	hex("0302010000", b);
	frame(0x51, b, 5);
	CHECK(get() == 0xd1 && g_len == 6 && g_buf[0] == 3 && g_buf[1] == 16 &&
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
	CHECK(get() == 0x81 && g_len == 17 &&
				g_buf[0] == (g_up ? 2 : 0));
	CHECK(get32(g_buf + 13) < 60);
	frame(5, 0, 0);
	CHECK(get() == 0x85 && g_len == 4);
	CHECK((unsigned)time(0) - get32(g_buf) < 3);
	frame(8, 0, 0);
	CHECK(get() == 0x88 && g_len == 35 + g_buf[28]);
	CHECK(g_buf[28] == (g_up ? 8 : 0));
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
	CHECK(get() == 0x83 && g_len == 1 &&
				g_buf[0] == (g_up ? 0 : 11));
	frame(3, "\0\0", 2);		/* the Game Room's join */
	CHECK(get() == 0x83 && g_len == 1);
	frame(2, 0, 0);
	CHECK(get() == 0x82 && g_len == (g_up ? 12 : 1));
	frame(3, "\3abc\3xy", 7);
	CHECK(error_code() == 10);
	CHECK(rd(1) == IDLE);
}

/* ---- JSON_GET's lookup ---- */

static int
json_is(const char *doc, const char *path, const char *want)
{
	byte	*out = 0;
	int	n = 0, ok;

	if(!cogs_json_find((const byte *)doc, (int)strlen(doc),
				(const byte *)path, (int)strlen(path), &out, &n)) {
		return want == 0;
	}
	ok = want && n == (int)strlen(want) && !memcmp(out, want, n);
	free(out);
	return ok;
}

static void
test_json(void)
{
	static const char *doc = " {\"a\": {\"b\":[1, -2.5e3 ,{\"c\":\"x\\ny\"}],"
		"\"s\":\"}]\\\"\\\\\"} , \"t\":true,\"n\":null,\"e\":\"\","
		"\"u\":\"\\u00e9\\u20AC\\ud83d\\ude00\\ud83d!\\/\",\"ab\":7,"
		"\"o\":{ \"k\" : [ ] }, \"\\u0061\":3}\n";
	char	*deep;
	int	i;

	CHECK(json_is(doc, "a.b[0]", "1"));
	CHECK(json_is(doc, "a.b[1]", "-2.5e3"));
	CHECK(json_is(doc, "a.b[2].c", "x\ny"));
	CHECK(json_is(doc, "a.b[2]", "{\"c\":\"x\\ny\"}"));
	CHECK(json_is(doc, "a.s", "}]\"\\"));
	CHECK(json_is(doc, "t", "true"));
	CHECK(json_is(doc, "n", "null"));
	CHECK(json_is(doc, "e", ""));
	CHECK(json_is(doc, "ab", "7"));
	CHECK(json_is(doc, "o", "{ \"k\" : [ ] }"));
	CHECK(json_is(doc, "o.k", "[ ]"));
	CHECK(json_is(doc, "u", "\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80"
						"\xef\xbf\xbd!/"));
	CHECK(json_is(doc, "\\u0061", "3"));	/* keys are raw bytes */
	CHECK(json_is(doc, "a.b[3]", 0));
	CHECK(json_is(doc, "o.k[0]", 0));
	CHECK(json_is(doc, "a.x", 0));
	CHECK(json_is(doc, "ab.c", 0));
	CHECK(json_is(doc, "a..b", 0));
	CHECK(json_is(doc, "a.", 0));
	CHECK(json_is(doc, ".a", 0));
	CHECK(json_is(doc, "a.b[", 0));
	CHECK(json_is(doc, "a.b[1", 0));
	CHECK(json_is(doc, "a.b[-1]", 0));
	CHECK(json_is(doc, "a.b[99999999999]", 0));
	CHECK(json_is("[[1,2],[3]]", "[1][0]", "3"));
	CHECK(json_is("[[1,2],[3]]", "", "[[1,2],[3]]"));
	CHECK(json_is("\xef\xbb\xbf\"a\\tb\"", "", "a\tb"));
	CHECK(json_is("", "", 0));
	CHECK(json_is("{\"a\"", "a", 0));
	CHECK(json_is("{\"a\":", "a", 0));
	CHECK(json_is("{\"a\":\"x", "a", 0));
	CHECK(json_is("{\"a\":\"x\\", "a", 0));
	CHECK(json_is("{\"a\":[1,2", "a", 0));
	CHECK(json_is("\"\\u12\"", "", "u12"));
	/* every shortened text must be survived */
	for(i = 0; i < (int)strlen(doc); i++) {
		byte	*out = 0, *cut = malloc(i + 1);
		int	n;

		memcpy(cut, doc, i);
		cut = realloc(cut, i ? i : 1);
		if(cogs_json_find(cut, i, (const byte *)"\\u0061", 6, &out,
									&n)) {
			free(out);
		}
		free(cut);
	}
	deep = malloc(32769);
	memset(deep, '[', 32768);
	deep[32768] = 0;
	CHECK(json_is(deep, "[0][0]", 0));
	free(deep);
}

/* ---- with servers, see run_cogs.py ---- */

static int	g_http_port, g_tcp_port, g_tls_port, g_closed_port;

static int
get_wait(void)		/* the next frame, awaited for 20 seconds */
{
	int	i, op;

	for(i = 0; i < 20000; i++) {
		op = get();
		if(op != -1) {
			return op;
		}
		SLEEP_MS(1);
	}
	return -1;
}

/* ---- the link layer ---- */

static int
command1(int op, int arg)	/* one byte there, one byte back */
{
	byte	b = (byte)arg;

	frame(op, &b, 1);
	return (get() == (op | 0x80) && g_len == 1) ? g_buf[0] : -1;
}

/* An Ethernet frame of n bytes: IP, or ARP if ip is 0 */
static byte	g_frame[1600];
static void
ether(int n, int multicast, const char *ip)
{
	int	a[4] = { 0 }, i;

	for(i = 0; i < n; i++) {
		g_frame[i] = (byte)(i * 3 + n);
	}
	memset(g_frame, multicast ? 0xff : 2, 6);
	g_frame[12] = 8;
	g_frame[13] = ip ? 0 : 6;
	g_frame[14] = 0x45;
	g_frame[16] = (byte)((n - 14) >> 8);
	g_frame[17] = (byte)(n - 14);
	if(ip) {
		sscanf(ip, "%d.%d.%d.%d", &a[0], &a[1], &a[2], &a[3]);
		for(i = 0; i < 4; i++) {
			g_frame[30 + i] = (byte)a[i];
		}
	}
}

static int
polled(int n)			/* LINK_POLL gives g_frame, n bytes; 0 = none */
{
	frame(0x44, 0, 0);
	return get() == 0xc4 && g_len == n && !memcmp(g_buf, g_frame, (size_t)n);
}

static unsigned
sum16(const byte *p, int n, unsigned s)
{
	int	i;

	for(i = 0; i < n; i++) {
		s += (i & 1) ? p[i] : (unsigned)p[i] << 8;
	}
	while(s >> 16) {
		s = (s & 0xffff) + (s >> 16);
	}
	return s;
}

/* The right checksums for the IP packet p, or (set 0) are they right? */
static int
checksums(byte *p, int n, int set)
{
	int	at = (p[9] == 6) ? 36 : 26;
	unsigned v;

	if(set) {
		p[10] = p[11] = p[at] = p[at + 1] = 0;
		v = ~sum16(p, 20, 0);
		p[10] = (byte)(v >> 8);
		p[11] = (byte)v;
		v = ~sum16(p + 12, n - 12, p[9] + (unsigned)n - 20);
		p[at] = (byte)(v >> 8);
		p[at + 1] = (byte)v;
	}
	return sum16(p, 20, 0) == 0xffff &&
		sum16(p + 12, n - 12, p[9] + (unsigned)n - 20) == 0xffff;
}

static int
netinfo_link(const char *want)		/* its last six bytes */
{
	frame(8, 0, 0);
	return get() == 0x88 && g_len == 35 + g_buf[28] &&
				!memcmp(g_buf + 29 + g_buf[28], want, 6);
}

static void
test_link(void)
{
	static const byte mac[6] = { 2, 'E', 'B', 0, 0, 3 };
	byte	p[600];
	int	i, n;

	CHECK(netinfo_link("\0\0\0\0\0\0"));
	if(!g_up) {
		CHECK(command1(0x40, 0x80) == 1);
		return;
	}
	frame(8, 0, 0);
	CHECK(get() == 0x88 && !memcmp(g_buf + 21, mac, 6));
	CHECK(command1(0x40, 2) == 10);
	frame(0x43, "\1\2\3\4", 4);		/* no link yet */
	CHECK(get() == 0xc3 && g_buf[0] == 8);
	ether(60, 0, "192.168.64.2");
	g_sent_n = 0;
	frame(0x41, g_frame, 60);
	CHECK(g_sent_n == 0);

	/* polled: one frame at a time, and nothing by itself */
	CHECK(command1(0x40, 0x80) == 0);
	CHECK(netinfo_link("\1\200\0\0\0\0"));
	CHECK(rd(4) == 0 && polled(0));
	frame(0x41, g_frame, 60);
	CHECK(g_sent_n == 1 && g_sent_len == 60 && !memcmp(g_sent, g_frame, 60));
	frame(0x41, g_frame, 13);		/* no frame at all, and too long */
	frame(0x41, g_frame, 1515);
	CHECK(g_sent_n == 1);
	frame(0x41, g_frame, 1514);
	CHECK(g_sent_n == 2 && g_sent_len == 1514);
	g_to_card(g_frame, 60);
	ether(1514, 0, "192.168.64.7");		/* any address until LINK_IP */
	g_to_card(g_frame, 1514);
	CHECK(rd(4) == 2 && rd(1) == IDLE);
	ether(60, 0, "192.168.64.2");
	CHECK(polled(60) && rd(4) == 1);
	ether(1514, 0, "192.168.64.7");
	CHECK(polled(1514) && rd(4) == 0 && polled(0));
	/* what does not go to the Apple */
	ether(60, 0, "192.168.64.253");
	g_to_card(g_frame, 60);			/* the card's own */
	ether(60, 0, "224.0.0.251");
	g_frame[0] = 1;
	g_to_card(g_frame, 60);			/* multicast */
	ether(60, 0, "192.168.64.2");
	g_frame[12] = 0x86;
	g_to_card(g_frame, 60);			/* IPv6 */
	CHECK(rd(4) == 0);
	/* with an address: its own, broadcasts and ARP */
	frame(0x43, "\300\250\100\2", 4);
	CHECK(get() == 0xc3 && g_len == 1 && g_buf[0] == 0);
	CHECK(netinfo_link("\1\200\300\250\100\2"));
	ether(60, 0, "192.168.64.7");
	g_to_card(g_frame, 60);
	CHECK(rd(4) == 0);
	ether(60, 0, "192.168.64.2");
	g_to_card(g_frame, 60);
	ether(61, 1, "255.255.255.255");
	g_to_card(g_frame, 61);
	ether(62, 0, 0);
	g_to_card(g_frame, 62);
	CHECK(rd(4) == 3);
	wr(4, 1);				/* the soft reset leaves it alone */
	CHECK(rd(4) == 3);
	ether(60, 0, "192.168.64.2");
	CHECK(polled(60));
	ether(61, 1, "255.255.255.255");
	CHECK(polled(61));
	ether(62, 0, 0);
	CHECK(polled(62));
	/* a full queue loses the newest; round its end several times */
	for(n = 0; n < 5; n++) {
		for(i = 0; i < 100; i++) {
			ether(1000 + i, 0, "192.168.64.2");
			g_to_card(g_frame, 1000 + i);
		}
		CHECK(rd(4) == 17);
		for(i = 0; i < 17; i++) {
			ether(1000 + i, 0, "192.168.64.2");
			CHECK(polled(1000 + i));
		}
		CHECK(rd(4) == 0);
	}
	for(i = 0; i < 400; i++) {
		g_to_card(g_frame, 42);		/* cut short: no IP */
		ether(42, 0, 0);
		g_to_card(g_frame, 42);
	}
	CHECK(rd(4) == 255);
	CHECK(command1(0x40, 0x80) == 0);	/* once more: a new start */
	CHECK(rd(4) == 0 && netinfo_link("\1\200\0\0\0\0"));
	/* no room for a frame: LINK_POLL waits, nothing is lost */
	ether(1514, 0, "192.168.64.2");
	g_to_card(g_frame, 1514);
	for(i = 0; i < 2200; i++) {
		frame(0, 0, 0);
	}
	frame(0x44, 0, 0);
	for(i = 0; i < 2200 && is_ping(); i++) {
	}
	CHECK(i == 2200);
	CHECK(get() == 0xc4 && g_len == 1514 && !memcmp(g_buf, g_frame, 1514));

	/* not polled: $96 events, also more than the FIFO holds */
	CHECK(command1(0x40, 0) == 0);
	CHECK(netinfo_link("\1\0\0\0\0\0"));
	for(i = 0; i < 11; i++) {
		ether(1500 + i, 0, "192.168.64.2");
		g_to_card(g_frame, 1500 + i);
	}
	CHECK(rd(4) == 0 && polled(0) == 0);	/* that was an event */
	for(i = 1; i < 11; i++) {
		n = get();
		if(n == 0xc4) {			/* LINK_POLL: always empty */
			CHECK(g_len == 0);
			n = get();
		}
		ether(1500 + i, 0, "192.168.64.2");
		CHECK(n == 0x96 && g_len == 1500 + i &&
				!memcmp(g_buf, g_frame, (size_t)g_len));
	}
	CHECK(rd(1) == IDLE);
	frame(0x42, 0, 0);
	CHECK(get() == 0xc2 && g_len == 1 && g_buf[0] == 0);
	g_to_card(g_frame, 60);
	CHECK(rd(1) == IDLE && netinfo_link("\0\0\0\0\0\0"));

	/* NAT: bare IP packets, other addresses, checksums right again */
	g_sent_n = 0;
	CHECK(command1(0x40, 0x81) == 0);
	CHECK(g_sent_n == 1 && g_sent[13] == 6);	/* here I am */
	for(i = 0; i < 40; i++) {
		int	tcp = i & 1;

		n = 60 + i * 7;
		ether(n + 14, 0, 0);
		memcpy(p, g_frame + 14, (size_t)n);
		p[0] = 0x45;
		p[2] = (byte)(n >> 8);
		p[3] = (byte)n;
		p[6] = p[7] = 0;
		p[9] = tcp ? 6 : 17;
		memcpy(p + 12, "\300\250\52\2\300\250\52\1", 8);
		if(i & 2) {
			memcpy(p + 16, "\10\10\4\4", 4);
		}
		CHECK(checksums(p, n, 1));
		frame(0x41, p, n + (i & 3));		/* and an odd end */
		CHECK(g_sent_len == n + 14 && g_sent[12] == 8 && !g_sent[13] &&
				!memcmp(g_sent + 6, mac, 6));
		CHECK(!memcmp(g_sent + 26, "\300\250\100\374", 4));
		CHECK(!memcmp(g_sent + 30, (i & 2) ? "\10\10\4\4" :
						"\300\250\100\1", 4));
		CHECK(checksums(g_sent + 14, n, 0));
		/* and back the same way: addresses swapped, with padding */
		memcpy(g_frame, g_sent, sizeof(g_frame));
		memcpy(g_frame + 26, g_sent + 30, 4);
		memcpy(g_frame + 30, g_sent + 26, 4);
		g_to_card(g_frame, n + 14 + (i & 3));
		CHECK(rd(4) == 1);
		frame(0x44, 0, 0);
		CHECK(get() == 0xc4 && g_len == n && checksums(g_buf, n, 0));
		CHECK(!memcmp(g_buf + 12, p + 16, 4) &&
				!memcmp(g_buf + 16, p + 12, 4) &&
				!memcmp(g_buf + 20, g_sent + 34, 6));
	}
	/* a later part of a packet has no checksum of its own there */
	p[7] = 10;
	p[10] = p[11] = 0;
	frame(0x41, p, n);
	CHECK(!memcmp(g_sent + 34, p + 20, (size_t)n - 20));
	/* somebody asks who has the address; ARP does not reach the Apple */
	ether(42, 1, 0);
	g_frame[21] = 1;
	memcpy(g_frame + 38, "\300\250\100\374", 4);
	g_sent_n = 0;
	g_to_card(g_frame, 42);
	CHECK(g_sent_n == 0 && rd(4) == 0 && g_sent_n == 1 && polled(0));
	CHECK(g_sent_n == 1 && g_sent[13] == 6 && g_sent[21] == 2 &&
			!memcmp(g_sent + 22, mac, 6) &&
			!memcmp(g_sent + 28, "\300\250\100\374", 4));
	g_card->reset();			/* the slot's reset ends it */
	CHECK(netinfo_link("\0\0\0\0\0\0"));
}

static void
http(int sock, int flags, const char *method, const char *url,
				const char *hdrs, const void *body, int body_len)
{
	static byte	b[2048];
	char	full[300];
	int	n = 0, k;

	if(url[0] == '/') {
		snprintf(full, sizeof(full), "http://127.0.0.1:%d%s",
							g_http_port, url);
		url = full;
	}
	b[n++] = (byte)sock;
	b[n++] = (byte)flags;
	b[n++] = (byte)strlen(method);
	memcpy(b + n, method, strlen(method));
	n += (int)strlen(method);
	b[n++] = (byte)strlen(url);
	memcpy(b + n, url, strlen(url));
	n += (int)strlen(url);
	k = (int)strlen(hdrs);
	b[n++] = (byte)k;
	b[n++] = (byte)(k >> 8);
	memcpy(b + n, hdrs, k);
	n += k;
	b[n++] = (byte)body_len;
	b[n++] = (byte)(body_len >> 8);
	if(body_len) {
		memcpy(b + n, body, body_len);
	}
	frame(0x20, b, n + body_len);
}

static byte	g_body[3000000];
static int	g_body_len, g_status;

/* Collects the answer on this socket: 0, or the code of its ERROR event */
static int
http_end(int sock)
{
	int	op;

	g_body_len = 0;
	g_status = 0;
	while((op = get_wait()) >= 0) {
		if(g_buf[0] != sock) {
			return -2;
		}
		if(op == 0x91) {
			if(g_len < 2 || g_len > 1025) {
				return -3;
			}
			memcpy(g_body + g_body_len, g_buf + 1, g_len - 1);
			g_body_len += g_len - 1;
		} else if(op == 0x95 && g_len == 7) {
			g_status = g_buf[1] | (g_buf[2] << 8);
			return ((int)get32(g_buf + 3) == g_body_len) ? 0 : -4;
		} else if(op == 0x93) {
			return g_buf[1];
		} else {
			return -5;
		}
	}
	return -1;
}

static int
body_is(const char *want)
{
	int	ok = g_body_len == (int)strlen(want) &&
					!memcmp(g_body, want, g_body_len);

	if(!ok) {
		printf("body: %.*s\n", g_body_len, g_body);
	}
	return ok;
}

static int
body_has(const char *want)
{
	g_body[g_body_len] = 0;
	if(strstr((char *)g_body, want)) {
		return 1;
	}
	printf("no \"%s\" in: %.600s\n", want, g_body);
	return 0;
}

static int
pattern_ok(int n)		/* /big: byte i is (i * 7 + i / 256) & 255 */
{
	int	i;

	for(i = 0; i < g_body_len; i++) {
		if(g_body[i] != (byte)(i * 7 + i / 256)) {
			return 0;
		}
	}
	return g_body_len == n;
}

static int
json(int sock, const char *path)	/* the value to g_body; the code */
{
	byte	b[300];
	int	total, op;

	b[0] = (byte)sock;
	b[1] = (byte)strlen(path);
	memcpy(b + 2, path, strlen(path));
	frame(0x32, b, 2 + (int)strlen(path));
	g_body_len = 0;
	for(;;) {
		op = get_wait();
		if(op != 0xb2 || g_len < 3) {
			return -1;
		}
		if(g_buf[0]) {
			return g_buf[0];
		}
		total = g_buf[1] | (g_buf[2] << 8);
		if(g_len > 3 + 1024 || (g_len > 3 &&
					(g_buf[3] & 0xc0) == 0x80)) {
			return -2;
		}
		memcpy(g_body + g_body_len, g_buf + 3, g_len - 3);
		g_body_len += g_len - 3;
		if(g_body_len >= total) {
			return (g_body_len == total) ? 0 : -3;
		}
	}
}

static void
test_http(void)
{
	char	hdrs[200];
	int	i;

	http(0, 0, "GET", "/hello", "", 0, 0);
	CHECK(http_end(0) == 0 && g_status == 200 && body_is("Hello, IIgs"));
	http(3, 0, "GET", "/none", "", 0, 0);
	CHECK(http_end(3) == 0 && g_status == 404 && body_is("no such page"));
	http(1, 0, "GET", "/chunked", "", 0, 0);
	CHECK(http_end(1) == 0 && body_is("one two three"));
	http(1, 1, "GET", "/until-close", "", 0, 0);
	CHECK(http_end(1) == 0 && body_is("the end is the close"));
	http(1, 0, "GET", "/cut", "", 0, 0);
	CHECK(http_end(1) == 4 && g_body_len == 0);
	http(0, 0, "HEAD", "/hello", "", 0, 0);
	CHECK(http_end(0) == 0 && g_status == 200 && g_body_len == 0);

	/* what is sent */
	http(0, 0, "GET", "/echo", "X-One: 1\r\nx-two: 2\nAccept: text/x\r\n",
									0, 0);
	CHECK(http_end(0) == 0);
	CHECK(body_has("GET /echo HTTP/1.1") && body_has("X-One: 1\n") &&
		body_has("x-two: 2\n") && body_has("Accept: text/x\n") &&
		body_has("Connection: close\n") && body_has("User-Agent: EmuBuddy/") &&
		body_has("Accept-Encoding: identity\n"));
	CHECK(!strstr((char *)g_body, "Content-") &&
					!strstr((char *)g_body, "*/*"));
	http(0, 8, "POST", "/echo", "Content-Type: a/b", "x=\0y", 4);
	CHECK(http_end(0) == 0 && body_has("POST /echo") &&
		body_has("Content-Length: 4\n") && body_has("keep-alive") &&
		body_has("Content-Type: a/b\n") &&
		!memcmp(g_body + g_body_len - 4, "x=\0y", 4));
	http(0, 0, "PUT", "/echo", "User-Agent: Mine", "abc", 3);
	CHECK(http_end(0) == 0 && body_has("PUT /echo") &&
		body_has("User-Agent: Mine\n") && !strstr((char *)g_body,
							"Content-Type"));
	http(0, 0, "POST", "/echo", "", 0, 0);
	CHECK(http_end(0) == 0 && body_has("Content-Length: 0\n"));

	/* the connection is kept, and only when asked for */
	http(2, 8, "GET", "/conn", "", 0, 0);
	CHECK(http_end(2) == 0);
	i = atoi((g_body[g_body_len] = 0, (char *)g_body));
	http(2, 8, "GET", "/conn", "", 0, 0);
	CHECK(http_end(2) == 0);
	CHECK(i == atoi((g_body[g_body_len] = 0, (char *)g_body)));
	http(1, 0, "GET", "/conn", "", 0, 0);
	CHECK(http_end(1) == 0);
	CHECK(i != atoi((g_body[g_body_len] = 0, (char *)g_body)));

	/* redirects: three are followed */
	http(0, 2, "GET", "/hop/3", "", 0, 0);
	CHECK(http_end(0) == 0 && g_status == 200 && body_has("Hello, IIgs"));
	CHECK(!memcmp(g_body, "HTTP/1.1 200", 12) &&
					!strstr((char *)g_body, "Location"));
	http(0, 0, "GET", "/hop/4", "", 0, 0);
	CHECK(http_end(0) == 0 && g_status == 302 && g_body_len == 0);
	http(0, 0, "GET", "/to-file", "", 0, 0);
	CHECK(http_end(0) == 11);

	/* flags */
	http(0, 2, "GET", "/hello", "", 0, 0);
	CHECK(http_end(0) == 0 && body_has("Content-Length: 11\r\n") &&
						body_has("\r\n\r\nHello"));
	http(0, 0x10, "GET", "/hello", "", 0, 0);
	CHECK(get_wait() == 0x95 && get32(g_buf + 3) == 11);

	/* refused addresses */
	http(0, 0, "GET", "file:///etc/hosts", "", 0, 0);
	CHECK(http_end(0) == 11);
	http(0, 0, "GET", "card:/e/x", "", 0, 0);
	CHECK(http_end(0) == 11);
	http(0, 0, "GET", "http://a b/", "", 0, 0);
	CHECK(http_end(0) == 10);
	http(0, 0, "GE T", "/hello", "", 0, 0);
	CHECK(http_end(0) == 10);
	http(0, 0, "GET", "", "", 0, 0);
	CHECK(error_code() == 10);
	frame(0x20, "\0\0\3GET\1x\5\0ab", 12);
	CHECK(error_code() == 10);
	frame(0x20, "\4\0\3GET\1x\0\0\0\0", 12);
	CHECK(error_code() == 10);
	http(0, 0, "GET", "http://no-such-host.invalid/", "", 0, 0);
	CHECK(http_end(0) == 2);
	snprintf(hdrs, sizeof(hdrs), "http://127.0.0.1:%d/", g_closed_port);
	http(0, 0, "GET", hdrs, "", 0, 0);
	CHECK(http_end(0) == 4);

	/* larger than the FIFO, with and without STREAM */
	http(0, 0, "GET", "/big/300000", "", 0, 0);
	CHECK(http_end(0) == 0 && pattern_ok(300000));
	http(0, 1, "GET", "/big/2500000", "", 0, 0);
	SLEEP_MS(300);			/* a slow reader */
	CHECK(http_end(0) == 0 && pattern_ok(2500000));
	http(0, 0, "GET", "/big/2500000", "", 0, 0);
	SLEEP_MS(300);
	CHECK(http_end(0) == 0 && pattern_ok(2500000));

#ifdef SILENCE_MS			/* built with a short one, not 60 s */
	http(0, 8, "GET", "/silent", "", 0, 0);
	CHECK(http_end(0) == 3);
	http(0, 1, "GET", "/silent/9", "", 0, 0);	/* after 9 bytes */
	CHECK(http_end(0) == 3 && g_body_len == 9);
	http(0, 0, "GET", "/hello", "", 0, 0);
	CHECK(http_end(0) == 0 && body_is("Hello, IIgs"));
	/* the Apple itself may take its time: that is no silence */
	http(0, 1, "GET", "/big/2500000", "", 0, 0);
	SLEEP_MS(3 * SILENCE_MS);
	CHECK(http_end(0) == 0 && pattern_ok(2500000));
#endif

	/* two at once, and commands in between */
	http(0, 0, "GET", "/slow", "", 0, 0);
	http(1, 0, "GET", "/hello", "", 0, 0);
	CHECK(http_end(1) == 0 && body_is("Hello, IIgs"));
	http(0, 0, "GET", "/hello", "", 0, 0);	/* 0 is in use */
	CHECK(error_code() == 8);
	frame(0, 0, 0);
	CHECK(is_ping());
	CHECK(http_end(0) == 0 && body_is("slow"));
}

static void
test_retain(void)
{
	int	i, n;

	CHECK(json(0, "a") == 13);
	http(0, 4, "GET", "/json", "", 0, 0);
	CHECK(get_wait() == 0x95 && g_buf[1] == 200 && get32(g_buf + 3) > 9);
	CHECK(json(0, "current.temp") == 0 && body_is("54.2"));
	CHECK(json(0, "list[1].name") == 0 && body_is("Z\xc3\xbcrich"));
	CHECK(json(0, "empty") == 0 && g_body_len == 0);
	CHECK(json(0, "nope") == 14);
	CHECK(json(1, "current") == 13);
	/* another request leaves it alone */
	http(0, 0, "GET", "/hello", "", 0, 0);
	CHECK(http_end(0) == 0 && body_is("Hello, IIgs"));
	CHECK(json(0, "current.temp") == 0 && body_is("54.2"));
	/* the limit; and a value longer than the FIFO, in 2-byte characters */
	http(1, 4, "GET", "/json/32768", "", 0, 0);
	CHECK(get_wait() == 0x95 && get32(g_buf + 3) == 32768);
	frame(0x32, "\1\1s", 3);
	frame(0, 0, 0);			/* must wait behind the value */
	n = 0;
	for(i = 0; i < 40; i++) {
		if(get_wait() != 0xb2) {
			break;
		}
		n += g_len - 3;
	}
	CHECK(n == 32768 - 8 && i > 31);
	CHECK(g_buf[0] == 1 && g_buf[3] == 0x3f);	/* the PING's */
	CHECK(json(1, "s") == 0);
	for(i = 0; i < g_body_len && g_body[i] == ((i & 1) ? 0xbc : 0xc3); i++) {
	}
	CHECK(i == g_body_len);
	/* flushed half way: nothing of it comes later */
	frame(0x32, "\1\1s", 3);
	wr(4, 4);
	frame(0, 0, 0);
	CHECK(is_ping());
	CHECK(rd(1) == IDLE);
	http(1, 4, "GET", "/json/32769", "", 0, 0);
	CHECK(http_end(1) == 9);
	CHECK(json(1, "s") == 13);
	wr(4, 1);
	CHECK(json(0, "current.temp") == 13);	/* a reset forgets it */
}

/* ---- byte streams ---- */

static byte	g_stream_got[300000];
static int	g_stream_n;

/* STREAM_OPEN; offset -1 = without one, wire -1 = without one */
static void
stream_ask(const char *scheme, int port, const char *path, int offset, int wire)
{
	byte	b[300];
	int	n;

	n = 1 + snprintf((char *)b + 1, 256, "%s127.0.0.1:%d%s", scheme, port,
									path);
	b[0] = (byte)(n - 1);
	if(offset >= 0) {
		b[n++] = (byte)offset;
		b[n++] = (byte)(offset >> 8);
		b[n++] = (byte)(offset >> 16);
		b[n++] = 0;
		if(wire >= 0) {
			b[n++] = (byte)wire;
		}
	}
	frame(0x70, b, n);
}

static int
stream_open(const char *path, int offset, int wire)
{
	stream_ask("http://", g_http_port, path, offset, wire);
	return (get_wait() == 0xf0 && g_len == 2 && !g_buf[0]) ? g_buf[1] : -1;
}

static int
stream_seek(int offset)
{
	byte	b[5] = { 0 };

	b[1] = (byte)offset;
	b[2] = (byte)(offset >> 8);
	b[3] = (byte)(offset >> 16);
	frame(0x74, b, 5);
	return (get_wait() == 0xf4 && g_len == 2 && !g_buf[0]) ? g_buf[1] : -1;
}

static int
stream_read(int handle, int max)	/* the length, or -the code */
{
	byte	b[3];

	b[0] = (byte)handle;
	b[1] = (byte)max;
	b[2] = (byte)(max >> 8);
	frame(0x71, b, 3);
	if(get() != 0xf1 || g_len < 6 || g_buf[0] != handle ||
				g_len != 6 + g_buf[4] + g_buf[5] * 256) {
		return -100;
	}
	return g_buf[1] ? -g_buf[1] : g_len - 6;
}

static int
stream_one(int op, int handle)		/* STREAM_CLOSE, STREAM_STAT */
{
	byte	b = (byte)handle;

	frame(op, &b, 1);
	return (get() == (op | 0x80) && g_len == ((op == 0x73) ? 12 : 2) &&
				g_buf[0] == handle) ? g_buf[1] : -1;
}

static int
stream_wait(int state, unsigned buffered)	/* until STREAM_STAT says so */
{
	int	i;

	for(i = 0; i < 2000; i++) {
		if(stream_one(0x73, 0) == 0 && g_buf[2] == state &&
					get32(g_buf + 4) == buffered) {
			return 1;
		}
		SLEEP_MS(5);
	}
	printf("stream: state %d, %u bytes\n", g_buf[2], get32(g_buf + 4));
	return 0;
}

/* Reads to the end; the number of bytes, into g_stream_got */
static int
stream_all(int handle, int max)
{
	int	i, n, end, empty = 0;

	g_stream_n = 0;
	for(i = 0; i < 100000 && empty < 4000; i++) {
		n = stream_read(handle, max);
		if(n < 0) {
			return n;
		}
		end = g_buf[2] & 2;
		if(n > max || n > 4096 || !!end == (g_buf[2] & 1) ||
			g_stream_n + n > (int)sizeof(g_stream_got)) {
			/* the last bytes after the source has ended have
			 * neither flag */
			if(end || (g_buf[2] & 1) || n > max || n > 4096) {
				return -200;
			}
		}
		memcpy(g_stream_got + g_stream_n, g_buf + 6, (size_t)n);
		g_stream_n += n;
		if(end) {
			return g_stream_n;
		}
		if(!n) {
			empty++;
			SLEEP_MS(5);
		}
	}
	return -300;
}

static int
big(int i)
{
	return (i * 7 + i / 256) & 255;
}

static int
stream_is_big(int from, int raw)	/* what the server has from there on */
{
	int	i, c;

	for(i = 0; i < g_stream_n; i++) {
		c = big(from + i);
		if(g_stream_got[i] != ((c || raw) ? c : 1)) {
			return 0;
		}
	}
	return 1;
}

static void
test_streams(int talk_port)
{
	int	i, n, l, r;

	/* none open; a wrong length */
	CHECK(stream_read(0, 10) == -18 && stream_read(2, 10) == -18);
	CHECK(stream_read(1, 10) == -18);
	CHECK(stream_one(0x72, 0) == 18 && stream_one(0x73, 0) == 18);
	CHECK(stream_seek(5) == 18);
	frame(0x70, "\5http", 5);
	CHECK(error_code() == 10);
	frame(0x71, "\0\1", 2);
	CHECK(error_code() == 10);
	/* a small one, whole */
	CHECK(stream_open("/hello", 0, 4) == 0);
	CHECK(stream_all(0, 64) == 11 &&
				!memcmp(g_stream_got, "Hello, IIgs", 11));
	CHECK(stream_read(0, 64) == 0 && g_buf[2] == 2);
	CHECK(stream_one(0x73, 0) == 0 && g_buf[2] == 3 &&
			get32(g_buf + 4) == 0 && get32(g_buf + 8) == 11);
	CHECK(stream_open("/hello", 0, 4) == 15);	/* must be closed */
	wr(0xd, 8);
	CHECK(rd(0xf) == 0x80);			/* the card's state */
	CHECK(stream_one(0x72, 0) == 0 && stream_one(0x72, 0) == 18);
	CHECK(rd(0xf) == 0);
	/* the ring fills up and the server waits; other commands go on */
	CHECK(stream_open("/range/300000", 0, 4) == 0);
	CHECK(stream_wait(2, 32768) && g_buf[3] == 255);
	SLEEP_MS(50);
	CHECK(stream_wait(2, 32768));
	CHECK(stream_read(0, 0) == 0 && g_buf[2] == 1 && g_buf[3] == 255);
	frame(0, 0, 0);
	CHECK(is_ping());
	CHECK(stream_read(0, 65535) == 4096);
	CHECK(!memcmp(g_buf + 6, "\0\7\16", 3));
	CHECK(stream_one(0x73, 0) == 0 && get32(g_buf + 8) == 4096);
	/* another place, then the rest */
	CHECK(stream_seek(100001) == 0);
	CHECK(stream_all(0, 1000) == 199999 && stream_is_big(100001, 1));
	CHECK(stream_seek(299999) == 0 && stream_all(0, 9) == 1 &&
						stream_is_big(299999, 1));
	CHECK(stream_seek(0) == 0 && stream_all(0, 4096) == 300000 &&
						stream_is_big(0, 1));
	CHECK(stream_seek(300000) == 4);	/* behind the end */
	CHECK(stream_one(0x73, 0) == 0 && g_buf[2] == 4);
	/* after that failure a new one may be opened */
	CHECK(stream_open("/range/300000", 250000, -1) == 0);
	CHECK(stream_all(0, 4096) == 50000 && stream_is_big(250000, 0));
	CHECK(stream_one(0x72, 0) == 0);
	CHECK(stream_open("/hello", -1, -1) == 0 && stream_all(0, 5) == 11);
	CHECK(stream_one(0x72, 0) == 0);
	/* what can't be opened leaves nothing open */
	CHECK(stream_open("/nothing", 0, 4) == 4);
	CHECK(stream_open("/big/100", 50, 4) == 11);	/* no ranges */
	CHECK(stream_open("/type/audio/mpeg", 0, 4) == 11);
	CHECK(stream_open("/type/Audio/AACP;x=1", 0, 4) == 11);
	CHECK(stream_open("/hop/4", 0, 4) == 4);
	CHECK(stream_open("/to-file", 0, 4) != 0);
	stream_ask("http://", g_closed_port, "/", 0, 4);
	CHECK(get_wait() == 0xf0 && g_buf[1] == 4);
	stream_ask("ftp://", g_http_port, "/", 0, 4);
	CHECK(get() == 0xf0 && g_buf[0] == 0 && g_buf[1] == 11);
	stream_ask("file://", g_http_port, "/etc/hosts", 0, 4);
	CHECK(get() == 0xf0 && g_buf[1] == 11);
	stream_ask("tool://226?base=", 1, "", -1, -1);
	CHECK(get() == 0xf0 && g_buf[0] == 1 && g_buf[1] == 11);
	CHECK(stream_one(0x73, 0) == 18);
	CHECK(stream_open("/type/audio/basic", 0, 4) == 0);
	CHECK(stream_all(0, 99) == 5 && stream_one(0x72, 0) == 0);
	/* redirects, chunks, the end is the close, a body cut short */
	CHECK(stream_open("/hop/2", 0, 4) == 0 && stream_all(0, 99) == 11);
	stream_one(0x72, 0);
	CHECK(stream_open("/chunked", 0, 4) == 0);
	CHECK(stream_all(0, 99) == 13 &&
				!memcmp(g_stream_got, "one two three", 13));
	stream_one(0x72, 0);
	CHECK(stream_open("/until-close", 0, 4) == 0);
	CHECK(stream_all(0, 99) == 20 && stream_one(0x72, 0) == 0);
	CHECK(stream_open("/cut", 0, 4) == 0 && stream_all(0, 99) == 9);
	CHECK(stream_one(0x73, 0) == 0 && g_buf[2] == 4);
	stream_one(0x72, 0);
	/* closed and asked again while the server still thinks */
	stream_ask("http://", g_http_port, "/slow", 0, 4);
	CHECK(stream_one(0x73, 0) == 0 && g_buf[2] == 1);
	CHECK(stream_read(0, 9) == 0 && g_buf[2] == 5);
	CHECK(stream_seek(0) == 15);
	CHECK(stream_one(0x72, 0) == 0);
	CHECK(stream_open("/hello", 0, 4) == 0 && stream_all(0, 99) == 11);
	stream_one(0x72, 0);
	/* stereo made mono: 8 KB left, 8 KB right, the mean of each pair */
	CHECK(stream_open("/range/60000", 0, 12) == 0);
	n = stream_all(0, 3000);
	for(i = 0; i < n; i++) {
		l = big(i / 8192 * 16384 + i % 8192);
		r = i / 8192 * 16384 + i % 8192 + 8192;
		r = (r < 60000) ? big(r) : l;
		if(g_stream_got[i] != (l + r) / 2) {
			break;
		}
	}
	/* 60000 is 3 blocks and 10848 bytes: 2656 pairs, 5536 without right */
	CHECK(n == 3 * 8192 + 8192 && i == n);
	CHECK(stream_seek(8192 + 100) == 0 && stream_all(0, 4096) == 3 * 8192);
	CHECK(g_stream_got[1] == (big(16385) + big(24577)) / 2);
	stream_one(0x72, 0);
	/* a plain connection: the server talks first */
	stream_ask("tcp://", talk_port, "", 0, 4);
	CHECK(get_wait() == 0xf0 && g_buf[0] == 0 && g_buf[1] == 0);
	CHECK(stream_wait(2, 32768));
	CHECK(stream_seek(5) == 11);
	CHECK(stream_all(0, 4096) == 100000 && stream_is_big(0, 1));
	stream_one(0x72, 0);
	stream_ask("tcp://", g_closed_port, "", -1, -1);
	CHECK(get_wait() == 0xf0 && g_buf[1] == 4);
	frame(0x70, "\17tcp://127.0.0.1", 16);
	CHECK(get() == 0xf0 && g_buf[1] == 10);

	/* the retained document, while a stream is open */
	CHECK(stream_open("/range/300000", 0, 4) == 0);
	http(1, 4, "GET", "/json/30000", "", 0, 0);
	CHECK(get_wait() == 0x95);
	CHECK(stream_one(0x73, 2) == 0 && g_buf[2] == 2 && g_buf[3] == 255 &&
						get32(g_buf + 4) == 30000);
	CHECK(stream_read(2, 10) == 10 && !memcmp(g_buf + 6, "{\"s\":\"", 6) &&
							g_buf[2] == 1);
	CHECK(stream_all(2, 4096) == 29990);
	CHECK(stream_read(2, 10) == 0 && g_buf[2] == 2);
	CHECK(json(1, "s") == 0 && g_body_len == 30000 - 8);
	CHECK(stream_one(0x72, 2) == 0 && stream_read(2, 1) == -18);
	CHECK(json(1, "s") == 0);
	http(1, 4, "GET", "/hello", "", 0, 0);
	CHECK(get_wait() == 0x95 && stream_all(2, 5) == 11);
	http(1, 4, "GET", "/slow", "", 0, 0);
	CHECK(stream_read(2, 5) == -18);	/* the old one is gone */
	CHECK(get_wait() == 0x95 && stream_all(2, 5) == 4);
	CHECK(stream_all(0, 4096) == 300000 && stream_is_big(0, 1));
	stream_one(0x72, 0);
	/* a large answer finds room although a fast server fills the FIFO */
	CHECK(stream_open("/range/300000", 0, 4) == 0);
	CHECK(stream_wait(2, 32768));
	http(0, 1, "GET", "/big/2500000", "", 0, 0);
	for(i = 0; i < 1000 && !rd(7); i++) {
		SLEEP_MS(5);
	}
	SLEEP_MS(50);
	rd(1);
	frame(0x71, "\0\0\20", 3);
	for(i = 0; i < 40 && get_wait() == 0x91; i++) {
	}
	CHECK(i > 0 && i < 20 && g_len == 6 + 4096);
	wr(4, 1);				/* the reset ends both */
	CHECK(stream_one(0x73, 0) == 18 && stream_one(0x73, 2) == 18);
	for(i = 0; i < 40; i++) {
		stream_ask("http://", g_http_port, (i & 1) ? "/slow" :
						"/range/300000", 0, i & 12);
		SLEEP_MS(i % 5);
		if(i % 3 == 0) {
			wr(4, 1);
		} else {
			frame(0x72, "", 1);
			if(get() == 0xf0) {	/* the open's came first */
				CHECK(get() == 0xf2);
			}
		}
		CHECK(stream_one(0x73, 0) == 18 && rd(1) == IDLE);
	}
}

static void
connect_to(int sock, int flags, const char *host, int port)
{
	byte	b[300];

	b[0] = (byte)sock;
	b[1] = (byte)flags;
	b[2] = (byte)port;
	b[3] = (byte)(port >> 8);
	b[4] = (byte)strlen(host);
	memcpy(b + 5, host, strlen(host));
	frame(0x10, b, 5 + (int)strlen(host));
}

static int
event2(int op, int sock, int code)	/* the next frame is this one */
{
	int	got = get_wait();

	if(got == op && g_len == 2 && g_buf[0] == sock && g_buf[1] == code) {
		return 1;
	}
	printf("got %02x len %d: %02x %02x\n", got & 0xff, g_len, g_buf[0],
								g_buf[1]);
	return 0;
}

static void
send_text(int sock, const char *p, int n)
{
	static byte	b[2048];

	b[0] = (byte)sock;
	memcpy(b + 1, p, n);
	frame(0x11, b, n + 1);
}

/* Collects n bytes from a socket to g_body; *acks counts SEND_ACKs */
static int
receive(int sock, int n, int *acks)
{
	int	op;

	g_body_len = 0;
	while(g_body_len < n || *acks > 0) {
		op = get_wait();
		if(op == 0x9a && g_buf[0] == sock && g_buf[1] == 0) {
			(*acks)--;
		} else if(op == 0x91 && g_buf[0] == sock) {
			memcpy(g_body + g_body_len, g_buf + 1, g_len - 1);
			g_body_len += g_len - 1;
		} else {
			printf("receive: %02x\n", op & 0xff);
			return 0;
		}
	}
	return g_body_len == n;
}

/* One conversation with an echo server, for each kind of connection */
static void
test_echo(int flags, const char *host, int port)
{
	static char	block[2047];
	static byte	want[2047 * 40];
	char	bye[4] = "bye";
	byte	z = 0;
	int	acks, i;

	connect_to(0, flags, host, port);
	CHECK(event2(0x90, 0, 0));
	send_text(0, "hello", 5);
	acks = 1;
	CHECK(receive(0, 5, &acks) && body_is("hello"));
	send_text(0, (char *)&z, 1);
	acks = 1;
	CHECK(receive(0, 1, &acks) && g_body[0] == 0);
	/* more than the FIFO holds, and in order */
	for(i = 0; i < 40; i++) {
		memset(block, 'A' + i, sizeof(block));
		block[0] = (char)i;
		memcpy(want + i * 2047, block, 2047);
		send_text(0, block, 2047);
	}
	acks = 40;
	CHECK(receive(0, 2047 * 40, &acks) && !memcmp(g_body, want,
								2047 * 40));
	/* the server closes after "bye", which arrives first */
	send_text(0, bye, 3);
	acks = 1;
	CHECK(receive(0, 3, &acks) && body_is("bye"));
	CHECK(event2(0x92, 0, 0));
	send_text(0, bye, 3);
	CHECK(error_code() == 8);
	if(!(flags & 8)) {
		/* with TLS's goodbye; and a reset, which is not orderly */
		connect_to(0, flags, host, port);
		CHECK(event2(0x90, 0, 0));
		send_text(0, "goodbye", 7);
		acks = 1;
		CHECK(receive(0, 7, &acks) && event2(0x92, 0, 0));
		connect_to(0, flags, host, port);
		CHECK(event2(0x90, 0, 0));
		send_text(0, "reset", 5);
		acks = 1;
		CHECK(receive(0, 5, &acks) && event2(0x92, 0, 4));
	}
	/* we close; the socket can be used again at once */
	connect_to(0, flags, host, port);
	CHECK(event2(0x90, 0, 0));
	send_text(0, "x", 1);
	frame(0x12, "\0", 1);
	do {
		i = get_wait();
	} while(i == 0x9a || i == 0x91);
	CHECK(i == 0x92 && g_buf[0] == 0 && g_buf[1] == 0);
	connect_to(0, flags, host, port);
	CHECK(event2(0x90, 0, 0));
	frame(0x12, "\0", 1);
	CHECK(event2(0x92, 0, 0));
	CHECK(rd(1) == IDLE);
}

static void
test_sockets(void)
{
	int	i, acks;

	test_echo(0, "127.0.0.1", g_tcp_port);
	CHECK(g_up);
	if(g_tls_port) {
		connect_to(1, 1, "localhost", g_tls_port);
		CHECK(event2(0x90, 1, 6));	/* nobody vouches for it */
		frame(9, 0, 0);
		CHECK(get() == 0x89 && g_len == 5 && g_buf[0] == 0);
		test_echo(3, "localhost", g_tls_port);
		frame(9, 0, 0);
		CHECK(get() == 0x89 && g_buf[0] == 1 && g_buf[1] == 0);
		printf("TLS_INFO: \"%.*s\"", g_buf[2], g_buf + 3);
		i = 3 + g_buf[2];
		printf(" \"%.*s\"", g_buf[i], g_buf + i + 1);
		i += 1 + g_buf[i];
		printf(" \"%.*s\"\n", g_buf[i], g_buf + i + 1);
		/* two at a time */
		connect_to(0, 3, "localhost", g_tls_port);
		connect_to(1, 3, "localhost", g_tls_port);
		connect_to(2, 3, "localhost", g_tls_port);
		CHECK(event2(0x90, 2, 7));
		wr(4, 1);
		connect_to(0, 1, "127.0.0.1", g_tcp_port);	/* no TLS there */
		i = get_wait();
		CHECK(i == 0x90 && (g_buf[1] == 5 || g_buf[1] == 4));
	}
	test_echo(8, "127.0.0.1/ws?a=b", g_http_port);
	connect_to(0, 8, "127.0.0.1/hello", g_http_port);
	CHECK(event2(0x90, 0, 23));

	connect_to(0, 0, "127.0.0.1", g_closed_port);
	CHECK(event2(0x90, 0, 4));
	connect_to(0, 0, "no-such-host.invalid", 80);
	CHECK(event2(0x90, 0, 2));
	connect_to(0, 0, "a@b/c", 80);
	CHECK(event2(0x90, 0, 10));
	frame(0x12, "\0", 1);
	CHECK(error_code() == 8);
	frame(0x12, "\4", 1);
	CHECK(error_code() == 10);

	/* the server's close is waiting when we close: one CLOSED, not two */
	connect_to(0, 0, "127.0.0.1", g_tcp_port);
	CHECK(event2(0x90, 0, 0));
	send_text(0, "bye", 3);
	SLEEP_MS(300);
	for(i = 0; i < 20; i++) {
		rd(1);
	}
	frame(0x12, "\0", 1);
	acks = 1;
	CHECK(receive(0, 3, &acks));
	CHECK(event2(0x92, 0, 0));
	CHECK(rd(1) == IDLE);

	/* four at once; one that is full does not stop commands */
	for(i = 0; i < 4; i++) {
		connect_to(i, 0, "127.0.0.1", g_tcp_port);
	}
	for(i = 0; i < 4; i++) {
		CHECK(get_wait() == 0x90 && g_buf[1] == 0);
	}
	connect_to(2, 0, "127.0.0.1", g_tcp_port);
	CHECK(error_code() == 8);
	frame(1, 0, 0);
	CHECK(get() == 0x81 && g_buf[8] == 4);
	send_text(1, "flood", 5);
	CHECK(event2(0x9a, 1, 0));
	for(i = 0; i < 200; i++) {
		rd(1);
		SLEEP_MS(1);
	}
	frame(0x12, "\1", 1);
	for(i = 0; i < 100 && get() == 0x91; i++) {
	}
	CHECK(i > 5 && i < 20 && g_buf[0] == 1 && g_len == 2);
	send_text(3, "still", 5);
	acks = 1;
	CHECK(receive(3, 5, &acks) && body_is("still"));
	wr(4, 1);
	CHECK(rd(1) == IDLE);
}

static void
test_tools(void)
{
	char	b[40];

	frame(0xb, "localhost", 9);
	CHECK(get_wait() == 0x8b && g_buf[0] == 0 && g_buf[1] >= 1 &&
				g_len == 2 + 4 * g_buf[1] && g_buf[2] == 127);
	frame(0xb, "no-such-host.invalid", 20);
	frame(0xb, "localhost", 9);
	CHECK(error_code() == 15);
	CHECK(get_wait() == 0x8b && g_len == 2 && g_buf[0] == 2 &&
							g_buf[1] == 0);
	b[0] = (char)g_tcp_port;
	b[1] = (char)(g_tcp_port >> 8);
	memcpy(b + 2, "localhost", 9);
	frame(0xc, b, 11);
	CHECK(get_wait() == 0x8c && g_len == 7 && g_buf[0] == 0 &&
							g_buf[3] == 127);
	b[0] = (char)g_closed_port;
	b[1] = (char)(g_closed_port >> 8);
	frame(0xc, b, 11);
	CHECK(get_wait() == 0x8c && g_len == 7 && g_buf[0] == 4);
	frame(0xb, 0, 0);
	CHECK(error_code() == 10);
	frame(0xc, b, 2);
	CHECK(error_code() == 10);
}

/* Everything can be broken off at any moment, and the next request works */
static void
test_break(void)
{
	int	i;

	for(i = 0; i < 60; i++) {
		http(0, i & 1, "GET", (i & 2) ? "/slow" : "/big/2500000", "",
									0, 0);
		connect_to(1, 0, "127.0.0.1", g_tcp_port);
		connect_to(2, 8, "127.0.0.1/ws", g_http_port);
		frame(0xb, "localhost", 9);
		if(i % 3) {
			SLEEP_MS(i % 7);
			rd(1);
		}
		if(i % 5 == 0) {
			g_card->reset();
		} else if(i % 5 == 1) {
			cogs_attach(0);
			cogs_attach(4);
		} else {
			wr(4, 1);
		}
		CHECK(rd(1) == IDLE);
		SLEEP_MS(1);
		CHECK(rd(1) == IDLE);
	}
	http(0, 0, "GET", "/slow", "", 0, 0);	/* CLOSE ends a request */
	frame(0x12, "\0", 1);
	CHECK(event2(0x92, 0, 0));
	http(0, 0, "GET", "/hello", "", 0, 0);
	CHECK(http_end(0) == 0 && body_is("Hello, IIgs"));
	/* leave some under way for the end of the program */
	http(0, 0, "GET", "/slow", "", 0, 0);
	connect_to(1, 0, "127.0.0.1", g_tcp_port);
	SLEEP_MS(20);
}

/* ---- disks ---- */

static char	g_url[300];

static const char *
disk(const char *path)
{
	snprintf(g_url, sizeof(g_url), "http://127.0.0.1:%d/disk/%s",
							g_http_port, path);
	return g_url;
}

static int
asked(const char *path)		/* how often the server was asked for it */
{
	char	url[200];

	snprintf(url, sizeof(url), "/asked/%s", path);
	http(3, 0, "GET", url, "", 0, 0);
	if(http_end(3) != 0) {
		return -1;
	}
	g_body[g_body_len] = 0;
	return atoi((char *)g_body);
}

static void
tell(const char *path)
{
	http(3, 0, "GET", path, "", 0, 0);
	CHECK(http_end(3) == 0);
}

static int
vol_open(int handle, const char *url)	/* the result; blocks in g_buf + 2 */
{
	byte	b[300];
	int	n = (int)strlen(url);

	b[0] = (byte)handle;
	b[1] = 0;
	b[2] = (byte)n;
	memcpy(b + 3, url, (size_t)n);
	frame(0x50, b, 3 + n);
	return (get_wait() == 0xd0 && g_len == 6 && g_buf[0] == handle) ?
							g_buf[1] : -1;
}

static void
ask_block(int handle, int block, int flags)
{
	byte	b[6];

	b[0] = (byte)handle;
	b[1] = (byte)block;
	b[2] = (byte)(block >> 8);
	b[3] = (byte)(block >> 16);
	b[4] = 0;
	b[5] = (byte)flags;
	frame(0x51, b, flags < 0 ? 5 : 6);
}

static int
is_block(const byte *p, int block)
{
	int	i;

	for(i = 0; i < 512; i++) {
		if(p[i] != (byte)(block * 3 + block / 256 + i)) {
			return 0;
		}
	}
	return 1;
}

static int
vol_read(int handle, int block)		/* 0 and the right data, or the code */
{
	ask_block(handle, block, -1);
	if(get_wait() != 0xd1 || g_buf[0] != handle ||
					(int)get32(g_buf + 2) != block) {
		return -1;
	}
	if(g_buf[1]) {
		return g_len == 6 ? g_buf[1] : -2;
	}
	return (g_len == 518 && is_block(g_buf + 6, block)) ? 0 : -3;
}

static int
vol_write(int handle, int block, const byte *data)
{
	byte	b[517];

	b[0] = (byte)handle;
	b[1] = (byte)block;
	b[2] = (byte)(block >> 8);
	b[3] = b[4] = 0;
	memcpy(b + 5, data, 512);
	frame(0x57, b, 517);
	return (get_wait() == 0xd7 && g_len == 6 && g_buf[0] == handle &&
			(int)get32(g_buf + 2) == block) ? g_buf[1] : -1;
}

static int
vol_simple(int op, int arg)		/* a command with one byte */
{
	byte	b = (byte)arg;

	frame(op, &b, 1);
	return (get_wait() == (op | 0x80)) ? 0 : -1;
}

static int
vol_stat(int handle)		/* blocks, + 1000000 when read only; -code */
{
	if(vol_simple(0x5b, handle) || g_len != 7 || g_buf[0] != handle) {
		return -1000;
	}
	return g_buf[1] ? -g_buf[1] :
			(int)get32(g_buf + 2) + (g_buf[6] ? 1000000 : 0);
}

static int
mount_set(int unit, const char *url)
{
	byte	b[300];
	int	n = (int)strlen(url);

	b[0] = (byte)unit;
	b[1] = (byte)n;
	memcpy(b + 2, url, (size_t)n);
	frame(0x55, b, 2 + n);
	return (get_wait() == 0xd5 && g_len == 1) ? g_buf[0] : -1;
}

static int
mount_is(int unit, const char *url)
{
	return vol_simple(0x56, unit) == 0 && g_buf[0] == 0 &&
		g_buf[1] == unit && g_buf[2] == strlen(url) &&
		!memcmp(g_buf + 3, url, strlen(url));
}

static int
switched(int unit)
{
	return (vol_simple(0x58, unit) == 0 && g_buf[0] == 0) ? g_buf[2] : -1;
}

static void
test_volumes(void)
{
	byte	data[512];
	char	first[300];
	int	i, n, count;

	/* handles, sizes and formats */
	CHECK(vol_stat(3) == -16 && vol_read(3, 0) == 16);
	CHECK(vol_open(3, disk("rw/raw.po")) == 0 && get32(g_buf + 2) == 300);
	CHECK(vol_stat(3) == 300);
	CHECK(vol_read(3, 0) == 0 && vol_read(3, 299) == 0);
	CHECK(vol_read(3, 300) == 17 && vol_read(3, 0x10000) == 17);
	CHECK(vol_open(0, disk("rw/a.2mg")) == 0 && get32(g_buf + 2) == 80);
	CHECK(vol_read(0, 0) == 0 && vol_read(0, 79) == 0);
	CHECK(vol_open(1, disk("rw/lies.2mg")) == 0 && get32(g_buf + 2) == 80);
	CHECK(vol_read(1, 79) == 0);
	CHECK(vol_open(1, disk("rw/part.2mg")) == 0 && get32(g_buf + 2) == 70);
	CHECK(vol_read(1, 69) == 0 && vol_read(1, 70) == 17);
	CHECK(vol_open(1, disk("rw/dos.2mg")) == 11);
	CHECK(vol_open(1, disk("rw/tiny")) == 12);
	CHECK(vol_open(1, disk("rw/none.po")) == 12);
	CHECK(vol_open(1, disk("rw/big.po")) == 0 && get32(g_buf + 2) == 65535);
	CHECK(vol_stat(1) == 65535);
	CHECK(vol_open(1, "file:///etc/hosts") == 11);
	CHECK(vol_open(1, "http://a b/") == 10);
	snprintf(first, sizeof(first), "http://127.0.0.1:%d/x", g_closed_port);
	CHECK(vol_open(1, first) == 4);
	CHECK(vol_read(0, 5) == 0);		/* the others are still there */

	/* reading ahead: one request for 32 blocks, then more at a time */
	count = asked("rw/raw.po");
	for(i = 32; i < 256; i++) {
		CHECK(vol_read(3, i) == 0);
	}
	n = asked("rw/raw.po") - count;
	CHECK(n == 2);
	count = rd(9);
	CHECK(vol_read(3, 40) == 0 && rd(9) == ((count + 1) & 0xff));

	/* the registers */
	wr(0xd, 3);
	CHECK(rd(0xf) == 0x80 && rd(0xd) == (300 & 0xff) && rd(0xe) == 1);
	wr(0xd, 5);
	CHECK(rd(0xf) == 0 && rd(0xd) == 0);
	wr(0xd, 8);
	CHECK(rd(0xf) == 0);

	/* the block window */
	ask_block(3, 7, 1);
	CHECK(get_wait() == 0xd1 && g_len == 6 && g_buf[1] == 0);
	CHECK(g_card->exp_read(0, g_now) == 0xff);
	wr(4, 0x80);
	for(i = 0; i < 512; i++) {
		data[i] = (byte)g_card->exp_read(i, g_now);
	}
	CHECK(is_block(data, 7));
	wr(4, 0x40);
	CHECK(g_card->exp_read(5, g_now) == 0xff);
	wr(4, 0x80);
	for(i = 0; i < 511; i++) {
		g_card->exp_write(i, 0x33, g_now);
	}
	wr(4, 0x40);
	frame(0x57, "\3\7\0\0\0\1", 6);
	CHECK(get_wait() == 0xd7 && g_len == 6 && g_buf[1] == 19);
	wr(4, 0x80);
	for(i = 0; i < 512; i++) {
		g_card->exp_write(i, (unsigned)i >> 1, g_now);
	}
	frame(0x57, "\3\7\0\0\0\1", 6);
	CHECK(get_wait() == 0xd7 && g_buf[1] == 0);

	/* writing: the cache and the server both have it */
	ask_block(3, 7, -1);
	CHECK(get_wait() == 0xd1 && g_len == 518 && g_buf[6 + 100] == 50);
	CHECK(vol_simple(0x52, 3) == 0 && g_len == 2 && g_buf[1] == 0);
	CHECK(vol_stat(3) == -16);
	CHECK(vol_open(3, disk("rw/raw.po")) == 0);
	ask_block(3, 7, -1);
	CHECK(get_wait() == 0xd1 && g_len == 518 && g_buf[6 + 100] == 50);
	CHECK(vol_read(3, 6) == 0 && vol_read(3, 8) == 0);
	for(i = 0; i < 512; i++) {
		data[i] = (byte)(7 * 3 + i);
	}
	CHECK(vol_write(3, 7, data) == 0 && vol_read(3, 7) == 0);
	memset(data, 1, sizeof(data));
	CHECK(vol_write(0, 79, data) == 0);	/* 2IMG: behind the header */
	CHECK(vol_open(0, disk("rw/a.2mg")) == 0 && vol_read(0, 78) == 0);
	ask_block(0, 79, -1);
	CHECK(get_wait() == 0xd1 && g_buf[1] == 0 && g_buf[6] == 1);
	CHECK(vol_write(3, 300, data) == 17);

	/* and where that is not allowed, without asking the server */
	CHECK(vol_open(2, disk("ro/raw.po")) == 0 && vol_stat(2) == 1000300);
	CHECK(vol_open(1, disk("plain/raw.po")) == 0 && vol_stat(1) == 1000300);
	count = asked("plain/raw.po");
	CHECK(vol_write(1, 3, data) == 11 && asked("plain/raw.po") == count);
	CHECK(vol_open(1, disk("rw/locked.2mg")) == 0 && vol_stat(1) == 1000080);
	CHECK(vol_open(1, disk("refuse/raw.po")) == 0 && vol_stat(1) == 300);
	CHECK(vol_write(1, 3, data) == 11 && vol_stat(1) == 1000300);
	count = asked("refuse/raw.po");
	CHECK(vol_write(1, 3, data) == 11 && asked("refuse/raw.po") == count);
	CHECK(vol_read(1, 3) == 0);
	/* the share is locked and unlocked while in use */
	CHECK(vol_open(1, disk("rw/raw.po")) == 0 && switched(2) == 0);
	tell("/lock/1");
	CHECK(vol_read(1, 0) == 0 && vol_stat(1) == 1000300 && switched(2) == 1);
	tell("/lock/0");
	CHECK(vol_read(1, 40) == 0 && vol_stat(1) == 300 && switched(2) == 1);

	/* servers of all kinds */
	CHECK(vol_open(1, disk("whole/raw.po")) == 0 && get32(g_buf + 2) == 300);
	CHECK(vol_read(1, 0) == 11);
	cogs_vol_text(1, first, sizeof(first));
	CHECK(!strcmp(first, "no ranges on server"));
	CHECK(vol_open(1, disk("moved/raw.po")) == 0);
	CHECK(vol_read(1, 0) == 0 && vol_read(1, 100) == 0);
	CHECK(asked("moved/raw.po") == 1);	/* the way is remembered */
	CHECK(vol_open(1, disk("signed/raw.po")) == 0);
	CHECK(vol_read(1, 0) == 0 && vol_read(1, 100) == 0);
	CHECK(asked("signed/raw.po") == 2);	/* and asked for again */
	CHECK(vol_open(1, disk("rw/grow.po")) == 0 && vol_read(1, 0) == 0);
	tell("/grow/grow.po");
	CHECK(vol_read(1, 0) == 0);
	CHECK(vol_read(1, 64) == 16 && switched(2) == 1);
	CHECK(vol_stat(1) == -16);
	CHECK(mount_set(2, disk("rw/grow.po")) == 0 && vol_read(1, 0) == 0);
	tell("/grow/grow.po");
	CHECK(switched(2) == 1 && vol_read(1, 64) == 12 && switched(2) == 1);
	CHECK(vol_stat(1) == 102 && vol_read(1, 64) == 0);
	CHECK(mount_set(2, "") == 0);

	/* a slow server holds up nobody else */
	CHECK(vol_open(1, disk("slow/raw.po")) == 0);
	ask_block(1, 0, -1);
	frame(0, 0, 0);
	CHECK(is_ping());
	CHECK(vol_read(0, 0) == 0);
	ask_block(1, 1, -1);			/* one at a time per disk */
	CHECK(get() == 0xd1 && g_len == 6 && g_buf[1] == 15);
	CHECK(get_wait() == 0xd1 && g_len == 518 && is_block(g_buf + 6, 0));
	ask_block(1, 64, -1);			/* taken away meanwhile */
	frame(0x52, "\1", 1);
	CHECK(get() == 0xd2 && get_wait() == 0xd1 && g_buf[1] == 16);
	CHECK(vol_open(1, disk("slow/raw.po")) == 0);
	ask_block(1, 0, -1);			/* a reset ends the command, */
	wr(4, 1);
	CHECK(rd(1) == IDLE);
	SLEEP_MS(600);
	CHECK(rd(1) == IDLE);
	count = asked("slow/raw.po");		/* not the disk */
	CHECK(vol_read(1, 0) == 0 && asked("slow/raw.po") == count);

	/* more blocks than the FIFO holds: each comes whole and in order */
	for(i = 0; i < 8; i++) {
		CHECK(vol_open(i, disk("rw/raw.po")) == 0);
		CHECK(vol_read(i, 0) == 0);
	}
	for(n = 0; n < 6; n++) {
		for(i = 0; i < 8; i++) {
			ask_block(i, n, -1);
		}
		for(i = 0; i < 8; i++) {
			CHECK(get_wait() == 0xd1 && g_len == 518 &&
						is_block(g_buf + 6, n));
		}
	}

#ifdef VOL_SILENCE_MS			/* built with a short one, not 8 s */
	CHECK(vol_open(1, disk("mute/raw.po")) == 0);
	CHECK(vol_read(1, 64) == 0);		/* the second try */
	CHECK(asked("mute/raw.po") == 3);
#endif

	/* stored addresses */
	for(i = 0; i < 8; i++) {
		CHECK(vol_simple(0x52, i) == 0);
	}
	wr(4, 1);
	strcpy(first, disk("rw/raw.po"));
	CHECK(mount_is(3, ""));
	CHECK(mount_set(3, first) == 0 && mount_is(3, first));
	CHECK(mount_set(4, first) == 20 && mount_is(4, ""));
	CHECK(mount_set(3, first) == 0);
	CHECK(mount_set(9, first) == 10 && mount_set(0, first) == 10);
	CHECK(mount_set(4, "ftp://x/y") == 11);
	CHECK(switched(3) == 1 && switched(3) == 0);
	CHECK(vol_read(2, 1) == 0 && vol_stat(2) == 300);
	CHECK(mount_set(3, disk("rw/part.2mg")) == 0 && vol_stat(2) == 70);
	CHECK(mount_set(3, "") == 0 && vol_stat(2) == -16);
	snprintf((char *)data, sizeof(data), "%c%s", (int)strlen(first), first);
	frame(0x53, data, 1 + (int)strlen(first));
	CHECK(get_wait() == 0xd3 && g_len == 1 && g_buf[0] == 0);
	frame(0x54, 0, 0);
	CHECK(get_wait() == 0xd4 && g_buf[0] == strlen(first) &&
				!memcmp(g_buf + 1, first, g_buf[0]));
	CHECK(mount_is(1, first) && vol_read(0, 2) == 0);
	/* the look that a start-up takes also answers the first call */
	CHECK(mount_set(8, disk("slow/none.po")) == 0);
	CHECK(vol_stat(7) == -12 && asked("slow/none.po") == 1);
	CHECK(mount_set(8, "") == 0);
	/* settings that are changed from outside (a bookmark) */
	g_cogs_disk[0] = strdup(disk("rw/part.2mg"));
	CHECK(vol_stat(0) == 70 && switched(1) == 1);

	/* Eject: another call after it, and the disk is gone for good */
	CHECK(mount_set(2, first) == 0 && vol_stat(1) == 300);
	CHECK(vol_simple(0x69, 1) == 0 && g_len == 2 && g_buf[0] == 0);
	CHECK(vol_simple(0x69, 2) == 0 && g_len == 2 && g_buf[1] == 2);
	wr(0xd, 1);
	CHECK(rd(0xf) == 0);
	CHECK(g_cogs_disk[0][0] && g_cogs_disk[1][0]);
	/* a new start first: it was Shut Down, and they come back */
	frame(0x6a, "\0", 1);
	CHECK(vol_stat(1) == 300 && vol_stat(0) == 70);
	CHECK(vol_simple(0x69, 2) == 0);
	g_card->reset();
	CHECK(vol_stat(1) == 300);
	CHECK(vol_simple(0x69, 2) == 0);
	CHECK(vol_stat(1) == -16 && !g_cogs_disk[1][0] && mount_is(1, g_url));
	CHECK(vol_simple(0x69, 9) == 0 && g_buf[0] == 10);

	/* nothing left over when the card goes in the middle of it all */
	for(i = 0; i < 30; i++) {
		mount_set(1 + i % 8, disk(i & 1 ? "slow/raw.po" : "rw/raw.po"));
		ask_block(i % 8, i, -1);
		SLEEP_MS(i % 5);
		if(i % 10 == 9) {
			cogs_attach(0);
			cogs_attach(4);
		} else if(i % 3 == 0) {
			wr(4, 1);
		}
	}
	for(i = 0; i < 8; i++) {
		g_cogs_disk[i] = "";
	}
	cogs_attach(0);
	cogs_attach(4);
	CHECK(rd(1) == IDLE && vol_stat(0) == -16);
}

/* test_cogs web <https address>: one page and one TLS socket from outside */
static int
test_web(const char *url)
{
	char	host[256];
	int	acks = 1, i;

	http(0, 0, "GET", url, "", 0, 0);
	CHECK(http_end(0) == 0 && g_status == 200 && g_body_len > 0);
	printf("%d bytes\n", g_body_len);
	frame(9, 0, 0);
	CHECK(get() == 0x89 && g_buf[0] == 1 && g_buf[1] == 1);
	for(i = 2; i < g_len; i += 1 + g_buf[i]) {
		printf("TLS_INFO: %.*s\n", g_buf[i], g_buf + i + 1);
	}
	snprintf(host, sizeof(host), "%s", strstr(url, "//") + 2);
	host[strcspn(host, "/")] = 0;
	connect_to(0, 1, host, 443);
	CHECK(event2(0x90, 0, 0));
	snprintf((char *)g_body, 400, "HEAD / HTTP/1.1\r\nHost: %s\r\n\r\n",
									host);
	send_text(0, (char *)g_body, (int)strlen((char *)g_body));
	while(acks > 0 && (i = get_wait()) == 0x9a) {
		acks--;
	}
	CHECK(get_wait() == 0x91 && !memcmp(g_buf + 1, "HTTP/1.1 ", 9));
	return g_failed != 0;
}

int
main(int argc, char **argv)
{
	cogs_attach(4);
	if(!g_card) {
		printf("the card is not there\n");
		return 1;
	}
	g_up = rd(1) & 0x10;
	printf("network: %s\n", g_up ? "yes" : "no libcurl");
	if(argc == 3 && !strcmp(argv[1], "web")) {
		return test_web(argv[2]);
	}
	test_registers();
	test_indexed_store();
	test_frames();
	test_commands();
	test_json();
	test_link();
	if(argc >= 5) {
		g_http_port = atoi(argv[1]);
		g_tcp_port = atoi(argv[2]);
		g_closed_port = atoi(argv[3]);
		g_tls_port = atoi(argv[4]);	/* 0 = no such server */
		CHECK(g_up);
		if(g_up) {
			test_http();
			test_retain();
			test_sockets();
			test_tools();
			test_break();
			wr(4, 1);
			if(argc >= 6) {
				test_streams(atoi(argv[5]));
				wr(4, 1);
			}
			test_volumes();
			/* one under way for the end of the program */
			mount_set(1, disk("slow/raw.po"));
			stream_open("/range/300000", 0, 4);
		}
	} else {
		cogs_attach(0);
		CHECK(g_card == 0);
	}
	printf("test_cogs: %d checks, %d failed\n", g_checks, g_failed);
	return g_failed != 0;
}
