/*
 * Self-contained unit tests for mini-regex (no external test framework).
 * Build and run with `make test` or `make test-san`.
 */
#include "miniregex.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_tests;
static int g_checks;
static int g_failures;
static const char *g_current = "";

static void check_failed(int line, const char *expr)
{
    g_failures++;
    fprintf(stderr, "FAIL %s:%d [%s]: %s\n", __FILE__, line, g_current, expr);
}

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond))                                                         \
            check_failed(__LINE__, #cond);                                   \
    } while (0)

#define SPAN(span, s_, e_)                                                   \
    ((span).start == (size_t)(s_) && (span).end == (size_t)(e_))
#define CHECK_SPAN(span, s_, e_)                                             \
    CHECK((span).start == (size_t)(s_) && (span).end == (size_t)(e_))
#define CHECK_UNSET(span)                                                    \
    CHECK((span).start == MR_UNSET && (span).end == MR_UNSET)

static const char *span_str(mr_span sp, char buf[48])
{
    if (sp.start == MR_UNSET)
        snprintf(buf, 48, "UNSET");
    else
        snprintf(buf, 48, "[%zu,%zu)", sp.start, sp.end);
    return buf;
}

#define CHECK_SPAN_MSG(span, s_, e_)                                         \
    do {                                                                     \
        g_checks++;                                                          \
        if ((span).start != (size_t)(s_) || (span).end != (size_t)(e_)) {    \
            char b_[48];                                                     \
            g_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d [%s]: span is %s, expected [%zu,%zu)\n", \
                    __FILE__, __LINE__, g_current, span_str((span), b_),     \
                    (size_t)(s_), (size_t)(e_));                             \
        }                                                                    \
    } while (0)

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static mr_regex *compile_bytes_expect(const char *pat, size_t len,
                                      unsigned flags, int line)
{
    mr_regex *re = (mr_regex *)(uintptr_t)1;
    mr_error err;
    memset(&err, 0, sizeof err);
    int rc = mr_compile(pat, len, flags, &re, &err);
    g_checks++;
    if (rc != MR_OK || !re) {
        g_failures++;
        fprintf(stderr, "FAIL %s:%d [%s]: compile failed rc=%d offset=%zu msg=%s\n",
                __FILE__, line, g_current, rc, err.offset, err.message);
        return NULL;
    }
    CHECK(err.code == 0);
    return re;
}

#define COMPILE(pat, flags) compile_bytes_expect((pat), strlen(pat), (flags), __LINE__)

#define COMPILE_BYTES(arr, flags) compile_bytes_expect((const char *)(arr), sizeof(arr), (flags), __LINE__)

static int search_pat_line(const char *pat, unsigned flags, const char *text,
                           size_t tlen, size_t start, mr_match *m, int line)
{
    mr_regex *re = compile_bytes_expect(pat, strlen(pat), flags, line);
    if (!re)
        return -2;
    int r = mr_search(re, text, tlen, start, m);
    mr_free(re);
    g_checks++;
    if (r < 0) {
        g_failures++;
        fprintf(stderr, "FAIL %s:%d [%s]: search returned %d\n", __FILE__, line,
                g_current, r);
    }
    return r;
}

#define SEARCH(pat, flags, text, start, m)                                   \
    search_pat_line((pat), (flags), (text), strlen(text), (start), &(m),     \
                    __LINE__)
#define SEARCH_LEN(pat, flags, text, tlen, start, m)                         \
    search_pat_line((pat), (flags), (text), (tlen), (start), &(m), __LINE__)

static int search_re(const mr_regex *re, const char *text, size_t tlen,
                     size_t start, mr_match *m, int line)
{
    int r = mr_search(re, text, tlen, start, m);
    g_checks++;
    if (r < 0) {
        g_failures++;
        fprintf(stderr, "FAIL %s:%d [%s]: search returned %d\n", __FILE__, line,
                g_current, r);
    }
    return r;
}

static void expect_error_at(const char *pat, unsigned flags, int code,
                            size_t offset, int check_offset, int line)
{
    mr_regex *re = (mr_regex *)(uintptr_t)1;
    mr_error err;
    memset(&err, 0, sizeof err);
    int rc = mr_compile(pat, strlen(pat), flags, &re, &err);
    g_checks++;
    if (rc != code || re != NULL || err.code != code ||
        (check_offset && err.offset != offset) || err.message[0] == '\0') {
        g_failures++;
        fprintf(stderr, "FAIL %s:%d [%s]: pattern \"%s\": rc=%d (want %d) "
                        "err.code=%d offset=%zu (want %zu) msg=\"%s\"\n",
                __FILE__, line, g_current, pat, rc, code, err.code, err.offset,
                offset, err.message);
    }
}

#define EXPECT_ERROR(pat, code, offset) \
    expect_error_at((pat), 0, (code), (offset), 1, __LINE__)
#define EXPECT_ERROR_FLAGS(pat, flags, code, offset) \
    expect_error_at((pat), (flags), (code), (offset), 1, __LINE__)
#define EXPECT_ERROR_CODE(pat, flags, code) \
    expect_error_at((pat), (flags), (code), 0, 0, __LINE__)
#define EXPECT_ERROR_ANY(pat, code) \
    expect_error_at((pat), 0, (code), 0, 0, __LINE__)

static double now_seconds(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ------------------------------------------------------------------ */
/* Compile-time error handling                                         */
/* ------------------------------------------------------------------ */

static void test_compile_errors(void)
{
    g_current = "compile_errors";

    /* Groups and classes. */
    EXPECT_ERROR("(", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("a(b", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("(()", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR(")", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("a)", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("(a))", MR_ERR_SYNTAX, 3);
    EXPECT_ERROR("(?:a", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("[abc", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("a[", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("[]", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("[^]", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("[a-", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("[a-z", MR_ERR_SYNTAX, 0);

    /* Backslashes. */
    EXPECT_ERROR("\\", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("a\\", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("[a\\", MR_ERR_SYNTAX, 2);
    EXPECT_ERROR("\\q", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("x\\Q", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("[\\q]", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("[z\\q]", MR_ERR_SYNTAX, 2);

    /* Invalid ranges. */
    EXPECT_ERROR("[z-a]", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("[9-0]", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("[a-\\d]", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("[\\d-a]", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("[a-b\\w-x]", MR_ERR_SYNTAX, 4);

    /* Quantifiers with nothing to repeat. */
    EXPECT_ERROR("*a", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("+a", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("?a", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("{2}", MR_ERR_SYNTAX, 0);
    EXPECT_ERROR("a|*b", MR_ERR_SYNTAX, 2);
    EXPECT_ERROR("(*a)", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("(?:+a)", MR_ERR_SYNTAX, 3);
    EXPECT_ERROR("^*", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("$+", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a^?", MR_ERR_SYNTAX, 2);

    /* Multiple repeats. */
    EXPECT_ERROR("a**", MR_ERR_SYNTAX, 2);
    EXPECT_ERROR("a++", MR_ERR_SYNTAX, 2);
    EXPECT_ERROR("a??*", MR_ERR_SYNTAX, 3);
    EXPECT_ERROR("a*??", MR_ERR_SYNTAX, 3);
    EXPECT_ERROR("a+?+", MR_ERR_SYNTAX, 3);
    EXPECT_ERROR("a*{2}", MR_ERR_SYNTAX, 2);
    EXPECT_ERROR("a{2}{3}", MR_ERR_SYNTAX, 4);
    EXPECT_ERROR("a{2}*", MR_ERR_SYNTAX, 4);
    EXPECT_ERROR("a{2,3}?+", MR_ERR_SYNTAX, 7);

    /* Invalid counted repetition syntax and bounds. */
    EXPECT_ERROR("a{", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{x}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{,2}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{-1}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{ 1}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{1", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{1x}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{1,", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{1,2", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{1,2x}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{3,2}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{1001}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{0,1001}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{1000,1001}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{999999999999999999999999}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("a{2,999999999999999999999999}", MR_ERR_SYNTAX, 1);
    EXPECT_ERROR("x{1,2}{3}", MR_ERR_SYNTAX, 6);

    /* Unsupported constructs produce MR_ERR_UNSUPPORTED. */
    EXPECT_ERROR("(?=a)", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(?!a)", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(?<=a)", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(?<!a)", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(?P<n>a)", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(?<n>a)", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(?'n'a)", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(?i)a", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(?", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("\\b", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("a\\b", MR_ERR_UNSUPPORTED, 1);
    EXPECT_ERROR("\\B", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("\\A", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("\\Z", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("\\1", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("(a)\\1", MR_ERR_UNSUPPORTED, 3);
    EXPECT_ERROR("\\0", MR_ERR_UNSUPPORTED, 0);
    EXPECT_ERROR("[\\1]", MR_ERR_UNSUPPORTED, 1);
    EXPECT_ERROR("[a\\0]", MR_ERR_UNSUPPORTED, 2);

    /* Group and state limits. */
    char pat[256];
    memset(pat, 0, sizeof pat);
    for (int i = 0; i < 16; i++)
        strcat(pat, "()");
    mr_regex *re = COMPILE(pat, 0);
    CHECK(re && mr_group_count(re) == 16);
    mr_free(re);
    strcat(pat, "()");
    EXPECT_ERROR(pat, MR_ERR_TOO_MANY_GROUPS, 32);

    EXPECT_ERROR_ANY("(abcdefghij){1000}", MR_ERR_TOO_MANY_STATES);
    EXPECT_ERROR_ANY("(abcdefgh){1000}", MR_ERR_TOO_MANY_STATES);
    EXPECT_ERROR_ANY("(abcdefghij){999}", MR_ERR_TOO_MANY_STATES);
    EXPECT_ERROR_ANY("(abcdefgh){999}", MR_ERR_TOO_MANY_STATES);
}

/* Separate test for the state limit (larger buffers). */
static void test_state_limit(void)
{
    g_current = "state_limit";
    /* 8189 literal bytes + 3 fixed states (SAVE, SAVE, MATCH) = 8192. */
    const size_t max_lit = MR_MAX_STATES - 3;
    char *pat = malloc(max_lit + 2);
    CHECK(pat != NULL);
    if (!pat)
        return;
    memset(pat, 'a', max_lit);
    pat[max_lit] = '\0';
    mr_regex *re = COMPILE(pat, 0);
    CHECK(re != NULL);
    mr_free(re);

    pat[max_lit] = 'a';
    pat[max_lit + 1] = '\0';
    EXPECT_ERROR_ANY(pat, MR_ERR_TOO_MANY_STATES);

    /* A group repeated 1000 times: (ab){1000} -> 4003 states, fits. */
    re = COMPILE("(ab){1000}", 0);
    CHECK(re != NULL);
    if (re) {
        char *text = malloc(2000);
        CHECK(text != NULL);
        if (text) {
            for (int i = 0; i < 1000; i++) {
                text[2 * i] = 'a';
                text[2 * i + 1] = 'b';
            }
            mr_match m;
            int r = mr_search(re, text, 2000, 0, &m);
            CHECK(r == 1);
            CHECK_SPAN(m.groups[0], 0, 2000);
            CHECK_SPAN(m.groups[1], 1998, 2000);
            free(text);
        }
        mr_free(re);
    }

    /* a{1000} itself fits comfortably. */
    re = COMPILE("a{1000}", 0);
    CHECK(re != NULL);
    if (re) {
        char *text = malloc(1001);
        CHECK(text != NULL);
        if (text) {
            memset(text, 'a', 1001);
            mr_match m;
            CHECK(search_re(re, text, 1001, 0, &m, __LINE__) == 1);
            CHECK_SPAN(m.groups[0], 0, 1000);
            CHECK(search_re(re, text, 999, 0, &m, __LINE__) == 0);
            CHECK_UNSET(m.groups[0]);
            CHECK(search_re(re, text, 1000, 0, &m, __LINE__) == 1);
            CHECK_SPAN(m.groups[0], 0, 1000);
            free(text);
        }
        mr_free(re);
    }
    free(pat);
}

/* ------------------------------------------------------------------ */
/* Literals, escapes, dot                                              */
/* ------------------------------------------------------------------ */

static void test_literals_and_escapes(void)
{
    g_current = "literals_and_escapes";
    mr_match m;

    CHECK(SEARCH("abc", 0, "xxabcyy", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 2, 5);
    CHECK(m.ngroups == 0);
    CHECK(SEARCH("abc", 0, "ab", 0, m) == 0);
    CHECK_UNSET(m.groups[0]);
    CHECK(SEARCH("", 0, "", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 0);
    CHECK(SEARCH("", 0, "abc", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 0);
    CHECK(SEARCH("", 0, "abc", 2, m) == 1); /* empty pattern at offset 2 */
    CHECK_SPAN(m.groups[0], 2, 2);

    /* Every required metacharacter escape. */
    CHECK(SEARCH("\\.", 0, "a.b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\*", 0, "a*b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\+", 0, "a+b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\?", 0, "a?b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\^", 0, "a^b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\$", 0, "a$b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\(", 0, "a(b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\)", 0, "a)b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\[", 0, "a[b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\]", 0, "a]b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\{", 0, "a{b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\}", 0, "a}b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\|", 0, "a|b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\\\", 0, "a\\b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));

    CHECK(SEARCH("\\.\\*\\+\\?\\^\\(\\)\\[\\]\\{\\}\\|\\\\", 0,
                 "x.*+?^()[]{}|\\y", 0, m) == 1);
    CHECK_SPAN_MSG(m.groups[0], 1, 14);

    /* Control-character escapes. */
    CHECK(SEARCH("\\n", 0, "a\nb", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\r", 0, "a\rb", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\t", 0, "a\tb", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\f", 0, "a\fb", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\v", 0, "a\vb", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\a", 0, "a\ab", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("\\r\\t", 0, "x\r\ty", 0, m) == 1 && SPAN(m.groups[0], 1, 3));

    /* Escaping punctuation and '_' gives the literal byte (Python-like). */
    CHECK(SEARCH("a\\/b\\_c", 0, "a/b_c", 0, m) == 1 && SPAN(m.groups[0], 0, 5));
    CHECK(SEARCH("\\-\\:\\,\\<\\>\\=\\!", 0, "-:,<>=!", 0, m) == 1);
    CHECK_SPAN_MSG(m.groups[0], 0, 7);

    /* Non-ASCII byte escape (backslash followed by a raw high byte). */
    const char pat_ff[] = {'\\', (char)0xff};
    const char text_ff[] = {'x', (char)0xff, 'y'};
    mr_regex *re = compile_bytes_expect(pat_ff, sizeof pat_ff, 0, __LINE__);
    if (re) {
        CHECK(search_re(re, text_ff, sizeof text_ff, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 1, 2);
        mr_free(re);
    }

    /* A NUL byte is a valid pattern byte when the length is explicit. */
    const char pat_nul[] = {'a', '\0', 'b'};
    const char text_nul[] = {'x', 'x', 'a', '\0', 'b', 'y'};
    re = compile_bytes_expect(pat_nul, sizeof pat_nul, 0, __LINE__);
    if (re) {
        CHECK(search_re(re, text_nul, sizeof text_nul, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 2, 5);
        mr_free(re);
    }

    /* Literal NUL and high bytes without escapes. */
    re = compile_bytes_expect("\0", 1, 0, __LINE__);
    if (re) {
        CHECK(search_re(re, "a\0b", 3, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 1, 2);
        mr_free(re);
    }
    const char lit_high[] = {(char)0xc3, (char)0xa9};
    re = compile_bytes_expect(lit_high, sizeof lit_high, 0, __LINE__);
    if (re) {
        const char t2[] = {'x', (char)0xc3, (char)0xa9, 'y'};
        CHECK(search_re(re, t2, sizeof t2, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 1, 3);
        mr_free(re);
    }

    /* ']' and '}' outside classes are ordinary literals; '{' is not
     * (unescaped '{' is rejected as an invalid repetition; see errors). */
    CHECK(SEARCH("]", 0, "a]b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("}", 0, "a}b", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
}

static void test_dot(void)
{
    g_current = "dot";
    mr_match m;

    CHECK(SEARCH(".", 0, "a", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH(".", 0, "\n", 0, m) == 0);
    CHECK(SEARCH(".", MR_FLAG_DOTALL, "\n", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("a.c", 0, "a\nc", 0, m) == 0);
    CHECK(SEARCH("a.c", MR_FLAG_DOTALL, "a\nc", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("a.c", 0, "a\rc", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH(".+", 0, "a\nb", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH(".+", MR_FLAG_DOTALL, "a\nb", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH(".+", 0, "\n\nab\n", 0, m) == 1 && SPAN(m.groups[0], 2, 4));

    /* Dot matches NUL and bytes >= 0x80. */
    const char raw[] = {'\0', (char)0x80, (char)0xff};
    for (size_t i = 0; i < sizeof raw; i++) {
        CHECK(SEARCH_LEN(".", 0, raw + i, 1, 0, m) == 1);
        CHECK_SPAN_MSG(m.groups[0], 0, 1);
    }
    CHECK(SEARCH_LEN(".", 0, raw, sizeof raw, 0, m) == 1);
    CHECK_SPAN_MSG(m.groups[0], 0, 1); /* stops at NUL: first byte only */
}

/* ------------------------------------------------------------------ */
/* Character classes                                                   */
/* ------------------------------------------------------------------ */

static void test_classes(void)
{
    g_current = "classes";
    mr_match m;

    CHECK(SEARCH("[abc]+", 0, "xxabcabz", 0, m) == 1 && SPAN(m.groups[0], 2, 7));
    CHECK(SEARCH("[^a]+", 0, "aaabbbaaa", 0, m) == 1 && SPAN(m.groups[0], 3, 6));
    CHECK(SEARCH("[a-z]+", 0, "123abcXYZ", 0, m) == 1 && SPAN(m.groups[0], 3, 6));
    CHECK(SEARCH("[A-Za-z0-9_]+", 0, "  foo_123  ", 0, m) == 1 && SPAN(m.groups[0], 2, 9));
    CHECK(SEARCH("[0-9a-fA-F]+", 0, "zzDeadBeef99zz", 0, m) == 1 && SPAN(m.groups[0], 2, 12));
    CHECK(SEARCH("[a]+", 0, "baaab", 0, m) == 1 && SPAN(m.groups[0], 1, 4));

    /* ']' as the first class member is a literal. */
    CHECK(SEARCH("[]a]", 0, "]]", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("[]a]", 0, "a", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("[]a]", 0, "b", 0, m) == 0);
    CHECK(SEARCH("[]a]+", 0, "x]aay", 0, m) == 1 && SPAN(m.groups[0], 1, 4));
    CHECK(SEARCH("[]a]+", 0, "x]aay", 2, m) == 1 && SPAN(m.groups[0], 2, 4));
    CHECK(SEARCH("[]-a]", 0, "]", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("[]-a]", 0, "_", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("[]-a]", 0, "[", 0, m) == 0);
    CHECK(SEARCH("[]-a]", 0, "b", 0, m) == 0);
    CHECK(SEARCH("[^]]+", 0, "ab]cd", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("[^]]+", 0, "ab]cd", 0, m) == 1);
    CHECK(SEARCH("[^a]", 0, "a", 0, m) == 0);
    CHECK(SEARCH("[^a]", 0, "b", 0, m) == 1 && SPAN(m.groups[0], 0, 1));

    /* '-' is literal at the start, at the end and right after a range. */
    CHECK(SEARCH("[a-]+", 0, "a-b", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("[-a]+", 0, "-a-b", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("[a\\-z]+", 0, "a-z", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("[a\\-z]+", 0, "b", 0, m) == 0);
    CHECK(SEARCH("[a-b-c]+", 0, "a-bc-d", 0, m) == 1 && SPAN(m.groups[0], 0, 5));
    CHECK(SEARCH("[a-c-e]+", 0, "a-c-e", 0, m) == 1 && SPAN(m.groups[0], 0, 5));
    CHECK(SEARCH("[--0]+", 0, ",-./012", 0, m) == 1 && SPAN(m.groups[0], 1, 5));

    /* Escapes inside classes. */
    CHECK(SEARCH("[\\]]", 0, "]", 0, m) == 1);
    CHECK(SEARCH("[\\]]", 0, "a", 0, m) == 0);
    CHECK(SEARCH("[\\-]", 0, "-", 0, m) == 1);
    CHECK(SEARCH("[\\\\]", 0, "\\", 0, m) == 1);
    CHECK(SEARCH("[\\^a]+", 0, "^a^", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("[a^]+", 0, "a^", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("[\\n\\r\\t]+", 0, "a\n\r\tb", 0, m) == 1 && SPAN(m.groups[0], 1, 4));
    CHECK(SEARCH("[\\f\\v\\a]+", 0, "\f\v\a", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("[\\b]", 0, "\b", 0, m) == 1); /* backspace in class */
    CHECK(SEARCH("[\\b]", 0, "b", 0, m) == 0);
    CHECK(SEARCH("[\\d\\s]+", 0, "12 34\tx", 0, m) == 1 && SPAN(m.groups[0], 0, 6));
    CHECK(SEARCH("[^\\d]+", 0, "123abc456", 0, m) == 1 && SPAN(m.groups[0], 3, 6));
    CHECK(SEARCH("[\\D]+", 0, "123abc456", 0, m) == 1 && SPAN(m.groups[0], 3, 6));
    CHECK(SEARCH("[\\W]+", 0, "hi there_42!", 0, m) == 1 && SPAN(m.groups[0], 2, 3));
    CHECK(SEARCH("[\\S]+", 0, "  abc  def  ", 0, m) == 1 && SPAN(m.groups[0], 2, 5));
    CHECK(SEARCH("[\\w-]+", 0, "a-b_c!", 0, m) == 1 && SPAN(m.groups[0], 0, 5));
    CHECK(SEARCH("[\\[\\](){}]+", 0, "x[](){}y", 0, m) == 1 && SPAN(m.groups[0], 1, 7));

    /* Shorthands outside classes. */
    CHECK(SEARCH("\\d+", 0, "ab123cd45", 0, m) == 1 && SPAN(m.groups[0], 2, 5));
    CHECK(SEARCH("\\D+", 0, "123abc456", 0, m) == 1 && SPAN(m.groups[0], 3, 6));
    CHECK(SEARCH("\\w+", 0, "hi there_42!", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("\\W+", 0, "hi there_42!", 0, m) == 1 && SPAN(m.groups[0], 2, 3));
    CHECK(SEARCH("\\s+", 0, "a \t\n\r\f\v b", 0, m) == 1 && SPAN(m.groups[0], 1, 8));
    CHECK(SEARCH("\\S+", 0, "  abc  def  ", 0, m) == 1 && SPAN(m.groups[0], 2, 5));
    CHECK(SEARCH("\\d\\D\\w\\W\\s\\S", 0, "1x_! y", 0, m) == 1 && SPAN(m.groups[0], 0, 6));

    /* Exact ASCII sets for \w, \d, \s and their complements. */
    const char *word_yes = "azAZ09_";
    const char *word_no = "-\t \x80";
    for (const char *p = word_yes; *p; p++) {
        CHECK(SEARCH("\\w", 0, p, 0, m) == 1);
        CHECK(SEARCH("\\W", 0, p, 0, m) == 0);
    }
    for (const char *p = word_no; *p; p++) {
        CHECK(SEARCH("\\w", 0, p, 0, m) == 0);
        CHECK(SEARCH("\\W", 0, p, 0, m) == 1);
    }
    const char *space_yes = " \t\n\r\f\v";
    for (const char *p = space_yes; *p; p++) {
        CHECK(SEARCH("\\s", 0, p, 0, m) == 1);
        CHECK(SEARCH("\\S", 0, p, 0, m) == 0);
    }
    CHECK(SEARCH("\\s", 0, "a", 0, m) == 0);
    CHECK(SEARCH("\\S", 0, "a", 0, m) == 1);
    for (char c = '0'; c <= '9'; c++) {
        char t[1] = {c};
        CHECK(SEARCH_LEN("\\d", 0, t, 1, 0, m) == 1);
    }
    CHECK(SEARCH("\\d", 0, "a", 0, m) == 0);
    CHECK(SEARCH("\\D", 0, "5", 0, m) == 0);
    CHECK(SEARCH("\\D", 0, "a", 0, m) == 1);

    /* High bytes are non-word, non-digit, non-space. */
    const char hi = (char)0xff;
    CHECK(SEARCH_LEN("\\W", 0, &hi, 1, 0, m) == 1);
    CHECK(SEARCH_LEN("\\D", 0, &hi, 1, 0, m) == 1);
    CHECK(SEARCH_LEN("\\S", 0, &hi, 1, 0, m) == 1);
    CHECK(SEARCH_LEN("[^a]", 0, &hi, 1, 0, m) == 1);
    const char nul = '\0';
    CHECK(SEARCH_LEN("\\W", 0, &nul, 1, 0, m) == 1);
    CHECK(SEARCH_LEN("\\S", 0, &nul, 1, 0, m) == 1);
    CHECK(SEARCH_LEN("[^a]", 0, &nul, 1, 0, m) == 1);

    /* Case-insensitive classes fold ASCII letters before negation. */
    CHECK(SEARCH("[a-c]+", MR_FLAG_ICASE, "xABCy", 0, m) == 1 && SPAN(m.groups[0], 1, 4));
    CHECK(SEARCH("[A-C]+", MR_FLAG_ICASE, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("[^a]+", MR_FLAG_ICASE, "aAbB", 0, m) == 1 && SPAN(m.groups[0], 2, 4));
    CHECK(SEARCH("[^a-z]+", MR_FLAG_ICASE, "Ab5", 0, m) == 1 && SPAN(m.groups[0], 2, 3));
    CHECK(SEARCH("[a-z]+", 0, "ABC", 0, m) == 0);
    CHECK(SEARCH("[A-Z]+", 0, "abc", 0, m) == 0);

    /* No Unicode folding of high bytes under ICASE (Python bytes behavior). */
    const char pat_c9[] = {(char)0xc9};
    mr_regex *re = compile_bytes_expect(pat_c9, 1, MR_FLAG_ICASE, __LINE__);
    if (re) {
        const char e9 = (char)0xe9;
        CHECK(search_re(re, &e9, 1, 0, &m, __LINE__) == 0);
        mr_free(re);
    }
    const char pat_range[] = "[\xC0-\xDF]";
    re = compile_bytes_expect(pat_range, sizeof pat_range - 1, MR_FLAG_ICASE, __LINE__);
    if (re) {
        const char e9 = (char)0xe9;
        CHECK(search_re(re, &e9, 1, 0, &m, __LINE__) == 0);
        mr_free(re);
    }
}

/* ------------------------------------------------------------------ */
/* Quantifiers (greedy and lazy)                                       */
/* ------------------------------------------------------------------ */

static void test_quantifiers(void)
{
    g_current = "quantifiers";
    mr_match m;

    CHECK(SEARCH("a*", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("a*", 0, "bbb", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a*", 0, "", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a+", 0, "baaa", 0, m) == 1 && SPAN(m.groups[0], 1, 4));
    CHECK(SEARCH("a+", 0, "bbb", 0, m) == 0);
    CHECK(SEARCH("a?", 0, "a", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("a?", 0, "b", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a*", 0, "aaa", 1, m) == 1 && SPAN(m.groups[0], 1, 3));
    CHECK(SEARCH("a*", 0, "aaa", 3, m) == 1 && SPAN(m.groups[0], 3, 3));

    CHECK(SEARCH("a{2}", 0, "aaab", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a{2}", 0, "aab", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a{2}", 0, "a", 0, m) == 0);
    CHECK(SEARCH("a{2}", 0, "aaaa", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a{2,}", 0, "aaaa", 0, m) == 1 && SPAN(m.groups[0], 0, 4));
    CHECK(SEARCH("a{2,}", 0, "baaa", 0, m) == 1 && SPAN(m.groups[0], 1, 4));
    CHECK(SEARCH("a{2,}", 0, "a", 0, m) == 0);
    CHECK(SEARCH("a{2,3}", 0, "aaaa", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("a{2,3}?", 0, "aaaa", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a{2,}?", 0, "aaaa", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a{0}", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a{0,2}", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a{0,2}?", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a{0,2}b", 0, "aaab", 0, m) == 1 && SPAN(m.groups[0], 1, 4));

    /* Lazy variants. */
    CHECK(SEARCH("a+?", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("a*?", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a??", 0, "a", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a??a", 0, "a", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("a*?a", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("a+?a", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a{1,3}?a", 0, "aaa", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a*?b", 0, "aaab", 0, m) == 1 && SPAN(m.groups[0], 0, 4));
    CHECK(SEARCH("a+?b", 0, "aaab", 0, m) == 1 && SPAN(m.groups[0], 0, 4));
    CHECK(SEARCH("a??b", 0, "ab", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("<.*?>", 0, "<a><b>", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("<.*>", 0, "<a><b>", 0, m) == 1 && SPAN(m.groups[0], 0, 6));

    /* Quantified groups and non-capturing groups. */
    CHECK(SEARCH("(ab){2}", 0, "ababab", 0, m) == 1 && SPAN(m.groups[0], 0, 4));
    CHECK(SEARCH("(?:ab){2,}", 0, "ababab", 0, m) == 1 && SPAN(m.groups[0], 0, 6));
    CHECK(SEARCH("(ab){1,2}?", 0, "ababab", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("(a|b){2,4}", 0, "abba", 0, m) == 1 && SPAN(m.groups[0], 0, 4));
    CHECK(SEARCH("(?:a|b)*c", 0, "abac", 0, m) == 1 && SPAN(m.groups[0], 0, 4));
    CHECK(SEARCH("x(ab)*y", 0, "xababy", 0, m) == 1 && SPAN(m.groups[0], 0, 6));

    /* Python-compatible bounded nullable repeats. */
    CHECK(SEARCH("(a?){2}", 0, "a", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 1);
    CHECK_SPAN(m.groups[1], 1, 1);
    CHECK(SEARCH("(a?){2,3}", 0, "a", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 1);
    CHECK_SPAN(m.groups[1], 1, 1);

    /* a{1000} on 1000, 999 and 1001 bytes. */
    char *text = malloc(1001);
    CHECK(text != NULL);
    if (text) {
        memset(text, 'a', 1001);
        CHECK(SEARCH_LEN("a{1000}", 0, text, 1001, 0, m) == 1);
        CHECK_SPAN(m.groups[0], 0, 1000);
        mr_regex *re = COMPILE("a{1000}b?", 0);
        if (re) {
            CHECK(search_re(re, text, 999, 0, &m, __LINE__) == 0);
            CHECK(search_re(re, text, 1000, 0, &m, __LINE__) == 1);
            CHECK_SPAN(m.groups[0], 0, 1000);
            CHECK(search_re(re, text, 1001, 0, &m, __LINE__) == 1);
            CHECK_SPAN(m.groups[0], 0, 1000);
            mr_free(re);
        }
        free(text);
    }
}

/* ------------------------------------------------------------------ */
/* Alternation, precedence, groups, captures                           */
/* ------------------------------------------------------------------ */

static void test_alternation(void)
{
    g_current = "alternation";
    mr_match m;

    CHECK(SEARCH("ab|cd", 0, "xcdab", 0, m) == 1 && SPAN(m.groups[0], 1, 3));
    CHECK(SEARCH("a(b|c)d", 0, "acd", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK_SPAN(m.groups[1], 1, 2);
    CHECK(SEARCH("ab|a", 0, "ab", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a|ab", 0, "ab", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("a|ab", 0, "xab", 0, m) == 1 && SPAN(m.groups[0], 1, 2));
    CHECK(SEARCH("a|bc|def", 0, "zzdefbc", 0, m) == 1 && SPAN(m.groups[0], 2, 5));
    CHECK(SEARCH("(a|ab)c", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK_SPAN(m.groups[1], 0, 2);
    CHECK(SEARCH("(?:a|ab)c", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("(ab|a)(c|bc)", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK_SPAN(m.groups[1], 0, 2);
    CHECK_SPAN(m.groups[2], 2, 3);
    CHECK(SEARCH("(a|b)*c", 0, "abac", 0, m) == 1 && SPAN(m.groups[0], 0, 4));
    CHECK_SPAN(m.groups[1], 2, 3);
    CHECK(SEARCH("(a|b)+?", 0, "abba", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("(?:ab|cd)+?", 0, "abcdab", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("a|b|c", 0, "c", 0, m) == 1 && SPAN(m.groups[0], 0, 1));

    /* Empty alternatives and groups. */
    CHECK(SEARCH("a|", 0, "a", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("a|", 0, "b", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("|a", 0, "a", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("(?:)", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("(?:)*", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a||b", 0, "b", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("a||b", 0, "x", 0, m) == 1 && SPAN(m.groups[0], 0, 0));

    mr_regex *re = COMPILE("|a", 0);
    if (re) {
        CHECK(mr_fullmatch(re, "a", 1, &m) == 1);
        CHECK_SPAN_MSG(m.groups[0], 0, 1);
        CHECK(mr_fullmatch(re, "", 0, &m) == 1);
        CHECK_SPAN_MSG(m.groups[0], 0, 0);
        mr_free(re);
    }
}

static void test_groups(void)
{
    g_current = "groups";
    mr_match m;

    CHECK(SEARCH("(a)(b)", 0, "ab", 0, m) == 1);
    CHECK(m.ngroups == 2);
    CHECK_SPAN(m.groups[0], 0, 2);
    CHECK_SPAN(m.groups[1], 0, 1);
    CHECK_SPAN(m.groups[2], 1, 2);

    CHECK(SEARCH("(a(b))c", 0, "xxabc", 0, m) == 1);
    CHECK(m.ngroups == 2);
    CHECK_SPAN(m.groups[0], 2, 5);
    CHECK_SPAN(m.groups[1], 2, 4);
    CHECK_SPAN(m.groups[2], 3, 4);

    CHECK(SEARCH("(a)?b", 0, "b", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 1);
    CHECK_UNSET(m.groups[1]);
    CHECK(SEARCH("(a)?b", 0, "ab", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 2);
    CHECK_SPAN(m.groups[1], 0, 1);

    CHECK(SEARCH("(a)|(b)", 0, "b", 0, m) == 1);
    CHECK_UNSET(m.groups[1]);
    CHECK_SPAN(m.groups[2], 0, 1);
    CHECK(SEARCH("(a)|(b)", 0, "a", 0, m) == 1);
    CHECK_SPAN(m.groups[1], 0, 1);
    CHECK_UNSET(m.groups[2]);

    /* Captures from earlier iterations are retained when a later iteration
     * does not participate; the last participating capture wins. */
    CHECK(SEARCH("((a)|b)*", 0, "ab", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 2);
    CHECK_SPAN(m.groups[1], 1, 2);
    CHECK_SPAN(m.groups[2], 0, 1);
    CHECK(SEARCH("((a)|(b))*", 0, "ab", 0, m) == 1);
    CHECK_SPAN(m.groups[1], 1, 2);
    CHECK_SPAN(m.groups[2], 0, 1);
    CHECK_SPAN(m.groups[3], 1, 2);
    CHECK(SEARCH("((a)?b)*", 0, "abb", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 3);
    CHECK_SPAN(m.groups[1], 2, 3);
    CHECK_SPAN(m.groups[2], 0, 1);
    CHECK(SEARCH("(a|b)*", 0, "ab", 0, m) == 1);
    CHECK_SPAN(m.groups[1], 1, 2);
    CHECK(SEARCH("(a|b)*?", 0, "ab", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 0);
    CHECK_UNSET(m.groups[1]);
    CHECK(SEARCH("(a(b)?)+", 0, "aba", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 3);
    CHECK_SPAN(m.groups[1], 2, 3);
    CHECK_SPAN(m.groups[2], 1, 2); /* retained from the "ab" iteration */

    /* Captures are reported even for zero-length participating groups. */
    CHECK(SEARCH("()", 0, "ab", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 0);
    CHECK_SPAN(m.groups[1], 0, 0);
    CHECK(SEARCH("(a*)", 0, "b", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 0);
    CHECK_SPAN(m.groups[1], 0, 0);
    CHECK(SEARCH("(a*)", 0, "aa", 0, m) == 1);
    CHECK_SPAN(m.groups[1], 0, 2);

    /* Zero-count repetition leaves groups unset. */
    CHECK(SEARCH("(a){0}", 0, "a", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 0);
    CHECK_UNSET(m.groups[1]);
    CHECK(SEARCH("((a)|b){0}", 0, "ab", 0, m) == 1);
    CHECK_UNSET(m.groups[1]);
    CHECK_UNSET(m.groups[2]);
    CHECK(SEARCH("(a){0}b", 0, "b", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 1);
    CHECK_UNSET(m.groups[1]);

    /* Bounded repeats over optional captures (Python-compatible). */
    CHECK(SEARCH("(a?){2}", 0, "a", 0, m) == 1);
    CHECK_SPAN(m.groups[1], 1, 1);
    CHECK(SEARCH("(a?){2,3}", 0, "a", 0, m) == 1);
    CHECK_SPAN(m.groups[1], 1, 1);
    CHECK(SEARCH("(a?){0,3}", 0, "", 0, m) == 1);
    CHECK_SPAN(m.groups[1], 0, 0);

    mr_regex *re = COMPILE("(a)(b)?(?:(c)|(d))?", 0);
    if (re) {
        CHECK(mr_group_count(re) == 4);
        CHECK(search_re(re, "ab", 2, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 0, 2);
        CHECK_SPAN(m.groups[1], 0, 1);
        CHECK_SPAN(m.groups[2], 1, 2);
        CHECK_UNSET(m.groups[3]);
        CHECK_UNSET(m.groups[4]);
        mr_free(re);
    }
}

/* Documented differences from Python's backtracking engine. */
static void test_nullable_repeat_semantics(void)
{
    g_current = "nullable_repeat_semantics";
    mr_match m;

    /* Whole span for a nullable loop can be longer than Python's: Python
     * stops the loop after an empty iteration, the Pike VM explores the
     * non-empty alternative because the loop-back path is dead. */
    CHECK(SEARCH("(|a)*", 0, "a", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 1);
    CHECK_SPAN(m.groups[1], 0, 1);

    /* Python performs a final empty iteration and overwrites the capture;
     * the Pike VM keeps the capture from the last consuming iteration. */
    CHECK(SEARCH("(a*)*", 0, "a", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 1);
    CHECK_SPAN(m.groups[1], 0, 1);
    CHECK(SEARCH("(a?)*", 0, "b", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 0);
    CHECK_UNSET(m.groups[1]);
    CHECK(SEARCH("(a|)*", 0, "b", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 0);
    CHECK_UNSET(m.groups[1]);
    CHECK(SEARCH("(|a)*b", 0, "ab", 0, m) == 1);
    CHECK_SPAN(m.groups[0], 0, 2);
    CHECK_SPAN(m.groups[1], 0, 1);
}

/* ------------------------------------------------------------------ */
/* Anchors                                                             */
/* ------------------------------------------------------------------ */

static void test_anchors(void)
{
    g_current = "anchors";
    mr_match m;

    CHECK(SEARCH("^abc", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("^abc", 0, "xabc", 0, m) == 0);
    CHECK(SEARCH("^abc", 0, "abc", 1, m) == 0);
    CHECK(SEARCH("abc$", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("abc$", 0, "abc\n", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("abc$", 0, "abc\nx", 0, m) == 0);
    CHECK(SEARCH("abc$", 0, "abc\n\n", 0, m) == 0);
    CHECK(SEARCH("^$", 0, "", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("^$", 0, "a", 0, m) == 0);
    /* Without MULTILINE, $ also matches before a final newline. */
    CHECK(SEARCH("^$", 0, "\n", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("^$", MR_FLAG_MULTILINE, "\n", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("^$", MR_FLAG_MULTILINE, "\n", 1, m) == 1 && SPAN(m.groups[0], 1, 1));

    /* $ matches at end, or before a final '\n' (Python behavior). */
    CHECK(SEARCH("$", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 3, 3));
    CHECK(SEARCH("$", 0, "abc\n", 0, m) == 1 && SPAN(m.groups[0], 3, 3));
    CHECK(SEARCH("$", 0, "abc\n\n", 0, m) == 1 && SPAN(m.groups[0], 4, 4));
    CHECK(SEARCH("$", 0, "", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("^", 0, "abc", 0, m) == 1 && SPAN(m.groups[0], 0, 0));
    CHECK(SEARCH("^", 0, "abc", 1, m) == 0);

    /* Anchors in the middle of a pattern can only match at boundaries. */
    CHECK(SEARCH("a^b", 0, "ab", 0, m) == 0);
    CHECK(SEARCH("a$b", 0, "ab", 0, m) == 0);
    CHECK(SEARCH("a^", 0, "a", 0, m) == 0);
    CHECK(SEARCH("$a", 0, "a", 0, m) == 0);

    /* Multiline line boundaries. */
    CHECK(SEARCH("^b", MR_FLAG_MULTILINE, "a\nb", 0, m) == 1 && SPAN(m.groups[0], 2, 3));
    CHECK(SEARCH("^b", 0, "a\nb", 0, m) == 0);
    CHECK(SEARCH("a$", MR_FLAG_MULTILINE, "a\nb", 0, m) == 1 && SPAN(m.groups[0], 0, 1));
    CHECK(SEARCH("b$", MR_FLAG_MULTILINE, "a\nb", 0, m) == 1 && SPAN(m.groups[0], 2, 3));
    CHECK(SEARCH("a$", 0, "a\nb", 0, m) == 0);
    CHECK(SEARCH("^a", MR_FLAG_MULTILINE, "a\na", 1, m) == 1 && SPAN(m.groups[0], 2, 3));
    CHECK(SEARCH("^a", 0, "a\na", 1, m) == 0);
    CHECK(SEARCH("(^a|b$)", MR_FLAG_MULTILINE, "x\na\nb\nx", 0, m) == 1);
    CHECK_SPAN_MSG(m.groups[0], 2, 3);
    CHECK_SPAN(m.groups[1], 2, 3);
    CHECK(SEARCH("(^a|b$)", MR_FLAG_MULTILINE, "x\na\nb\nx", 5, m) == 0);

    /* NEWLINE handling with repeated anchor-bearing alternatives. */
    CHECK(SEARCH("(?:^x|y$)", MR_FLAG_MULTILINE, "ax\nx\ny", 0, m) == 1);
    CHECK_SPAN_MSG(m.groups[0], 3, 4);

    /* ^ and $ combined with repetition and alternation. */
    CHECK(SEARCH("(?:^|a)+", MR_FLAG_MULTILINE, "aa", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
    CHECK(SEARCH("(?:$|a)+", MR_FLAG_MULTILINE, "aa", 0, m) == 1 && SPAN(m.groups[0], 0, 2));
}

/* ------------------------------------------------------------------ */
/* Case-insensitivity and dotall                                       */
/* ------------------------------------------------------------------ */

static void test_icase_dotall(void)
{
    g_current = "icase_dotall";
    mr_match m;

    CHECK(SEARCH("abc", MR_FLAG_ICASE, "xxABCyy", 0, m) == 1 && SPAN(m.groups[0], 2, 5));
    CHECK(SEARCH("aBc", MR_FLAG_ICASE, "AbC", 0, m) == 1 && SPAN(m.groups[0], 0, 3));
    CHECK(SEARCH("abc", 0, "ABC", 0, m) == 0);
    CHECK(SEARCH("(abc)+", MR_FLAG_ICASE, "ABCabcAbC", 0, m) == 1 && SPAN(m.groups[0], 0, 9));
    CHECK_SPAN(m.groups[1], 6, 9);
    CHECK(SEARCH("\\w+", MR_FLAG_ICASE, "AbC_12", 0, m) == 1 && SPAN(m.groups[0], 0, 6));
    CHECK(SEARCH("[^a]+", MR_FLAG_ICASE, "aAbB", 0, m) == 1 && SPAN(m.groups[0], 2, 4));
    CHECK(SEARCH("[a-z]+", MR_FLAG_ICASE, "123ABCxyz", 0, m) == 1 && SPAN(m.groups[0], 3, 9));
    CHECK(SEARCH("\\d+", MR_FLAG_ICASE, "123", 0, m) == 1 && SPAN(m.groups[0], 0, 3));

    /* High bytes are not case-folded. */
    const char pat[] = {(char)0xc9};
    mr_regex *re = compile_bytes_expect(pat, 1, MR_FLAG_ICASE, __LINE__);
    if (re) {
        const char t[] = {(char)0xe9};
        CHECK(search_re(re, t, 1, 0, &m, __LINE__) == 0);
        mr_free(re);
    }

    /* Dotall on its own and combined with the other flags. */
    CHECK(SEARCH("a.b", MR_FLAG_DOTALL | MR_FLAG_ICASE, "A\nB", 0, m) == 1);
    CHECK_SPAN_MSG(m.groups[0], 0, 3);
    CHECK(SEARCH("a.b", MR_FLAG_ICASE, "A\nB", 0, m) == 0);
    CHECK(SEARCH("^a.b$", MR_FLAG_DOTALL | MR_FLAG_MULTILINE, "x\na\nb\ny", 0, m) == 1);
    CHECK_SPAN_MSG(m.groups[0], 2, 5);
    CHECK(SEARCH("^a.b$", MR_FLAG_DOTALL, "x\na\nb\ny", 0, m) == 0);
}

/* ------------------------------------------------------------------ */
/* Find-all iteration and fullmatch                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    size_t count;
    int bad;
    size_t limit;
    size_t stop_after;
    int stop_hit;
    mr_span spans[64];
    mr_span group0_span[64];
    mr_span group1_span[64];
    int has_group1[64];
} Collect;

static int collect_cb(const mr_match *m, void *ctx)
{
    Collect *c = ctx;
    if (c->count < 64) {
        c->spans[c->count] = m->groups[0];
        if (m->ngroups >= 1) {
            c->group1_span[c->count] = m->groups[1];
            c->has_group1[c->count] = 1;
        }
    }
    c->count++;
    if (c->stop_after && c->count >= c->stop_after) {
        c->stop_hit = 1;
        return 1;
    }
    return 0;
}

static void test_find_all(void)
{
    g_current = "find_all";
    static const struct {
        const char *pat;
        unsigned flags;
        const char *text;
        size_t n;
        size_t spans[16][2];
    } cases[] = {
        {"a*", 0, "ba", 3, {{0, 0}, {1, 2}, {2, 2}}},
        {"a*", 0, "aaa", 2, {{0, 3}, {3, 3}}},
        {"a*", 0, "", 1, {{0, 0}}},
        {"a*", 0, "ab", 3, {{0, 1}, {1, 1}, {2, 2}}},
        {"a*", 0, "bbb", 4, {{0, 0}, {1, 1}, {2, 2}, {3, 3}}},
        {"a*?", 0, "aa", 5, {{0, 0}, {0, 1}, {1, 1}, {1, 2}, {2, 2}}},
        {"a??", 0, "aa", 5, {{0, 0}, {0, 1}, {1, 1}, {1, 2}, {2, 2}}},
        {"|a", 0, "a", 3, {{0, 0}, {0, 1}, {1, 1}}},
        {"(?:|ab)", 0, "ab", 3, {{0, 0}, {0, 2}, {2, 2}}},
        {"b*?", 0, "ab", 4, {{0, 0}, {1, 1}, {1, 2}, {2, 2}}},
        {"(?:b*?|a)", 0, "ab", 5, {{0, 0}, {0, 1}, {1, 1}, {1, 2}, {2, 2}}},
        {"()", 0, "ab", 3, {{0, 0}, {1, 1}, {2, 2}}},
        {"a*?", 0, "aaa", 7, {{0, 0}, {0, 1}, {1, 1}, {1, 2}, {2, 2}, {2, 3}, {3, 3}}},
        {"abc", 0, "xxabcxxabc", 2, {{2, 5}, {7, 10}}},
        {"abc", 0, "xxx", 0, {{0, 0}}},
        {"^", MR_FLAG_MULTILINE, "a\nb\n", 3, {{0, 0}, {2, 2}, {4, 4}}},
        {"$", MR_FLAG_MULTILINE, "a\nb\n", 3, {{1, 1}, {3, 3}, {4, 4}}},
        {"^a", MR_FLAG_MULTILINE, "a\na", 2, {{0, 1}, {2, 3}}},
        {"a*?b", 0, "aab", 1, {{0, 3}}},
        {"", 0, "abc", 4, {{0, 0}, {1, 1}, {2, 2}, {3, 3}}},
        {"", 0, "", 1, {{0, 0}}},
        {"(a)+", 0, "aa", 1, {{0, 2}}},
        {"a+", 0, "baaa", 1, {{1, 4}}},
    };

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        mr_regex *re = COMPILE(cases[i].pat, cases[i].flags);
        if (!re)
            continue;
        Collect c;
        memset(&c, 0, sizeof c);
        size_t n = mr_find_all(re, cases[i].text, strlen(cases[i].text),
                               collect_cb, &c);
        CHECK(n != MR_UNSET);
        CHECK(n == c.count);
        CHECK(c.count == cases[i].n);
        CHECK(c.count <= 64);
        for (size_t k = 0; k < c.count && k < cases[i].n && k < 64; k++) {
            if (c.spans[k].start != cases[i].spans[k][0] ||
                c.spans[k].end != cases[i].spans[k][1]) {
                g_checks++;
                g_failures++;
                fprintf(stderr, "FAIL find_all case %zu (/%s/): match %zu is [%zu,%zu), want [%zu,%zu)\n",
                        i, cases[i].pat, k, c.spans[k].start, c.spans[k].end,
                        cases[i].spans[k][0], cases[i].spans[k][1]);
            } else {
                g_checks++;
            }
        }
        mr_free(re);
    }

    /* Capture groups through find-all. */
    mr_regex *re = COMPILE("(|a)", 0);
    if (re) {
        Collect c;
        memset(&c, 0, sizeof c);
        CHECK(mr_find_all(re, "a", 1, collect_cb, &c) == 3);
        CHECK(c.count == 3);
        CHECK_SPAN(c.spans[0], 0, 0);
        CHECK_SPAN(c.group1_span[0], 0, 0);
        CHECK_SPAN(c.spans[1], 0, 1);
        CHECK_SPAN(c.group1_span[1], 0, 1);
        CHECK_SPAN(c.spans[2], 1, 1);
        CHECK_SPAN(c.group1_span[2], 1, 1);
        mr_free(re);
    }
    re = COMPILE("(a)+", 0);
    if (re) {
        Collect c;
        memset(&c, 0, sizeof c);
        CHECK(mr_find_all(re, "aaa", 3, collect_cb, &c) == 1);
        CHECK_SPAN(c.spans[0], 0, 3);
        CHECK_SPAN(c.group1_span[0], 2, 3);
        mr_free(re);
    }
    re = COMPILE("a?", 0);
    if (re) {
        Collect c;
        memset(&c, 0, sizeof c);
        CHECK(mr_find_all(re, "ba", 2, collect_cb, &c) == 3);
        CHECK(c.count == 3);
        CHECK_SPAN(c.spans[0], 0, 0);
        CHECK_SPAN(c.spans[1], 1, 2);
        CHECK_SPAN(c.spans[2], 2, 2);
        /* Early stop after the first match. */
        memset(&c, 0, sizeof c);
        c.stop_after = 1;
        CHECK(mr_find_all(re, "baba", 4, collect_cb, &c) == 1);
        CHECK(c.stop_hit == 1);
        CHECK(c.count == 1);
        mr_free(re);
    }

    /* Invalid arguments. */
    re = COMPILE("a", 0);
    if (re) {
        CHECK(mr_find_all(NULL, "a", 1, collect_cb, &(Collect){0}) == MR_UNSET);
        CHECK(mr_find_all(re, "a", 1, NULL, NULL) == MR_UNSET);
        CHECK(mr_find_all(re, NULL, 3, collect_cb, &(Collect){0}) == MR_UNSET);
        Collect c;
        memset(&c, 0, sizeof c);
        CHECK(mr_find_all(re, NULL, 0, collect_cb, &c) == 0);
        mr_free(re);
    }
}

static void test_fullmatch(void)
{
    g_current = "fullmatch";
    mr_match m;

    mr_regex *re = COMPILE("a|ab", 0);
    if (re) {
        CHECK(mr_fullmatch(re, "ab", 2, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 2);
        CHECK(mr_fullmatch(re, "a", 1, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 1);
        CHECK(mr_fullmatch(re, "abc", 3, &m) == 0);
        CHECK_UNSET(m.groups[0]);
        CHECK(mr_fullmatch(re, "b", 1, NULL) == 0);
        mr_free(re);
    }
    re = COMPILE("a*", 0);
    if (re) {
        CHECK(mr_fullmatch(re, "aaa", 3, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 3);
        CHECK(mr_fullmatch(re, "b", 1, &m) == 0);
        CHECK(mr_fullmatch(re, "", 0, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 0);
        CHECK(mr_fullmatch(re, NULL, 0, &m) == 1);
        mr_free(re);
    }
    re = COMPILE("a$", 0);
    if (re) {
        CHECK(mr_fullmatch(re, "a", 1, &m) == 1);
        CHECK(mr_fullmatch(re, "a\n", 2, &m) == 0);
        mr_free(re);
    }
    re = COMPILE("^a$", 0);
    if (re) {
        CHECK(mr_fullmatch(re, "a", 1, &m) == 1);
        CHECK(mr_fullmatch(re, "aa", 2, &m) == 0);
        mr_free(re);
    }
    re = COMPILE("(a)(b)?", 0);
    if (re) {
        CHECK(mr_fullmatch(re, "a", 1, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 1);
        CHECK_SPAN(m.groups[1], 0, 1);
        CHECK_UNSET(m.groups[2]);
        CHECK(mr_fullmatch(re, "ab", 2, &m) == 1);
        CHECK_SPAN(m.groups[1], 0, 1);
        CHECK_SPAN(m.groups[2], 1, 2);
        mr_free(re);
    }
    re = COMPILE("(ab|a)(b?)", 0);
    if (re) {
        CHECK(mr_fullmatch(re, "ab", 2, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 2);
        CHECK_SPAN(m.groups[1], 0, 2);
        CHECK_SPAN(m.groups[2], 2, 2);
        mr_free(re);
    }
    re = COMPILE("(a|ab)c", 0);
    if (re) {
        CHECK(mr_fullmatch(re, "abc", 3, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 3);
        CHECK_SPAN(m.groups[1], 0, 2);
        CHECK(mr_fullmatch(re, "ab", 2, &m) == 0);
        mr_free(re);
    }
    re = COMPILE("a", 0);
    if (re) {
        CHECK(mr_fullmatch(re, NULL, 2, &m) == -1);
        CHECK(mr_fullmatch(NULL, "a", 1, &m) == -1);
        mr_free(re);
    }
}

/* ------------------------------------------------------------------ */
/* Offsets, API edge cases, ownership                                  */
/* ------------------------------------------------------------------ */

static void test_api(void)
{
    g_current = "api";
    mr_match m;

    mr_regex *re = COMPILE("aa", 0);
    if (re) {
        CHECK(search_re(re, "aaaa", 4, 0, &m, __LINE__) == 1 && SPAN(m.groups[0], 0, 2));
        CHECK(search_re(re, "aaaa", 4, 1, &m, __LINE__) == 1 && SPAN(m.groups[0], 1, 3));
        CHECK(search_re(re, "aaaa", 4, 2, &m, __LINE__) == 1 && SPAN(m.groups[0], 2, 4));
        CHECK(search_re(re, "aaaa", 4, 3, &m, __LINE__) == 0);
        CHECK_UNSET(m.groups[0]);
        CHECK(search_re(re, "aaaa", 4, 4, &m, __LINE__) == 0);
        CHECK(mr_search(re, "aaaa", 4, 5, &m) == -1);
        CHECK(mr_search(re, "aaaa", 4, 0, NULL) == 1);
        CHECK(mr_search(NULL, "aaaa", 4, 0, &m) == -1);
        CHECK(mr_search(re, NULL, 2, 0, &m) == -1);
        CHECK(mr_group_count(re) == 0);
        CHECK(mr_flags(re) == 0);
        mr_free(re);
    }

    re = COMPILE("^a", MR_FLAG_MULTILINE | MR_FLAG_ICASE);
    if (re) {
        CHECK(mr_group_count(re) == 0);
        CHECK(mr_flags(re) == (MR_FLAG_MULTILINE | MR_FLAG_ICASE));
        CHECK(search_re(re, "x\na", 3, 0, &m, __LINE__) == 1 && SPAN(m.groups[0], 2, 3));
        CHECK(search_re(re, "x\na", 3, 1, &m, __LINE__) == 1 && SPAN(m.groups[0], 2, 3));
        CHECK(search_re(re, "x\nA", 3, 1, &m, __LINE__) == 1 && SPAN(m.groups[0], 2, 3));
        mr_free(re);
    }

    re = COMPILE("^a", 0);
    if (re) {
        CHECK(search_re(re, "aa", 2, 1, &m, __LINE__) == 0);
        CHECK(search_re(re, "aa", 2, 0, &m, __LINE__) == 1 && SPAN(m.groups[0], 0, 1));
        mr_free(re);
    }

    re = COMPILE("a$", 0);
    if (re) {
        CHECK(search_re(re, "aa", 2, 0, &m, __LINE__) == 1 && SPAN(m.groups[0], 1, 2));
        CHECK(search_re(re, "aa", 2, 1, &m, __LINE__) == 1 && SPAN(m.groups[0], 1, 2));
        CHECK(search_re(re, "aa", 2, 2, &m, __LINE__) == 0);
        CHECK(search_re(re, "a\n", 2, 0, &m, __LINE__) == 1 && SPAN(m.groups[0], 0, 1));
        CHECK(search_re(re, "a\nb", 3, 0, &m, __LINE__) == 0);
        mr_free(re);
    }

    /* Empty text and NULL text with length 0. */
    re = COMPILE("a*", 0);
    if (re) {
        CHECK(search_re(re, NULL, 0, 0, &m, __LINE__) == 1 && SPAN(m.groups[0], 0, 0));
        CHECK(search_re(re, "", 0, 0, &m, __LINE__) == 1 && SPAN(m.groups[0], 0, 0));
        CHECK(mr_search(re, NULL, 0, 1, &m) == -1);
        mr_free(re);
    }

    /* MR_SEARCH_ADVANCE behavior via mr_search_ex. */
    re = COMPILE("a*?", 0);
    if (re) {
        CHECK(mr_search_ex(re, "aa", 2, 0, 0, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 0);
        CHECK(mr_search_ex(re, "aa", 2, 0, MR_SEARCH_ADVANCE, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 1);
        CHECK(mr_search_ex(re, "aa", 2, 1, MR_SEARCH_ADVANCE, &m) == 1);
        CHECK_SPAN(m.groups[0], 1, 2);
        CHECK(mr_search_ex(re, "aa", 2, 2, MR_SEARCH_ADVANCE, &m) == 0);
        CHECK(mr_search_ex(re, "aa", 2, 0, 0x80u, &m) == -1);
        CHECK(mr_search_ex(re, "aa", 2, 3, 0, &m) == -1);
        mr_free(re);
    }
    re = COMPILE("|a", 0);
    if (re) {
        CHECK(mr_search_ex(re, "a", 1, 0, 0, &m) == 1 && SPAN(m.groups[0], 0, 0));
        CHECK(mr_search_ex(re, "a", 1, 0, MR_SEARCH_ADVANCE, &m) == 1);
        CHECK_SPAN(m.groups[0], 0, 1);
        mr_free(re);
    }

    /* Compile argument validation and err == NULL. */
    mr_regex *sentinel = (mr_regex *)(uintptr_t)1;
    mr_error err;
    memset(&err, 0, sizeof err);
    CHECK(mr_compile("a", 1, 0, NULL, &err) == MR_ERR_INVALID_ARG);
    CHECK(err.code == MR_ERR_INVALID_ARG);
    CHECK(mr_compile(NULL, 1, 0, &sentinel, &err) == MR_ERR_INVALID_ARG);
    CHECK(sentinel == NULL);
    CHECK(mr_compile("a", 1, 0x80000000u, &sentinel, &err) == MR_ERR_UNSUPPORTED);
    CHECK(sentinel == NULL);
    CHECK(mr_compile("a", 1, 0, &sentinel, NULL) == MR_OK && sentinel != NULL);
    mr_free(sentinel);
    sentinel = (mr_regex *)(uintptr_t)1;
    CHECK(mr_compile("*", 1, 0, &sentinel, NULL) == MR_ERR_SYNTAX);
    CHECK(sentinel == NULL);
    CHECK(mr_compile(NULL, 0, 0, &sentinel, &err) == MR_OK && sentinel != NULL);
    if (sentinel != NULL && sentinel != (mr_regex *)(uintptr_t)1) {
        mr_free(sentinel);
    }
    CHECK(mr_compile("", 0, MR_FLAG_ALL, &sentinel, &err) == MR_OK);
    mr_free(sentinel);
    mr_free(NULL);
    CHECK(mr_group_count(NULL) == 0);
    CHECK(mr_flags(NULL) == 0);
    CHECK(mr_search(NULL, "a", 1, 0, &m) == -1);
    CHECK(mr_fullmatch(NULL, "a", 1, &m) == -1);
}

static void test_reuse_and_recompile(void)
{
    g_current = "reuse_and_recompile";
    mr_regex *re = COMPILE("(ab)+", 0);
    if (!re)
        return;
    static const struct {
        const char *text;
        int found;
        size_t s, e, gs, ge;
        int full;
    } cases[] = {
        {"abab", 1, 0, 4, 2, 4, 1},
        {"xxab", 1, 2, 4, 2, 4, 0},
        {"nope", 0, 0, 0, 0, 0, 0},
        {"ababab", 1, 0, 6, 4, 6, 1},
        {"", 0, 0, 0, 0, 0, 0},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        mr_match m;
        int r = search_re(re, cases[i].text, strlen(cases[i].text), 0, &m, __LINE__);
        CHECK(r == cases[i].found);
        if (r == 1) {
            CHECK_SPAN(m.groups[0], cases[i].s, cases[i].e);
            CHECK_SPAN(m.groups[1], cases[i].gs, cases[i].ge);
            CHECK(mr_fullmatch(re, cases[i].text, strlen(cases[i].text), &m) == cases[i].full);
        }
    }
    mr_free(re);

    /* Repeated compile/free cycles exercise all allocation cleanup paths. */
    for (int i = 0; i < 2000; i++) {
        mr_regex *r = NULL;
        mr_error err;
        const char *pat = (i % 3 == 0) ? "a(b|c)*d" : ((i % 3 == 1) ? "[z-a]" : "(?=x)");
        int rc = mr_compile(pat, strlen(pat), (unsigned)(i & 7), &r, &err);
        CHECK(rc == ((i % 3 == 0) ? MR_OK : (i % 3 == 1 ? MR_ERR_SYNTAX : MR_ERR_UNSUPPORTED)));
        if (rc == MR_OK) {
            mr_match m;
            CHECK(mr_search(r, "xxabcbcdyy", 10, 0, &m) == 1);
            CHECK_SPAN(m.groups[0], 2, 8);
            mr_free(r);
        } else {
            CHECK(r == NULL);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Linear-time behavior on catastrophic-backtracking patterns           */
/* ------------------------------------------------------------------ */

static void test_catastrophic_patterns(void)
{
    g_current = "catastrophic_patterns";
    double t0 = now_seconds();

    /* (a+)+$ on many a's followed by '!' must fail quickly. */
    {
        mr_regex *re = COMPILE("(a+)+$", 0);
        size_t n = 50000;
        char *text = malloc(n + 1);
        CHECK(re && text);
        if (re && text) {
            memset(text, 'a', n);
            text[n] = '!';
            mr_match m;
            CHECK(search_re(re, text, n + 1, 0, &m, __LINE__) == 0);
            text[n] = '\0';
            CHECK(search_re(re, text, n, 0, &m, __LINE__) == 1);
            CHECK_SPAN(m.groups[0], 0, n);
            CHECK_SPAN(m.groups[1], 0, n);
            free(text);
            mr_free(re);
        } else {
            free(text);
            mr_free(re);
        }
    }

    /* (a|aa)+$ is also exponential for backtracking engines. */
    {
        mr_regex *re = COMPILE("(a|aa)+$", 0);
        size_t n = 20000;
        char *text = malloc(n + 1);
        CHECK(re && text);
        if (re && text) {
            memset(text, 'a', n);
            text[n] = '!';
            mr_match m;
            CHECK(search_re(re, text, n + 1, 0, &m, __LINE__) == 0);
            free(text);
            mr_free(re);
        } else {
            free(text);
            mr_free(re);
        }
    }

    /* (a?){25}a{25}: Python's re takes seconds on 25 a's; here it is a
     * small NFA and finishes immediately. */
    {
        mr_regex *re = COMPILE("(a?){25}a{25}", 0);
        char text[51];
        CHECK(re != NULL);
        if (re) {
            memset(text, 'a', 50);
            mr_match m;
            CHECK(search_re(re, text, 25, 0, &m, __LINE__) == 1);
            CHECK_SPAN(m.groups[0], 0, 25);
            CHECK(search_re(re, text, 24, 0, &m, __LINE__) == 0);
            CHECK(search_re(re, text, 50, 0, &m, __LINE__) == 1);
            CHECK_SPAN(m.groups[0], 0, 50);
            CHECK_SPAN(m.groups[1], 24, 25);
            CHECK(search_re(re, text, 25, 0, &m, __LINE__) == 1);
            CHECK_SPAN(m.groups[0], 0, 25);
            CHECK_SPAN(m.groups[1], 0, 0);
            mr_free(re);
        }
    }

    /* Nested nullable loops: ((a*)*)*b never matches 'a'*N without b.
     * A backtracking engine can loop or explode here; the NFA is linear. */
    {
        mr_regex *re = COMPILE("((a*)*)*b", 0);
        size_t n = 5000;
        char *text = malloc(n);
        CHECK(re && text);
        if (re && text) {
            memset(text, 'a', n);
            mr_match m;
            CHECK(search_re(re, text, n, 0, &m, __LINE__) == 0);
            free(text);
            mr_free(re);
        } else {
            free(text);
            mr_free(re);
        }
    }

    /* (x+x+)+y with a long run of x's and no y. */
    {
        mr_regex *re = COMPILE("(x+x+)+y", 0);
        size_t n = 3000;
        char *text = malloc(n);
        CHECK(re && text);
        if (re && text) {
            memset(text, 'x', n);
            mr_match m;
            CHECK(search_re(re, text, n, 0, &m, __LINE__) == 0);
            free(text);
            mr_free(re);
        } else {
            free(text);
            mr_free(re);
        }
    }

    double elapsed = now_seconds() - t0;
    CHECK(elapsed < 5.0); /* expected to take milliseconds */
    printf("catastrophic-pattern suite finished in %.4f s\n", elapsed);
}

/* ------------------------------------------------------------------ */
/* Long inputs                                                         */
/* ------------------------------------------------------------------ */

static void test_long_inputs(void)
{
    g_current = "long_inputs";
    const size_t n = 300000;
    char *text = malloc(n);
    CHECK(text != NULL);
    if (!text)
        return;
    memset(text, 'x', n);
    memcpy(text + n - 6, "needle", 6);

    mr_match m;
    mr_regex *re = COMPILE("needle", 0);
    if (re) {
        CHECK(search_re(re, text, n, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], n - 6, n);
        CHECK(search_re(re, text, n, n - 5, &m, __LINE__) == 0);
        mr_free(re);
    }

    /* "needle" at the end: n[aeiou]+dl matches "needl". */
    re = COMPILE("n[aeiou]+dl", 0);
    if (re) {
        CHECK(search_re(re, text, n, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], n - 6, n - 1);
        /* Replace the final needle with x's and put one at offset 1000. */
        memset(text + n - 6, 'x', 6);
        memcpy(text + 1000, "needle", 6);
        CHECK(search_re(re, text, n, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 1000, 1005);
        mr_free(re);
    }

    /* Greedy .*needle spans from 0 through the single needle. */
    re = COMPILE(".*needle", 0);
    if (re) {
        CHECK(search_re(re, text, n, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 0, 1006);
        mr_free(re);
    }

    /* With every byte equal to 'x', x+$ spans the whole buffer. */
    memset(text + 1000, 'x', 6);
    re = COMPILE("x+$", 0);
    if (re) {
        CHECK(search_re(re, text, n, 0, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 0, n);
        CHECK(search_re(re, text, n, 1, &m, __LINE__) == 1);
        CHECK_SPAN(m.groups[0], 1, n);
        mr_free(re);
    }
    free(text);
}

/* ------------------------------------------------------------------ */
/* Randomized robustness (no crash, hang or invalid result)             */
/* ------------------------------------------------------------------ */

static uint32_t g_rng = 0x9e3779b9u;

static uint32_t rng_next(void)
{
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static int match_valid(const mr_match *m, size_t len)
{
    if (m->ngroups > MR_MAX_GROUPS)
        return 0;
    mr_span whole = m->groups[0];
    if (whole.start == MR_UNSET || whole.end == MR_UNSET ||
        whole.start > whole.end || whole.end > len)
        return 0;
    for (size_t g = 1; g <= m->ngroups; g++) {
        mr_span sp = m->groups[g];
        if (sp.start == MR_UNSET) {
            if (sp.end != MR_UNSET)
                return 0;
            continue;
        }
        if (sp.end == MR_UNSET || sp.start > sp.end || sp.end > len)
            return 0;
        if (sp.start < whole.start || sp.end > whole.end)
            return 0;
    }
    return 1;
}

typedef struct {
    size_t count;
    size_t len;
    int bad;
} FuzzCtx;

static int fuzz_cb(const mr_match *m, void *ctx)
{
    FuzzCtx *c = ctx;
    if (!match_valid(m, c->len))
        c->bad = 1;
    c->count++;
    /* At most one empty match per position plus one non-empty match at that
     * same position (e.g. pattern "|0" on "0" yields two matches at 0). */
    if (c->count > 2 * c->len + 1)
        c->bad = 1;
    return 0;
}

static void test_fuzzish(void)
{
    g_current = "fuzzish";
    static const unsigned char pool[] = {
        'a', 'b', 'c', '(', ')', '[', ']', '{', '}', '*', '+', '?', '|',
        '.', '^', '$', '\\', ',', '-', ':', '0', '1', '2', '9', 'd', 's',
        'w', 'D', 'S', 'W', '<', '>', '!', '=', 'P', '_', '\n', '\t',
        0x00, 0xff
    };
    static const unsigned char talpha[] = {
        'a', 'b', 'c', '0', ' ', '\n', 0x00, 0xff, ']', '('
    };
    enum { PATTERNS = 3000 };
    int compiled = 0, rejected = 0;
    size_t searches = 0, found = 0, findall_total = 0;

    for (int iter = 0; iter < PATTERNS; iter++) {
        unsigned char pat[32];
        size_t plen = rng_next() % 29;
        for (size_t i = 0; i < plen; i++)
            pat[i] = pool[rng_next() % (sizeof pool)];
        unsigned flags = rng_next() & 7u;

        mr_regex *re = NULL;
        mr_error err;
        memset(&err, 0, sizeof err);
        int rc = mr_compile((const char *)pat, plen, flags, &re, &err);
        g_checks++;
        if (rc != MR_OK) {
            rejected++;
            if (re != NULL || rc < MR_ERR_NOMEM || rc > MR_ERR_UNSUPPORTED ||
                err.code != rc || err.offset > plen || err.message[0] == '\0') {
                g_failures++;
                fprintf(stderr, "FAIL fuzzish: bad compile error rc=%d code=%d offset=%zu len=%zu\n",
                        rc, err.code, err.offset, plen);
            }
            continue;
        }
        compiled++;

        unsigned char text[40];
        size_t tlen = rng_next() % 33;
        for (size_t i = 0; i < tlen; i++)
            text[i] = talpha[rng_next() % sizeof talpha];
        size_t start = rng_next() % (tlen + 1);

        mr_match m;
        int sr = mr_search(re, (const char *)text, tlen, start, &m);
        searches++;
        if (sr < 0 || sr > 1 || (sr == 1 && (!match_valid(&m, tlen) || m.groups[0].start < start)) ||
            (sr == 0 && (m.groups[0].start != MR_UNSET || m.groups[0].end != MR_UNSET))) {
            g_failures++;
            fprintf(stderr, "FAIL fuzzish: bad search result sr=%d pattern='%.*s'\n",
                    sr, (int)plen, (const char *)pat);
        }
        if (sr == 1)
            found++;

        int fr = mr_fullmatch(re, (const char *)text, tlen, &m);
        if (fr < 0 || fr > 1 ||
            (fr == 1 && (!match_valid(&m, tlen) || m.groups[0].start != 0 ||
                         m.groups[0].end != tlen))) {
            g_failures++;
            fprintf(stderr, "FAIL fuzzish: bad fullmatch result fr=%d\n", fr);
        }

        FuzzCtx ctx;
        memset(&ctx, 0, sizeof ctx);
        ctx.len = tlen;
        size_t n = mr_find_all(re, (const char *)text, tlen, fuzz_cb, &ctx);
        if (n == MR_UNSET || n != ctx.count || ctx.bad || n > 2 * tlen + 1) {
            g_failures++;
            fprintf(stderr, "FAIL fuzzish: bad find-all n=%zu count=%zu bad=%d len=%zu\n  pattern=",
                    n, ctx.count, ctx.bad, tlen);
            for (size_t k = 0; k < plen; k++)
                fprintf(stderr, "%02x", pat[k]);
            fprintf(stderr, "\n  text=");
            for (size_t k = 0; k < tlen; k++)
                fprintf(stderr, "%02x", text[k]);
            fprintf(stderr, "\n");
        }
        findall_total += ctx.count;
        mr_free(re);
    }

    /* Truly arbitrary bytes as patterns, compile only. */
    int raw_ok = 0, raw_err = 0;
    for (int iter = 0; iter < 800; iter++) {
        unsigned char pat[24];
        size_t plen = rng_next() % 21;
        for (size_t i = 0; i < plen; i++)
            pat[i] = (unsigned char)rng_next();
        unsigned flags = rng_next() & 7u;
        mr_regex *re = NULL;
        mr_error err;
        memset(&err, 0, sizeof err);
        int rc = mr_compile((const char *)pat, plen, flags, &re, &err);
        g_checks++;
        if (rc == MR_OK) {
            raw_ok++;
            mr_free(re);
        } else {
            raw_err++;
            if (re != NULL || err.code != rc || err.offset > plen || err.message[0] == '\0') {
                g_failures++;
                fprintf(stderr, "FAIL fuzzish: bad raw compile error rc=%d\n", rc);
            }
        }
    }

    printf("fuzzish: %d generated patterns (%d compiled, %d rejected), "
           "%zu searches, %zu matches, %zu find-all matches; "
           "raw-byte patterns: %d compiled, %d rejected\n",
           PATTERNS, compiled, rejected, searches, found, findall_total,
           raw_ok, raw_err);
}

/* ------------------------------------------------------------------ */
/* Runner                                                              */
/* ------------------------------------------------------------------ */

#define RUN(fn)                                                              \
    do {                                                                     \
        int before_ = g_failures;                                            \
        g_tests++;                                                           \
        fn();                                                                \
        if (g_failures == before_)                                           \
            printf("ok   %-28s (%d checks so far)\n", #fn, g_checks);        \
        else                                                                 \
            printf("FAIL %-28s\n", #fn);                                     \
    } while (0)

int main(void)
{
    RUN(test_compile_errors);
    RUN(test_state_limit);
    RUN(test_literals_and_escapes);
    RUN(test_dot);
    RUN(test_classes);
    RUN(test_quantifiers);
    RUN(test_alternation);
    RUN(test_groups);
    RUN(test_nullable_repeat_semantics);
    RUN(test_anchors);
    RUN(test_icase_dotall);
    RUN(test_find_all);
    RUN(test_fullmatch);
    RUN(test_api);
    RUN(test_reuse_and_recompile);
    RUN(test_catastrophic_patterns);
    RUN(test_long_inputs);
    RUN(test_fuzzish);

    printf("unit tests: %d test functions, %d checks, %d failures\n",
           g_tests, g_checks, g_failures);
    return g_failures ? 1 : 0;
}
