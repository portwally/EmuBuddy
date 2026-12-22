/* The network of the CoGS card: HTTP, sockets, name lookup. See cogs_net.h.
 *
 * Each connection, request or lookup is a Job with a thread of its own. The
 * emulator's thread and the job's thread share it under one lock for all jobs.
 * When the Apple closes a socket or resets the card, the emulator only marks
 * the job as cancelled and lets go of it; the thread notices, stops and frees
 * it. So the emulator never waits, not even for a server that is silent.
 *
 * What a server sends is held here, in this computer's memory, until the Apple
 * has made room in the card's FIFO. Above a limit the thread stops reading and
 * TCP slows the server down, as the real card does. */

#ifdef _WIN32
# include <winsock2.h>
# include <ws2tcpip.h>
# include <windows.h>
# include <process.h>
#else
# include <errno.h>
# include <netdb.h>
# include <netinet/in.h>
# include <poll.h>
# include <pthread.h>
# include <signal.h>
# include <sys/socket.h>
# include <time.h>
# include <unistd.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CURL_DISABLE_DEPRECATION	/* CURLOPT_PROTOCOLS, see http_only() */
#include "hostcurl.h"
#include "cogs_net.h"

typedef unsigned char	byte;
typedef unsigned int	word32;

const char *
cogs_error_text(int code)
{
	switch(code) {
	case E_NOT_JOINED:	return "no network";
	case E_DNS_FAIL:	return "host not found";
	case E_CONN_TIMEOUT:	return "no answer";
	case E_CONN_REFUSED:	return "refused or reset";
	case E_TLS_HANDSHAKE:	return "TLS failed";
	case E_CERT_VERIFY:	return "bad certificate";
	case E_BUF_OVERRUN:	return "too long";
	case E_BAD_FRAME:	return "bad address";
	case E_UNSUPPORTED:	return "unsupported address";
	default:		return "failed";
	}
}

#ifdef EMUBUDDY_HAVE_CURL

#ifndef GSPLUS_VERSION_STR
# define GSPLUS_VERSION_STR	"dev"
#endif

/* CONNECT flags */
#define CON_TLS		0x01
#define CON_NOVERIFY	0x02
#define CON_WS		0x08
/* HTTP flags */
#define HTTP_STREAM	0x01
#define HTTP_HDRECHO	0x02
#define HTTP_RETAIN	0x04
#define HTTP_KEEPALIVE	0x08
#define HTTP_DISCARD	0x10

#define RETAIN_MAX	32768		/* as on the card */
#define HELD_MAX	(256 * 1024)	/* received, not yet read by the Apple */
#define WHOLE_MAX	(1024 * 1024)	/* a longer body is not awaited whole */
#define SEND_FULL	(64 * 1024)	/* SEND_ACK waits while more is queued */
#define SEND_MAX	(1024 * 1024)	/* the Apple does not wait for them */
#define CONNECT_MS	15000L
#define PING_MS		5000L
#ifndef SILENCE_MS
# define SILENCE_MS	60000		/* a server that sends nothing */
#endif
#ifndef VOL_SILENCE_MS
# define VOL_SILENCE_MS	8000		/* the same for a disk */
#endif
#define VOL_TOTAL_MS	60000L		/* 64 KB must have come by then */
#define FLUSH_MS	3000		/* to send the rest after CLOSE */

/* ---- threads ---- */

#ifdef _WIN32
static SRWLOCK			g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE	g_cond = CONDITION_VARIABLE_INIT;
# define LOCK()		AcquireSRWLockExclusive(&g_lock)
# define UNLOCK()	ReleaseSRWLockExclusive(&g_lock)
# define WAKE()		WakeAllConditionVariable(&g_cond)
# define WAIT()		SleepConditionVariableSRW(&g_cond, &g_lock, INFINITE, 0)
# define SLEEP_MS(n)	Sleep(n)
# define poll		WSAPoll
#else
static pthread_mutex_t	g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t	g_cond = PTHREAD_COND_INITIALIZER;
# define LOCK()		pthread_mutex_lock(&g_lock)
# define UNLOCK()	pthread_mutex_unlock(&g_lock)
# define WAKE()		pthread_cond_broadcast(&g_cond)
# define WAIT()		pthread_cond_wait(&g_cond, &g_lock)
# define SLEEP_MS(n)	usleep((n) * 1000)
#endif

static long long
now_ms(void)
{
#ifdef _WIN32
	return (long long)GetTickCount64();
#else
	struct timespec	ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
#endif
}

/* ---- a queue of bytes ---- */

typedef struct Queue {
	byte	*buf;
	size_t	rd, wr, size;
} Queue;

static size_t
q_count(const Queue *q)
{
	return q->wr - q->rd;
}

static int
q_put(Queue *q, const void *p, size_t n)
{
	byte	*buf;
	size_t	size;

	if(q->rd) {
		memmove(q->buf, q->buf + q->rd, q_count(q));
		q->wr -= q->rd;
		q->rd = 0;
	}
	if(q->wr + n > q->size) {
		size = (q->wr + n) * 2;
		buf = realloc(q->buf, size);
		if(!buf) {
			return 0;
		}
		q->buf = buf;
		q->size = size;
	}
	if(n) {
		memcpy(q->buf + q->wr, p, n);
	}
	q->wr += n;
	return 1;
}

static size_t
q_get(Queue *q, void *p, size_t n)
{
	if(n > q_count(q)) {
		n = q_count(q);
	}
	if(n) {
		memcpy(p, q->buf + q->rd, n);
	}
	q->rd += n;
	return n;
}

/* ---- jobs ---- */

typedef struct Tls {			/* for TLS_INFO */
	int	seen, verified;
	char	version[32], cipher[64], name[80];
} Tls;

typedef struct Job {
	/* set before the thread starts, then only read */
	int	op;			/* $0B, $0C, $10, $20, $70 a stream; $51
					 * and $57 for part of a file */
	int	sock, flags, port;
	char	host[256], path[256], method[256];
	char	url[COGS_URL_MAX];
	long long offset;		/* $51, $57 */
	int	want, probe;
	int	silence_ms;
	size_t	hold;			/* $10, $70: received and not yet read */
	char	*hdrs;			/* the program's own header lines */
	byte	*body;
	int	body_len;
	/* under the lock */
	int	refs;			/* the emulator and the thread */
	int	cancel;			/* the emulator has let go of it */
	int	closing;		/* send what is queued, then stop */
	int	connected;
	int	done, error, status;
	int	deliver;		/* the Apple may have the body now */
	word32	total;
	long long start, size;		/* $51: what Content-Range says */
	int	writable;
	Queue	in, out;		/* from and to the Apple */
	byte	reply[24];
	int	reply_len;
	/* the thread's, and the emulator's when done is set */
	CURL	*curl;
	/* the thread's */
	Tls	tls;
	Queue	head;			/* response headers */
	int	body_begun, overrun;
	int	refused;		/* $70: why the answer is no good */
	char	type[40];		/* $70: Content-Type */
	byte	*mix;			/* $70: the left half of a block */
	int	mix_n;
	long long last_ms;		/* when bytes last moved */
	curl_off_t moved;
	/* WebSocket: 0 = the answer to the upgrade is awaited, 1 = frames */
	int	ws_up, ws_op, ws_hn;
	byte	ws_hdr[14];
	unsigned long long ws_left;
	byte	ws_ctl[125];
	int	ws_ctl_n;
} Job;

typedef struct Sock {			/* the emulator's side of a socket */
	Job	*job;
	int	announced;		/* CONNECTED was sent */
	int	acks;			/* SENDs not acknowledged yet */
	CURL	*parked;		/* HTTP KEEPALIVE */
	byte	*doc;			/* HTTP RETAIN */
	int	doc_len;
} Sock;

static const Host_curl *g_curl;
static Sock	g_sock[COGS_SOCKETS];
static struct {
	Job	*job;
	CURL	*parked;
} g_range[COGS_UNITS];
static Job	*g_tool;		/* the lookup under way */
static struct {				/* the network stream */
	Job	*job;
	int	reply;			/* $F0 or $F4 is still owed */
	int	wire, n;
	byte	url[256];
	word32	total;			/* bytes the Apple has got */
} g_stream;
static int	g_doc_sock = -1;	/* whose document handle 2 reads, or -1 */
static int	g_doc_pos;
static int	g_jobs;			/* jobs the emulator still holds */
static int	g_next;			/* whose turn it is for an event */
static int	g_threads;		/* under the lock */
static Tls	g_tls;			/* under the lock: the last session */

static void
job_free(Job *j)
{
	if(j->curl) {
		g_curl->easy_cleanup(j->curl);
	}
	free(j->hdrs);
	free(j->body);
	free(j->mix);
	free(j->in.buf);
	free(j->out.buf);
	free(j->head.buf);
	free(j);
}

/* The emulator lets go of a job. */
static void
job_drop(Job **ptr, int cancel)
{
	Job	*j = *ptr;
	int	refs;

	if(!j) {
		return;
	}
	*ptr = 0;
	g_jobs--;
	LOCK();
	if(cancel) {
		j->cancel = 1;
	} else {
		j->closing = 1;
	}
	refs = --j->refs;
	WAKE();
	UNLOCK();
	if(refs == 0) {
		job_free(j);
	}
}

static int
is_cancelled(Job *j)
{
	int	cancel;

	LOCK();
	cancel = j->cancel;
	UNLOCK();
	return cancel;
}

/* ---- in the job's thread ---- */

static int
error_code(CURL *c, CURLcode rc)
{
	long	err = 0;

	switch(rc) {
	case CURLE_OK:
		return 0;
	case CURLE_COULDNT_RESOLVE_HOST:
	case CURLE_COULDNT_RESOLVE_PROXY:
		return E_DNS_FAIL;
	case CURLE_COULDNT_CONNECT:
		g_curl->easy_getinfo(c, CURLINFO_OS_ERRNO, &err);
#ifdef _WIN32
		return (err == WSAECONNREFUSED) ? E_CONN_REFUSED :
							E_CONN_TIMEOUT;
#else
		return (err == ECONNREFUSED) ? E_CONN_REFUSED : E_CONN_TIMEOUT;
#endif
	case CURLE_OPERATION_TIMEDOUT:
	case CURLE_ABORTED_BY_CALLBACK:		/* http_progress(): silence */
		return E_CONN_TIMEOUT;
	case CURLE_SEND_ERROR:
	case CURLE_RECV_ERROR:
	case CURLE_GOT_NOTHING:
	case CURLE_PARTIAL_FILE:
		return E_CONN_REFUSED;		/* "refused, or reset it" */
	case CURLE_SSL_CONNECT_ERROR:
	case CURLE_SSL_CIPHER:
	case CURLE_SSL_CERTPROBLEM:
	case CURLE_SSL_CACERT_BADFILE:
		return E_TLS_HANDSHAKE;
	case CURLE_PEER_FAILED_VERIFICATION:
	case CURLE_SSL_ISSUER_ERROR:
		return E_CERT_VERIFY;
	case CURLE_URL_MALFORMAT:
		return E_BAD_FRAME;
	case CURLE_UNSUPPORTED_PROTOCOL:
		return E_UNSUPPORTED;
	default:
		return E_INTERNAL;
	}
}

static void
copy_until(char *out, size_t size, const char *p, const char *end,
							const char *stop)
{
	size_t	n = 0;

	while(p < end && *p >= ' ' && !strchr(stop, *p) && n + 1 < size) {
		out[n++] = *p++;
	}
	while(n && out[n - 1] == ' ') {
		n--;
	}
	out[n] = 0;
}

static const char *
find_text(const char *p, const char *end, const char *what)
{
	size_t	n = strlen(what);

	for(; (size_t)(end - p) >= n; p++) {
		if(!memcmp(p, what, n)) {
			return p + n;
		}
	}
	return 0;
}

/* libcurl's own messages are the only common way to learn the TLS version, the
 * cipher and the certificate's name. Where they say nothing it stays empty. */
static int
on_debug(CURL *c, curl_infotype type, char *data, size_t size, void *arg)
{
	Job	*j = arg;
	const char *end = data + size, *p, *q;

	(void)c;
	if(type != CURLINFO_TEXT) {
		return 0;
	}
	p = find_text(data, end, "SSL connection using ");
	if(p) {
		copy_until(j->tls.version, sizeof(j->tls.version), p, end, "/(");
		q = find_text(p, end, "/ ");
		if(q) {
			copy_until(j->tls.cipher, sizeof(j->tls.cipher), q, end,
									"/");
		}
	}
	p = find_text(data, end, "subject:");
	if(p && (p = find_text(p, end, "CN=")) != 0) {
		copy_until(j->tls.name, sizeof(j->tls.name), p, end, ";,/");
	}
	return 0;
}

static void
keep_tls_info(Job *j, int verified)
{
	LOCK();
	g_tls = j->tls;
	g_tls.seen = 1;
	g_tls.verified = verified;
	UNLOCK();
}

/* Web addresses and nothing else: libcurl could also read this computer's
 * files. These options have newer forms, which Linux's libcurl may not know. */
static int
http_only(CURL *c)
{
	return g_curl->easy_setopt(c, CURLOPT_PROTOCOLS,
			(long)(CURLPROTO_HTTP | CURLPROTO_HTTPS)) == CURLE_OK &&
		g_curl->easy_setopt(c, CURLOPT_REDIR_PROTOCOLS,
			(long)(CURLPROTO_HTTP | CURLPROTO_HTTPS)) == CURLE_OK;
}

static int
common_options(Job *j, CURL *c)
{
	g_curl->easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	g_curl->easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, CONNECT_MS);
	g_curl->easy_setopt(c, CURLOPT_HTTP_VERSION,
						(long)CURL_HTTP_VERSION_1_1);
	g_curl->easy_setopt(c, CURLOPT_SSL_ENABLE_ALPN, 0L);
	g_curl->easy_setopt(c, CURLOPT_VERBOSE, 1L);
	g_curl->easy_setopt(c, CURLOPT_DEBUGFUNCTION, on_debug);
	g_curl->easy_setopt(c, CURLOPT_DEBUGDATA, j);
#if defined(_WIN32) && defined(CURLSSLOPT_REVOKE_BEST_EFFORT)
	/* Windows asks whether a certificate was withdrawn; don't fail when
	 * that server can't be reached */
	g_curl->easy_setopt(c, CURLOPT_SSL_OPTIONS,
					(long)CURLSSLOPT_REVOKE_BEST_EFFORT);
#endif
	return http_only(c) &&
		g_curl->easy_setopt(c, CURLOPT_URL, j->url) == CURLE_OK;
}

/* ---- HTTP ---- */

static int
http_give(Job *j, const void *p, size_t n)	/* under the lock */
{
	int	discard = (j->flags & (HTTP_DISCARD | HTTP_RETAIN)) ==
								HTTP_DISCARD;

	if(!discard) {
		if((j->flags & HTTP_RETAIN) &&
					q_count(&j->out) + n > RETAIN_MAX) {
			j->overrun = 1;
			return 0;
		}
		if(!q_put(&j->out, p, n)) {
			return 0;
		}
	}
	j->total += (word32)n;
	return 1;
}

static int
http_begin_body(Job *j)			/* under the lock */
{
	int	ok = 1;

	if(!j->body_begun) {
		j->body_begun = 1;
		if((j->flags & (HTTP_HDRECHO | HTTP_RETAIN | HTTP_DISCARD)) ==
							HTTP_HDRECHO) {
			ok = http_give(j, j->head.buf + j->head.rd,
							q_count(&j->head));
		}
	}
	return ok;
}

static size_t
on_body(char *p, size_t size, size_t n, void *arg)
{
	Job	*j = arg;
	int	ok;

	n *= size;
	LOCK();
	ok = !j->cancel && http_begin_body(j) && http_give(j, p, n);
	if(!(j->flags & HTTP_RETAIN) && ((j->flags & HTTP_STREAM) ||
					q_count(&j->out) > WHOLE_MAX)) {
		j->deliver = 1;
	}
	while(ok && j->deliver && q_count(&j->out) > HELD_MAX) {
		WAIT();			/* until the Apple has read some */
		ok = !j->cancel;
	}
	UNLOCK();
	j->last_ms = now_ms();
	return ok ? n : 0;
}

static size_t
on_header(char *p, size_t size, size_t n, void *arg)
{
	Job	*j = arg;

	n *= size;
	if(j->body_begun) {
		return n;		/* a line behind a chunked body */
	}
	if(n >= 5 && !memcmp(p, "HTTP/", 5)) {
		j->head.rd = j->head.wr = 0;	/* a redirect came before */
	}
	if(q_count(&j->head) + n > WHOLE_MAX || !q_put(&j->head, p, n)) {
		return 0;
	}
	return n;
}

static int
on_progress(void *arg, curl_off_t dltotal, curl_off_t dlnow,
				curl_off_t ultotal, curl_off_t ulnow)
{
	Job	*j = arg;

	(void)dltotal;
	(void)ultotal;
	if(dlnow + ulnow != j->moved) {
		j->moved = dlnow + ulnow;
		j->last_ms = now_ms();
	}
	return is_cancelled(j) || now_ms() - j->last_ms > j->silence_ms;
}

static int
lower(int c)
{
	return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

/* Is the header line p "name: ..."? */
static int
line_is(const char *p, const char *name)
{
	while(*name && lower(*p) == lower(*name)) {
		p++;
		name++;
	}
	return !*name && *p == ':';
}

/* The program's header lines and ours. Ours stay out where the program gave
 * its own. A line that ends with the colon makes libcurl leave out its own. */
static struct curl_slist *
http_headers(Job *j)
{
	static const char *ours[] = {
		"Accept-Encoding: identity",
		"User-Agent: EmuBuddy/" GSPLUS_VERSION_STR,
		"Accept:", "Expect:", "Content-Type:", 0, 0
	};
	struct curl_slist	*list = 0;
	int	given[5] = { 0 }, i, n;
	char	*p, *next;

	for(p = j->hdrs; p && *p; p = next) {
		n = (int)strcspn(p, "\r\n");
		next = p + n + strspn(p + n, "\r\n");
		p[n] = 0;
		if(!strchr(p, ':')) {
			continue;		/* no header line */
		}
		for(i = 0; i < 5; i++) {
			given[i] |= (i == 0) ? line_is(p, "Accept-Encoding") :
				(i == 1) ? line_is(p, "User-Agent") :
				(i == 2) ? line_is(p, "Accept") :
				(i == 3) ? line_is(p, "Expect") :
						line_is(p, "Content-Type");
		}
		if(!line_is(p, "Content-Length") && !line_is(p, "Connection")) {
			list = g_curl->slist_append(list, p);
		}
	}
	for(i = 0; i < 5; i++) {
		if(!given[i]) {
			list = g_curl->slist_append(list, ours[i]);
		}
	}
	return g_curl->slist_append(list, (j->flags & HTTP_KEEPALIVE) ?
			"Connection: keep-alive" : "Connection: close");
}

static void
run_http(Job *j)
{
	struct curl_slist	*list = 0;
	CURL	*c = j->curl;
	CURLcode rc = CURLE_FAILED_INIT;
	long	status = 0, connects = 0;
	char	*url = 0;
	int	error;

	if(c) {
		g_curl->easy_reset(c);	/* keeps the connection */
	} else {
		j->curl = c = g_curl->easy_init();
	}
	if(c && common_options(j, c)) {
		list = http_headers(j);
		g_curl->easy_setopt(c, CURLOPT_HTTPHEADER, list);
		g_curl->easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
		g_curl->easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
		g_curl->easy_setopt(c, CURLOPT_PATH_AS_IS, 1L);
		g_curl->easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
		g_curl->easy_setopt(c, CURLOPT_WRITEDATA, j);
		g_curl->easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
		g_curl->easy_setopt(c, CURLOPT_HEADERDATA, j);
		g_curl->easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
		g_curl->easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
		g_curl->easy_setopt(c, CURLOPT_XFERINFODATA, j);
		if(!(j->flags & HTTP_KEEPALIVE)) {
			g_curl->easy_setopt(c, CURLOPT_FORBID_REUSE, 1L);
		}
		if(j->body_len || !strcmp(j->method, "POST")) {
			g_curl->easy_setopt(c, CURLOPT_POST, 1L);
			g_curl->easy_setopt(c, CURLOPT_POSTFIELDSIZE,
							(long)j->body_len);
			g_curl->easy_setopt(c, CURLOPT_POSTFIELDS,
						j->body ? (char *)j->body : "");
		}
		/* POST has its own option: after a redirect it becomes GET */
		if(!strcmp(j->method, "HEAD")) {
			g_curl->easy_setopt(c, CURLOPT_NOBODY, 1L);
		} else if(strcmp(j->method, "POST") &&
				(j->body_len || strcmp(j->method, "GET"))) {
			g_curl->easy_setopt(c, CURLOPT_CUSTOMREQUEST, j->method);
		}
		j->last_ms = now_ms();
		rc = g_curl->easy_perform(c);
		g_curl->easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
		if(rc == CURLE_TOO_MANY_REDIRECTS) {
			rc = CURLE_OK;		/* that answer is the result */
		}
	}
	error = error_code(c, rc);
	if(rc == CURLE_OK) {
		/* a new connection, and with TLS? On Windows libcurl's
		 * messages have no version to go by. */
		g_curl->easy_getinfo(c, CURLINFO_NUM_CONNECTS, &connects);
		g_curl->easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &url);
		if(connects && url && !strncmp(url, "https:", 6)) {
			keep_tls_info(j, 1);
		}
	}
	if(c && (error || !(j->flags & HTTP_KEEPALIVE))) {
		g_curl->easy_cleanup(c);
		j->curl = 0;
	} else if(c) {
		/* the handle outlives this job and the list */
		g_curl->easy_reset(c);
	}
	g_curl->slist_free_all(list);
	LOCK();
	if(!error && !http_begin_body(j)) {	/* headers, but no body */
		error = E_INTERNAL;
	}
	j->error = j->overrun ? E_BUF_OVERRUN : error;
	j->status = (int)status;
	if(!j->error) {
		j->deliver = 1;
	}
	UNLOCK();
}

/* ---- part of a file, for the disks ---- */

static size_t
on_range_header(char *p, size_t size, size_t n, void *arg)
{
	Job	*j = arg;
	char	line[200];
	long long a, b, t;
	size_t	k;

	n *= size;
	k = (n < sizeof(line) - 1) ? n : sizeof(line) - 1;
	memcpy(line, p, k);
	line[k] = 0;
	if(!strncmp(line, "HTTP/", 5)) {	/* a redirect came before */
		j->start = 0;
		j->size = -1;
		j->writable = -1;
		j->status = 0;
		sscanf(line, "%*s %d", &j->status);
	} else if(line_is(line, "Content-Range")) {
		if(sscanf(line + 14, " %*[Bb]ytes %lld-%lld/%lld", &a, &b,
								&t) == 3) {
			j->start = a;
			j->size = t;
		}
	} else if(line_is(line, "Content-Length") && j->status == 200) {
		sscanf(line + 15, "%lld", &j->size);
	} else if(line_is(line, "X-CoGS-Writable")) {
		sscanf(line + 16, "%d", &j->writable);
	}
	return n;
}

static size_t
on_range_body(char *p, size_t size, size_t n, void *arg)
{
	Job	*j = arg;
	size_t	room;

	n *= size;
	j->last_ms = now_ms();
	if(j->op != 0x51 || (j->status != 206 && j->status != 200)) {
		j->total += (word32)n;		/* an error page */
		return (j->total <= WHOLE_MAX) ? n : 0;
	}
	if(j->status == 200 && !j->probe) {
		return 0;			/* the whole file: no use */
	}
	room = (size_t)j->want - q_count(&j->out);
	if(!q_put(&j->out, p, (n < room) ? n : room)) {
		return 0;
	}
	return (n <= room) ? n : 0;
}

static CURLcode
range_try(Job *j)
{
	struct curl_slist	*list = 0;
	CURL	*c = j->curl;
	CURLcode rc = CURLE_FAILED_INIT;
	char	text[80], *url = 0;

	if(c) {
		g_curl->easy_reset(c);		/* keeps the connection */
	} else {
		j->curl = c = g_curl->easy_init();
	}
	if(!c || !common_options(j, c)) {
		return rc;
	}
	j->out.rd = j->out.wr = 0;
	j->total = 0;
	j->status = 0;
	j->size = -1;
	j->writable = -1;
	list = g_curl->slist_append(list, "Accept-Encoding: identity");
	list = g_curl->slist_append(list,
				"User-Agent: EmuBuddy/" GSPLUS_VERSION_STR);
	list = g_curl->slist_append(list, "Accept:");
	list = g_curl->slist_append(list, "Expect:");
	if(j->op == 0x57) {
		snprintf(text, sizeof(text), "Content-Range: bytes %lld-%lld/*",
					j->offset, j->offset + j->want - 1);
		list = g_curl->slist_append(list, text);
		list = g_curl->slist_append(list,
				"Content-Type: application/octet-stream");
		g_curl->easy_setopt(c, CURLOPT_POST, 1L);
		g_curl->easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)j->want);
		g_curl->easy_setopt(c, CURLOPT_POSTFIELDS, (char *)j->body);
		g_curl->easy_setopt(c, CURLOPT_CUSTOMREQUEST, "PUT");
	} else {
		snprintf(text, sizeof(text), "%lld-%lld", j->offset,
						j->offset + j->want - 1);
		g_curl->easy_setopt(c, CURLOPT_RANGE, text);
		g_curl->easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
		g_curl->easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	}
	g_curl->easy_setopt(c, CURLOPT_HTTPHEADER, list);
	g_curl->easy_setopt(c, CURLOPT_PATH_AS_IS, 1L);
	g_curl->easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, (long)j->silence_ms);
	g_curl->easy_setopt(c, CURLOPT_TIMEOUT_MS, VOL_TOTAL_MS);
	g_curl->easy_setopt(c, CURLOPT_WRITEFUNCTION, on_range_body);
	g_curl->easy_setopt(c, CURLOPT_WRITEDATA, j);
	g_curl->easy_setopt(c, CURLOPT_HEADERFUNCTION, on_range_header);
	g_curl->easy_setopt(c, CURLOPT_HEADERDATA, j);
	g_curl->easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	g_curl->easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
	g_curl->easy_setopt(c, CURLOPT_XFERINFODATA, j);
	j->last_ms = now_ms();
	j->moved = 0;
	rc = g_curl->easy_perform(c);
	if(rc == CURLE_WRITE_ERROR && j->status == 200 && j->op == 0x51) {
		rc = CURLE_OK;		/* stopped by on_range_body() */
	}
	if(rc == CURLE_OK) {
		g_curl->easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &url);
		if(url && strlen(url) < sizeof(j->url)) {
			strcpy(j->url, url);
		}
	}
	g_curl->easy_reset(c);		/* it outlives the list and the job */
	g_curl->slist_free_all(list);
	return rc;
}

static void
run_range(Job *j)
{
	CURLcode rc = range_try(j);
	int	error;

	/* a server that fell silent is asked once more, on a new connection */
	if(rc == CURLE_ABORTED_BY_CALLBACK && j->op == 0x51 &&
							!is_cancelled(j)) {
		g_curl->easy_cleanup(j->curl);
		j->curl = 0;
		rc = range_try(j);
	}
	error = error_code(j->curl, rc);
	if(rc != CURLE_OK && j->curl) {
		g_curl->easy_cleanup(j->curl);
		j->curl = 0;
	}
	LOCK();
	j->error = error;
	UNLOCK();
}

/* ---- byte streams ---- */

/* Into the ring. While it is full the server is made to wait. 0 = stop */
static int
ring_put(Job *j, const byte *p, size_t n)
{
	size_t	k;
	int	ok = 1;

	LOCK();
	while(n && ok && !j->cancel) {
		k = j->hold - q_count(&j->out);
		if(k == 0) {
			WAIT();
			continue;
		}
		k = (k < n) ? k : n;
		ok = q_put(&j->out, p, k);
		p += k;
		n -= k;
	}
	ok = ok && !j->cancel;
	UNLOCK();
	return ok;
}

#define PLANE	8192		/* planar stereo: 8 KB left, then 8 KB right */

static int
mix_down(Job *j, const byte *p, size_t n)
{
	byte	buf[2048];
	size_t	i, k = 0;

	for(i = 0; i < n; i++) {
		if(j->mix_n < PLANE) {
			j->mix[j->mix_n] = p[i];
		} else {
			buf[k++] = (byte)((j->mix[j->mix_n - PLANE] + p[i]) / 2);
			if(k == sizeof(buf)) {
				if(!ring_put(j, buf, k)) {
					return 0;
				}
				k = 0;
			}
		}
		j->mix_n = (j->mix_n + 1) % (2 * PLANE);
	}
	return ring_put(j, buf, k);
}

/* Is this answer one that can be passed on? 0 or an error code */
static int
stream_refuse(Job *j)
{
	/* The real card decodes MP3; this one cannot yet, nor the others. */
	static const char *sound[] = {
		"audio/mpeg", "audio/mp3", "audio/x-mpeg", "audio/aac",
		"audio/x-aac", "audio/mp4", "audio/x-m4a", "audio/ogg",
		"application/ogg", "audio/vorbis", "audio/opus", "audio/flac",
		"audio/x-flac", 0
	};
	int	i;

	if(j->status < 200 || j->status > 299) {
		return E_CONN_REFUSED;
	}
	if(j->offset && (j->status != 206 || j->start != j->offset)) {
		return E_UNSUPPORTED;		/* it knows no ranges */
	}
	for(i = 0; sound[i]; i++) {		/* also audio/aacp */
		if(!strncmp(j->type, sound[i], strlen(sound[i]))) {
			return E_UNSUPPORTED;
		}
	}
	return 0;
}

static size_t
on_stream_header(char *p, size_t size, size_t n, void *arg)
{
	Job	*j = arg;
	size_t	i, k = 0;

	n *= size;
	if(j->deliver) {
		return n;			/* a line behind a chunked body */
	}
	on_range_header(p, 1, n, j);
	if(n >= 5 && !memcmp(p, "HTTP/", 5)) {
		j->type[0] = 0;
	} else if(n >= 4 && !memcmp(p, "ICY ", 4)) {	/* a radio station */
		j->status = 200;
		strcpy(j->type, "audio/mpeg");
	} else if(n > 13 && line_is(p, "Content-Type")) {
		for(i = 13; i < n && k + 1 < sizeof(j->type); i++) {
			if(p[i] > ' ') {
				j->type[k++] = (char)lower(p[i]);
			}
		}
		j->type[k] = 0;
	} else if((p[0] == '\r' || p[0] == '\n') && (j->status / 100 == 2 ||
							j->status >= 400)) {
		j->refused = stream_refuse(j);
		if(j->refused) {
			return 0;
		}
		LOCK();
		j->deliver = 1;
		UNLOCK();
	}
	return n;
}

static size_t
on_stream_body(char *p, size_t size, size_t n, void *arg)
{
	Job	*j = arg;
	int	ok;

	n *= size;
	if(!j->deliver) {
		return n;			/* the page with a redirect */
	}
	ok = j->mix ? mix_down(j, (byte *)p, n) : ring_put(j, (byte *)p, n);
	j->last_ms = now_ms();
	return ok ? n : 0;
}

static void
run_stream(Job *j)
{
	struct curl_slist	*list = 0;
	CURL	*c = j->curl = g_curl->easy_init();
	CURLcode rc = CURLE_FAILED_INIT;
	char	text[32];
	int	error, from;

	j->start = 0;
	if(c && common_options(j, c)) {
		list = g_curl->slist_append(list, "Accept-Encoding: identity");
		list = g_curl->slist_append(list,
				"User-Agent: EmuBuddy/" GSPLUS_VERSION_STR);
		list = g_curl->slist_append(list, "Accept:");
		list = g_curl->slist_append(list, "Connection: close");
		if(j->offset) {
			snprintf(text, sizeof(text), "%lld-", j->offset);
			g_curl->easy_setopt(c, CURLOPT_RANGE, text);
		}
		g_curl->easy_setopt(c, CURLOPT_HTTPHEADER, list);
		g_curl->easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
		g_curl->easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
		g_curl->easy_setopt(c, CURLOPT_PATH_AS_IS, 1L);
		/* a proxy's own answer is not the server's */
		g_curl->easy_setopt(c, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
		g_curl->easy_setopt(c, CURLOPT_WRITEFUNCTION, on_stream_body);
		g_curl->easy_setopt(c, CURLOPT_WRITEDATA, j);
		g_curl->easy_setopt(c, CURLOPT_HEADERFUNCTION,
							on_stream_header);
		g_curl->easy_setopt(c, CURLOPT_HEADERDATA, j);
		g_curl->easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
		g_curl->easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
		g_curl->easy_setopt(c, CURLOPT_XFERINFODATA, j);
		j->last_ms = now_ms();
		rc = g_curl->easy_perform(c);
	}
	error = j->refused ? j->refused :
		(rc == CURLE_TOO_MANY_REDIRECTS || (!rc && !j->deliver)) ?
					E_CONN_REFUSED : error_code(c, rc);
	if(!error && j->mix && j->mix_n) {	/* a left half without its right */
		from = (j->mix_n > PLANE) ? j->mix_n - PLANE : 0;
		ring_put(j, j->mix + from, (size_t)(((j->mix_n > PLANE) ?
						PLANE : j->mix_n) - from));
	}
	if(c) {
		g_curl->easy_cleanup(c);
		j->curl = 0;
	}
	g_curl->slist_free_all(list);
	LOCK();
	j->error = error;
	UNLOCK();
}

/* ---- sockets ---- */

/* One WebSocket frame for the server, into the queue; under the lock */
static int
ws_put(Job *j, int op, const byte *p, int n)
{
	byte	hdr[8], *buf;
	int	h = 2, i, ok;

	buf = malloc((size_t)n + 1);
	if(!buf) {
		return 0;
	}
	hdr[0] = (byte)(0x80 | op);
	if(n < 126) {
		hdr[1] = (byte)(0x80 | n);
	} else {
		hdr[1] = 0x80 | 126;
		hdr[2] = (byte)(n >> 8);
		hdr[3] = (byte)n;
		h = 4;
	}
	cogs_random(hdr + h, 4);
	for(i = 0; i < n; i++) {
		buf[i] = p[i] ^ hdr[h + (i & 3)];
	}
	ok = q_put(&j->in, hdr, (size_t)h + 4) && q_put(&j->in, buf, (size_t)n);
	free(buf);
	return ok;
}

static void
ws_ask(Job *j)			/* queues the request for the upgrade */
{
	static const char b64[] =
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	byte	r[18];
	char	key[25], req[800], port[8];
	int	i, n;

	memset(r, 0, sizeof(r));
	cogs_random(r, 16);
	for(i = 0; i < 6; i++) {
		n = (r[3 * i] << 16) | (r[3 * i + 1] << 8) | r[3 * i + 2];
		key[4 * i] = b64[n >> 18];
		key[4 * i + 1] = b64[(n >> 12) & 63];
		key[4 * i + 2] = b64[(n >> 6) & 63];
		key[4 * i + 3] = b64[n & 63];
	}
	key[22] = key[23] = '=';
	key[24] = 0;
	port[0] = 0;
	if(j->port != ((j->flags & CON_TLS) ? 443 : 80)) {
		snprintf(port, sizeof(port), ":%d", j->port);
	}
	n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s%s\r\n"
		"Upgrade: websocket\r\nConnection: Upgrade\r\n"
		"Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n"
		"User-Agent: EmuBuddy/" GSPLUS_VERSION_STR "\r\n"
		"\r\n", j->path, j->host, port, key);
	LOCK();
	q_put(&j->in, req, (size_t)n);
	UNLOCK();
}

/* Takes received bytes apart. Returns -1 to go on, else the reason to close */
static int
ws_receive(Job *j, const byte *p, size_t n)
{
	size_t	k;
	int	need, ok = 1, c;

	while(n && !j->ws_up) {
		q_put(&j->head, p, 1);
		p++;
		n--;
		k = q_count(&j->head);
		if(k >= 4 && !memcmp(j->head.buf + k - 4, "\r\n\r\n", 4)) {
			if(k < 13 || memcmp(j->head.buf, "HTTP/1.1 101", 12)) {
				return E_WS_UPGRADE;
			}
			j->ws_up = 1;
			LOCK();
			j->connected = 1;
			UNLOCK();
		} else if(k > 16384) {
			return E_WS_UPGRADE;
		}
	}
	while(n) {
		need = 2;
		if(j->ws_hn >= 2) {
			c = j->ws_hdr[1] & 0x7f;
			need += (c == 126) ? 2 : (c == 127) ? 8 : 0;
			need += (j->ws_hdr[1] & 0x80) ? 4 : 0;
		}
		if(j->ws_hn < need) {
			j->ws_hdr[j->ws_hn++] = *p++;
			n--;
			if(j->ws_hn < 2) {
				continue;
			}
			c = j->ws_hdr[1] & 0x7f;
			need = 2 + ((c == 126) ? 2 : (c == 127) ? 8 : 0) +
					((j->ws_hdr[1] & 0x80) ? 4 : 0);
			if(j->ws_hn < need) {
				continue;
			}
			/* A server must not mask, and uses no extensions here */
			if((j->ws_hdr[0] & 0x70) || (j->ws_hdr[1] & 0x80)) {
				return E_BAD_FRAME;
			}
			j->ws_op = j->ws_hdr[0] & 15;
			j->ws_left = (unsigned long long)c;
			if(c >= 126) {
				j->ws_left = 0;
				for(c = 2; c < need; c++) {
					j->ws_left = (j->ws_left << 8) |
								j->ws_hdr[c];
				}
			}
			j->ws_ctl_n = 0;
			if((j->ws_op & 8) && j->ws_left > 125) {
				return E_BAD_FRAME;
			}
		}
		k = (j->ws_left < n) ? (size_t)j->ws_left : n;
		if(j->ws_op & 8) {
			memcpy(j->ws_ctl + j->ws_ctl_n, p, k);
			j->ws_ctl_n += (int)k;
		} else {
			LOCK();
			ok = q_put(&j->out, p, k);
			UNLOCK();
		}
		p += k;
		n -= k;
		j->ws_left -= k;
		if(!ok) {
			return E_INTERNAL;
		}
		if(j->ws_left) {
			continue;
		}
		j->ws_hn = 0;			/* the frame is complete */
		if(j->ws_op == 8 || j->ws_op == 9) {
			LOCK();
			ws_put(j, (j->ws_op == 8) ? 8 : 10, j->ws_ctl,
								j->ws_ctl_n);
			UNLOCK();
			if(j->ws_op == 8) {
				return 0;
			}
		}
	}
	return -1;
}

/* What waits on a socket, without taking it: 1 bytes, 0 the other side's
 * orderly close, -1 nothing, -2 the connection was reset */
static int
peek(curl_socket_t fd)
{
	char	c;
	int	n = (int)recv(fd, &c, 1, MSG_PEEK);

	if(n >= 0) {
		return n;
	}
#ifdef _WIN32
	return (WSAGetLastError() == WSAEWOULDBLOCK) ? -1 : -2;
#else
	return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ?
								-1 : -2;
#endif
}

/* Linux: a reset whose error was already reported looks like an orderly close
 * to recv(). poll() still tells them apart: only after a reset are both
 * directions shut. Elsewhere the error stays or POLLHUP means something else. */
static int
was_reset(curl_socket_t fd)
{
#ifdef __linux__
	struct pollfd	pfd;

	memset(&pfd, 0, sizeof(pfd));
	pfd.fd = fd;
	pfd.events = POLLIN;
	return poll(&pfd, 1, 0) > 0 && (pfd.revents & (POLLHUP | POLLERR));
#else
	(void)fd;
	return 0;
#endif
}

/* Moves bytes both ways until one side closes; returns the reason */
static int
socket_loop(Job *j, CURL *c, curl_socket_t fd)
{
	struct pollfd	pfd;
	byte	rbuf[16384], sbuf[4096];
	size_t	want = 0, sent, got, room;
	CURLcode rc;
	long long begin = now_ms(), close_ms = 0;
	int	reason = -1, moved, cancel, closing, up;
	int	waiting = -1;

	for(;;) {
		moved = 0;
		LOCK();
		cancel = j->cancel;
		closing = j->closing;
		up = j->connected;
		if(!want) {
			want = q_get(&j->in, sbuf, sizeof(sbuf));
		}
		room = j->hold > q_count(&j->out) ?
					j->hold - q_count(&j->out) : 0;
		UNLOCK();
		if(cancel) {
			return 0;
		}
		if(!up && now_ms() - begin > CONNECT_MS) {
			return E_CONN_TIMEOUT;	/* no answer to the upgrade */
		}
		if((closing || reason >= 0) && !close_ms) {
			close_ms = now_ms();
		}
		if(close_ms && (!want || now_ms() - close_ms > FLUSH_MS)) {
			return (reason > 0) ? reason : 0;
		}
		if(want) {
			sent = 0;
			rc = g_curl->easy_send(c, sbuf, want, &sent);
			if(rc == CURLE_OK && sent) {
				memmove(sbuf, sbuf + sent, want - sent);
				want -= sent;
				moved = 1;
			} else if(rc != CURLE_OK && rc != CURLE_AGAIN) {
				/* what the server sent before may still
				 * be there to read */
				want = 0;
				if(close_ms) {
					return (reason > 0) ? reason : 0;
				}
			}
		}
		if(room && !close_ms) {
			got = 0;
			if(waiting != -2) {
				waiting = peek(fd);
			}
			rc = g_curl->easy_recv(c, rbuf, (room < sizeof(rbuf)) ?
						room : sizeof(rbuf), &got);
			if(rc == CURLE_OK && got) {
				moved = 1;
				if(j->flags & CON_WS) {
					reason = ws_receive(j, rbuf, got);
				} else {
					LOCK();
					if(!q_put(&j->out, rbuf, got)) {
						reason = E_INTERNAL;
					}
					UNLOCK();
				}
			} else if(rc != CURLE_AGAIN) {
				if(j->flags & CON_WS && !j->ws_up) {
					return E_WS_UPGRADE;
				}
				/* Many servers close a TLS connection without
				 * TLS's own goodbye. Some builds of libcurl
				 * take that for an error; here it is a close
				 * like any other, and only a reset is not. */
				if(waiting == -2) {
					/* Linux reports a reset only once: peek()
					 * took it, and libcurl saw a plain end */
					return E_CONN_REFUSED;
				}
				if(rc && (j->flags & CON_TLS) && (waiting == 0 ||
					(waiting == -1 && !was_reset(fd) &&
					peek(fd) == 0))) {
					rc = CURLE_OK;
				}
				return rc ? E_CONN_REFUSED : 0;
			}
		}
		if(!moved) {
			/* libcurl has nothing more. The wait is short: the
			 * Apple may queue something at any time. */
			memset(&pfd, 0, sizeof(pfd));
			pfd.fd = fd;
			pfd.events = (short)(((room && !close_ms) ? POLLIN :
						0) | (want ? POLLOUT : 0));
			if(!pfd.events || poll(&pfd, 1, 5) < 0) {
				SLEEP_MS(5);
			}
		}
	}
}

static void
run_socket(Job *j)
{
	CURL	*c = j->curl = g_curl->easy_init();
	CURLcode rc = CURLE_FAILED_INIT;
	curl_socket_t	fd = CURL_SOCKET_BAD;
	int	error;

	if(c && common_options(j, c)) {
		g_curl->easy_setopt(c, CURLOPT_CONNECT_ONLY, 1L);
		g_curl->easy_setopt(c, CURLOPT_PROXY, "");
		g_curl->easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
		g_curl->easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
		g_curl->easy_setopt(c, CURLOPT_XFERINFODATA, j);
		if(j->flags & CON_NOVERIFY) {
			g_curl->easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
			g_curl->easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
		}
		j->last_ms = now_ms();
		rc = g_curl->easy_perform(c);
		if(rc == CURLE_OK) {
			rc = g_curl->easy_getinfo(c, CURLINFO_ACTIVESOCKET, &fd);
		}
	}
	error = error_code(c, rc);
	if(!error && fd == CURL_SOCKET_BAD) {
		error = E_INTERNAL;
	}
	if(!error) {
		if(j->flags & CON_TLS) {
			keep_tls_info(j, !(j->flags & CON_NOVERIFY));
		}
		if(j->flags & CON_WS) {
			ws_ask(j);
		} else {
			LOCK();
			j->connected = 1;
			UNLOCK();
		}
		error = socket_loop(j, c, fd);
	}
	if(c) {
		g_curl->easy_cleanup(c);
		j->curl = 0;
	}
	LOCK();
	j->error = error;
	UNLOCK();
}

/* ---- RESOLVE and TCP_PING ---- */

static void
run_resolve(Job *j)
{
	struct addrinfo	hints, *list = 0, *a;
	byte	reply[2 + 4 * 4];
	int	n = 0;

	memset(&hints, 0, sizeof(hints));
	memset(reply, 0, sizeof(reply));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if(getaddrinfo(j->host, 0, &hints, &list) == 0) {
		for(a = list; a && n < 4; a = a->ai_next) {
			if(a->ai_family == AF_INET) {
				memcpy(reply + 2 + 4 * n++,
					&((struct sockaddr_in *)
						(void *)a->ai_addr)->sin_addr, 4);
			}
		}
		freeaddrinfo(list);
	}
	reply[0] = n ? 0 : E_DNS_FAIL;
	reply[1] = (byte)n;
	LOCK();
	memcpy(j->reply, reply, sizeof(reply));
	j->reply_len = 2 + 4 * n;
	UNLOCK();
}

static void
run_tcp_ping(Job *j)
{
	CURL	*c = j->curl = g_curl->easy_init();
	CURLcode rc = CURLE_FAILED_INIT;
	double	name = 0, connect = 0;
	unsigned a[4] = { 0, 0, 0, 0 };
	char	*ip = 0;
	int	ms = 0, i, error;

	if(c && common_options(j, c)) {
		g_curl->easy_setopt(c, CURLOPT_CONNECT_ONLY, 1L);
		g_curl->easy_setopt(c, CURLOPT_PROXY, "");
		g_curl->easy_setopt(c, CURLOPT_IPRESOLVE,
						(long)CURL_IPRESOLVE_V4);
		g_curl->easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, PING_MS);
		rc = g_curl->easy_perform(c);
		g_curl->easy_getinfo(c, CURLINFO_NAMELOOKUP_TIME, &name);
		g_curl->easy_getinfo(c, CURLINFO_CONNECT_TIME, &connect);
		g_curl->easy_getinfo(c, CURLINFO_PRIMARY_IP, &ip);
		if(ip && sscanf(ip, "%u.%u.%u.%u", &a[0], &a[1], &a[2],
								&a[3]) != 4) {
			a[0] = a[1] = a[2] = a[3] = 0;
		}
		ms = (int)((connect - name) * 1000 + 0.5);
	}
	error = error_code(c, rc);
	LOCK();
	j->reply[0] = (byte)error;
	if(!error) {
		j->reply[1] = (byte)ms;
		j->reply[2] = (byte)(ms >> 8);
	}
	for(i = 0; i < 4; i++) {
		j->reply[3 + i] = (byte)a[i];
	}
	j->reply_len = 7;
	UNLOCK();
}

#ifdef _WIN32
static unsigned __stdcall
#else
static void *
#endif
job_thread(void *arg)
{
	Job	*j = arg;
	int	refs;

#ifndef _WIN32
	sigset_t	set;

	/* writing to a closed connection must not end EmuBuddy */
	sigemptyset(&set);
	sigaddset(&set, SIGPIPE);
	pthread_sigmask(SIG_BLOCK, &set, 0);
#endif
	switch(j->op) {
	case 0x0b:	run_resolve(j);		break;
	case 0x0c:	run_tcp_ping(j);	break;
	case 0x10:	run_socket(j);		break;
	case 0x70:			/* tcp:// has a port, http:// not */
		if(j->port) {
			run_socket(j);
		} else {
			run_stream(j);
		}
		break;
	case 0x51:
	case 0x57:	run_range(j);		break;
	default:	run_http(j);		break;
	}
	LOCK();
	j->done = 1;
	refs = --j->refs;
	UNLOCK();
	if(refs == 0) {
		job_free(j);
	}
	LOCK();
	g_threads--;
	UNLOCK();
	return 0;
}

/* ---- in the emulator's thread ---- */

static int
job_start(Job **ptr, Job *j)
{
	int	ok;

	j->refs = 2;
	if(!j->silence_ms) {
		j->silence_ms = SILENCE_MS;
	}
	LOCK();
	g_threads++;
	UNLOCK();
#ifdef _WIN32
	{
		uintptr_t	t = _beginthreadex(0, 0, job_thread, j, 0, 0);

		ok = (t != 0);
		if(ok) {
			CloseHandle((HANDLE)t);
		}
	}
#else
	{
		pthread_attr_t	attr;
		pthread_t	t;

		pthread_attr_init(&attr);
		pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
		ok = pthread_create(&t, &attr, job_thread, j) == 0;
		pthread_attr_destroy(&attr);
	}
#endif
	if(!ok) {
		LOCK();
		g_threads--;
		UNLOCK();
		job_free(j);
		return E_INTERNAL;
	}
	*ptr = j;
	g_jobs++;
	return 0;
}

/* The program ends: the threads must be out of libcurl before the libraries
 * are taken down. A lookup that hangs in the system is not waited for. */
static void
at_exit(void)
{
	int	i, n = 1;

	cogs_net_reset();
	for(i = 0; i < COGS_UNITS; i++) {
		cogs_net_range_drop(i);
	}
	for(i = 0; i < 150 && n; i++) {
		LOCK();
		n = g_threads;
		UNLOCK();
		if(n) {
			SLEEP_MS(10);
		}
	}
}

int
cogs_net_start(void)
{
	if(!g_curl) {
		g_curl = host_curl();
		if(g_curl) {
			atexit(at_exit);
		}
	}
	return g_curl != 0;
}

void
cogs_net_reset(void)
{
	Sock	*s;

	for(s = g_sock; s < g_sock + COGS_SOCKETS; s++) {
		job_drop(&s->job, 1);
		if(s->parked) {
			g_curl->easy_cleanup(s->parked);
		}
		free(s->doc);
		memset(s, 0, sizeof(*s));
	}
	job_drop(&g_tool, 1);
	job_drop(&g_stream.job, 1);
	g_stream.reply = 0;
	g_doc_sock = -1;
}

int
cogs_net_active(void)
{
	int	i, n = 0;

	for(i = 0; i < COGS_SOCKETS; i++) {
		n += g_sock[i].job != 0;
	}
	return n;
}

/* A host name that is safe to put into an address */
static int
host_ok(const byte *p, int n)
{
	int	i;

	for(i = 0; i < n; i++) {
		if(!((p[i] >= '0' && p[i] <= '9') || p[i] == '.' ||
				p[i] == '-' || p[i] == '_' ||
				(lower(p[i]) >= 'a' && lower(p[i]) <= 'z'))) {
			return 0;
		}
	}
	return n > 0 && n < 256;
}

int
cogs_net_connect(int sock, int flags, int port, const byte *host, int n)
{
	Sock	*s = &g_sock[sock];
	Job	*j;
	int	i, tls = 0, hn = n;

	if(!g_curl) {
		return E_NOT_JOINED;
	}
	if(s->job) {
		return E_SOCKET_STATE;
	}
	for(i = 0; i < COGS_SOCKETS; i++) {
		tls += g_sock[i].job && g_sock[i].job->op == 0x10 &&
					(g_sock[i].job->flags & CON_TLS);
	}
	if((flags & CON_TLS) && tls >= 2) {
		return E_NO_FREE_SOCK;
	}
	if(flags & CON_WS) {			/* host/path */
		for(hn = 0; hn < n && host[hn] != '/'; hn++) {
		}
		for(i = hn; i < n; i++) {
			if(host[i] <= ' ' || host[i] > '~') {
				return E_BAD_FRAME;
			}
		}
	}
	if(!host_ok(host, hn) || port == 0) {
		return E_BAD_FRAME;
	}
	j = calloc(1, sizeof(*j));
	if(!j) {
		return E_INTERNAL;
	}
	j->op = 0x10;
	j->hold = HELD_MAX;
	j->sock = sock;
	j->flags = flags;
	j->port = port;
	memcpy(j->host, host, (size_t)hn);
	memcpy(j->path, host + hn, (size_t)(n - hn));
	if(hn == n) {
		strcpy(j->path, "/");
	}
	snprintf(j->url, sizeof(j->url), "%s://%s:%d/",
			(flags & CON_TLS) ? "https" : "http", j->host, port);
	s->announced = 0;
	s->acks = 0;
	return job_start(&s->job, j);
}

int
cogs_net_send(int sock, const byte *p, int n)
{
	Sock	*s = &g_sock[sock];
	Job	*j = s->job;
	int	ok;

	if(!j || j->op != 0x10 || !s->announced) {
		return E_SOCKET_STATE;
	}
	LOCK();
	ok = q_count(&j->in) + (size_t)n <= SEND_MAX;
	if(ok && !j->done) {		/* the server may just have closed */
		ok = (j->flags & CON_WS) ? ws_put(j, 2, p, n) :
						q_put(&j->in, p, (size_t)n);
	}
	UNLOCK();
	if(!ok) {
		return E_BUF_OVERRUN;
	}
	s->acks++;
	return 0;
}

int
cogs_net_close(int sock)
{
	Job	*j = g_sock[sock].job;

	if(!j) {
		return E_SOCKET_STATE;
	}
	if((j->flags & CON_WS) && j->op == 0x10 && g_sock[sock].announced) {
		LOCK();
		ws_put(j, 8, (const byte *)"\x03\xe8", 2);
		UNLOCK();
	}
	/* What the Apple sent before still goes out */
	job_drop(&g_sock[sock].job, j->op != 0x10 || !g_sock[sock].announced);
	return 0;
}

static char *
copy_text(const byte *p, int n)
{
	char	*s = malloc((size_t)n + 1);

	if(s) {
		if(n) {
			memcpy(s, p, (size_t)n);
		}
		s[n] = 0;
	}
	return s;
}

int
cogs_net_http(const Cogs_http *h)
{
	Sock	*s = &g_sock[h->sock];
	Job	*j;
	int	i;

	if(!g_curl) {
		return E_NOT_JOINED;
	}
	if(s->job) {
		return E_SOCKET_STATE;
	}
	for(i = 0; i < h->method_len; i++) {
		if(lower(h->method[i]) < 'a' || lower(h->method[i]) > 'z') {
			return E_BAD_FRAME;
		}
	}
	for(i = 0; i < h->url_len; i++) {
		if(h->url[i] <= ' ' || h->url[i] == 0x7f) {
			return E_BAD_FRAME;
		}
	}
	for(i = 0; i < h->hdrs_len; i++) {
		if(h->hdrs[i] == 0) {
			return E_BAD_FRAME;
		}
	}
	j = calloc(1, sizeof(*j));
	if(!j) {
		return E_INTERNAL;
	}
	j->op = 0x20;
	j->sock = h->sock;
	j->flags = h->flags;
	memcpy(j->method, h->method, (size_t)h->method_len);
	memcpy(j->url, h->url, (size_t)h->url_len);
	for(i = 0; j->url[i] && j->url[i] != ':'; i++) {
		j->url[i] = (char)lower(j->url[i]);
	}
	if(strncmp(j->url, "http://", 7) && strncmp(j->url, "https://", 8)) {
		job_free(j);
		return E_UNSUPPORTED;
	}
	j->hdrs = copy_text(h->hdrs, h->hdrs_len);
	j->body = (byte *)copy_text(h->body, h->body_len);
	j->body_len = h->body_len;
	if(!j->hdrs || !j->body) {
		job_free(j);
		return E_INTERNAL;
	}
	if(h->flags & HTTP_RETAIN) {
		if(g_doc_sock == h->sock) {
			g_doc_sock = -1;
		}
		free(s->doc);
		s->doc = 0;
	}
	j->curl = s->parked;
	s->parked = 0;
	return job_start(&s->job, j);
}

int
cogs_net_tool(int op, int port, const byte *host, int n)
{
	Job	*j;

	if(!g_curl) {
		return E_NOT_JOINED;
	}
	if(g_tool) {
		return E_BUSY;
	}
	if(!host_ok(host, n)) {
		return E_DNS_FAIL;
	}
	j = calloc(1, sizeof(*j));
	if(!j) {
		return E_INTERNAL;
	}
	j->op = op;
	memcpy(j->host, host, (size_t)n);
	snprintf(j->url, sizeof(j->url), "http://%s:%d/", j->host, port);
	return job_start(&g_tool, j);
}

/* The next event of one socket, see cogs_net_event() */
static int
sock_event(int sock, byte *buf, int *len)
{
	Sock	*s = &g_sock[sock];
	Job	*j = s->job;
	int	op = -1, finished = 0;

	if(!j) {
		return -1;
	}
	buf[0] = (byte)sock;
	buf[1] = 0;
	*len = 2;
	LOCK();
	if(j->op == 0x10 && !s->announced) {
		if(j->connected || j->done) {
			op = 0x90;
			s->announced = 1;
			if(!j->connected) {
				buf[1] = (byte)(j->error ? j->error : E_INTERNAL);
				finished = 1;
			}
		}
	} else if(j->op == 0x10 && s->acks && (j->done ||
					q_count(&j->in) < SEND_FULL)) {
		op = 0x9a;
		s->acks--;
	} else if((j->op == 0x10 || j->deliver) && q_count(&j->out) &&
						!(j->op == 0x20 &&
						(j->flags & HTTP_RETAIN))) {
		op = 0x91;
		*len = 1 + (int)q_get(&j->out, buf + 1, COGS_DATA_MAX);
		WAKE();
	} else if(j->done) {
		finished = 1;
		if(j->op == 0x10) {
			op = 0x92;
			buf[1] = (byte)j->error;
		} else if(j->error) {
			op = 0x93;
			buf[1] = (byte)j->error;
		} else {
			op = 0x95;
			buf[1] = (byte)j->status;
			buf[2] = (byte)(j->status >> 8);
			buf[3] = (byte)j->total;
			buf[4] = (byte)(j->total >> 8);
			buf[5] = (byte)(j->total >> 16);
			buf[6] = (byte)(j->total >> 24);
			*len = 7;
			if(j->flags & HTTP_RETAIN) {
				s->doc_len = (int)q_count(&j->out);
				s->doc = malloc((size_t)s->doc_len + 1);
				if(s->doc) {
					q_get(&j->out, s->doc,
							(size_t)s->doc_len);
					g_doc_sock = sock;
					g_doc_pos = 0;
				}
			}
			s->parked = j->curl;	/* 0 without KEEPALIVE */
			j->curl = 0;
		}
	}
	UNLOCK();
	if(finished) {
		job_drop(&s->job, 1);
	}
	return op;
}

/* Starts the stream's job, from this place of the file on */
static int
stream_start(word32 offset, int reply)
{
	const char *url = (const char *)g_stream.url;
	const char *colon;
	int	tcp = !strncmp(url, "tcp://", 6), port = 0, code;
	Job	*j = calloc(1, sizeof(*j));

	if(!j) {
		return E_INTERNAL;
	}
	j->op = 0x70;
	j->hold = COGS_RING;
	if(tcp) {
		url += 6;
		colon = strchr(url, ':');
		port = colon ? atoi(colon + 1) : 0;
		if(port < 1 || port > 65535 ||
				!host_ok((const byte *)url, (int)(colon - url))) {
			job_free(j);
			return E_BAD_FRAME;
		}
		j->port = port;
		snprintf(j->url, sizeof(j->url), "http://%.*s:%d/",
						(int)(colon - url), url, port);
	} else {
		strcpy(j->url, url);
		j->offset = offset;
		if(g_stream.wire & WIRE_DOWNMIX) {
			/* twice as far in the file, and where a block begins */
			j->offset = offset * 2LL / (2 * PLANE) * (2 * PLANE);
			j->mix = malloc(PLANE);
			if(!j->mix) {
				job_free(j);
				return E_INTERNAL;
			}
		}
	}
	code = job_start(&g_stream.job, j);
	g_stream.reply = code ? 0 : reply;
	return code;
}

int
cogs_net_stream_open(const byte *url, int n, word32 offset, int wire)
{
	int	i, failed;

	if(!g_curl) {
		return E_NOT_JOINED;
	}
	if(g_stream.job) {
		LOCK();			/* a seek that failed left this one */
		failed = g_stream.job->done && g_stream.job->error;
		UNLOCK();
		if(!failed || g_stream.reply) {
			return E_BUSY;
		}
		job_drop(&g_stream.job, 1);
	}
	for(i = 0; i < n; i++) {
		if(url[i] <= ' ' || url[i] == 0x7f) {
			return E_BAD_FRAME;
		}
	}
	memset(&g_stream, 0, sizeof(g_stream));
	memcpy(g_stream.url, url, (size_t)n);
	for(i = 0; g_stream.url[i] && g_stream.url[i] != ':'; i++) {
		g_stream.url[i] = (byte)lower(g_stream.url[i]);
	}
	if(strncmp((char *)g_stream.url, "http://", 7) &&
			strncmp((char *)g_stream.url, "https://", 8) &&
			strncmp((char *)g_stream.url, "tcp://", 6)) {
		return E_UNSUPPORTED;
	}
	g_stream.wire = wire;
	if(offset && !strncmp((char *)g_stream.url, "tcp://", 6)) {
		return E_UNSUPPORTED;
	}
	return stream_start(offset, 0xf0);
}

int
cogs_net_stream_seek(int handle, word32 offset)
{
	if(handle != 0 || !g_stream.job) {
		return E_STREAM_NONE;
	}
	if(!strncmp((char *)g_stream.url, "tcp://", 6)) {
		return E_UNSUPPORTED;
	}
	if(g_stream.reply) {
		return E_BUSY;
	}
	job_drop(&g_stream.job, 1);
	return stream_start(offset, 0xf4);
}

/* STREAM_OPEN or STREAM_SEEK has come to an end: handle, result */
static int
stream_event(byte *buf, int *len)
{
	Job	*j = g_stream.job;
	int	op = g_stream.reply, up, done, error;

	LOCK();
	up = j->deliver || j->connected;
	done = j->done;
	error = j->error;
	UNLOCK();
	if(!up && !done) {
		return -1;
	}
	g_stream.reply = 0;
	buf[0] = 0;
	buf[1] = (byte)(up ? 0 : error ? error : E_INTERNAL);
	*len = 2;
	if(!up && op == 0xf0) {
		job_drop(&g_stream.job, 1);
	}
	return op;
}

static int
ring_level(size_t n)
{
	return (n >= COGS_RING) ? 255 : (int)(n * 255 / COGS_RING);
}

int
cogs_net_stream_read(int handle, byte *buf, int max, int *len, int *flags,
								int *level)
{
	Job	*j = g_stream.job;
	int	i, left, done;

	if(handle == 2 && g_doc_sock >= 0) {
		left = g_sock[g_doc_sock].doc_len - g_doc_pos;
		*len = (max < left) ? max : left;
		if(*len) {
			memcpy(buf, g_sock[g_doc_sock].doc + g_doc_pos,
								(size_t)*len);
		}
		g_doc_pos += *len;
		*flags = (*len == left) ? STREAM_END : STREAM_FLOWING;
		*level = (*len == left) ? 0 : 255;
		return 0;
	}
	if(handle != 0 || !j) {
		return E_STREAM_NONE;
	}
	LOCK();
	*len = (int)q_get(&j->out, buf, (size_t)max);
	left = (int)q_count(&j->out);
	done = j->done;
	WAKE();
	UNLOCK();
	/* A 0 would stop the IIgs's sound chip. A program that wants the
	 * bytes as they are says so. */
	for(i = 0; i < *len && !(g_stream.wire & WIRE_NOEQ); i++) {
		buf[i] = buf[i] ? buf[i] : 1;
	}
	g_stream.total += (word32)*len;
	*level = ring_level((size_t)left);
	*flags = !done ? STREAM_FLOWING | (left ? 0 : STREAM_STALLED) :
						left ? 0 : STREAM_END;
	return 0;
}

int
cogs_net_stream_stat(int handle, Cogs_stream *st)
{
	Job	*j = g_stream.job;

	memset(st, 0, sizeof(*st));
	if(handle == 2 && g_doc_sock >= 0) {
		st->total = (word32)g_doc_pos;
		st->buffered = (word32)(g_sock[g_doc_sock].doc_len - g_doc_pos);
		st->level = st->buffered ? 255 : 0;
		st->state = st->buffered ? 2 : 3;
		return 0;
	}
	if(handle != 0 || !j) {
		return E_STREAM_NONE;
	}
	LOCK();
	st->buffered = (word32)q_count(&j->out);
	st->state = g_stream.reply ? 1 : !j->done ? 2 : j->error ? 4 : 3;
	UNLOCK();
	st->level = ring_level(st->buffered);
	st->total = g_stream.total;
	return 0;
}

int
cogs_net_stream_close(int handle)
{
	if(handle == 2 && g_doc_sock >= 0) {
		g_doc_sock = -1;	/* JSON_GET still has the document */
		return 0;
	}
	if(handle != 0 || !g_stream.job) {
		return E_STREAM_NONE;
	}
	job_drop(&g_stream.job, 1);
	g_stream.reply = 0;
	return 0;
}

int
cogs_net_streaming(void)
{
	return g_stream.job != 0;
}

int
cogs_net_event(byte *buf, int *len)
{
	int	i, op = -1;

	if(!g_jobs) {
		return -1;		/* the usual case, without the lock */
	}
	if(g_tool) {
		LOCK();
		if(g_tool->done) {
			op = g_tool->op | 0x80;
			*len = g_tool->reply_len;
			memcpy(buf, g_tool->reply, (size_t)*len);
		}
		UNLOCK();
		if(op >= 0) {
			job_drop(&g_tool, 1);
			return op;
		}
	}
	if(g_stream.reply && (op = stream_event(buf, len)) >= 0) {
		return op;
	}
	for(i = 0; i < COGS_SOCKETS && op < 0; i++) {
		op = sock_event(g_next, buf, len);
		g_next = (g_next + 1) % COGS_SOCKETS;
	}
	return op;
}

const byte *
cogs_net_retained(int sock, int *len)
{
	*len = g_sock[sock].doc_len;
	return g_sock[sock].doc;
}

int
cogs_net_tls_info(byte *buf)
{
	const char *text[3];
	Tls	t;
	int	i, n = 2, k;

	LOCK();
	t = g_tls;
	UNLOCK();
	buf[0] = (byte)t.seen;
	buf[1] = (byte)t.verified;
	text[0] = t.version;
	text[1] = t.cipher;
	text[2] = t.name;
	for(i = 0; i < 3; i++) {
		k = (int)strlen(text[i]);
		buf[n++] = (byte)k;
		memcpy(buf + n, text[i], (size_t)k);
		n += k;
	}
	return n;
}

int
cogs_net_range(int unit, const char *url, long long offset, int len,
						const byte *write, int probe)
{
	Job	*j;

	if(!g_curl) {
		return E_NOT_JOINED;
	}
	if(g_range[unit].job) {
		return E_BUSY;
	}
	j = calloc(1, sizeof(*j));
	if(!j) {
		return E_INTERNAL;
	}
	j->op = write ? 0x57 : 0x51;
	j->offset = offset;
	j->want = len;
	j->probe = probe;
	j->silence_ms = VOL_SILENCE_MS;
	snprintf(j->url, sizeof(j->url), "%s", url);
	if(write) {
		j->body = (byte *)copy_text(write, len);
		if(!j->body) {
			job_free(j);
			return E_INTERNAL;
		}
	}
	j->curl = g_range[unit].parked;
	g_range[unit].parked = 0;
	return job_start(&g_range[unit].job, j);
}

int
cogs_net_range_done(int unit, Cogs_range *r)
{
	Job	*j = g_range[unit].job;
	int	done;

	if(!j) {
		return 0;
	}
	LOCK();
	done = j->done;
	if(done) {
		r->error = j->error;
		r->status = j->status;
		r->start = j->start;
		r->total = j->size;
		r->writable = j->writable;
		r->data = j->out.buf;		/* rd is 0: nobody took any */
		r->len = (int)q_count(&j->out);
		memcpy(r->url, j->url, sizeof(r->url));
		memset(&j->out, 0, sizeof(j->out));
		g_range[unit].parked = j->curl;
		j->curl = 0;
	}
	UNLOCK();
	if(done) {
		job_drop(&g_range[unit].job, 1);
	}
	return done;
}

void
cogs_net_range_drop(int unit)
{
	Job	*j = g_range[unit].job;

	job_drop(&g_range[unit].job, j && j->op == 0x51);
	if(g_range[unit].parked) {
		g_curl->easy_cleanup(g_range[unit].parked);
		g_range[unit].parked = 0;
	}
}

#else	/* built without libcurl: there is no network */

int
cogs_net_start(void)
{
	return 0;
}

void
cogs_net_reset(void)
{
}

int
cogs_net_active(void)
{
	return 0;
}

int
cogs_net_connect(int sock, int flags, int port, const byte *host, int n)
{
	(void)sock; (void)flags; (void)port; (void)host; (void)n;
	return E_NOT_JOINED;
}

int
cogs_net_send(int sock, const byte *p, int n)
{
	(void)sock; (void)p; (void)n;
	return E_SOCKET_STATE;
}

int
cogs_net_close(int sock)
{
	(void)sock;
	return E_SOCKET_STATE;
}

int
cogs_net_http(const Cogs_http *h)
{
	(void)h;
	return E_NOT_JOINED;
}

int
cogs_net_tool(int op, int port, const byte *host, int n)
{
	(void)op; (void)port; (void)host; (void)n;
	return E_NOT_JOINED;
}

int
cogs_net_event(byte *buf, int *len)
{
	(void)buf; (void)len;
	return -1;
}

const byte *
cogs_net_retained(int sock, int *len)
{
	(void)sock;
	*len = 0;
	return 0;
}

int
cogs_net_tls_info(byte *buf)
{
	memset(buf, 0, 5);
	return 5;
}

int
cogs_net_stream_open(const byte *url, int n, unsigned offset, int wire)
{
	(void)url; (void)n; (void)offset; (void)wire;
	return E_NOT_JOINED;
}

int
cogs_net_stream_seek(int handle, unsigned offset)
{
	(void)handle; (void)offset;
	return E_STREAM_NONE;
}

int
cogs_net_stream_read(int handle, byte *buf, int max, int *len, int *flags,
								int *level)
{
	(void)handle; (void)buf; (void)max; (void)len; (void)flags;
	(void)level;
	return E_STREAM_NONE;
}

int
cogs_net_stream_stat(int handle, Cogs_stream *st)
{
	(void)handle;
	memset(st, 0, sizeof(*st));
	return E_STREAM_NONE;
}

int
cogs_net_stream_close(int handle)
{
	(void)handle;
	return E_STREAM_NONE;
}

int
cogs_net_streaming(void)
{
	return 0;
}

int
cogs_net_range(int unit, const char *url, long long offset, int len,
						const byte *write, int probe)
{
	(void)unit; (void)url; (void)offset; (void)len; (void)write;
	(void)probe;
	return E_NOT_JOINED;
}

int
cogs_net_range_done(int unit, Cogs_range *r)
{
	(void)unit; (void)r;
	return 0;
}

void
cogs_net_range_drop(int unit)
{
	(void)unit;
}

#endif
