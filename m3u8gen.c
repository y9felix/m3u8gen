#define _GNU_SOURCE

#include <err.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TAGSZ 512

enum {
	ENC_LATIN1 = 0,
	ENC_UTF16BOM = 1,
	ENC_UTF16BE = 2,
	ENC_UTF8 = 3
};

struct tag {
	char title[TAGSZ];
	char artist[TAGSZ];
};

static void
trim(char *s)
{
	char *p;
	char *start;

	start = s;
	while (*start != '\0' && (unsigned char)*start <= ' ')
		start++;
	p = start + strlen(start);
	while (p > start && (unsigned char)*(p - 1) <= ' ')
		p--;
	*p = '\0';
	if (start != s)
		memmove(s, start, (size_t)(p - start + 1));
}

static size_t
put_utf8(char *dst, size_t rem, unsigned int cp)
{
	if (cp < 0x20 || cp == 0x7F)
		cp = ' ';
	if (cp < 0x80) {
		if (rem < 2)
			return 0;
		dst[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		if (rem < 3)
			return 0;
		dst[0] = (char)(0xC0 | (cp >> 6));
		dst[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000) {
		if (rem < 4)
			return 0;
		dst[0] = (char)(0xE0 | (cp >> 12));
		dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		dst[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	if (cp <= 0x10FFFF) {
		if (rem < 5)
			return 0;
		dst[0] = (char)(0xF0 | (cp >> 18));
		dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
		dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
		dst[3] = (char)(0x80 | (cp & 0x3F));
		return 4;
	}
	return 0;
}

static void
decode_latin1(char *dst, size_t dlen, const unsigned char *src, size_t slen)
{
	size_t di;
	size_t i;
	size_t n;

	di = 0;
	for (i = 0; i < slen && src[i] != '\0'; i++) {
		n = put_utf8(dst + di, dlen - di, src[i]);
		if (!n)
			break;
		di += n;
	}
	if (dlen > 0)
		dst[di] = '\0';
}

static size_t
utf8_cp(const unsigned char *s, size_t len, unsigned int *cp)
{
	unsigned int u;

	if (s[0] < 0x80) {
		*cp = s[0];
		return 1;
	}
	if ((s[0] & 0xE0) == 0xC0 && len >= 2 && (s[1] & 0xC0) == 0x80) {
		u = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F);
		if (u < 0x80)
			return 0;
		*cp = u;
		return 2;
	}
	if ((s[0] & 0xF0) == 0xE0 && len >= 3 && (s[1] & 0xC0) == 0x80 &&
	    (s[2] & 0xC0) == 0x80) {
		u = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
		if (u < 0x800 || (u >= 0xD800 && u <= 0xDFFF))
			return 0;
		*cp = u;
		return 3;
	}
	if ((s[0] & 0xF8) == 0xF0 && len >= 4 && (s[1] & 0xC0) == 0x80 &&
	    (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
		u = ((s[0] & 0x07) << 18) | ((s[1] & 0x3F) << 12) |
		    ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
		if (u < 0x10000 || u > 0x10FFFF)
			return 0;
		*cp = u;
		return 4;
	}
	return 0;
}

static void
decode_utf8(char *dst, size_t dlen, const unsigned char *src, size_t slen)
{
	size_t di;
	size_t si;
	size_t step;
	size_t n;
	unsigned int u;

	di = 0;
	si = 0;
	while (si < slen && src[si] != '\0') {
		step = utf8_cp(src + si, slen - si, &u);
		if (!step) {
			si++;
			continue;
		}
		si += step;
		n = put_utf8(dst + di, dlen - di, u);
		if (!n)
			break;
		di += n;
	}
	if (dlen > 0)
		dst[di] = '\0';
}

static unsigned int
u16_at(const unsigned char *p, int be)
{
	return be ? ((unsigned int)p[0] << 8) | p[1] : ((unsigned int)p[1] << 8) | p[0];
}

static size_t
u16_cp(const unsigned char *s, size_t len, int be, unsigned int *cp)
{
	unsigned int u;
	unsigned int u2;

	u = u16_at(s, be);
	if (u >= 0xD800 && u <= 0xDBFF && len >= 4) {
		u2 = u16_at(s + 2, be);
		if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
			*cp = 0x10000 + (((u - 0xD800) << 10) | (u2 - 0xDC00));
			return 4;
		}
	}
	*cp = u;
	return 2;
}

static void
decode_utf16(char *dst, size_t dlen, const unsigned char *src, size_t slen, int enc)
{
	size_t di;
	size_t si;
	size_t n;
	unsigned int u;
	int be;

	di = 0;
	si = 0;
	be = enc == ENC_UTF16BE;
	if (enc == ENC_UTF16BOM && slen >= 2) {
		if (src[0] == 0xFE && src[1] == 0xFF) {
			be = 1;
			si = 2;
		} else if (src[0] == 0xFF && src[1] == 0xFE) {
			be = 0;
			si = 2;
		}
	}
	while (si + 1 < slen) {
		si += u16_cp(src + si, slen - si, be, &u);
		if (u == 0)
			break;
		if (u == 0xFEFF || (u >= 0xD800 && u <= 0xDFFF))
			continue;
		n = put_utf8(dst + di, dlen - di, u);
		if (!n)
			break;
		di += n;
	}
	if (dlen > 0)
		dst[di] = '\0';
}

static void
decode_tag(char *dst, size_t dlen, const unsigned char *src, size_t slen, int enc)
{
	switch (enc) {
	case ENC_LATIN1:
		decode_latin1(dst, dlen, src, slen);
		break;
	case ENC_UTF16BOM:
	case ENC_UTF16BE:
		decode_utf16(dst, dlen, src, slen, enc);
		break;
	case ENC_UTF8:
		decode_utf8(dst, dlen, src, slen);
		break;
	default:
		if (dlen > 0)
			dst[0] = '\0';
		break;
	}
	if (dlen > 0)
		trim(dst);
}

static int
valid_id(const unsigned char *p)
{
	int i;

	for (i = 0; i < 4; i++) {
		if ((p[i] < 'A' || p[i] > 'Z') && (p[i] < '0' || p[i] > '9'))
			return 0;
	}
	return 1;
}

static size_t
be32(const unsigned char *p)
{
	return ((size_t)p[0] << 24) | ((size_t)p[1] << 16) | ((size_t)p[2] << 8) | p[3];
}

static size_t
sync_sz(const unsigned char *p)
{
	return ((size_t)(p[0] & 0x7F) << 21) | ((size_t)(p[1] & 0x7F) << 14) | ((size_t)(p[2] & 0x7F) << 7) | (p[3] & 0x7F);
}

static void
read_v2(FILE *fp, struct tag *tp)
{
	char *dst;
	size_t pos;
	size_t readsz;
	size_t sz;
	size_t tagsz;
	int ver;
	unsigned char buf[TAGSZ];
	unsigned char h[10];

	if (fread(h, 1, sizeof(h), fp) != sizeof(h) || memcmp(h, "ID3", 3) != 0)
		return;
	ver = h[3];
	if (ver != 3 && ver != 4)
		return;
	tagsz = sync_sz(h + 6);
	pos = 0;
	if (h[5] & 0x40) {
		if (tagsz < 4 || fread(buf, 1, 4, fp) != 4)
			return;
		pos = ver == 4 ? sync_sz(buf) : be32(buf) + 4;
		if (pos < 4 || pos > tagsz || fseek(fp, (long)(pos - 4), SEEK_CUR) < 0)
			return;
	}
	while (pos + 10 <= tagsz && (tp->title[0] == '\0' || tp->artist[0] == '\0')) {
		if (fread(buf, 1, 10, fp) != 10)
			break;
		if (!valid_id(buf))
			break;
		sz = ver == 4 ? sync_sz(buf + 4) : be32(buf + 4);
		pos += 10;
		if (sz > tagsz - pos)
			break;
		dst = NULL;
		if (tp->title[0] == '\0' && memcmp(buf, "TIT2", 4) == 0)
			dst = tp->title;
		else if (tp->artist[0] == '\0' && memcmp(buf, "TPE1", 4) == 0)
			dst = tp->artist;
		readsz = 0;
		if (dst && sz > 1)
			readsz = sz < sizeof(buf) ? sz : sizeof(buf);
		if (readsz > 0 && fread(buf, 1, readsz, fp) != readsz)
			break;
		if (readsz > 0)
			decode_tag(dst, TAGSZ, buf + 1, readsz - 1, buf[0]);
		if (sz > readsz && fseek(fp, (long)(sz - readsz), SEEK_CUR) < 0)
			break;
		pos += sz;
	}
}

static void
read_v1(FILE *fp, struct tag *tp)
{
	unsigned char v1[128];

	if (fseek(fp, -128, SEEK_END) < 0)
		return;
	if (fread(v1, 1, sizeof(v1), fp) != sizeof(v1) || memcmp(v1, "TAG", 3) != 0)
		return;
	if (tp->title[0] == '\0')
		decode_tag(tp->title, sizeof(tp->title), v1 + 3, 30, ENC_LATIN1);
	if (tp->artist[0] == '\0')
		decode_tag(tp->artist, sizeof(tp->artist), v1 + 33, 30, ENC_LATIN1);
}

static void
read_tags(FILE *fp, struct tag *tp)
{
	tp->title[0] = '\0';
	tp->artist[0] = '\0';
	read_v2(fp, tp);
	if (tp->title[0] == '\0' || tp->artist[0] == '\0')
		read_v1(fp, tp);
}

static void
put_uri_path(const char *path)
{
	const char *p;

	for (p = path; *p != '\0'; p++) {
		if (*p == '%' || *p == '#' || *p == '?')
			printf("%%%02X", (unsigned char)*p);
		else
			putchar(*p);
	}
	putchar('\n');
}

static int
process_file(const char *path)
{
	FILE *fp;
	struct tag tag;
	const char *base;
	const char *dot;
	size_t blen;

	if (!(fp = fopen(path, "rbe"))) {
		warn("%s", path);
		return -1;
	}
	read_tags(fp, &tag);
	fclose(fp);
	if (tag.title[0] == '\0') {
		base = strrchr(path, '/');
		base = base ? base + 1 : path;
		dot = strrchr(base, '.');
		if (dot && dot != base)
			blen = (size_t)(dot - base);
		else
			blen = strlen(base);
		decode_tag(tag.title, sizeof(tag.title), (const unsigned char *)base, blen, ENC_UTF8);
	}
	if (tag.artist[0] != '\0')
		printf("#EXTINF:-1,%s - %s\n", tag.artist, tag.title);
	else
		printf("#EXTINF:-1,%s\n", tag.title);
	put_uri_path(path);
	return 0;
}

static int
process_stream(void)
{
	char *line;
	size_t sz;
	ssize_t len;
	int ret;

	line = NULL;
	sz = 0;
	ret = 0;
	while ((len = getline(&line, &sz, stdin)) >= 0) {
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = '\0';
		if (len > 0 && process_file(line) < 0)
			ret = -1;
	}
	free(line);
	if (ferror(stdin) || !feof(stdin)) {
		warn("stdin");
		ret = -1;
	}
	return ret;
}

static void
usage(void)
{
	fprintf(stderr, "usage: %s [file ...]\n", program_invocation_short_name);
	exit(1);
}

int
main(int argc, char *argv[])
{
	int res;
	int ret;

	ret = 0;
	opterr = 0;
	while (getopt(argc, argv, "") >= 0)
		usage();
	argc -= optind;
	argv += optind;
	puts("#EXTM3U");
	if (!argc && process_stream() < 0)
		ret = 1;
	for (; argc > 0; argv++, argc--) {
		if (strcmp(*argv, "-") == 0)
			res = process_stream();
		else
			res = process_file(*argv);
		if (res < 0)
			ret = 1;
	}
	if (fflush(stdout) < 0 || ferror(stdout)) {
		warn("stdout");
		ret = 1;
	}
	return ret;
}
