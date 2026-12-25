/*
 * Machine-readable probe for differential testing.
 *
 * Reads line-oriented requests from stdin and writes one JSON object per
 * line to stdout. Byte strings are hex encoded ("-" denotes an empty
 * string), so arbitrary bytes including NUL are supported.
 *
 *   search <flags> <pattern_hex> <text_hex> <start>
 *   fullmatch <flags> <pattern_hex> <text_hex>
 *   findall <flags> <pattern_hex> <text_hex>
 *
 * Match encoding: [start, end, [group1, ...]] where each group is either
 * null (unset) or [start, end].
 */
#include "miniregex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p;
    const char *end;
} Cursor;

static int next_token(Cursor *c, const char **start, size_t *len)
{
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r'))
        c->p++;
    if (c->p >= c->end)
        return 0;
    *start = c->p;
    while (c->p < c->end && *c->p != ' ' && *c->p != '\t' && *c->p != '\r')
        c->p++;
    *len = (size_t)(c->p - *start);
    return 1;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Returns NULL on malformed hex. On success *out_len bytes are stored. */
static unsigned char *decode_hex(const char *s, size_t n, size_t *out_len)
{
    if (n == 1 && s[0] == '-') {
        unsigned char *buf = malloc(1);
        *out_len = 0;
        return buf;
    }
    if (n % 2 != 0)
        return NULL;
    size_t bytes = n / 2;
    unsigned char *buf = malloc(bytes ? bytes : 1);
    if (!buf)
        return NULL;
    for (size_t i = 0; i < bytes; i++) {
        int hi = hex_nibble(s[2 * i]);
        int lo = hex_nibble(s[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            free(buf);
            return NULL;
        }
        buf[i] = (unsigned char)((hi << 4) | lo);
    }
    *out_len = bytes;
    return buf;
}

static void print_json_string(const char *s)
{
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            putchar('\\');
            putchar((int)c);
        } else if (c == '\n') {
            fputs("\\n", stdout);
        } else if (c == '\r') {
            fputs("\\r", stdout);
        } else if (c == '\t') {
            fputs("\\t", stdout);
        } else if (c < 0x20 || c >= 0x7f) {
            printf("\\u%04x", (unsigned)c);
        } else {
            putchar((int)c);
        }
    }
    putchar('"');
}

static void print_match(const mr_match *m, int matched)
{
    if (!matched) {
        fputs("null", stdout);
        return;
    }
    printf("[%zu,%zu,[", m->groups[0].start, m->groups[0].end);
    for (size_t g = 1; g <= m->ngroups; g++) {
        if (g > 1)
            putchar(',');
        if (m->groups[g].start == MR_UNSET) {
            fputs("null", stdout);
        } else {
            printf("[%zu,%zu]", m->groups[g].start, m->groups[g].end);
        }
    }
    fputs("]]", stdout);
}

int main(void)
{
    size_t cap = 1u << 16;
    size_t len = 0;
    unsigned char *input = malloc(cap);
    if (!input) {
        fputs("{\"ok\":false,\"code\":-1,\"offset\":0,\"message\":\"out of memory\"}\n", stdout);
        return 1;
    }
    for (;;) {
        if (len == cap) {
            size_t ncap = cap * 2;
            unsigned char *nb = realloc(input, ncap);
            if (!nb) {
                free(input);
                return 1;
            }
            input = nb;
            cap = ncap;
        }
        size_t got = fread(input + len, 1, cap - len, stdin);
        len += got;
        if (got == 0)
            break;
    }

    size_t pos = 0;
    while (pos < len) {
        size_t line_end = pos;
        while (line_end < len && input[line_end] != '\n')
            line_end++;
        size_t next = line_end < len ? line_end + 1 : len;

        Cursor c;
        c.p = (const char *)input + pos;
        c.end = (const char *)input + line_end;
        pos = next;

        const char *cmd, *flags_s, *pat_s, *text_s, *start_s;
        size_t cmd_n, flags_n, pat_n, text_n, start_n;
        if (!next_token(&c, &cmd, &cmd_n))
            continue;
        if (!next_token(&c, &flags_s, &flags_n) ||
            !next_token(&c, &pat_s, &pat_n) ||
            !next_token(&c, &text_s, &text_n)) {
            fputs("{\"ok\":false,\"code\":-1,\"offset\":0,\"message\":\"malformed request\"}\n", stdout);
            continue;
        }
        int is_search = (cmd_n == 6 && memcmp(cmd, "search", 6) == 0);
        int is_full = (cmd_n == 9 && memcmp(cmd, "fullmatch", 9) == 0);
        int is_findall = (cmd_n == 7 && memcmp(cmd, "findall", 7) == 0);
        if (!is_search && !is_full && !is_findall) {
            fputs("{\"ok\":false,\"code\":-1,\"offset\":0,\"message\":\"unknown command\"}\n", stdout);
            continue;
        }
        size_t start_val = 0;
        if (is_search) {
            if (!next_token(&c, &start_s, &start_n)) {
                fputs("{\"ok\":false,\"code\":-1,\"offset\":0,\"message\":\"malformed request\"}\n", stdout);
                continue;
            }
            char tmp[32];
            if (start_n == 0 || start_n >= sizeof tmp) {
                fputs("{\"ok\":false,\"code\":-1,\"offset\":0,\"message\":\"bad start\"}\n", stdout);
                continue;
            }
            memcpy(tmp, start_s, start_n);
            tmp[start_n] = '\0';
            start_val = (size_t)strtoull(tmp, NULL, 10);
        }

        unsigned flags = (unsigned)strtoul(flags_s, NULL, 10);
        size_t pat_len = 0, text_len = 0;
        unsigned char *pat = decode_hex(pat_s, pat_n, &pat_len);
        unsigned char *text = decode_hex(text_s, text_n, &text_len);
        if (!pat || !text) {
            free(pat);
            free(text);
            fputs("{\"ok\":false,\"code\":-1,\"offset\":0,\"message\":\"bad hex\"}\n", stdout);
            continue;
        }

        mr_regex *re = NULL;
        mr_error err;
        int rc = mr_compile((const char *)pat, pat_len, flags, &re, &err);
        if (rc != MR_OK) {
            printf("{\"ok\":false,\"code\":%d,\"offset\":%zu,\"message\":",
                   err.code, err.offset);
            print_json_string(err.message);
            fputs("}\n", stdout);
            free(pat);
            free(text);
            continue;
        }

        const char *txt = (const char *)text;
        if (is_search) {
            mr_match m;
            int r = mr_search(re, txt, text_len, start_val, &m);
            if (r < 0) {
                fputs("{\"ok\":false,\"code\":-1,\"offset\":0,\"message\":\"search failed\"}\n", stdout);
            } else {
                fputs("{\"ok\":true,\"match\":", stdout);
                print_match(&m, r == 1);
                fputs("}\n", stdout);
            }
        } else if (is_full) {
            mr_match m;
            int r = mr_fullmatch(re, txt, text_len, &m);
            if (r < 0) {
                fputs("{\"ok\":false,\"code\":-1,\"offset\":0,\"message\":\"fullmatch failed\"}\n", stdout);
            } else {
                fputs("{\"ok\":true,\"match\":", stdout);
                print_match(&m, r == 1);
                fputs("}\n", stdout);
            }
        } else {
            fputs("{\"ok\":true,\"matches\":[", stdout);
            size_t sp = 0;
            unsigned sf = 0;
            int count = 0;
            while (sp <= text_len) {
                mr_match m;
                int r = mr_search_ex(re, txt, text_len, sp, sf, &m);
                if (r <= 0)
                    break;
                if (count++ > 0)
                    putchar(',');
                print_match(&m, 1);
                size_t s = m.groups[0].start;
                size_t e = m.groups[0].end;
                if (s == e && e == text_len)
                    break;
                sp = e;
                sf = (s == e) ? MR_SEARCH_ADVANCE : 0;
            }
            fputs("]}\n", stdout);
        }

        mr_free(re);
        free(pat);
        free(text);
    }

    free(input);
    return 0;
}
