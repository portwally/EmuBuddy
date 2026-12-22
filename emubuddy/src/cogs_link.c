/* The link layer of the CoGS card: the Apple's own TCP/IP, Marinetti for one,
 * sends and receives network frames through the card. See cogs_link.h.
 *
 * The frames go into the same private network as the Uthernet II's
 * (net_slirp.c). The real card's bridge puts the Apple into the house's
 * network; here it is one more machine in EmuBuddy's.
 *
 * In bridge mode a frame is an Ethernet frame. In NAT mode it is a bare IP
 * packet of 192.168.42.2, with the gateway and DNS server at 192.168.42.1, and
 * the card changes the addresses. All of this runs in the emulator's thread. */

#include <string.h>
#include "uthernet2.h"
#include "cogs_link.h"
#include "cogs_net.h"

typedef unsigned char	byte;
typedef unsigned int	word32;

#define FRAME_MAX	COGS_FRAME_MAX
#define QUEUE_SIZE	17920		/* as on the card */

/* The card's address here. It lies outside of those that net_slirp.c gives
 * to its clients (from .2 on), so that no TCP/IP ever gets the same one. */
const byte g_cogs_ip[4] = { 192, 168, 64, 253 };
const byte g_cogs_gate[4] = { 192, 168, 64, 1 };	/* and DNS */
const byte g_cogs_mac[6] = { 0x02, 'E', 'B', 0, 0, 3 };

/* NAT mode: the Apple's side, and the address it has in our network */
static const byte g_nat_host[4] = { 192, 168, 42, 2 };
static const byte g_nat_gate[4] = { 192, 168, 42, 1 };
static const byte g_nat_ip[4] = { 192, 168, 64, 252 };

static int	g_open, g_mode;
static int	g_have_ip;		/* LINK_IP came */
static byte	g_ip[4];
static int	g_arp_due;		/* NAT: somebody asked for our address */

/* Frames for the Apple, each after its length in two bytes */
static byte	g_q[QUEUE_SIZE];
static word32	g_q_rd, g_q_wr;		/* only go up */
static int	g_frames;
static unsigned	g_tx_count, g_rx_count;	/* for the status bar */

static void
q_byte(int val)
{
	g_q[g_q_wr++ % QUEUE_SIZE] = (byte)val;
}

static void
q_frame(const byte *p, int n)
{
	int	i;

	if(QUEUE_SIZE - (g_q_wr - g_q_rd) < (word32)n + 2) {
		return;			/* full: the newest is lost */
	}
	q_byte(n);
	q_byte(n >> 8);
	for(i = 0; i < n; i++) {
		q_byte(p[i]);
	}
	g_frames++;
}

static void
q_clear(void)
{
	g_q_rd = g_q_wr = 0;
	g_frames = 0;
}

/* ---- NAT ---- */

/* The checksum of IP, TCP and UDP: a sum of 16-bit words, inverted. When one
 * address is replaced, the old one is taken out and the new one put in. */
static void
fix_checksum(byte *sum, const byte *was, const byte *is)
{
	word32	s = (word32)(~((sum[0] << 8) | sum[1]) & 0xffff);
	int	i;

	for(i = 0; i < 4; i += 2) {
		s += (word32)(~((was[i] << 8) | was[i + 1]) & 0xffff);
		s += (word32)((is[i] << 8) | is[i + 1]);
	}
	while(s >> 16) {
		s = (s & 0xffff) + (s >> 16);
	}
	s = ~s & 0xffff;
	sum[0] = (byte)(s >> 8);
	sum[1] = (byte)s;
}

/* Replaces the address at offset at (12 source, 16 destination) if it is was */
static void
replace_ip(byte *ip, int n, int at, const byte *was, const byte *is)
{
	int	hdr = (ip[0] & 15) * 4;
	int	first = !(ip[6] & 0x1f) && !ip[7];	/* not a later part */

	if(memcmp(ip + at, was, 4)) {
		return;
	}
	fix_checksum(ip + 10, was, is);
	if(first && ip[9] == 6 && n >= hdr + 18) {
		fix_checksum(ip + hdr + 16, was, is);
	} else if(first && ip[9] == 17 && n >= hdr + 8 &&
					(ip[hdr + 6] || ip[hdr + 7])) {
		fix_checksum(ip + hdr + 6, was, is);
		if(!ip[hdr + 6] && !ip[hdr + 7]) {
			ip[hdr + 6] = ip[hdr + 7] = 0xff; /* 0 means "none" */
		}
	}
	memcpy(ip + at, is, 4);
}

/* The length of the IP packet at p, 0 if it is none; n bytes are there */
static int
ip_length(const byte *p, int n)
{
	int	len, hdr;

	if(n < 20 || (p[0] >> 4) != 4) {
		return 0;
	}
	hdr = (p[0] & 15) * 4;
	len = (p[2] << 8) | p[3];
	return (hdr >= 20 && len >= hdr && len <= n) ? len : 0;
}

/* Tells the network that g_nat_ip is here */
static void
nat_arp(void)
{
	static const byte head[8] = { 0, 1, 8, 0, 6, 4, 0, 2 };
	byte	f[60];

	memset(f, 0, sizeof(f));
	memset(f, 0xff, 6);
	memcpy(f + 6, g_cogs_mac, 6);
	f[12] = 0x08;
	f[13] = 0x06;
	memcpy(f + 14, head, 8);
	memcpy(f + 22, g_cogs_mac, 6);
	memcpy(f + 28, g_nat_ip, 4);
	memset(f + 32, 0xff, 6);
	memcpy(f + 38, g_nat_ip, 4);
	net_send(f, sizeof(f));
}

/* ---- from the network ---- */

static void
link_receive(const uint8_t *f, int n)
{
	static const byte everyone[6] = { 255, 255, 255, 255, 255, 255 };
	byte	ip[FRAME_MAX];
	int	type, len;

	if(!g_open || n < 14 || n > FRAME_MAX) {
		return;
	}
	type = (f[12] << 8) | f[13];
	if(type == 0x0806) {
		if(!(g_mode & LINK_NAT)) {
			q_frame(f, n);
		} else if(n >= 42 && f[21] == 1 &&
						!memcmp(f + 38, g_nat_ip, 4)) {
			g_arp_due = 1;	/* not now: the network is calling */
		}
		return;
	}
	len = (type == 0x0800) ? ip_length(f + 14, n - 14) : 0;
	if(!len) {
		return;
	}
	if(g_mode & LINK_NAT) {
		if(!memcmp(f + 30, g_nat_ip, 4)) {
			memcpy(ip, f + 14, (size_t)len);
			replace_ip(ip, len, 16, g_nat_ip, g_nat_host);
			replace_ip(ip, len, 12, g_cogs_gate, g_nat_gate);
			q_frame(ip, len);
		}
		return;
	}
	if(memcmp(f, everyone, 6)) {
		if((f[0] & 1) || !memcmp(f + 30, g_cogs_ip, 4) ||
				(g_have_ip && memcmp(f + 30, g_ip, 4))) {
			return;		/* multicast, or not for the Apple */
		}
	}
	q_frame(f, n);
}

/* ---- commands ---- */

int
cogs_link_open(int mode)
{
	if(mode & ~(LINK_NAT | LINK_POLLED)) {
		return E_BAD_FRAME;
	}
	if(net_init() != 0) {
		return E_UNSUPPORTED;	/* built without libslirp */
	}
	cogs_link_close();
	net_set_receiver(link_receive);
	g_mode = mode;
	g_open = 1;
	if(mode & LINK_NAT) {
		nat_arp();
	}
	return 0;
}

void
cogs_link_close(void)
{
	g_open = g_mode = 0;
	g_have_ip = 0;
	memset(g_ip, 0, sizeof(g_ip));
	g_arp_due = 0;
	q_clear();
}

int
cogs_link_ip(const byte *ip)
{
	if(!g_open) {
		return E_SOCKET_STATE;
	}
	memcpy(g_ip, ip, 4);
	g_have_ip = (ip[0] | ip[1] | ip[2] | ip[3]) != 0;
	return 0;
}

void
cogs_link_send(const byte *p, int n)
{
	byte	f[FRAME_MAX];
	int	len;

	if(!g_open || n > FRAME_MAX) {
		return;
	}
	if(!(g_mode & LINK_NAT)) {
		if(n >= 14) {
			net_send(p, n);
			g_tx_count++;
		}
		return;
	}
	len = ip_length(p, n);
	if(!len || len > FRAME_MAX - 14) {
		return;
	}
	memset(f, 0xff, 6);		/* there is only the gateway to hear it */
	memcpy(f + 6, g_cogs_mac, 6);
	f[12] = 0x08;
	f[13] = 0x00;
	memcpy(f + 14, p, (size_t)len);
	replace_ip(f + 14, len, 12, g_nat_host, g_nat_ip);
	replace_ip(f + 14, len, 16, g_nat_gate, g_cogs_gate);
	net_send(f, 14 + len);
	g_tx_count++;
}

static void
answer_arp(void)
{
	if(g_arp_due) {
		g_arp_due = 0;
		nat_arp();
	}
}

int
cogs_link_take(byte *out, int polled)
{
	int	n, i;

	answer_arp();
	if(!g_frames || polled != ((g_mode & LINK_POLLED) != 0)) {
		return 0;
	}
	n = g_q[g_q_rd % QUEUE_SIZE] | (g_q[(g_q_rd + 1) % QUEUE_SIZE] << 8);
	g_q_rd += 2;
	for(i = 0; i < n; i++) {
		out[i] = g_q[g_q_rd++ % QUEUE_SIZE];
	}
	g_frames--;
	g_rx_count++;
	return n;
}

void
cogs_link_counters(unsigned *tx, unsigned *rx)
{
	*tx = g_tx_count;
	*rx = g_rx_count;
}

int
cogs_link_queued(void)
{
	answer_arp();		/* an idle driver looks at nothing else */
	return !(g_mode & LINK_POLLED) ? 0 : (g_frames > 255) ? 255 : g_frames;
}

int
cogs_link_active(void)
{
	return g_open;
}

void
cogs_link_info(byte *out)
{
	out[0] = (byte)g_open;
	out[1] = (byte)g_mode;
	memcpy(out + 2, g_ip, 4);
}
