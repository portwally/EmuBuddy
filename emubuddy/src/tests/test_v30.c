/* Host test for the V30 core (v30/):
 *   cmake --build build --target test_v30 && build/test_v30
 *
 * 1. A small hand-assembled program: arithmetic, LOOP, memory, stack, DAA,
 *    DIV, OUT/IN (a word IN retried once, as the PC Transporter's 6502
 *    stall does), and an interrupt that wakes the CPU from HLT.  Run on
 *    the V30 (16-bit I/O) and the V20 (8-bit I/O).
 * 2. Speed: 10 seconds of V30 time at 7.16 MHz (71.6 million clocks) of a
 *    memory loop, timed against the plan's 1-second limit: once with the
 *    RAM as plain memory, once with every access through the callbacks.
 *
 * With a folder of the SingleStepTests V20 suite (MOO files, MIT license,
 * not shipped):  build/test_v30 --moo <folder> [opcode files...]
 * runs each test on the core as a V20 and compares registers and memory
 * (flags under the suite's undefined-flag masks); see test_v30_moo.c. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../v30/v30.h"

int v30_moo_main(int argc, char **argv);

static uint8_t ram[0x100000];
static int out42 = -1;
static int in_calls, retry_once;
static v30 *cpu;

static uint8_t rd8(void *ctx, uint32_t a) { (void)ctx; return ram[a]; }
static void wr8(void *ctx, uint32_t a, uint8_t v) { (void)ctx; ram[a] = v; }

static uint8_t in8(void *ctx, uint16_t p)
{
	(void)ctx;
	in_calls++;
	if (retry_once && p == 0x300) {
		retry_once = 0;
		v30_retry_access(cpu);
		v30_abort_run(cpu);
		return 0;
	}
	if (p == 0x300) return 0xef;
	if (p == 0x301) return 0xbe;
	return 0xff;
}

static void out8(void *ctx, uint16_t p, uint8_t v)
{
	(void)ctx;
	if (p == 0x42) out42 = v;
}

static uint16_t in16(void *ctx, uint16_t p)
{
	(void)ctx;
	in_calls++;
	if (retry_once && p == 0x300) {
		retry_once = 0;
		v30_retry_access(cpu);
		v30_abort_run(cpu);
		return 0;
	}
	return p == 0x300 ? 0xbeef : 0xffff;
}

static void out16(void *ctx, uint16_t p, uint16_t v)
{
	(void)ctx; (void)p; (void)v;
}

static int irq_ack(void *ctx) { (void)ctx; v30_set_irq(cpu, 0); return 0x20; }

static const uint8_t prog[] = {
	0xb8, 0x34, 0x12,	/* 100 mov ax,1234h */
	0xbb, 0x01, 0x00,	/* 103 mov bx,1 */
	0x01, 0xd8,		/* 106 add ax,bx */
	0xb9, 0x0a, 0x00,	/* 108 mov cx,10 */
	0x31, 0xd2,		/* 10b xor dx,dx */
	0x42,			/* 10d inc dx */
	0xe2, 0xfd,		/* 10e loop 10d */
	0xbe, 0x00, 0x02,	/* 110 mov si,200h */
	0x89, 0x04,		/* 113 mov [si],ax */
	0x50,			/* 115 push ax */
	0x5f,			/* 116 pop di */
	0xb0, 0x99,		/* 117 mov al,99h */
	0x04, 0x01,		/* 119 add al,1 */
	0x27,			/* 11b daa */
	0xe6, 0x42,		/* 11c out 42h,al */
	0xba, 0x00, 0x03,	/* 11e mov dx,300h */
	0xed,			/* 121 in ax,dx */
	0x89, 0xc5,		/* 122 mov bp,ax */
	0xb8, 0x64, 0x00,	/* 124 mov ax,100 */
	0xb3, 0x07,		/* 127 mov bl,7 */
	0xf6, 0xf3,		/* 129 div bl */
	0xfb,			/* 12b sti */
	0xf4,			/* 12c hlt */
	0xf4,			/* 12d hlt */
};
static const uint8_t handler[] = {
	0xc7, 0x06, 0x10, 0x02, 0x55, 0x55,	/* 180 mov word [210h],5555h */
	0xcf,					/* 186 iret */
};

static int fails;
#define CHECK(name, got, want) do { long g_ = (long)(got), w_ = (long)(want); \
	if (g_ != w_) { printf("  FAIL %s: %lx, want %lx\n", name, g_, w_); fails++; } } while (0)

static void program_test(int type)
{
	v30_bus bus;
	int i;

	memset(&bus, 0, sizeof(bus));
	bus.read8 = rd8; bus.write8 = wr8;
	bus.in8 = in8; bus.out8 = out8; bus.in16 = in16; bus.out16 = out16;
	bus.irq_ack = irq_ack;
	/* the low 64 KB as plain memory, the rest through the callbacks */
	bus.fast_mem = ram; bus.fast_size = 0x10000;

	memset(ram, 0, sizeof(ram));
	memcpy(ram + 0x100, prog, sizeof(prog));
	memcpy(ram + 0x180, handler, sizeof(handler));
	ram[0x80] = 0x80; ram[0x81] = 0x01; ram[0x82] = 0; ram[0x83] = 0;
	out42 = -1; in_calls = 0; retry_once = 1;

	cpu = v30_new(&bus, type);
	CHECK("reset PS", v30_get(cpu, V30_PS), 0xffff);
	CHECK("reset IP", v30_get(cpu, V30_IP), 0);
	v30_set(cpu, V30_PS, 0);
	v30_set(cpu, V30_IP, 0x100);
	v30_set(cpu, V30_SS, 0);
	v30_set(cpu, V30_SP, 0x1000);
	v30_set(cpu, V30_DS0, 0);
	v30_set(cpu, V30_DS1, 0);

	/* run until HLT; the IN is retried once, ending one run early */
	for (i = 0; i < 100 && !v30_halted(cpu); i++)
		v30_run(cpu, 50);
	CHECK("halted at 12d", v30_pc(cpu), 0x12d);
	CHECK("AX after DIV", v30_get(cpu, V30_AW), 0x020e);
	CHECK("BX", v30_get(cpu, V30_BW), 0x0007);
	CHECK("CX after LOOP", v30_get(cpu, V30_CW), 0);
	CHECK("DX", v30_get(cpu, V30_DW), 0x300);
	CHECK("SI", v30_get(cpu, V30_IX), 0x200);
	CHECK("DI from the stack", v30_get(cpu, V30_IY), 0x1235);
	CHECK("BP from IN", v30_get(cpu, V30_BP), 0xbeef);
	CHECK("SP", v30_get(cpu, V30_SP), 0x1000);
	CHECK("memory word", ram[0x200] | (ram[0x201] << 8), 0x1235);
	CHECK("DAA result out", out42, 0x00);
	/* V30: the retried IN and the real one; V20: two bytes each time,
	 * the first try stopped at its first byte */
	CHECK("IN calls", in_calls, type == V30_TYPE_V30 ? 2 : 3);

	/* the interrupt wakes it, the handler runs, IRET returns to the
	 * second HLT */
	v30_set_irq(cpu, 1);
	for (i = 0; i < 100 && (i == 0 || !v30_halted(cpu)); i++)
		v30_run(cpu, 50);
	CHECK("handler wrote", ram[0x210] | (ram[0x211] << 8), 0x5555);
	CHECK("halted after IRET", v30_pc(cpu), 0x12e);
	CHECK("SP after IRET", v30_get(cpu, V30_SP), 0x1000);
	CHECK("IF still set", (v30_get(cpu, V30_PSW) >> 9) & 1, 1);
	v30_free(cpu);
}

/* a sum over 256 words with LOOP, a far jump back, forever */
static const uint8_t loop_prog[] = {
	0x31, 0xc0,		/* 000 xor ax,ax */
	0x31, 0xf6,		/* 002 xor si,si */
	0xb9, 0x00, 0x01,	/* 004 mov cx,256 */
	0x03, 0x04,		/* 007 add ax,[si] */
	0x46,			/* 009 inc si */
	0x46,			/* 00a inc si */
	0xe2, 0xfa,		/* 00b loop 007 */
	0xa3, 0x00, 0x80,	/* 00d mov [8000h],ax */
	0xea, 0x00, 0x00, 0x00, 0x10,	/* 010 jmp far 1000:0000 */
};

static void speed_test(uint32_t fast_size)
{
	v30_bus bus;
	const long total = 71600000;	/* 10 s at 7.16 MHz */
	long done = 0;
	clock_t t0, t1;
	double secs;

	memset(&bus, 0, sizeof(bus));
	bus.read8 = rd8; bus.write8 = wr8;
	bus.in8 = in8; bus.out8 = out8; bus.in16 = in16; bus.out16 = out16;
	/* the PC Transporter's 768 KB of RAM as plain memory, or (0) every
	 * access through the callbacks, as the card's BIOS at F0000 will be */
	bus.fast_mem = ram; bus.fast_size = fast_size;

	memset(ram, 0, sizeof(ram));
	memcpy(ram + 0x10000, loop_prog, sizeof(loop_prog));
	cpu = v30_new(&bus, V30_TYPE_V30);
	v30_set(cpu, V30_PS, 0x1000);
	v30_set(cpu, V30_IP, 0);
	v30_set(cpu, V30_DS0, 0x2000);

	t0 = clock();
	while (done < total)
		done += v30_run(cpu, 7160);	/* 1 ms slices */
	t1 = clock();
	secs = (double)(t1 - t0) / CLOCKS_PER_SEC;
	printf("speed, %s: %ld clocks (10 s of V30 time) in %.3f s of CPU time%s\n",
	    fast_size ? "plain memory" : "all through callbacks",
	    done, secs, secs < 1.0 ? "" : "  FAIL: over 1 s");
	if (secs >= 1.0)
		fails++;
	v30_free(cpu);
}

int main(int argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "--moo") == 0)
		return v30_moo_main(argc - 2, argv + 2);

	printf("V30 program test\n");
	program_test(V30_TYPE_V30);
	printf("V20 program test\n");
	program_test(V30_TYPE_V20);
	speed_test(0xc0000);
	speed_test(0);
	printf(fails ? "%d FAILED\n" : "all passed\n", fails);
	return fails != 0;
}
