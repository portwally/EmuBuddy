/* The link layer of the CoGS card (cogs_link.c): network frames of the Apple's
 * own TCP/IP. For the emulator's thread; nothing here waits. */
#ifndef EMUBUDDY_COGS_LINK_H
#define EMUBUDDY_COGS_LINK_H

/* The mode of LINK_OPEN: 0 is a bridge that carries Ethernet frames */
#define LINK_NAT	0x01		/* IP packets, the card translates */
#define LINK_POLLED	0x80		/* the Apple fetches them: LINK_POLL */

#define COGS_FRAME_MAX	1514

/* The card's own place in EmuBuddy's network, also for NETINFO */
extern const unsigned char g_cogs_ip[4], g_cogs_gate[4], g_cogs_mac[6];

int	cogs_link_open(int mode);		/* 0 or an error code */
void	cogs_link_close(void);
int	cogs_link_active(void);
/* The address that the Apple's TCP/IP has; 0 or an error code */
int	cogs_link_ip(const unsigned char *ip);
void	cogs_link_send(const unsigned char *p, int n);
/* The next frame for the Apple into out (COGS_FRAME_MAX bytes); returns its
 * length, 0 = none. polled says which way the caller delivers it. */
int	cogs_link_take(unsigned char *out, int polled);
int	cogs_link_queued(void);			/* for the LINKQ register */
/* Frames sent and received since the start, for the status bar */
void	cogs_link_counters(unsigned *tx, unsigned *rx);
/* The last six bytes of NETINFO: open, mode, the Apple's address */
void	cogs_link_info(unsigned char *out);

#endif
