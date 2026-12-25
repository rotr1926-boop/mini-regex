/*
 * mini-regex - a small, linear-time regular expression engine in C11.
 *
 * Public API. The engine operates on bytes (not Unicode code points) and
 * implements leftmost-first matching with a Thompson NFA simulated by a
 * Pike VM. See README.md for the supported syntax and semantics.
 */
#ifndef MINIREGEX_H
#define MINIREGEX_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MR_VERSION_MAJOR 1
#define MR_VERSION_MINOR 0
#define MR_VERSION_PATCH 0
#define MR_VERSION "1.0.0"

/* Hard limits enforced at compile time. */
#define MR_MAX_GROUPS 16
#define MR_MAX_STATES 8192
#define MR_MAX_REPEAT 1000

/* Compile flags. */
#define MR_FLAG_ICASE     (1u << 0) /* ASCII case-insensitive matching */
#define MR_FLAG_MULTILINE (1u << 1) /* ^ and $ also match at line boundaries */
#define MR_FLAG_DOTALL    (1u << 2) /* . also matches '\n' */
#define MR_FLAG_ALL       (MR_FLAG_ICASE | MR_FLAG_MULTILINE | MR_FLAG_DOTALL)

/* Result codes for mr_compile(). */
enum mr_errcode {
    MR_OK = 0,
    MR_ERR_NOMEM = 1,
    MR_ERR_SYNTAX = 2,
    MR_ERR_TOO_MANY_GROUPS = 3,
    MR_ERR_TOO_MANY_STATES = 4,
    MR_ERR_UNSUPPORTED = 5,
    MR_ERR_INVALID_ARG = 6
};

/* Start/end values used for groups that did not participate in a match. */
#define MR_UNSET ((size_t)-1)

/*
 * Compile-time diagnostics. On failure mr_compile() fills message with a
 * NUL-terminated human-readable description and offset with the byte
 * position in the pattern that caused the error.
 */
typedef struct {
    int code;          /* enum mr_errcode */
    size_t offset;     /* byte offset into the pattern */
    char message[160]; /* NUL-terminated description */
} mr_error;

/* Half-open byte range [start, end). */
typedef struct {
    size_t start;
    size_t end;
} mr_span;

/*
 * Match result. groups[0] is the whole match; groups[1..ngroups] are the
 * capturing groups in order of their opening parenthesis. A group that did
 * not participate has start == end == MR_UNSET.
 */
typedef struct {
    size_t ngroups;
    mr_span groups[MR_MAX_GROUPS + 1];
} mr_match;

/* Opaque compiled pattern. Immutable after compilation; may be shared. */
typedef struct mr_regex mr_regex;

/*
 * Compile pattern[0..len) with the given MR_FLAG_* bits.
 *
 * Returns MR_OK on success and stores the new object in *out (caller owns it
 * and releases it with mr_free()). On failure returns an error code, sets
 * *out to NULL, and fills *err when err is not NULL. When err is NULL,
 * diagnostics are discarded.
 */
int mr_compile(const char *pattern, size_t len, unsigned flags,
               mr_regex **out, mr_error *err);

/* Release a compiled pattern. NULL is accepted. */
void mr_free(mr_regex *re);

/*
 * Find the leftmost-first match that begins at or after byte offset `start`.
 *
 * Returns 1 on match (filling *match when non-NULL), 0 when there is no
 * match, and -1 on an invalid argument or allocation failure. `start` may
 * range from 0 to len inclusive. Anchors and `$` refer to the whole buffer
 * text[0..len), not to `start`. text may be NULL only when len == 0.
 * On a no-match result (0), *match is filled with MR_UNSET spans.
 *
 * To find successive matches with simple non-overlapping semantics, call
 * mr_search() again starting at the end of the previous match; when the
 * previous match was empty, start at end + 1 (unless end == len). For
 * iteration that is exactly equivalent to Python's re.finditer(), including
 * lazy patterns that prefer an empty match, use mr_search_ex() with
 * MR_SEARCH_ADVANCE or mr_find_all().
 */
int mr_search(const mr_regex *re, const char *text, size_t len, size_t start,
              mr_match *match);

/*
 * Search flag for mr_search_ex(): reject an empty match that starts at
 * exactly `start`. Lower-priority non-empty alternatives starting at `start`
 * are still considered, and matches starting after `start` are unaffected.
 * Pass this flag on the call that follows an empty match (with start set to
 * the empty match's end position). This reproduces Python re.finditer()
 * progression.
 */
#define MR_SEARCH_ADVANCE (1u << 0)

/*
 * Like mr_search(), with explicit scan flags (MR_SEARCH_ADVANCE or 0).
 * Unknown flag bits return -1.
 */
int mr_search_ex(const mr_regex *re, const char *text, size_t len, size_t start,
                 unsigned search_flags, mr_match *match);

/*
 * Callback for mr_find_all(). Return 0 to continue iterating, or non-zero
 * to stop early (the current match is counted).
 */
typedef int (*mr_match_fn)(const mr_match *match, void *ctx);

/*
 * Iterate over all matches left to right, exactly like Python's
 * re.finditer(): an empty match is followed by a search at the same position
 * that rejects another empty match there (but still allows a non-empty match
 * at that position), and an empty match at the very end terminates the
 * iteration.
 *
 * Returns the number of matches passed to fn (including a match on which fn
 * stopped early), or MR_UNSET on an invalid argument or allocation failure.
 * re, fn must be non-NULL; text may be NULL only when len == 0.
 */
size_t mr_find_all(const mr_regex *re, const char *text, size_t len,
                   mr_match_fn fn, void *ctx);

/*
 * Match the entire text[0..len). Equivalent to matching with an implicit
 * \A at the start and \Z at the end: the match must satisfy start == 0 and
 * end == len. Returns 1 on match (filling *match when non-NULL), 0 when the
 * text is not matched in full, and -1 on an invalid argument or memory
 * failure. match may be NULL.
 */
int mr_fullmatch(const mr_regex *re, const char *text, size_t len,
                 mr_match *match);

/* Number of capturing groups in a compiled pattern (0 when called on NULL). */
size_t mr_group_count(const mr_regex *re);

/* Flags the pattern was compiled with (0 when called on NULL). */
unsigned mr_flags(const mr_regex *re);

#ifdef __cplusplus
}
#endif

#endif /* MINIREGEX_H */
