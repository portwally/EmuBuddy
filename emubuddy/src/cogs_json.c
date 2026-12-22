/* JSON_GET of the CoGS card: one value out of a JSON text, see cogs_net.h.
 *
 * The text comes from the network, so nothing in it is trusted: every read
 * checks the end, and nesting needs no recursion. */

#include <stdlib.h>
#include <string.h>
#include "cogs_net.h"

typedef unsigned char	byte;

typedef struct Text {
	const byte	*p, *end;
} Text;

static void
skip_space(Text *t)
{
	while(t->p < t->end && (*t->p == ' ' || *t->p == '\t' ||
					*t->p == '\n' || *t->p == '\r')) {
		t->p++;
	}
}

/* t is at a quote: goes behind the closing one. 0 = there is none */
static int
skip_string(Text *t)
{
	for(t->p++; t->p < t->end; t->p++) {
		if(*t->p == '\\') {
			t->p++;
		} else if(*t->p == '"') {
			t->p++;
			return 1;
		}
	}
	t->p = t->end;
	return 0;
}

/* Goes behind the value at t. 0 = the text ends too early or makes no sense */
static int
skip_value(Text *t)
{
	const byte	*start = t->p;
	int	depth = 0;

	if(t->p >= t->end) {
		return 0;
	}
	if(*t->p == '"') {
		return skip_string(t);
	}
	if(*t->p == '{' || *t->p == '[') {
		while(t->p < t->end) {
			if(*t->p == '"') {
				if(!skip_string(t)) {
					return 0;
				}
				continue;
			}
			if(*t->p == '{' || *t->p == '[') {
				depth++;
			} else if(*t->p == '}' || *t->p == ']') {
				depth--;
			}
			t->p++;
			if(depth == 0) {
				return 1;
			}
		}
		return 0;
	}
	/* a number, true, false, null */
	while(t->p < t->end && (strchr("+-.", *t->p) ? *t->p != 0 :
				(*t->p >= '0' && *t->p <= '9') ||
				(*t->p >= 'a' && *t->p <= 'z') || *t->p == 'E')) {
		t->p++;
	}
	return t->p > start;
}

/* t is at '{': goes to the value of this key */
static int
enter_key(Text *t, const byte *key, int n)
{
	const byte	*name;
	int	name_len;

	if(t->p >= t->end || *t->p != '{') {
		return 0;
	}
	t->p++;
	for(;;) {
		skip_space(t);
		if(t->p >= t->end || *t->p != '"') {
			return 0;		/* the end, or not JSON */
		}
		name = t->p + 1;
		if(!skip_string(t)) {
			return 0;
		}
		name_len = (int)(t->p - name) - 1;
		skip_space(t);
		if(t->p >= t->end || *t->p != ':') {
			return 0;
		}
		t->p++;
		skip_space(t);
		if(name_len == n && !memcmp(name, key, n)) {
			return 1;
		}
		if(!skip_value(t)) {
			return 0;
		}
		skip_space(t);
		if(t->p >= t->end || *t->p != ',') {
			return 0;
		}
		t->p++;
	}
}

/* t is at '[': goes to the value with this number */
static int
enter_index(Text *t, int index)
{
	if(t->p >= t->end || *t->p != '[') {
		return 0;
	}
	t->p++;
	skip_space(t);
	for(; index > 0; index--) {
		if(!skip_value(t)) {
			return 0;
		}
		skip_space(t);
		if(t->p >= t->end || *t->p != ',') {
			return 0;
		}
		t->p++;
		skip_space(t);
	}
	return t->p < t->end && *t->p != ']';
}

static int
hex4(const byte *p, const byte *end)
{
	int	v = 0, i, c;

	if(end - p < 4) {
		return -1;
	}
	for(i = 0; i < 4; i++) {
		c = p[i];
		c = (c >= '0' && c <= '9') ? c - '0' :
			(c >= 'a' && c <= 'f') ? c - 'a' + 10 :
			(c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
		if(c < 0) {
			return -1;
		}
		v = v * 16 + c;
	}
	return v;
}

/* The characters between the quotes p..end to UTF-8; never gets longer */
static int
decode_string(const byte *p, const byte *end, byte *out)
{
	byte	*start = out;
	int	c, low;

	while(p < end) {
		if(*p != '\\' || p + 1 >= end) {
			*out++ = *p++;
			continue;
		}
		p++;
		c = *p++;
		switch(c) {
		case 'b':	*out++ = 8;	continue;
		case 'f':	*out++ = 12;	continue;
		case 'n':	*out++ = 10;	continue;
		case 'r':	*out++ = 13;	continue;
		case 't':	*out++ = 9;	continue;
		case 'u':	break;
		default:	*out++ = (byte)c; continue;
		}
		c = hex4(p, end);
		if(c < 0) {
			*out++ = 'u';
			continue;
		}
		p += 4;
		if(c >= 0xd800 && c < 0xdc00 && end - p >= 6 && p[0] == '\\' &&
								p[1] == 'u') {
			low = hex4(p + 2, end);
			if(low >= 0xdc00 && low < 0xe000) {
				c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
				p += 6;
			}
		}
		if(c >= 0xd800 && c < 0xe000) {
			c = 0xfffd;		/* half of a pair */
		}
		if(c < 0x80) {
			*out++ = (byte)c;
		} else if(c < 0x800) {
			*out++ = (byte)(0xc0 | (c >> 6));
			*out++ = (byte)(0x80 | (c & 63));
		} else if(c < 0x10000) {
			*out++ = (byte)(0xe0 | (c >> 12));
			*out++ = (byte)(0x80 | ((c >> 6) & 63));
			*out++ = (byte)(0x80 | (c & 63));
		} else {
			*out++ = (byte)(0xf0 | (c >> 18));
			*out++ = (byte)(0x80 | ((c >> 12) & 63));
			*out++ = (byte)(0x80 | ((c >> 6) & 63));
			*out++ = (byte)(0x80 | (c & 63));
		}
	}
	return (int)(out - start);
}

int
cogs_json_find(const byte *doc, int doc_len, const byte *path, int path_len,
						byte **out, int *out_len)
{
	const byte	*stop = path + path_len, *key, *start;
	Text	t;
	int	index, first = 1;

	t.p = doc;
	t.end = doc + doc_len;
	if(doc_len >= 3 && !memcmp(doc, "\xef\xbb\xbf", 3)) {
		t.p += 3;		/* a byte order mark */
	}
	skip_space(&t);
	while(path < stop) {
		if(*path == '[') {
			path++;
			if(path >= stop || *path < '0' || *path > '9') {
				return 0;
			}
			for(index = 0; path < stop && *path >= '0' &&
						*path <= '9'; path++) {
				if(index > 100000) {
					return 0;
				}
				index = index * 10 + *path - '0';
			}
			if(path >= stop || *path++ != ']' ||
						!enter_index(&t, index)) {
				return 0;
			}
		} else {
			if(!first && *path++ != '.') {
				return 0;
			}
			for(key = path; path < stop && *path != '.' &&
							*path != '['; path++) {
			}
			if(path == key || !enter_key(&t, key,
							(int)(path - key))) {
				return 0;
			}
		}
		first = 0;
	}
	start = t.p;
	if(!skip_value(&t)) {
		return 0;
	}
	*out = malloc((size_t)(t.p - start) + 1);
	if(!*out) {
		return 0;
	}
	if(*start == '"') {
		*out_len = decode_string(start + 1, t.p - 1, *out);
	} else {
		*out_len = (int)(t.p - start);
		memcpy(*out, start, (size_t)*out_len);
	}
	return 1;
}
