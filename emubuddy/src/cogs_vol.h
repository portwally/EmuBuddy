/* The disks of the CoGS card (cogs_vol.c): images on web servers.
 * All functions are for the emulator's thread, and none of them waits. */
#ifndef EMUBUDDY_COGS_VOL_H
#define EMUBUDDY_COGS_VOL_H

#include "cogs_net.h"

#define VOL_PENDING	(-1)	/* the network is at work: ask again */

/* One call for a disk. A unit counts from 0 here (the card's "handle"). */
typedef struct Vol_req {
	int	op;		/* $50 open, $51 read, $57 write, $5B status */
	int	unit;
	unsigned block;
	unsigned char data[512];	/* read or to be written */
	/* cogs_vol.c's own */
	int	job, wjob;
} Vol_req;

/* Starts a call, and goes on with it. Both return the card's result code or
 * VOL_PENDING. cogs_vol_open() is the start for $50. */
int	cogs_vol_begin(Vol_req *r, int op, int unit, unsigned block);
int	cogs_vol_open(Vol_req *r, int unit, const unsigned char *url, int n);
int	cogs_vol_step(Vol_req *r);

/* What is known of a unit, without asking the network */
#define VIEW_VALID	0x80	/* +F, the card's register */
#define VIEW_BIT16	0x04
#define VIEW_SWITCHED	0x02
#define VIEW_READONLY	0x01
int	cogs_vol_view(int unit, unsigned *blocks);
int	cogs_vol_take_switched(int unit);	/* and clears it */
int	cogs_vol_failed_before(int unit);	/* see cogs_vol.c */

/* These return the card's result code */
int	cogs_vol_mount_set(int unit, const unsigned char *url, int n);
int	cogs_vol_close(int unit);
int	cogs_vol_eject(int unit);
const char *cogs_vol_stored(int unit);

/* The IIgs calls the card: this settles what an eject meant (cogs_vol.c) */
#define HOST_BOOT	0	/* it starts up */
#define HOST_CALL	1	/* any call but an eject */
#define HOST_GSOS	2	/* a call as only GS/OS makes them */
void	cogs_vol_host(int what);

void	cogs_vol_drop_all(void);	/* the card is taken out */
int	cogs_vol_count(void);		/* VOLIO: blocks read and written */
/* For the window: a few words about the unit, "" for an empty one */
void	cogs_vol_text(int unit, char *buf, int size);

#endif
