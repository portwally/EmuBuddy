/* The network of the CoGS card (cogs_net.c) and its JSON lookup (cogs_json.c).
 *
 * All functions are for the emulator's thread. None of them waits for the
 * network: that work is done in threads of its own, and what came of it is
 * picked up with cogs_net_event(). */
#ifndef EMUBUDDY_COGS_NET_H
#define EMUBUDDY_COGS_NET_H

/* Error codes of the card, appendix A of its Technical Reference */
#define E_NOT_JOINED	1
#define E_DNS_FAIL	2
#define E_CONN_TIMEOUT	3
#define E_CONN_REFUSED	4
#define E_TLS_HANDSHAKE	5
#define E_CERT_VERIFY	6
#define E_NO_FREE_SOCK	7
#define E_SOCKET_STATE	8
#define E_BUF_OVERRUN	9
#define E_BAD_FRAME	10
#define E_UNSUPPORTED	11
#define E_INTERNAL	12
#define E_NO_RETAINED	13
#define E_JSON_NOPATH	14
#define E_BUSY		15
#define E_VOL_NOMOUNT	16
#define E_VOL_RANGE	17
#define E_STREAM_NONE	18
#define E_WIN_SHORT	19
#define E_VOL_DUP	20
#define E_WS_UPGRADE	23

#define COGS_SOCKETS	4
#define COGS_DATA_MAX	1024	/* bytes in one DATA event */
#define COGS_EVENT_MAX	(1 + COGS_DATA_MAX)

/* Looks for libcurl; 1 = there is a network. Call it before the others. */
int	cogs_net_start(void);
/* Ends everything under way and forgets the retained documents. */
void	cogs_net_reset(void);

/* These return 0 or an error code. Then an event ends or answers them. */
int	cogs_net_connect(int sock, int flags, int port, const unsigned char *host,
								int n);
int	cogs_net_send(int sock, const unsigned char *p, int n);
int	cogs_net_close(int sock);
typedef struct Cogs_http {
	int	sock, flags;
	const unsigned char *method, *url, *hdrs, *body;
	int	method_len, url_len, hdrs_len, body_len;
} Cogs_http;
int	cogs_net_http(const Cogs_http *h);
/* op is $0B RESOLVE or $0C TCP_PING */
int	cogs_net_tool(int op, int port, const unsigned char *host, int n);

/* The next event or late reply for the Apple: its opcode, with the payload in
 * buf (COGS_EVENT_MAX bytes) and its length in *len. -1 = none now. An ERROR
 * event ($93) has only the socket and the code. */
int	cogs_net_event(unsigned char *buf, int *len);
const char *cogs_error_text(int code);

int	cogs_net_active(void);		/* how many sockets are in use */
/* The document that an HTTP command with RETAIN left for this socket, or 0 */
const unsigned char *cogs_net_retained(int sock, int *len);
/* Byte streams. Handle 0 is the one network stream; its STREAM_OPEN and
 * STREAM_SEEK are answered by an event of cogs_net_event() if these return 0.
 * Handle 2 reads the document that the last HTTP command with RETAIN left. */
#define COGS_RING	32768		/* what the card holds of a stream */
#define COGS_STREAM_MAX	4096		/* bytes in one STREAM_READ */
/* its wire byte */
#define WIRE_NOEQ	0x04
#define WIRE_DOWNMIX	0x08
/* STREAM_READ's flags */
#define STREAM_FLOWING	0x01
#define STREAM_END	0x02
#define STREAM_STALLED	0x04
typedef struct Cogs_stream {
	int	state;		/* 1 connecting, 2 flowing, 3 ended, 4 error */
	int	level;		/* how full the ring is, 0-255 */
	unsigned buffered, total;
} Cogs_stream;
int	cogs_net_stream_open(const unsigned char *url, int n, unsigned offset,
								int wire);
int	cogs_net_stream_seek(int handle, unsigned offset);
/* These return 0 or a code, E_STREAM_NONE without an open stream */
int	cogs_net_stream_read(int handle, unsigned char *buf, int max, int *len,
						int *flags, int *level);
int	cogs_net_stream_stat(int handle, Cogs_stream *st);
int	cogs_net_stream_close(int handle);
int	cogs_net_streaming(void);		/* handle 0 is in use */

/* The payload of the TLS_INFO reply (at most 200 bytes); returns its length */
int	cogs_net_tls_info(unsigned char *buf);

/* Part of a file on a web server, for the disks (cogs_vol.c). Each of the
 * COGS_UNITS disks has one request at a time and keeps its connection. */
#define COGS_UNITS	8
#define COGS_URL_MAX	4096	/* redirects can lead to very long ones */
typedef struct Cogs_range {
	int	error;		/* 0, or a code when there was no answer */
	int	status;		/* HTTP status */
	long long start;	/* where the data begins, and the size of the */
	long long total;	/*  whole file; -1 = the server did not say */
	int	writable;	/* X-CoGS-Writable: 0 or 1, -1 = not sent */
	unsigned char *data;	/* to be freed by the caller; may be 0 */
	int	len;
	char	url[COGS_URL_MAX];	/* after redirects */
} Cogs_range;
/* Asks for len bytes from offset on; write: stores data there. With probe a
 * server that sends the whole file is good enough. Returns 0 or a code. */
int	cogs_net_range(int unit, const char *url, long long offset, int len,
				const unsigned char *write, int probe);
/* 1 = that has ended and *r is filled in; 0 = not yet, or nothing asked */
int	cogs_net_range_done(int unit, Cogs_range *r);
/* Forgets the request and the connection. A write still reaches the server. */
void	cogs_net_range_drop(int unit);

/* from cogs.c: random bytes of the system */
void	cogs_random(unsigned char *p, int n);

/* Finds path (a.b[2].c) in a JSON text. 1 = found: *out is the value, to be
 * freed by the caller, *out_len its length. A string is decoded, everything
 * else is the text as it stands. */
int	cogs_json_find(const unsigned char *doc, int doc_len,
		const unsigned char *path, int path_len,
		unsigned char **out, int *out_len);

#endif
