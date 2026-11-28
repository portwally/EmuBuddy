/* test_v30_moo.c: runs the SingleStepTests V20 suite (Daniel Balsom, MIT
 * license, https://github.com/SingleStepTests/v20; not shipped with
 * EmuBuddy) on the V30 core.  The files are in the MOO format
 * (https://github.com/dbalsom/moo, doc/moo_format_v1.md), gzipped or not.
 *
 *   test_v30 --moo [--v30] [-v] <folder or files...>
 *
 * Each test: the initial registers and RAM are set, one instruction is run
 * (v30_step), and the final registers and RAM are compared: registers the
 * file leaves out must be unchanged, flags are compared under the file's
 * RMSK masks (undefined flags), and every byte the CPU wrote must hold the
 * final value (or the initial one, if the file lists none).  If the folder
 * holds flagmasks.txt (lines "<file name> <hex mask> <status>", made from the
 * suite's v1_native/metadata.json), its mask is also applied to the flags.  Cycle counts
 * and bus cycles are not compared.  The core runs as a V20 unless --v30 is
 * given (the V30's flag quirks then differ from the V20 results). */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#ifdef HAVE_ZLIB
#include <zlib.h>
#endif

#include "../v30/v30.h"

static uint8_t mem[0x100000];
static uint32_t written[65536];
static int nwritten;
static uint8_t was_written[0x100000];

static uint8_t m_rd8(void *ctx, uint32_t a) { (void)ctx; return mem[a & 0xfffff]; }
static void m_wr8(void *ctx, uint32_t a, uint8_t v)
{
	(void)ctx;
	a &= 0xfffff;
	if (!was_written[a] && nwritten < 65536) {
		was_written[a] = 1;
		written[nwritten++] = a;
	}
	mem[a] = v;
}
static uint8_t m_in8(void *ctx, uint16_t p) { (void)ctx; (void)p; return 0xff; }
static void m_out8(void *ctx, uint16_t p, uint8_t v) { (void)ctx; (void)p; (void)v; }

/* MOO register order */
enum { R_AX, R_BX, R_CX, R_DX, R_CS, R_SS, R_DS, R_ES, R_SP, R_BP, R_SI, R_DI,
	R_IP, R_FLAGS, R_N };
static const char *rname[R_N] = { "ax", "bx", "cx", "dx", "cs", "ss", "ds",
	"es", "sp", "bp", "si", "di", "ip", "flags" };
static const int rmap[R_N] = { V30_AW, V30_BW, V30_CW, V30_DW, V30_PS, V30_SS,
	V30_DS0, V30_DS1, V30_SP, V30_BP, V30_IX, V30_IY, V30_IP, V30_PSW };

static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t *p) { return p[0] | (p[1] << 8); }

/* REGS/RMSK payload: bitmask, then a word for each set bit */
static void read_regs(const uint8_t *p, uint32_t len, int *have, uint16_t *val)
{
	uint16_t bits;
	int i, n = 0;
	if (len < 2)
		return;
	bits = le16(p);
	for (i = 0; i < R_N; i++)
		if (bits & (1 << i)) {
			if (2 + 2 * n + 2 > (int)len)
				return;
			have[i] = 1;
			val[i] = le16(p + 2 + 2 * n);
			n++;
		}
}

typedef struct {
	int have[R_N];
	uint16_t val[R_N];
	int mhave[R_N];
	uint16_t mask[R_N];
	const uint8_t *ram;	/* RAM payload: count, then 5-byte entries */
	uint32_t ram_n;
} state;

static void read_state(const uint8_t *p, uint32_t len, state *s)
{
	uint32_t o = 0;
	memset(s, 0, sizeof(*s));
	while (o + 8 <= len) {
		uint32_t clen = le32(p + o + 4);
		const uint8_t *d = p + o + 8;
		if (o + 8 + clen > len)
			break;
		if (!memcmp(p + o, "REGS", 4))
			read_regs(d, clen, s->have, s->val);
		else if (!memcmp(p + o, "RMSK", 4))
			read_regs(d, clen, s->mhave, s->mask);
		else if (!memcmp(p + o, "RAM ", 4) && clen >= 4) {
			s->ram_n = le32(d);
			if (4 + 5 * s->ram_n > clen)
				s->ram_n = (clen - 4) / 5;
			s->ram = d + 4;
		}
		o += 8 + clen;
	}
}

static int verbose, as_v30;
static uint16_t file_flagmask;	/* from flagmasks.txt */

/* the mask for a test file from flagmasks.txt next to it */
static uint16_t flagmask_for(const char *path)
{
	char dir[1024], line[256], want[64];
	const char *base = strrchr(path, '/');
	const char *dot;
	FILE *f;
	size_t n;
	uint16_t mask = 0xffff;

	base = base ? base + 1 : path;
	dot = strstr(base, ".MOO");
	n = dot ? (size_t)(dot - base) : strlen(base);
	if (n >= sizeof(want))
		return mask;
	memcpy(want, base, n);
	want[n] = 0;
	n = (size_t)(base - path);
	if (n >= sizeof(dir) - 16)
		return mask;
	memcpy(dir, path, n);
	strcpy(dir + n, "flagmasks.txt");
	f = fopen(dir, "r");
	if (!f)
		return mask;
	while (fgets(line, sizeof(line), f)) {
		char name[64];
		unsigned m;
		if (sscanf(line, "%63s %x", name, &m) == 2 && !strcmp(name, want)) {
			mask = (uint16_t)m;
			break;
		}
	}
	fclose(f);
	return mask;
}
static long total_pass, total_fail;

static int run_test(v30 *cpu, const uint8_t *p, uint32_t len, const int *fmhave,
    const uint16_t *fmask, const char *file)
{
	state ini, fin;
	char name[128] = "";
	uint32_t o = 4, i;
	int got_ini = 0, got_fin = 0, r, bad = 0;
	char why[256] = "";
	uint32_t fl_addr = 0xffffffff;
	uint16_t fl_mask = 0xffff;

	while (o + 8 <= len) {
		uint32_t clen = le32(p + o + 4);
		const uint8_t *d = p + o + 8;
		if (o + 8 + clen > len)
			break;
		if (!memcmp(p + o, "NAME", 4) && clen >= 4) {
			uint32_t n = le32(d);
			if (n > sizeof(name) - 1) n = sizeof(name) - 1;
			if (n > clen - 4) n = clen - 4;
			memcpy(name, d + 4, n);
			name[n] = 0;
		} else if (!memcmp(p + o, "BYTS", 4) && clen >= 4 && verbose) {
			uint32_t n = le32(d), k;
			size_t l = strlen(name);
			for (k = 0; k < n && k + 4 < clen && l + 4 < sizeof(name); k++)
				l += snprintf(name + l, sizeof(name) - l, "%s%02x",
				    k ? " " : " [", d[4 + k]);
			if (l + 2 < sizeof(name))
				strcat(name, "]");
		} else if (!memcmp(p + o, "INIT", 4)) {
			read_state(d, clen, &ini);
			got_ini = 1;
		} else if (!memcmp(p + o, "FINA", 4)) {
			read_state(d, clen, &fin);
			got_fin = 1;
		}
		o += 8 + clen;
	}
	if (!got_ini || !got_fin)
		return 0;

	/* set up */
	for (i = 0; i < ini.ram_n; i++)
		mem[le32(ini.ram + 5 * i) & 0xfffff] = ini.ram[5 * i + 4];
	v30_reset(cpu);
	for (r = 0; r < R_N; r++)
		v30_set(cpu, rmap[r], ini.val[r]);
	nwritten = 0;

	v30_step(cpu);

	/* registers */
	for (r = 0; r < R_N && !bad; r++) {
		uint16_t want = fin.have[r] ? fin.val[r] : ini.val[r];
		uint16_t got = (uint16_t)v30_get(cpu, rmap[r]);
		uint16_t m = 0xffff;
		if (fmhave[r]) m &= fmask[r];
		if (fin.mhave[r]) m &= fin.mask[r];
		if (r == R_FLAGS)
			m &= 0x0fd5 & file_flagmask;	/* the defined flag bits; bits 1, 3, 5, 12-15 are fixed */
		if ((got & m) != (want & m)) {
			snprintf(why, sizeof(why), "%s %04x, want %04x (mask %04x)",
			    rname[r], got, want, m);
			bad = 1;
		}
	}
	/* a divide error: the CPU is at the handler of vector 0 and the flags
	 * it pushed (at SS:SP+4) are compared under the flag mask too, since
	 * the suite leaves the division's flags undefined */
	{
		uint32_t vec = mem[0] | (mem[1] << 8) | (mem[2] << 16) | ((uint32_t)mem[3] << 24);
		uint16_t m = 0x0fd5 & file_flagmask;
		if (v30_get(cpu, V30_IP) == (int)(vec & 0xffff) &&
		    v30_get(cpu, V30_PS) == (int)(vec >> 16) && m != 0x0fd5) {
			fl_addr = ((uint32_t)v30_get(cpu, V30_SS) << 4) +
			    (uint16_t)(v30_get(cpu, V30_SP) + 4);
			fl_mask = m;
		} else
			fl_addr = 0xffffffff;
	}
	/* memory: the listed final bytes, and nothing else written */
	for (i = 0; i < fin.ram_n && !bad; i++) {
		uint32_t a = le32(fin.ram + 5 * i) & 0xfffff;
		uint8_t bm = a == (fl_addr & 0xfffff) ? (fl_mask & 0xff) :
		    a == ((fl_addr + 1) & 0xfffff) ? (fl_mask >> 8) : 0xff;
		if (fl_addr == 0xffffffff)
			bm = 0xff;
		if ((mem[a] & bm) != (fin.ram[5 * i + 4] & bm)) {
			snprintf(why, sizeof(why), "ram[%05x] %02x, want %02x", a,
			    mem[a], fin.ram[5 * i + 4]);
			bad = 1;
		}
	}
	for (i = 0; i < (uint32_t)nwritten && !bad; i++) {
		uint32_t a = written[i], k;
		int listed = 0, init = -1;
		for (k = 0; k < fin.ram_n; k++)
			if ((le32(fin.ram + 5 * k) & 0xfffff) == a) listed = 1;
		if (listed)
			continue;
		for (k = 0; k < ini.ram_n; k++)
			if ((le32(ini.ram + 5 * k) & 0xfffff) == a) init = ini.ram[5 * k + 4];
		if (mem[a] != (init < 0 ? 0 : init)) {
			snprintf(why, sizeof(why), "ram[%05x] written %02x, not expected",
			    a, mem[a]);
			bad = 1;
		}
	}

	/* clean up for the next test */
	for (i = 0; i < ini.ram_n; i++)
		mem[le32(ini.ram + 5 * i) & 0xfffff] = 0;
	for (i = 0; i < (uint32_t)nwritten; i++) {
		mem[written[i]] = 0;
		was_written[written[i]] = 0;
	}

	if (bad && verbose)
		printf("  %s: %s: %s\n", file, name, why);
	return bad ? -1 : 1;
}

static uint8_t *load(const char *path, uint32_t *len)
{
	size_t cap = 1 << 22, n = 0;
	uint8_t *buf = malloc(cap);
#ifdef HAVE_ZLIB
	gzFile f = gzopen(path, "rb");
	int k;
	if (!f) { free(buf); return NULL; }
	while ((k = gzread(f, buf + n, (unsigned)(cap - n))) > 0) {
		n += k;
		if (n == cap) buf = realloc(buf, cap *= 2);
	}
	gzclose(f);
#else
	FILE *f = fopen(path, "rb");
	size_t k;
	if (strstr(path, ".gz")) {
		fprintf(stderr, "%s: built without zlib, gunzip the files first\n", path);
		free(buf);
		return NULL;
	}
	if (!f) { free(buf); return NULL; }
	while ((k = fread(buf + n, 1, cap - n, f)) > 0) {
		n += k;
		if (n == cap) buf = realloc(buf, cap *= 2);
	}
	fclose(f);
#endif
	*len = (uint32_t)n;
	return buf;
}

static void run_file(v30 *cpu, const char *path)
{
	uint32_t len, o;
	uint8_t *buf = load(path, &len);
	int fmhave[R_N] = { 0 };
	uint16_t fmask[R_N] = { 0 };
	long pass = 0, fail = 0;
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;

	if (!buf || len < 8 || memcmp(buf, "MOO ", 4)) {
		printf("%s: not a MOO file\n", base);
		free(buf);
		return;
	}
	file_flagmask = flagmask_for(path);
	o = 8 + le32(buf + 4);
	while (o + 8 <= len) {
		uint32_t clen = le32(buf + o + 4);
		if (o + 8 + clen > len)
			break;
		if (!memcmp(buf + o, "RMSK", 4))
			read_regs(buf + o + 8, clen, fmhave, fmask);
		else if (!memcmp(buf + o, "TEST", 4)) {
			int r = run_test(cpu, buf + o + 8, clen, fmhave, fmask, base);
			if (r > 0) pass++;
			else if (r < 0) fail++;
		}
		o += 8 + clen;
	}
	printf("%-14s %6ld passed %6ld failed\n", base, pass, fail);
	total_pass += pass;
	total_fail += fail;
	free(buf);
}

static int cmpstr(const void *a, const void *b)
{
	return strcmp(*(char * const *)a, *(char * const *)b);
}

int v30_moo_main(int argc, char **argv)
{
	v30_bus bus;
	v30 *cpu;
	int i;

	memset(&bus, 0, sizeof(bus));
	bus.read8 = m_rd8; bus.write8 = m_wr8;
	bus.in8 = m_in8; bus.out8 = m_out8;
	for (i = 0; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "--v30")) as_v30 = 1;
		else if (!strcmp(argv[i], "-v")) verbose = 1;
	}
	cpu = v30_new(&bus, as_v30 ? V30_TYPE_V30 : V30_TYPE_V20);
	printf("SingleStepTests V20 suite on the core as a %s\n", as_v30 ? "V30" : "V20");

	for (; i < argc; i++) {
		DIR *d = opendir(argv[i]);
		if (d) {
			struct dirent *e;
			char **names = NULL;
			int n = 0, k;
			while ((e = readdir(d)) != NULL)
				if (strstr(e->d_name, ".MOO")) {
					names = realloc(names, (n + 1) * sizeof(*names));
					names[n] = malloc(strlen(argv[i]) + strlen(e->d_name) + 2);
					sprintf(names[n++], "%s/%s", argv[i], e->d_name);
				}
			closedir(d);
			qsort(names, n, sizeof(*names), cmpstr);
			for (k = 0; k < n; k++) {
				run_file(cpu, names[k]);
				free(names[k]);
			}
			free(names);
		} else
			run_file(cpu, argv[i]);
	}
	printf("total: %ld passed, %ld failed\n", total_pass, total_fail);
	v30_free(cpu);
	return total_fail != 0;
}
