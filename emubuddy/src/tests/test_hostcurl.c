/* Test of hostcurl.c: what the CoGS card needs from libcurl.
 *
 *   test_hostcurl                      libcurl is there and has HTTPS
 *   test_hostcurl get <url> <text>     a page that must contain <text>
 *   test_hostcurl range <url> <text>   bytes 4-7 of it must be <text>, by a 206
 *   test_hostcurl put <url>            a write of bytes 0-3 must give 2xx
 *   test_hostcurl refuse <url>         its certificate must be refused
 *   test_hostcurl socket <host> <port> <tls 0|1>
 *                                      a raw connection that answers a HEAD */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../hostcurl.h"

#ifndef EMUBUDDY_HAVE_CURL
int
main(void)
{
	printf("built without libcurl\n");
	return 1;
}
#else

static char	g_body[65536];
static size_t	g_len;

static size_t
on_body(char *p, size_t size, size_t n, void *arg)
{
	size_t	want = size * n, room = sizeof(g_body) - 1 - g_len;

	(void)arg;
	if(room > want) {
		room = want;
	}
	memcpy(g_body + g_len, p, room);
	g_len += room;
	g_body[g_len] = 0;
	return want;
}

static size_t
on_send(char *p, size_t size, size_t n, void *arg)
{
	int	*left = (int *)arg;

	if(size * n < 4 || !*left) {
		return 0;
	}
	*left = 0;
	memcpy(p, "wxyz", 4);
	return 4;
}

static int
result(int ok, const char *what)
{
	printf("%s: %s\n", ok ? "ok" : "FAILED", what);
	return ok ? 0 : 1;
}

int
main(int argc, char **argv)
{
	const Host_curl	*c = host_curl();
	struct curl_slist *headers = 0;
	CURL	*h;
	CURLcode rc;
	long	status = 0;
	char	url[600];
	size_t	n;
	int	i, left = 1;

	if(!c) {
		printf("no libcurl on this computer\n");
		return 1;
	}
	h = c->easy_init();
	if(!h) {
		return result(0, "easy_init");
	}
	if(argc < 3) {
		printf("%s\n", c->version());
		rc = c->easy_setopt(h, CURLOPT_URL, "https://localhost:1/");
		c->easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 5L);
		rc = c->easy_perform(h);	/* nobody is there */
		c->easy_cleanup(h);
		return result(rc == CURLE_COULDNT_CONNECT, "HTTPS is supported");
	}
	c->easy_setopt(h, CURLOPT_URL, argv[2]);
	c->easy_setopt(h, CURLOPT_TIMEOUT, 20L);
	c->easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
	c->easy_setopt(h, CURLOPT_USERAGENT, "EmuBuddy-test");
	c->easy_setopt(h, CURLOPT_WRITEFUNCTION, on_body);
	if(!strcmp(argv[1], "socket") && argc >= 5) {
		snprintf(url, sizeof(url), "%s://%s:%s",
			atoi(argv[4]) ? "https" : "http", argv[2], argv[3]);
		c->easy_setopt(h, CURLOPT_URL, url);
		c->easy_setopt(h, CURLOPT_CONNECT_ONLY, 1L);
		c->easy_setopt(h, CURLOPT_SSL_ENABLE_ALPN, 0L);
		c->easy_setopt(h, CURLOPT_HTTP_VERSION,
						(long)CURL_HTTP_VERSION_1_1);
		rc = c->easy_perform(h);
		if(rc != CURLE_OK) {
			return result(0, c->easy_strerror(rc));
		}
		snprintf(url, sizeof(url), "HEAD / HTTP/1.0\r\nHost: %s\r\n\r\n",
								argv[2]);
		rc = c->easy_send(h, url, strlen(url), &n);
		for(i = 0; rc == CURLE_OK && i < 200000000 && g_len < 5; i++) {
			rc = c->easy_recv(h, g_body + g_len, 100, &n);
			if(rc == CURLE_AGAIN) {
				rc = CURLE_OK;		/* nothing yet */
				continue;
			}
			g_len += n;
			if(n == 0) {
				break;
			}
		}
		c->easy_cleanup(h);
		return result(!strncmp(g_body, "HTTP/", 5), "socket");
	}
	if(!strcmp(argv[1], "range")) {
		c->easy_setopt(h, CURLOPT_RANGE, "4-7");
	}
	if(!strcmp(argv[1], "put")) {
		headers = c->slist_append(headers, "Content-Range: bytes 0-3/*");
		headers = c->slist_append(headers, "Expect:");
		c->easy_setopt(h, CURLOPT_HTTPHEADER, headers);
		c->easy_setopt(h, CURLOPT_UPLOAD, 1L);
		c->easy_setopt(h, CURLOPT_READFUNCTION, on_send);
		c->easy_setopt(h, CURLOPT_READDATA, &left);
		c->easy_setopt(h, CURLOPT_INFILESIZE, 4L);
	}
	rc = c->easy_perform(h);
	c->easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
	c->easy_cleanup(h);
	c->slist_free_all(headers);
	printf("%s, status %ld, %d bytes\n", c->easy_strerror(rc), status,
								(int)g_len);
	if(!strcmp(argv[1], "refuse")) {
		return result(rc == CURLE_PEER_FAILED_VERIFICATION,
						"the certificate is refused");
	}
	if(!strcmp(argv[1], "put")) {
		return result(rc == CURLE_OK && status / 100 == 2, "put");
	}
	if(!strcmp(argv[1], "range")) {
		return result(rc == CURLE_OK && status == 206 && argc >= 4 &&
					!strcmp(g_body, argv[3]), "range");
	}
	return result(rc == CURLE_OK && status == 200 && argc >= 4 &&
				strstr(g_body, argv[3]) != 0, "get");
}
#endif
