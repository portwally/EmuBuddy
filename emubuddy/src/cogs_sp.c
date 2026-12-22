/* The slot ROM of the CoGS card: starting up, ProDOS block calls and SmartPort
 * calls for its eight disks. The ROM itself (cogs.c) has only a WDM in it that
 * leads here by way of smartport.c.
 *
 * The network takes its time, and the emulator must not stand still for it:
 * no picture, no sound, no menu. So a call that has to wait puts the program
 * counter back on the WDM and returns. The IIgs executes it again at once and
 * asks again, as the real card's ROM waits in a loop, until the block is there.
 * How long that can take is limited in cogs_net.c. */

#include "defc.h"
#include "cogs.h"
#include "cogs_vol.h"

extern Engine_reg engine;

#define WDM_SIZE	3		/* 42 C7 00 */
#define UNITS		COGS_UNITS

#define SP_BADCMD	0x01
#define SP_BADPCNT	0x04
#define SP_BADCTL	0x21
#define SP_IOERROR	0x27
#define SP_NODRIVE	0x28
#define SP_NOWRITE	0x2b
#define SP_OFFLINE	0x2f

/* The call that is waiting. An interrupt can come in between, and what it
 * calls could end up here too: hence the check that it is the same one. */
static struct {
	int	busy;
	word32	key[4];
	Vol_req	req;
} g_wait;

void
cogs_sp_reset(void)
{
	g_wait.busy = 0;
}

/* A call for a disk: starts it, or goes on with it when it is the one that
 * waits. For a write the block is taken from buf, once. */
static int
volume(int op, int unit, word32 block, word32 buf, word32 caller)
{
	word32	key[4];
	int	i, result;

	key[0] = ((word32)op << 8) | (word32)unit;
	key[1] = block;
	key[2] = buf;
	key[3] = (caller << 16) | engine.stack;
	if(g_wait.busy && !memcmp(key, g_wait.key, sizeof(key))) {
		result = cogs_vol_step(&g_wait.req);
	} else if(caller && cogs_vol_failed_before(unit)) {
		result = E_VOL_NOMOUNT;	/* not at a start-up: that waits */
	} else {
		if(op == 0x57) {
			for(i = 0; i < 512; i++) {
				g_wait.req.data[i] = get_memory_c(buf + i);
			}
		}
		memcpy(g_wait.key, key, sizeof(key));
		result = cogs_vol_begin(&g_wait.req, op, unit, block);
	}
	g_wait.busy = result == VOL_PENDING;
	if(g_wait.busy) {
		engine.kpc = (engine.kpc - WDM_SIZE) & 0xffff;
	} else if(op == 0x51 && result == 0 && buf < 0xfc0000) {
		for(i = 0; i < 512; i++) {
			set_memory_c(buf + i, g_wait.req.data[i], 1);
		}
	}
	return result;
}

/* Is there a disk, and how large? 0, E_VOL_NOMOUNT or VOL_PENDING */
static int
look(int unit, word32 caller, word32 *blocks, int *readonly)
{
	int	result, view;

	*blocks = 0;
	*readonly = 0;
	result = volume(0x5b, unit, 0, 0, caller);
	if(result == 0) {
		view = cogs_vol_view(unit, blocks);
		*readonly = (view & VIEW_READONLY) != 0;
	}
	return result;
}

/* The card's result as an error of ProDOS */
static int
os_error(int result, int op)
{
	return (result == 0) ? 0 :
		(result == E_UNSUPPORTED && op == 0x57) ? SP_NOWRITE :
		(result == E_VOL_NOMOUNT) ? SP_OFFLINE : SP_IOERROR;
}

static void
finish(int error)			/* A, and the carry */
{
	engine.acc = (engine.acc & 0xff00) | (word32)error;
	engine.psr = (engine.psr & ~1) | (error != 0);
}

/* ---- the ProDOS block call: drives 1 and 2 are units 1 and 2 ---- */

static void
prodos_call(void)
{
	word32	dp = engine.direct, buf, block, blocks;
	int	cmd, unit, op, result, error, readonly;

	cmd = get_memory_c((dp + 0x42) & 0xffff);
	unit = get_memory_c((dp + 0x43) & 0xffff) >> 7;
	buf = get_memory_c((dp + 0x44) & 0xffff) |
				(get_memory_c((dp + 0x45) & 0xffff) << 8);
	block = get_memory_c((dp + 0x46) & 0xffff) |
				(get_memory_c((dp + 0x47) & 0xffff) << 8);
	if(!g_wait.busy) {
		cogs_vol_host(HOST_CALL);
	}
	if(cmd == 0 || cmd == 3) {	/* FORMAT: nothing to do on a server */
		result = look(unit, 1, &blocks, &readonly);
		if(result == VOL_PENDING) {
			return;
		}
		error = os_error(result, 0);
		if(!error) {
			error = readonly ? SP_NOWRITE : 0;
			if(cmd == 0) {
				engine.xreg = blocks & 0xff;
				engine.yreg = blocks >> 8;
			}
		}
	} else if(cmd == 1 || cmd == 2) {
		op = (cmd == 1) ? 0x51 : 0x57;
		result = volume(op, unit, block, buf, 1);
		if(result == VOL_PENDING) {
			return;
		}
		error = os_error(result, op);
	} else {
		error = SP_BADCMD;
	}
	/* The real card has no "offline" on this side */
	finish(error == SP_OFFLINE ? SP_IOERROR : error);
}

/* ---- SmartPort ---- */

/* STATUS of a unit, code 0, or its Device Information Block, code 3 */
static int
unit_status(int unit, int code, int ext, word32 ptr, word32 caller)
{
	static const char id[] = "COGS.NETWORK    ";
	word32	blocks;
	byte	b[26];
	int	result, readonly, n = 0, i;

	result = look(unit, caller, &blocks, &readonly);
	if(result == VOL_PENDING) {
		return result;
	}
	/* Every other failure is an empty drive as well. GS/OS decides at the
	 * start whether a drive can ever be written to: bit 6 stays set. */
	b[n++] = (byte)(result ? 0xe0 : readonly ? 0xf4 : 0xf0);
	if(result == 0) {
		b[0] |= (byte)cogs_vol_take_switched(unit);
	}
	for(i = 0; i < 3 + ext; i++) {
		b[n++] = (byte)(blocks >> (8 * i));
	}
	if(code == 3) {
		b[n++] = 12;
		memcpy(b + n, id, 16);
		n += 16;
		b[n++] = 0x06;		/* $02 would be a hard disk, but to */
		b[n++] = 0xc0;		/*  that GS/OS sends no Eject */
		b[n++] = 0x00;
		b[n++] = 0x10;		/* version */
	}
	for(i = 0; i < n; i++) {
		set_memory_c(ptr + i, b[i], 1);
	}
	engine.xreg = n;
	engine.yreg = 0;
	return 0;
}

static void
smartport_call(void)
{
	word32	ret, list, mask, ptr, base, block;
	int	cmd, ext, count, unit, code, op, result, error = 0, i, readonly;

	/* the return address stays on the stack until the call has ended */
	ret = get_memory_c(0x100 + ((engine.stack + 1) & 0xff)) |
		(get_memory_c(0x100 + ((engine.stack + 2) & 0xff)) << 8);
	ret = (ret + 1) & 0xffff;
	cmd = get_memory_c(ret);
	ext = (cmd & 0x40) ? 1 : 0;
	mask = ext ? 0xffffff : 0xffff;
	list = get_memory_c((ret + 1) & 0xffff) |
				(get_memory_c((ret + 2) & 0xffff) << 8);
	if(ext) {
		list |= get_memory_c((ret + 3) & 0xffff) << 16;
	}
	count = get_memory_c(list);
	unit = get_memory_c((list + 1) & mask);
	ptr = get_memory_c((list + 2) & mask) |
				(get_memory_c((list + 3) & mask) << 8);
	if(ext) {
		ptr |= get_memory_c((list + 4) & mask) << 16;
	}
	base = list + 4 + 2 * ext;	/* what follows the pointer */
	code = get_memory_c(base & mask);
	cmd &= 0xbf;			/* without the bit for "extended" */

	if(!g_wait.busy && !(cmd == 4 && code == 4) &&
						!(cmd == 0 && unit == 0)) {
		cogs_vol_host(ext ? HOST_GSOS : HOST_CALL);
	}
	if(cmd > 4) {
		error = SP_BADCMD;
	} else if(count != ((cmd == 3) ? 1 : 3)) {
		error = SP_BADPCNT;
	} else if(unit > UNITS || (unit == 0 && cmd != 0 && cmd != 4)) {
		error = SP_NODRIVE;
	} else if(cmd == 0 && unit == 0) {
		if(code != 0) {
			error = SP_BADCTL;
		} else {
			/* How many units? Only a system that starts up asks */
			cogs_vol_host(HOST_BOOT);
			for(i = 0; i < 8; i++) {
				set_memory_c(ptr + i, i ? 0 : UNITS, 1);
			}
			engine.xreg = 8;
			engine.yreg = 0;
		}
	} else if(cmd == 0) {
		if(code != 0 && code != 3) {
			error = SP_BADCTL;
		} else if(unit_status(unit - 1, code, ext, ptr, ret) ==
								VOL_PENDING) {
			return;
		}
	} else if(cmd == 1 || cmd == 2) {
		op = (cmd == 1) ? 0x51 : 0x57;
		block = 0;
		for(i = 0; i < 3 + ext; i++) {
			block |= get_memory_c((base + i) & mask) << (8 * i);
		}
		result = volume(op, unit - 1, block, ptr, ret);
		if(result == VOL_PENDING) {
			return;
		}
		error = os_error(result, op);
		engine.xreg = 0;
		engine.yreg = 2;
	} else if(cmd == 3) {		/* FORMAT: see prodos_call() */
		result = look(unit - 1, ret, &block, &readonly);
		if(result == VOL_PENDING) {
			return;
		}
		error = os_error(result, 0);
		if(!error && readonly) {
			error = SP_NOWRITE;
		}
	} else if(code == 4 && unit) {	/* CONTROL: Eject */
		cogs_vol_eject(unit - 1);
	}				/* the other codes do nothing */
	finish(error);
	engine.stack = 0x100 + ((engine.stack + 2) & 0xff);
	engine.kpc = (ret + 3 + 2 * ext) & 0xffff;
}

/* ---- starting up from unit 1 ---- */

static void
boot(int slot)
{
	int	result;

	if(!g_wait.busy) {
		cogs_vol_host(HOST_BOOT);
		printf("cogs: start-up from slot %d: %s\n", slot,
			cogs_vol_stored(0)[0] ? cogs_vol_stored(0) : "no disk");
	}
	result = volume(0x51, 0, 0, 0x800, 0);
	if(result == VOL_PENDING) {
		return;
	}
	if(result != 0 || get_memory_c(0x800) != 1) {
		/* nothing to start from: on with the next slot, through the
		 * monitor's own loop, as with the FujiNet card */
		printf("cogs: cannot start up (%d)\n", result);
		set_memory_c(0x00, 0x00, 1);
		set_memory_c(0x01, 0xc0 | slot, 1);
		engine.kpc = 0xfaba;		/* SLOOP */
		return;
	}
	set_memory16_c(0x42, (slot << 12) | 1, 1);
	set_memory16_c(0x44, 0x0800, 1);
	set_memory16_c(0x46, 0x0000, 1);
	engine.xreg = slot << 4;
	engine.kpc = 0x801;
}

void
cogs_sp_call(int entry)
{
	int	slot = (engine.kpc >> 8) & 7;

	set_memory_c(0x7f8, 0xc0 | slot, 1);
	if(entry == 0) {
		boot(slot);
	} else if(entry == 1) {
		prodos_call();
	} else {
		smartport_call();
	}
}
