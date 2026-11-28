// license:BSD-3-Clause
// copyright-holders:Bryan McPhail
/* v30.cpp: the NEC V30/V20 core of MAME (src/devices/cpu/nec/nec.cpp and
 * nec.h, Bryan McPhail, BSD-3-Clause), in a frame for EmuBuddy.
 *
 * MAME's instruction files are in mame/ unchanged.  This file holds what
 * nec.cpp and nec.h hold around them, with MAME's device, address spaces,
 * debugger and save states replaced by a plain object and the callbacks of
 * v30.h.  The code of nec.cpp is kept as it is (prefetch, fetch, reset,
 * interrupts, execute_run, the odd-word I/O latch); see README.md. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <algorithm>
#include <iterator>

#include "v30.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint32_t offs_t;

typedef uint8_t BOOLEAN;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;

#define CLEAR_LINE	0
#define ASSERT_LINE	1
#define BIT(x, n)	(((x) >> (n)) & 1)
#define LOG_BUSLOCK	(1 << 1)	/* logmacro.h: no logging here */
#define LOGMASKED(mask, ...)	do { } while (0)

#include "mame/necpriv.ipp"

/* MAME's address_space, as far as the core uses it: bytes and unaligned
 * words, little-endian, 20 address bits */
struct v30_space
{
	v30_bus bus;

	inline u8 read_byte(offs_t a)
	{
		a &= 0xfffff;
		if (a < bus.fast_size)
			return bus.fast_mem[a];
		return bus.read8 ? bus.read8(bus.ctx, a) : 0xff;
	}
	inline void write_byte(offs_t a, u8 v)
	{
		a &= 0xfffff;
		if (a < bus.fast_size)
			bus.fast_mem[a] = v;
		else if (bus.write8)
			bus.write8(bus.ctx, a, v);
	}
	inline u16 read_word_unaligned(offs_t a)
	{
		return read_byte(a) | (read_byte(a + 1) << 8);
	}
	inline void write_word_unaligned(offs_t a, u16 v)
	{
		write_byte(a, v & 0xff);
		write_byte(a + 1, v >> 8);
	}
};

class nec_common_device
{
public:
	nec_common_device(const v30_bus *bus, int type);

	void device_start();
	void device_reset();
	void execute_run();
	void set_int_line(int state);
	void set_nmi_line(int state);
	void set_poll_line(int state);

	/* EmuBuddy's frame */
	v30_space m_space;
	bool	m_redo;			/* v30_retry_access */
	bool access_to_be_redone_noclear() { return m_redo; }
	bool access_to_be_redone() { bool r = m_redo; m_redo = false; return r; }
	void logerror(const char *, ...) { }
	int standard_irq_callback(int, offs_t)
	{
		return m_space.bus.irq_ack ? m_space.bus.irq_ack(m_space.bus.ctx) : 0xff;
	}
	u16 get_flags() const;
	void put_flags(u16 f);

	virtual u8 io_read_byte(offs_t a) { return m_space.bus.in8 ? m_space.bus.in8(m_space.bus.ctx, a) : 0xff; }
	virtual u16 io_read_word(offs_t a);
	virtual void io_write_byte(offs_t a, u8 v) { if (m_space.bus.out8) m_space.bus.out8(m_space.bus.ctx, a, v); }
	virtual void io_write_word(offs_t a, u16 v);
	virtual ~nec_common_device() { }

	/* NEC registers */
	union necbasicregs
	{                   /* eight general registers */
		uint16_t w[8];    /* viewed as 16 bits registers */
		uint8_t  b[16];   /* or as 8 bit registers */
	};

	necbasicregs m_regs;
	uint16_t  m_sregs[4];

	uint16_t  m_ip;
	uint16_t  m_prev_ip;
	uint16_t  m_rep_ip;

	/* PSW flags */
	int32_t   m_SignVal;
	uint32_t  m_AuxVal;   /* 0 or non-0 valued flags */
	uint32_t  m_OverVal;
	uint32_t  m_ZeroVal;
	uint32_t  m_CarryVal;
	uint32_t  m_ParityVal;
	uint8_t   m_TF; /* 0 or 1 valued flags */
	uint8_t   m_IF;
	uint8_t   m_DF;
	uint8_t   m_MF;

	/* interrupt related */
	uint32_t  m_pending_irq;
	uint32_t  m_nmi_state;
	uint32_t  m_irq_state;
	uint32_t  m_poll_state;
	uint8_t   m_no_interrupt;
	uint8_t   m_halted;
	uint32_t  m_rep_params;
	bool      m_io_retry;
	bool      m_io_word_pending;
	uint8_t   m_io_word_latch;

	v30_space *m_program;
	int     m_icount;

	int32_t   m_cur_cycles;
	uint8_t   m_prefetch_size;
	int32_t   m_prefetch_cycles;
	int32_t   m_prefetch_count;
	uint8_t   m_prefetch_reset;
	const uint32_t m_chip_type;
	const bool m_has_v30_quirks;
	// https://github.com/mamedev/mame/pull/15620
	bool      m_has_div_quirk;

	uint32_t  m_prefix_base;    /* base address of the latest prefix segment */
	uint8_t   m_seg_prefix;     /* prefix segment indicator */

	uint32_t m_EA;
	uint16_t m_EO;
	uint16_t m_E16;

	uint32_t m_debugger_temp;
	uint8_t m_em;

	typedef void (nec_common_device::*nec_ophandler)();
	typedef uint32_t (nec_common_device::*nec_eahandler)();
	static const nec_ophandler s_nec_instruction[256];
	static const nec_ophandler s_nec80_instruction[256];
	static const nec_eahandler s_GetEA[192];

	bool m_xa;
	offs_t v33_translate(offs_t addr) { return addr & 0xfffff; }

	inline void prefetch();
	void do_prefetch();
	inline uint8_t fetch();
	inline uint16_t fetchword();
	uint8_t fetchop();
	void nec_interrupt(unsigned int_num, int source);
	void nec_trap();
	void nec_brk(unsigned int_num);
	void external_int();

	uint8_t start_rep();
	void cont_rep();
	void do_repnc(uint8_t next);
	void do_repc(uint8_t next);
	void do_repne(uint8_t next);
	void do_repe(uint8_t next);
	bool has_v30_quirks() const { return m_has_v30_quirks; }
	void decimal_adjust(bool subtract);
	void ascii_adjust(bool subtract);
	void packed_decimal(bool subtract, bool store);
	void bitfield_flags(unsigned position, unsigned length, bool extract);
	void mul_flags(uint32_t low, bool word);
	void divu_flags(uint32_t remainder, uint32_t divisor, bool word, bool overflow);
	void div_flags(int32_t quotient, bool word, bool overflow);
	void shift_rotate(uint32_t value, uint8_t modrm, uint8_t count, bool word, bool count_one);

#include "mame/nec_ops.h"
};

/* nec.cpp: V20 (8-bit bus, prefetch 4 bytes at 4 clocks) and V30 (16-bit
 * bus, 6 bytes at 2 clocks) */
nec_common_device::nec_common_device(const v30_bus *bus, int type)
	: m_prefetch_size(type == V30_TYPE_V20 ? 4 : 6)
	, m_prefetch_cycles(type == V30_TYPE_V20 ? 4 : 2)
	, m_chip_type(type == V30_TYPE_V20 ? V20_TYPE : V30_TYPE)
	, m_has_v30_quirks(type != V30_TYPE_V20)
	, m_has_div_quirk(true)
{
	m_space.bus = *bus;
	m_program = &m_space;
	m_redo = false;
	m_xa = false;
	m_icount = 0;
	m_halted = 0;
}

void nec_common_device::prefetch()
{
	m_prefetch_count--;
}

void nec_common_device::do_prefetch()
{
	/* The implementation is not accurate, but comes close.
	 * It does not respect that the V30 will fetch two bytes
	 * at once directly, but instead uses only 2 cycles instead
	 * of 4. There are however only very few sources publicly
	 * available and they are vague.
	 */
	while (m_prefetch_count < 0)
	{
		m_prefetch_count++;
		if (m_cur_cycles > m_prefetch_cycles)
			m_cur_cycles -= m_prefetch_cycles;
		else
			m_icount -= m_prefetch_cycles;
	}

	if (m_prefetch_reset)
	{
		m_prefetch_count = 0;
		m_prefetch_reset = 0;
		return;
	}

	while (m_cur_cycles >= m_prefetch_cycles && m_prefetch_count < m_prefetch_size)
	{
		m_cur_cycles -= m_prefetch_cycles;
		m_prefetch_count++;
	}
}

uint8_t nec_common_device::fetch()
{
	prefetch();
	return m_program->read_byte((Sreg(PS)<<4) + m_ip++);
}

uint16_t nec_common_device::fetchword()
{
	uint16_t r = fetch();
	r |= (fetch()<<8);
	return r;
}

#include "mame/necinstr.h"
#include "mame/necmacro.h"
#include "mame/necea.h"
#include "mame/necmodrm.h"

static uint8_t parity_table[256];

uint8_t nec_common_device::fetchop()
{
	prefetch();
	return m_program->read_byte((Sreg(PS)<<4) + m_ip++);
}



/***************************************************************************/

void nec_common_device::device_reset()
{
	// the V30 leaves its general registers undefined on reset; unverified on the other variants
	if (!has_v30_quirks())
		std::fill(std::begin(m_regs.w), std::end(m_regs.w), 0);

	m_ip = 0;
	m_prev_ip = 0;
	m_rep_ip = 0;
	m_TF = 0;
	m_IF = 0;
	m_DF = 0;
	m_MF = 1;
	m_em = 1;
	m_SignVal = 0;
	m_AuxVal = 0;
	m_OverVal = 0;
	m_ZeroVal = 1;
	m_CarryVal = 0;
	m_ParityVal = 1;
	m_pending_irq = 0;
	m_nmi_state = 0;
	m_irq_state = 0;
	m_poll_state = 1;
	m_halted = 0;
	m_rep_params = 0;
	m_io_retry = false;
	m_io_word_pending = false;
	m_io_word_latch = 0;

	if (m_chip_type == V33_TYPE)
		m_xa = false;

	Sreg(PS) = 0xffff;
	Sreg(SS) = 0;
	Sreg(DS0) = 0;
	Sreg(DS1) = 0;

	CHANGE_PC;
}


void nec_common_device::nec_interrupt(unsigned int_num, int/*INTSOURCES*/ source)
{
	uint32_t dest_seg, dest_off;

	m_rep_params = 0;
	i_pushf();
	m_TF = m_IF = 0;
	m_MF = 1;

	if (source == INT_IRQ)  /* get vector */
		int_num = standard_irq_callback(0, PC());

	dest_off = read_mem_word(int_num*4);
	dest_seg = read_mem_word(int_num*4+2);

	PUSH(Sreg(PS));
	PUSH(m_ip);
	m_prev_ip = m_ip = (WORD)dest_off;
	Sreg(PS) = (WORD)dest_seg;
	CHANGE_PC;
}

void nec_common_device::nec_trap()
{
	(this->*s_nec_instruction[fetchop()])();
	nec_interrupt(NEC_TRAP_VECTOR, BRK);
}

void nec_common_device::nec_brk(unsigned int_num)
{
	if (m_chip_type != V33_TYPE)
	{
		m_em = 0;
		m_MF = 0;
		i_pushf();
		PUSH(Sreg(PS));
		PUSH(m_ip);
	}
	m_prev_ip = m_ip = read_mem_word(int_num*4);
	Sreg(PS) = read_mem_word(int_num*4+2);
	CHANGE_PC;
}

void nec_common_device::external_int()
{
	if (m_pending_irq & NMI_IRQ)
	{
		nec_interrupt(NEC_NMI_VECTOR, NMI_IRQ);
		m_pending_irq &= ~NMI_IRQ;
	}
	else if (m_pending_irq)
	{
		/* the actual vector is retrieved after pushing flags */
		/* and clearing the IF */
		nec_interrupt((uint32_t)-1, INT_IRQ);
		m_irq_state = CLEAR_LINE;
		m_pending_irq &= ~INT_IRQ;
	}
}

/****************************************************************************/
/*                             OPCODES                                      */
/****************************************************************************/

#include "mame/necinstr.hxx"
#include "mame/nec80inst.hxx"

/*****************************************************************************/

void nec_common_device::set_int_line(int state)
{
	m_irq_state = state;
	if (state == CLEAR_LINE)
		m_pending_irq &= ~INT_IRQ;
	else
	{
		m_pending_irq |= INT_IRQ;
		m_halted = 0;
	}
}

void nec_common_device::set_nmi_line(int state)
{
	if (m_nmi_state == state)
		return;
	m_nmi_state = state;
	if (state != CLEAR_LINE)
	{
		m_pending_irq |= NMI_IRQ;
		m_halted = 0;
	}
}

void nec_common_device::set_poll_line(int state)
{
	m_poll_state = state;
}

void nec_common_device::device_start()
{
	unsigned int i, j, c;

	static const WREGS wreg_name[8]={ AW, CW, DW, BW, SP, BP, IX, IY };
	static const BREGS breg_name[8]={ AL, CL, DL, BL, AH, CH, DH, BH };

	for (i = 0; i < 256; i++)
	{
		for (j = i, c = 0; j > 0; j >>= 1)
			if (j & 1) c++;
		parity_table[i] = !(c & 1);
	}

	for (i = 0; i < 256; i++)
	{
		Mod_RM.reg.b[i] = breg_name[(i & 0x38) >> 3];
		Mod_RM.reg.w[i] = wreg_name[(i & 0x38) >> 3];
	}

	for (i = 0xc0; i < 0x100; i++)
	{
		Mod_RM.RM.w[i] = wreg_name[i & 7];
		Mod_RM.RM.b[i] = breg_name[i & 7];
	}

	m_no_interrupt = 0;
	m_cur_cycles = 0;
	m_prefetch_count = 0;
	m_prefetch_reset = 0;
	m_prefix_base = 0;
	m_seg_prefix = 0;
	m_EA = 0;
	m_EO = 0;
	m_E16 = 0;
	m_debugger_temp = 0;
	m_ip = 0;
	m_prev_ip = 0;
	m_rep_ip = 0;
	m_io_retry = false;
	m_io_word_pending = false;
	m_io_word_latch = 0;

	memset(m_regs.w, 0x00, sizeof(m_regs.w));
	memset(m_sregs, 0x00, sizeof(m_sregs));
}

/* state_export/state_import of NEC_PSW */
u16 nec_common_device::get_flags() const
{
	return CompressFlags();
}

void nec_common_device::put_flags(u16 f)
{
	ExpandFlags(f);
}

/* the V30's I/O bus is 16 bits wide, the V20's 8 */
u16 nec_common_device::io_read_word(offs_t a)
{
	if (!(a & 1) && m_chip_type != V20_TYPE && m_space.bus.in16)
		return m_space.bus.in16(m_space.bus.ctx, a);

	// an odd word (or an 8-bit bus) takes two cycles; keep the first byte if the second is retried
	if (!m_io_word_pending)
	{
		m_io_word_latch = io_read_byte(a);
		if (access_to_be_redone_noclear())
			return 0;
		m_io_word_pending = true;
	}
	const u16 result = m_io_word_latch | (io_read_byte((a + 1) & 0xffff) << 8);
	if (!access_to_be_redone_noclear())
		m_io_word_pending = false;
	return result;
}

void nec_common_device::io_write_word(offs_t a, u16 v)
{
	if (!(a & 1) && m_chip_type != V20_TYPE && m_space.bus.out16)
	{
		m_space.bus.out16(m_space.bus.ctx, a, v);
		return;
	}

	if (!m_io_word_pending)
	{
		io_write_byte(a, v);
		if (access_to_be_redone_noclear())
			return;
		m_io_word_pending = true;
	}
	io_write_byte((a + 1) & 0xffff, v >> 8);
	if (!access_to_be_redone_noclear())
		m_io_word_pending = false;
}

void nec_common_device::execute_run()
{
	if (m_halted)
	{
		m_icount = 0;
		return;
	}

	while(m_icount>0)
	{
		m_prev_ip = m_ip;

		// Dispatch IRQ
		if (!m_io_retry && m_pending_irq && m_no_interrupt==0)
		{
			if (m_pending_irq & NMI_IRQ)
				external_int();
			else if (m_IF)
				external_int();
		}

		// No interrupt allowed between last instruction and this one
		if (!m_io_retry && m_no_interrupt)
			m_no_interrupt--;

		m_cur_cycles = 0;

		if (m_rep_params)
			cont_rep();
		else
		{
			if (m_MF)
				(this->*s_nec_instruction[fetchop()])();
			else
				(this->*s_nec80_instruction[fetchop()])();
		}
		// only I/O accesses may be retried; other instructions would repeat their side effects
		m_io_retry = access_to_be_redone();
		if (m_io_retry)
		{
			m_ip = m_prev_ip;
			m_icount -= 4; // the attempted bus cycle
			m_prefetch_reset = 1;
		}
		else
		{
			do_prefetch();
		}
	}
}

/****************************************************************************/
/*                         EmuBuddy's C interface                           */
/****************************************************************************/

struct v30
{
	nec_common_device *d;
};

extern "C" {

v30 *v30_new(const v30_bus *bus, int type)
{
	v30 *c = (v30 *)calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	c->d = new nec_common_device(bus, type);
	c->d->device_start();
	c->d->device_reset();
	return c;
}

void v30_free(v30 *c)
{
	if (!c)
		return;
	delete c->d;
	free(c);
}

void v30_reset(v30 *c)
{
	c->d->m_redo = false;
	c->d->device_reset();
}

int v30_run(v30 *c, int cycles)
{
	nec_common_device *d = c->d;
	d->m_icount = cycles;
	d->execute_run();
	return cycles - d->m_icount;
}

int v30_step(v30 *c)
{
	nec_common_device *d = c->d;
	int used = 0;
	do {
		d->m_icount = 1;
		d->execute_run();
		used += 1 - d->m_icount;
	} while (d->m_rep_params || d->m_io_retry);
	return used;
}

void v30_abort_run(v30 *c)
{
	c->d->m_icount = 0;
}

void v30_retry_access(v30 *c)
{
	c->d->m_redo = true;
}

void v30_set_irq(v30 *c, int level)
{
	c->d->set_int_line(level ? ASSERT_LINE : CLEAR_LINE);
}

void v30_set_nmi(v30 *c, int level)
{
	c->d->set_nmi_line(level ? ASSERT_LINE : CLEAR_LINE);
}

void v30_set_poll(v30 *c, int level)
{
	c->d->set_poll_line(level ? ASSERT_LINE : CLEAR_LINE);
}

int v30_halted(const v30 *c)
{
	return c->d->m_halted;
}

int v30_get(const v30 *c, int reg)
{
	const nec_common_device *d = c->d;
	switch (reg)
	{
	case V30_IP:	return d->m_ip;
	case V30_AW:	return d->m_regs.w[AW];
	case V30_CW:	return d->m_regs.w[CW];
	case V30_DW:	return d->m_regs.w[DW];
	case V30_BW:	return d->m_regs.w[BW];
	case V30_SP:	return d->m_regs.w[SP];
	case V30_BP:	return d->m_regs.w[BP];
	case V30_IX:	return d->m_regs.w[IX];
	case V30_IY:	return d->m_regs.w[IY];
	case V30_DS1:	return d->m_sregs[DS1];
	case V30_PS:	return d->m_sregs[PS];
	case V30_SS:	return d->m_sregs[SS];
	case V30_DS0:	return d->m_sregs[DS0];
	case V30_PSW:	return d->get_flags();
	}
	return 0;
}

void v30_set(v30 *c, int reg, int value)
{
	nec_common_device *d = c->d;
	const uint16_t v = (uint16_t)value;
	switch (reg)
	{
	case V30_IP:	d->m_ip = d->m_prev_ip = v; d->m_prefetch_reset = 1; break;
	case V30_AW:	d->m_regs.w[AW] = v; break;
	case V30_CW:	d->m_regs.w[CW] = v; break;
	case V30_DW:	d->m_regs.w[DW] = v; break;
	case V30_BW:	d->m_regs.w[BW] = v; break;
	case V30_SP:	d->m_regs.w[SP] = v; break;
	case V30_BP:	d->m_regs.w[BP] = v; break;
	case V30_IX:	d->m_regs.w[IX] = v; break;
	case V30_IY:	d->m_regs.w[IY] = v; break;
	case V30_DS1:	d->m_sregs[DS1] = v; break;
	case V30_PS:	d->m_sregs[PS] = v; d->m_prefetch_reset = 1; break;
	case V30_SS:	d->m_sregs[SS] = v; break;
	case V30_DS0:	d->m_sregs[DS0] = v; break;
	case V30_PSW:	d->put_flags(v); break;
	}
}

uint32_t v30_pcbase(const v30 *c)
{
	return ((c->d->m_sregs[PS] << 4) + c->d->m_prev_ip) & 0xfffff;
}

uint32_t v30_pc(const v30 *c)
{
	return ((c->d->m_sregs[PS] << 4) + c->d->m_ip) & 0xfffff;
}

}
