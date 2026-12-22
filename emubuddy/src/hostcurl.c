/* libcurl for EmuBuddy, see hostcurl.h */

#include "hostcurl.h"

#ifdef EMUBUDDY_HAVE_CURL

#ifdef EMUBUDDY_CURL_DLOPEN
# include <dlfcn.h>
#endif

static Host_curl g_curl;
static int	g_curl_state = 0;	/* 0 not tried yet, 1 ready, -1 none */

#ifdef EMUBUDDY_CURL_DLOPEN
/* 1 = every function was found */
static int
curl_load(CURLcode (**global_init)(long))
{
	/* The second name is Debian's build with GnuTLS */
	static const char *names[] = { "libcurl.so.4", "libcurl-gnutls.so.4" };
	void	*lib = 0;
	int	i;

	for(i = 0; i < 2 && !lib; i++) {
		lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
	}
	if(!lib) {
		return 0;
	}
# define LOAD(ptr, name)	(*(void **)&(ptr) = dlsym(lib, name))
	if(!LOAD(*global_init, "curl_global_init") ||
			!LOAD(g_curl.easy_init, "curl_easy_init") ||
			!LOAD(g_curl.easy_setopt, "curl_easy_setopt") ||
			!LOAD(g_curl.easy_getinfo, "curl_easy_getinfo") ||
			!LOAD(g_curl.easy_perform, "curl_easy_perform") ||
			!LOAD(g_curl.easy_reset, "curl_easy_reset") ||
			!LOAD(g_curl.easy_cleanup, "curl_easy_cleanup") ||
			!LOAD(g_curl.easy_send, "curl_easy_send") ||
			!LOAD(g_curl.easy_recv, "curl_easy_recv") ||
			!LOAD(g_curl.easy_strerror, "curl_easy_strerror") ||
			!LOAD(g_curl.slist_append, "curl_slist_append") ||
			!LOAD(g_curl.slist_free_all, "curl_slist_free_all") ||
			!LOAD(g_curl.version, "curl_version")) {
		dlclose(lib);
		return 0;
	}
# undef LOAD
	return 1;
}
#else
static int
curl_load(CURLcode (**global_init)(long))
{
	*global_init = curl_global_init;
	g_curl.easy_init = curl_easy_init;
	g_curl.easy_setopt = (curl_easy_setopt);	/* not the macro */
	g_curl.easy_getinfo = (curl_easy_getinfo);
	g_curl.easy_perform = curl_easy_perform;
	g_curl.easy_reset = curl_easy_reset;
	g_curl.easy_cleanup = curl_easy_cleanup;
	g_curl.easy_send = curl_easy_send;
	g_curl.easy_recv = curl_easy_recv;
	g_curl.easy_strerror = curl_easy_strerror;
	g_curl.slist_append = curl_slist_append;
	g_curl.slist_free_all = curl_slist_free_all;
	g_curl.version = curl_version;
	return 1;
}
#endif

const Host_curl *
host_curl(void)
{
	CURLcode (*global_init)(long) = 0;

	if(g_curl_state == 0) {
		g_curl_state = -1;
		if(curl_load(&global_init) &&
				global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) {
			g_curl_state = 1;
		}
	}
	return (g_curl_state == 1) ? &g_curl : 0;
}

const char *
host_curl_version(void)
{
	const Host_curl *c = host_curl();

	return c ? c->version() : "";
}

#else

const char *
host_curl_version(void)
{
	return "";
}

#endif
