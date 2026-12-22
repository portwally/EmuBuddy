/* libcurl for EmuBuddy: HTTP, HTTPS and TLS sockets for the CoGS card.
 *
 * macOS has libcurl built in and the program is linked with it. Windows gets a
 * small static one that uses the TLS of Windows. On Linux the system's own
 * libcurl is loaded when it is first needed: it knows where the system keeps
 * its certificates, and EmuBuddy still starts on a system without it.
 *
 * Call libcurl through this table only, never directly. Remember that
 * easy_setopt takes a long for every number.
 *
 * A raw socket (CURLOPT_CONNECT_ONLY) must have CURLOPT_SSL_ENABLE_ALPN 0 and
 * HTTP version 1.1. Otherwise libcurl may agree on HTTP/2 with the server, and
 * easy_recv then crashes in macOS's libcurl 8.7.1. */
#ifndef EMUBUDDY_HOSTCURL_H
#define EMUBUDDY_HOSTCURL_H

#ifdef EMUBUDDY_HAVE_CURL
# include <curl/curl.h>

typedef struct Host_curl {
	CURL	*(*easy_init)(void);
	CURLcode (*easy_setopt)(CURL *h, CURLoption option, ...);
	CURLcode (*easy_getinfo)(CURL *h, CURLINFO info, ...);
	CURLcode (*easy_perform)(CURL *h);
	void	(*easy_reset)(CURL *h);
	void	(*easy_cleanup)(CURL *h);
	CURLcode (*easy_send)(CURL *h, const void *buf, size_t n, size_t *sent);
	CURLcode (*easy_recv)(CURL *h, void *buf, size_t n, size_t *got);
	const char *(*easy_strerror)(CURLcode code);
	struct curl_slist *(*slist_append)(struct curl_slist *l, const char *s);
	void	(*slist_free_all)(struct curl_slist *l);
	char	*(*version)(void);
} Host_curl;

/* The table, or 0 when this computer has no usable libcurl. The first call
 * must come from the main thread; the table may then be used from any thread
 * (one CURL handle in one thread at a time). */
const Host_curl *host_curl(void);
#endif

/* For a log or the About window: libcurl's version, or "" without it */
const char *host_curl_version(void);

#endif
