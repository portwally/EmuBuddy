/* The disks of the CoGS card: images on web servers. See cogs_vol.h, and
 * chapter 6 of the card's Technical Reference.
 *
 * Three sides use this file: the card's commands $50-$5B (cogs.c), the card's
 * slot ROM (cogs_sp.c) and EmuBuddy's window (ui_cogs.c). Nobody waits here.
 * A call that needs the network gets VOL_PENDING and comes back; it finds the
 * block in the cache once the request (cogs_net_range) has brought it.
 *
 * What was read stays in memory as long as the disk is mounted, in chunks of
 * 32 blocks. The real card keeps a part of it, also in flash memory. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "cogs.h"
#include "cogs_vol.h"

typedef unsigned char	byte;
typedef unsigned int	word32;

void	cfg_file_update_ptr(char **strptr, const char *str, int need_update);

#define BLOCK		512
#define CHUNK_BLOCKS	32
#define CHUNK_SIZE	(CHUNK_BLOCKS * BLOCK)
#define MAX_BLOCKS	65535
#define N_CHUNKS	(MAX_BLOCKS / CHUNK_BLOCKS + 1)
#define AHEAD		4	/* chunks at once when a file is read on */
#define HEADER		64	/* of a 2IMG file */
#define AGAIN_S		30	/* see cogs_vol_failed_before() */

/* config: the address of the image in each unit, "" = none */
char	*g_cogs_disk[COGS_UNITS] = { "", "", "", "", "", "", "", "" };

typedef struct Vol {
	char	*from;		/* the address it was mounted from, or 0 */
	int	opened;		/* by VOL_OPEN: from is not the stored one */
	char	*url;		/* where redirects led to */
	int	open;		/* the size is known */
	int	blocks, readonly;
	int	locked;		/* the image says so itself */
	int	writable;	/* what the server said last, -1 = nothing */
	int	whole;		/* the server only sends the whole file */
	long long base, size;	/* block 0 in the file; the file's size */
	byte	*chunk[N_CHUNKS];
	/* the request under way: 0 none, 'p' the header, 'r' or 'w' */
	int	job, job_id;
	int	at, n;		/* first chunk and their number; the block */
	byte	out[BLOCK];
	int	done_id, done_error;	/* how the last one ended */
	/* what the operating system still has to learn */
	int	switched;	/* another disk */
	int	hold;		/* show the drive empty once before that */
	int	ejected;	/* cogs_vol_host() decides what that was */
	int	failed;		/* why the header could not be read, */
	time_t	failed_at;	/*  and when */
	int	http;		/* or the server's own error */
} Vol;

static Vol	g_vol[COGS_UNITS];
static int	g_next_id;
static int	g_gsos;		/* a GS/OS desktop is using the card */
static int	g_count;

/* ---- mounting and letting go ---- */

static char *
copy(const char *s)
{
	char	*p = malloc(strlen(s) + 1);

	if(p) {
		strcpy(p, s);
	}
	return p;
}

static void
forget(int unit)		/* the disk leaves the drive */
{
	Vol	*v = &g_vol[unit];
	int	i;

	cogs_net_range_drop(unit);
	for(i = 0; i < N_CHUNKS; i++) {
		free(v->chunk[i]);
		v->chunk[i] = 0;
	}
	free(v->from);
	free(v->url);
	v->from = v->url = 0;
	v->opened = v->open = v->blocks = v->readonly = v->job = 0;
	v->failed = v->http = 0;
	v->done_id = 0;
}

static int
mount(int unit, const char *from)
{
	Vol	*v = &g_vol[unit];

	v->from = copy(from);
	v->url = malloc(COGS_URL_MAX);	/* a redirect may be longer */
	if(!v->from || !v->url || strlen(from) >= COGS_URL_MAX) {
		forget(unit);
		return 0;
	}
	strcpy(v->url, from);
	return 1;
}

const char *
cogs_vol_stored(int unit)
{
	return g_cogs_disk[unit] ? g_cogs_disk[unit] : "";
}

static int
chunk_bytes(const Vol *v, int chunk)	/* the last one may be shorter */
{
	int	n = v->blocks - chunk * CHUNK_BLOCKS;

	return ((n < CHUNK_BLOCKS) ? n : CHUNK_BLOCKS) * BLOCK;
}

static int
fetch_bytes(const Vol *v)
{
	int	i, n = 0;

	for(i = 0; i < v->n; i++) {
		n += chunk_bytes(v, v->at + i);
	}
	return n;
}

static void
ended(Vol *v, int job, int error)
{
	v->job = 0;
	v->done_id = v->job_id;
	v->done_error = error;
	if(job == 'p') {
		v->failed = error;
		v->failed_at = time(0);
	}
}

/* Sends the request that v->at and v->n describe */
static void
send_job(int unit, int job)
{
	Vol	*v = &g_vol[unit];
	int	error;

	if(job == 'p') {
		v->http = 0;
		error = cogs_net_range(unit, v->url, 0, HEADER, 0, 1);
	} else if(job == 'r') {
		error = cogs_net_range(unit, v->url, v->base +
				(long long)v->at * CHUNK_SIZE, fetch_bytes(v),
								0, 0);
	} else {
		error = cogs_net_range(unit, v->url, v->base +
				(long long)v->at * BLOCK, BLOCK, v->out, 0);
	}
	v->job = job;
	if(error) {			/* it ends before it began */
		ended(v, job, error);
	}
}

static int
start(int unit, int job)
{
	g_vol[unit].job_id = ++g_next_id;
	send_job(unit, job);
	return g_vol[unit].job_id;
}

/* The unit as the settings have it now: a stored address that changed (a
 * bookmark, the window) changes the disk. Returns 0 for an empty drive. */
static int
settle(int unit)
{
	Vol	*v = &g_vol[unit];
	const char *want = cogs_vol_stored(unit);

	if(v->from && !v->opened && strcmp(v->from, want)) {
		forget(unit);
		v->switched = 1;
		v->hold = g_gsos;
	}
	return v->from || (want[0] && mount(unit, want));
}

/* ---- when a request has ended ---- */

static word32
get32(const byte *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((word32)p[3] << 24);
}

/* The file's first bytes: is this a disk image, and how large is it? */
static int
probed(Vol *v, const Cogs_range *r)
{
	long long base = 0, blocks;
	word32	n;
	int	locked = 0;

	if((r->status != 206 && r->status != 200) || r->start != 0) {
		v->http = r->status;
		return E_INTERNAL;	/* the card has no code for that */
	}
	if(r->total < BLOCK || r->len < HEADER) {
		return E_INTERNAL;
	}
	blocks = r->total / BLOCK;
	if(!memcmp(r->data, "2IMG", 4)) {
		if(r->data[12] != 1) {
			return E_UNSUPPORTED;	/* not in ProDOS order */
		}
		base = get32(r->data + 24);
		if(base < HEADER) {
			base = HEADER;
		}
		blocks = (r->total - base) / BLOCK;
		n = get32(r->data + 20);
		if(n && n < blocks) {
			blocks = n;
		}
		if(r->data[19] & 0x80) {
			locked = 1;
		}
	}
	if(blocks < 1) {
		return E_INTERNAL;
	}
	v->base = base;
	v->size = r->total;
	v->blocks = (blocks > MAX_BLOCKS) ? MAX_BLOCKS : (int)blocks;
	/* Only a server that says it takes changes gets any. One that knows
	 * nothing of Content-Range could put the 512 bytes in place of the
	 * whole image. */
	v->locked = locked;
	v->whole = (r->status == 200);	/* it opens, but reads will fail */
	v->writable = r->writable;
	v->readonly = locked || r->writable != 1;
	v->open = 1;
	return 0;
}

static int
fetched(Vol *v, const Cogs_range *r)
{
	const byte *p = r->data;
	int	i, n;

	if(r->status != 206) {
		return r->status == 200 ? E_UNSUPPORTED : E_INTERNAL;
	}
	if(r->start != v->base + (long long)v->at * CHUNK_SIZE ||
							r->len != fetch_bytes(v)) {
		return E_INTERNAL;
	}
	for(i = 0; i < v->n; i++, p += n) {
		n = chunk_bytes(v, v->at + i);
		if(!v->chunk[v->at + i]) {
			v->chunk[v->at + i] = malloc(CHUNK_SIZE);
		}
		if(!v->chunk[v->at + i]) {
			return E_INTERNAL;
		}
		memcpy(v->chunk[v->at + i], p, (size_t)n);
	}
	return 0;
}

static int
written(Vol *v, const Cogs_range *r)
{
	int	chunk = v->at / CHUNK_BLOCKS;

	if(r->status >= 200 && r->status <= 299) {
		if(v->chunk[chunk]) {
			memcpy(v->chunk[chunk] + v->at % CHUNK_BLOCKS * BLOCK,
							v->out, BLOCK);
		}
		return 0;
	}
	if(r->status == 403 || r->status == 405 || r->status == 501) {
		v->readonly = 1;
		return E_UNSUPPORTED;
	}
	return E_INTERNAL;
}

/* Takes in what the network has done since the last time */
static void
collect(int unit)
{
	static Cogs_range	r;
	Vol	*v = &g_vol[unit];
	int	error, job = v->job, chunk;

	if(!job || !cogs_net_range_done(unit, &r)) {
		return;
	}
	error = r.error;
	if(!error && job == 'r' && r.status == 206 && r.total >= 0 &&
							r.total != v->size) {
		/* Another file has taken its place. The next call opens it,
		 * the operating system must know. */
		free(r.data);
		forget(unit);
		ended(v, job, E_INTERNAL);
		v->switched = 1;
		v->hold = g_gsos;
		return;
	}
	if(!error) {
		error = (job == 'p') ? probed(v, &r) :
			(job == 'r') ? fetched(v, &r) : written(v, &r);
	}
	free(r.data);
	if(error && job == 'r' && strcmp(v->url, v->from)) {
		/* The address that a redirect gives may be good for some
		 * minutes only: once more from the first one. */
		strcpy(v->url, v->from);	/* see mount() */
		send_job(unit, job);
		return;
	}
	if(!error && job != 'w') {
		strcpy(v->url, r.url);
	}
	if(!error && r.writable >= 0 && r.writable != v->writable) {
		v->writable = r.writable;	/* the share was (un)locked */
		v->readonly = v->locked || !r.writable;
		v->switched = 1;
	}
	if(r.error && job == 'w') {
		/* it may have been written or not */
		chunk = v->at / CHUNK_BLOCKS;
		free(v->chunk[chunk]);
		v->chunk[chunk] = 0;
	}
	ended(v, job, error);
}

/* ---- calls ---- */

void
cogs_vol_host(int what)
{
	int	i;

	/* Eject from the Finder means: take this disk away. But Shut Down
	 * ejects everything too, and then the disks must be back at the next
	 * start. What comes next tells which it was: the Finder looks at the
	 * drive at once, after Shut Down there is nothing but a new start. */
	for(i = 0; i < COGS_UNITS; i++) {
		if(!g_vol[i].ejected) {
			continue;
		}
		g_vol[i].ejected = 0;
		if(what != HOST_BOOT && cogs_vol_stored(i)[0]) {
			cfg_file_update_ptr(&g_cogs_disk[i], "", 1);
		}
	}
	if(what == HOST_BOOT) {
		g_gsos = 0;
		for(i = 0; i < COGS_UNITS; i++) {
			g_vol[i].hold = 0;
			/* all at once: one server that does not answer then
			 * costs its time only once */
			if(settle(i) && !g_vol[i].open && !g_vol[i].job) {
				start(i, 'p');
			}
		}
	} else if(what == HOST_GSOS) {
		g_gsos = 1;
	}
}

/* The start of every call but VOL_OPEN: 0, or the empty drive */
int
cogs_vol_begin(Vol_req *r, int op, int unit, word32 block)
{
	Vol	*v = &g_vol[unit];

	r->op = op;
	r->unit = unit;
	r->block = block;
	r->job = r->wjob = 0;
	collect(unit);
	if(!settle(unit) || v->ejected) {
		return E_VOL_NOMOUNT;
	}
	if(v->hold) {
		/* GS/OS must see the drive empty before it sees another disk
		 * in it, or it takes them for one */
		v->hold = 0;
		v->switched = 1;
		if(!v->open && !v->job) {
			start(unit, 'p');
		}
		return E_VOL_NOMOUNT;
	}
	return cogs_vol_step(r);
}

/* Web addresses only: libcurl would refuse the others as well */
static int
check_url(const byte *url, int n)
{
	int	i;

	for(i = 0; i < n; i++) {
		if(url[i] <= ' ' || url[i] == 0x7f) {
			return E_BAD_FRAME;
		}
	}
	if((n > 7 && !strncasecmp((const char *)url, "http://", 7)) ||
		(n > 8 && !strncasecmp((const char *)url, "https://", 8))) {
		return 0;
	}
	return E_UNSUPPORTED;
}

int
cogs_vol_open(Vol_req *r, int unit, const byte *url, int n)
{
	Vol	*v = &g_vol[unit];
	char	text[256];
	int	error = check_url(url, n);

	if(error) {
		return error;
	}
	memcpy(text, url, (size_t)n);
	text[n] = 0;
	forget(unit);
	v->hold = v->ejected = 0;
	if(!mount(unit, text)) {
		return E_INTERNAL;
	}
	v->opened = 1;
	r->op = 0x50;
	r->unit = unit;
	r->job = r->wjob = 0;
	return cogs_vol_step(r);
}

int
cogs_vol_step(Vol_req *r)
{
	Vol	*v = &g_vol[r->unit];
	int	at = (int)(r->block / CHUNK_BLOCKS), n, id;

	collect(r->unit);
	if(!settle(r->unit)) {
		return E_VOL_NOMOUNT;		/* taken out meanwhile */
	}
	id = r->wjob ? r->wjob : r->job;
	if(id && id == v->done_id && (v->done_error || id == r->wjob)) {
		if(!v->done_error) {
			g_count++;
		}
		return v->done_error;
	}
	if(v->job) {			/* perhaps for somebody else */
		if(v->job == 'p') {
			r->job = v->job_id;	/* its answer will do */
		}
		return VOL_PENDING;
	}
	if(!v->open) {
		r->job = start(r->unit, 'p');
		return VOL_PENDING;
	}
	if(r->op == 0x50 || r->op == 0x5b) {
		return 0;
	}
	if(r->block >= (word32)v->blocks) {
		return E_VOL_RANGE;
	}
	if(r->op == 0x57) {
		if(v->readonly) {
			return E_UNSUPPORTED;
		}
		v->at = (int)r->block;
		memcpy(v->out, r->data, BLOCK);
		r->wjob = start(r->unit, 'w');
		return VOL_PENDING;
	}
	if(v->chunk[at]) {
		memcpy(r->data, v->chunk[at] + r->block % CHUNK_BLOCKS * BLOCK,
								BLOCK);
		g_count++;
		return 0;
	}
	v->at = at;
	n = (at > 0 && v->chunk[at - 1]) ? AHEAD : 1;
	for(v->n = 1; v->n < n && (at + v->n) * CHUNK_BLOCKS < v->blocks &&
					!v->chunk[at + v->n]; v->n++) {
	}
	r->job = start(r->unit, 'r');
	return VOL_PENDING;
}

int
cogs_vol_view(int unit, word32 *blocks)
{
	Vol	*v = &g_vol[unit];
	int	view = v->switched ? VIEW_SWITCHED : 0;

	collect(unit);
	*blocks = 0;
	if(settle(unit) && v->open && !v->hold && !v->ejected) {
		*blocks = (word32)v->blocks;
		view |= VIEW_VALID | (v->readonly ? VIEW_READONLY : 0) |
				((v->blocks & 0x10000) ? VIEW_BIT16 : 0);
	}
	return view;
}

int
cogs_vol_take_switched(int unit)
{
	int	val;

	settle(unit);
	val = g_vol[unit].switched;
	g_vol[unit].switched = 0;
	return val;
}

/* The Finder looks at every drive all the time. While a server does not
 * answer, the IIgs must not stand still each time: then the drive is empty,
 * and is looked for again now and then, with nobody waiting. */
int
cogs_vol_failed_before(int unit)
{
	Vol	*v = &g_vol[unit];

	collect(unit);
	if(!settle(unit) || v->open || !v->failed) {
		return 0;
	}
	if(!v->job && difftime(time(0), v->failed_at) >= AGAIN_S) {
		start(unit, 'p');
	}
	return 1;
}

int
cogs_vol_mount_set(int unit, const byte *url, int n)
{
	Vol	*v = &g_vol[unit];
	char	text[256];
	int	i, error;

	if(n && (error = check_url(url, n)) != 0) {
		return error;
	}
	memcpy(text, url, (size_t)n);
	text[n] = 0;
	for(i = 0; n && i < COGS_UNITS; i++) {
		if(i != unit && !strcmp(cogs_vol_stored(i), text)) {
			return E_VOL_DUP;	/* GS/OS can't have it twice */
		}
	}
	if(v->from) {
		v->hold = g_gsos;
	}
	forget(unit);
	v->switched = 1;
	v->ejected = 0;
	if(strcmp(cogs_vol_stored(unit), text)) {
		cfg_file_update_ptr(&g_cogs_disk[unit], text, 1);
	}
	if(settle(unit)) {
		start(unit, 'p');
	}
	return 0;
}

int
cogs_vol_close(int unit)
{
	forget(unit);
	return 0;
}

int
cogs_vol_eject(int unit)
{
	forget(unit);
	g_vol[unit].ejected = 1;
	g_vol[unit].hold = 0;
	g_vol[unit].switched = 0;
	return 0;
}

void
cogs_vol_drop_all(void)
{
	int	i;

	for(i = 0; i < COGS_UNITS; i++) {
		forget(i);
		g_vol[i].switched = g_vol[i].hold = g_vol[i].ejected = 0;
	}
	g_gsos = 0;
}

int
cogs_vol_count(void)
{
	return g_count;
}

void
cogs_vol_text(int unit, char *buf, int size)
{
	Vol	*v = &g_vol[unit];

	collect(unit);
	buf[0] = 0;
	if(!settle(unit) || v->ejected) {
		return;
	}
	if(v->open && v->whole) {
		snprintf(buf, (size_t)size, "no ranges on server");
	} else if(v->open) {
		snprintf(buf, (size_t)size, "%dK%s", v->blocks / 2,
					v->readonly ? ", read only" : "");
	} else if(v->job) {
		snprintf(buf, (size_t)size, "connecting...");
	} else if(v->http) {
		snprintf(buf, (size_t)size, "server says %d", v->http);
	} else if(v->failed) {
		snprintf(buf, (size_t)size, "%s", v->failed == E_INTERNAL ?
				"no disk image" : v->failed == E_UNSUPPORTED ?
			"not in ProDOS order" : cogs_error_text(v->failed));
	} else {
		snprintf(buf, (size_t)size, "not used yet");
	}
}
