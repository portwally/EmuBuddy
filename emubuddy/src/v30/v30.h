// license:BSD-3-Clause
// copyright-holders:Bryan McPhail
/* v30.h: the NEC V30 (and V20) processor, MAME's src/devices/cpu/nec core
 * (Bryan McPhail, BSD-3-Clause) with a C interface for EmuBuddy.  See
 * README.md in this folder.
 *
 * The host supplies the bus: memory and I/O callbacks, and the interrupt
 * vector on an interrupt acknowledge.  Memory below fast_size can also be
 * a plain array (fast_mem), read and written without a callback. */
#ifndef EMUBUDDY_V30_H
#define EMUBUDDY_V30_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct v30 v30;

enum { V30_TYPE_V30 = 0, V30_TYPE_V20 = 1 };

typedef struct v30_bus {
	void	*ctx;
	/* fast_mem/fast_size: 0..fast_size-1 is this array (may be NULL/0) */
	uint8_t	*fast_mem;
	uint32_t fast_size;
	/* the rest of the 1 MB address space */
	uint8_t	(*read8)(void *ctx, uint32_t addr);
	void	(*write8)(void *ctx, uint32_t addr, uint8_t v);
	/* I/O: bytes, and words at even ports (an odd word is two bytes) */
	uint8_t	(*in8)(void *ctx, uint16_t port);
	void	(*out8)(void *ctx, uint16_t port, uint8_t v);
	uint16_t (*in16)(void *ctx, uint16_t port);
	void	(*out16)(void *ctx, uint16_t port, uint16_t v);
	/* interrupt acknowledge: returns the vector (may be NULL: 0xff) */
	int	(*irq_ack)(void *ctx);
} v30_bus;

/* registers for v30_get/v30_set */
enum {
	V30_IP = 0,
	V30_AW, V30_CW, V30_DW, V30_BW, V30_SP, V30_BP, V30_IX, V30_IY,
	V30_DS1, V30_PS, V30_SS, V30_DS0,	/* ES, CS, SS, DS */
	V30_PSW,
	V30_NREGS
};

v30	*v30_new(const v30_bus *bus, int type);
void	v30_free(v30 *c);
void	v30_reset(v30 *c);
/* Runs at least `cycles` clocks (ends after the instruction that crosses
 * it) and returns the clocks used.  A halted CPU (HLT) uses them all. */
int	v30_run(v30 *c, int cycles);
/* Runs one instruction to its end (a REP string instruction to its last
 * repeat) and returns the clocks used.  For tests. */
int	v30_step(v30 *c);
/* Inside a callback: end v30_run after the current instruction. */
void	v30_abort_run(v30 *c);
/* Inside an I/O callback: the access is not done; the instruction is run
 * again on the next v30_run (MAME's access retry). */
void	v30_retry_access(v30 *c);

void	v30_set_irq(v30 *c, int level);		/* INT, level */
void	v30_set_nmi(v30 *c, int level);		/* NMI, edge */
void	v30_set_poll(v30 *c, int level);	/* POLL (WAIT instruction) */
int	v30_halted(const v30 *c);		/* in HLT */

int	v30_get(const v30 *c, int reg);
void	v30_set(v30 *c, int reg, int value);
/* linear address of the instruction being run (MAME's pcbase) */
uint32_t v30_pcbase(const v30 *c);
/* linear address of the next instruction */
uint32_t v30_pc(const v30 *c);

#ifdef __cplusplus
}
#endif

#endif
