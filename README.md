# mini-regex

A small, linear-time regular expression engine and grep-like command line tool
written in C11 with no dependencies beyond the C standard library and libc.

mini-regex compiles patterns to a Thompson NFA and simulates it with a Pike VM.
There is no backtracking, so matching time is bounded by
`O(input_length * nfa_states)` in the worst case. Patterns that make
backtracking engines take exponential time, such as `(a+)+$` or
`(a?){25}a{25}`, finish in milliseconds or microseconds here.

The engine works on **bytes**, not Unicode code points. Its semantics are
modelled on Python's `re` for the supported subset, and a randomized
differential test suite checks that claim against Python on thousands of cases.

## Features

- Thompson NFA construction with a Pike VM: leftmost-first priority, no
  backtracking, no exponential blow-up.
- Capturing groups (up to 16), non-capturing groups, alternation, greedy and
  lazy quantifiers, character classes and ranges, ASCII shorthands
  (`\d \D \w \W \s \S`), anchors `^` and `$`, and the flags `ICASE`,
  `MULTILINE` and `DOTALL`.
- Byte-oriented operation: patterns and subjects are `(pointer, length)` pairs
  and may contain NUL or arbitrary bytes. No UTF-8 handling or Unicode classes.
- Precomputed 256-bit character sets in NFA states, iterative epsilon closure
  with one visited state per position, generation-stamped deduplication.
- Public C library API with explicit ownership and diagnostics (error code,
  message, byte offset), plus `mr_find_all()` with Python-`finditer`-compatible
  zero-length match progression.
- `mini-regex` CLI: `-i -v -n -c -o -q -m -s -e`, `--`, `--help`, `--version`,
  grep-like exit statuses, multiple files and stdin.
- Self-contained unit tests, randomized robustness tests, differential tests
  against Python `re` (API and CLI), sanitizer build, deterministic
  benchmarks.
- Zero compiler warnings with `-std=c11 -Wall -Wextra -Wpedantic`; clean under
  AddressSanitizer, UndefinedBehaviorSanitizer and LeakSanitizer.

## Build and test

Requirements: a C11 compiler (tested with gcc 16), `make`, and Python 3
(standard library only) for the test and benchmark scripts.

```sh
make            # builds ./mini-regex and ./libminiregex.a
make test       # C unit tests + differential tests + CLI tests
make test-san   # the same suite under ASan + UBSan + LSan
make fuzz       # larger randomized differential run (25,000 engine cases)
make bench      # throughput and pathological-pattern benchmarks
make clean      # removes build/, build-san/, binary and static library
```

`make test-san` runs a separate sanitizer build under `build-san/` with
`-fsanitize=address,undefined -fno-sanitize-recover=all` and enables leak
detection (`ASAN_OPTIONS=detect_leaks=1:abort_on_error=1`,
`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`).

Project layout:

```text
include/miniregex.h   public API and limits
src/parse.c           pattern bytes -> AST (recursive descent)
src/compile.c         AST -> Thompson NFA program
src/vm.c              Pike VM simulation
src/miniregex.c       public API wrappers and mr_find_all()
src/internal.h        shared internal declarations
cli/main.c            mini-regex command line tool
tests/test_unit.c     self-contained C unit and robustness tests
tests/rx_probe.c      hex/JSON probe around the public API (differential tests)
tests/difftest.py     randomized differential tests vs Python re (API and CLI)
tests/test_cli.py     curated CLI option/exit-status/byte-handling tests
bench/bench.c         throughput and linear-scaling benchmarks
scripts/              deterministic data generator and benchmark drivers
.github/workflows/    CI definition (ubuntu-latest, gcc, python3)
```

## Syntax reference

All pattern and subject data is bytes. A pattern is given as a pointer and a
length, so it may contain NUL bytes and bytes above 0x7f.

### Literals, dot and escapes

| Construct | Meaning |
|---|---|
| `abc`, any byte | Literal byte. Meta-characters are `\ . ^ $ * + ? ( ) [ { \|`. |
| `]` and `}` outside a class/quantifier | Ordinary literal bytes (they may also be escaped). |
| `\{` and other escaped punctuation | Literal byte. Backslash followed by any ASCII non-alphanumeric byte, `_`, or any non-ASCII byte matches that byte literally. |
| `.` | Any byte except `\n` (0x0a). With `DOTALL`, any byte. |
| `\n` `\r` `\t` `\f` `\v` `\a` | Line feed, carriage return, tab, form feed, vertical tab, bell. |
| `\\` `\.` `\*` `\+` `\?` `\^` `\$` `\(` `\)` `\[` `\]` `\{` `\}` `\|` | Literal punctuation (as above). |
| `\d` `\D` | ASCII digits `0-9` / their complement. |
| `\w` `\W` | ASCII `A-Za-z0-9_` / their complement. |
| `\s` `\S` | ASCII whitespace `[ \t\n\r\f\v]` / its complement. |

The class complements (`\D`, `\W`, `\S`) cover all 256 byte values, including
bytes `>= 0x80`. Backslash followed by any other ASCII letter is a compile
error ("bad escape"). Numeric escapes (`\1`, `\0`, ...) are rejected as
unsupported. `\xHH` is not a supported escape; put raw bytes in the pattern
through the `(pointer, length)` API instead.

### Character classes

| Construct | Meaning |
|---|---|
| `[abc]` | Any listed byte. |
| `[a-z]` | Inclusive byte range; `[z-a]` is an error. |
| `[^...]` | Negation over all 256 byte values. |
| `[]a]` | `]` as the first member (after `[` or `[^`) is a literal `]`. |
| `[a-]`, `[-a]` | A `-` at the start or end is a literal `-`. |
| `[a-b-c]` | Range `a-b`, literal `-`, literal `c` (the `-` after a range is literal). |
| `[\d\s]`, `[^\w]` | Shorthands may be combined inside classes; complements are taken over 256 bytes. |
| `\n \r \t \f \v \a` | Control escapes inside classes. |
| `\b` | Backspace (0x08) **inside a class only**. Outside a class `\b` is unsupported. |
| `\]`, `\-`, `\\`, `\^`, ... | Escaped literal bytes inside classes. |

Class shorthands cannot be range endpoints (`[a-\d]` and `[\d-a]` are errors,
like Python). An empty class such as `[]` or `[^]` is an unterminated-class
error because the leading `]` is treated as a literal member.

### Anchors

| Construct | Without `MULTILINE` | With `MULTILINE` |
|---|---|---|
| `^` | At byte offset 0 of the subject. | At offset 0 or immediately after a `\n`. |
| `$` | At end of subject, or immediately before a final `\n` at the end of the subject. | At end of subject, or immediately before any `\n`. |

The `$` behavior matches Python `re` (in both modes `$` also matches before a
final newline). Anchors always refer to the entire buffer passed to the API,
not to the `start` offset of a search: `^` does not match at `start` unless
`start == 0`, and `$` does not match at the artificial end. Anchors cannot be
quantified (`^*` is an error).

### Groups and alternation

| Construct | Meaning |
|---|---|
| `(...)` | Capturing group. Groups are numbered 1..16 in order of their opening parenthesis. |
| `(?:...)` | Non-capturing group. |
| `a\|b\|c` | Alternation. Earlier alternatives have higher priority (leftmost-first). |
| `()` , `(?:)` , empty branch | Allowed; matches the empty string. |

Precedence from lowest to highest: alternation `|`, concatenation, quantifiers
(binding to the preceding atom only). For example `ab|cd` is `(ab)|(cd)`, and
`a(b|c)d` applies the repetition-free group between literals.

### Quantifiers

| Greedy | Lazy | Meaning |
|---|---|---|
| `*` | `*?` | Zero or more. |
| `+` | `+?` | One or more. |
| `?` | `??` | Zero or one. |
| `{n}` | `{n}?` | Exactly `n`. |
| `{n,}` | `{n,}?` | At least `n`. |
| `{n,m}` | `{n,m}?` | Between `n` and `m` inclusive. |

- Quantifiers apply to the preceding literal, class, dot, or group. Applying
  one to nothing (`*a`, `(*a)`, `a|+b`), to an anchor (`^*`, `$+`), or twice
  (`a**`, `a+?+`) is a compile error.
- `0 <= n <= m <= 1000`; counts above 1000 are rejected. `m` may not be less
  than `n` (`a{3,2}` is an error).
- `{` always starts a counted quantifier in a valid pattern. Malformed or
  dangling forms (`a{`, `a{x}`, `a{1,2`, `{2}`) are compile errors; use `\{`
  for a literal brace. (This is stricter than Python, which sometimes treats
  a malformed brace as a literal.)
- Greedy quantifiers prefer more repetitions, lazy quantifiers prefer fewer,
  with priority resolved by the VM's thread order.
- Repeating a nullable expression is accepted; see
  "Intentional differences from Python `re`" for the capture/empty-loop
  corner cases that differ from Python's backtracking engine.

### Flags

| Flag | Value | Effect |
|---|---|---|
| `MR_FLAG_ICASE` | `1u << 0` | ASCII case-insensitive matching for literals and classes. Only `A-Z` and `a-z` are folded; bytes `>= 0x80` are not. For classes, folding happens before negation, so `[^a]` with `ICASE` excludes both `a` and `A`. |
| `MR_FLAG_MULTILINE` | `1u << 1` | `^` and `$` also match at `\n` boundaries as described above. |
| `MR_FLAG_DOTALL` | `1u << 2` | `.` also matches `\n`. |

Unknown flag bits are rejected with `MR_ERR_UNSUPPORTED`. Inline flags such as
`(?i)` are not supported.

### Limits

| Limit | Value | On violation |
|---|---|---|
| Capturing groups | 16 | `MR_ERR_TOO_MANY_GROUPS` |
| NFA states per pattern | 8192 | `MR_ERR_TOO_MANY_STATES` |
| Counted repetition bound | 1000 | `MR_ERR_SYNTAX` |
| Parser nesting depth | 256 | `MR_ERR_SYNTAX` |

State usage scales with the pattern text, group save markers, and counted
repetitions (each counted copy is expanded in the NFA). For example `a{1000}`
uses 1003 states, `(ab){1000}` uses 4003 states, and `(abcdefgh){1000}` is
rejected because it would need 10003 states.

### Explicitly not supported

The following are rejected with a compile error (mostly `MR_ERR_UNSUPPORTED`,
with the error message naming the construct):

- Backreferences (`\1`, `(?P=name)`) and numeric/octal/hex escapes (`\0`, `\xHH`).
- Lookahead and lookbehind: `(?=...)`, `(?!...)`, `(?<=...)`, `(?<!...)`.
- Named groups `(?P<name>...)`, `(?<name>...)`, inline flag groups `(?i)`.
- Word boundaries `\b` and `\B` outside a class; absolute anchors `\A` and `\Z`.
- Possessive quantifiers (`a++`, `a*+`), atomic groups `(?>...)`, conditionals.
- Unicode classes, UTF-8 aware matching, case folding outside ASCII,
  POSIX classes like `[[:alpha:]]`, and set operations inside classes
  (`[a-z&&[^x]]`).
- Replacement/substitution APIs and CLI replacement mode (not implemented).

## CLI: `mini-regex`

```text
Usage: mini-regex [OPTION]... PATTERN [FILE]...
```

Searches each line of each FILE (or standard input when no FILE is given, or
when FILE is `-`) and prints matching lines. Options must appear before the
first positional argument. `-e PATTERN` may be used instead of the positional
PATTERN, in which case all positionals are files. At most one pattern is
supported.

| Option | Meaning |
|---|---|
| `-i` | ASCII case-insensitive matching (`MR_FLAG_ICASE`). |
| `-v` | Invert selection: print lines with no match (and count them with `-c`). |
| `-n` | Prefix each output line (or `-o` match) with its 1-based line number. |
| `-c` | Print only the number of selected lines per input. |
| `-o` | Print every non-empty match on its own line (matching Python `finditer` progression, so lazy patterns such as `a*?` yield their non-empty matches). |
| `-q` | Quiet: no output; exit 0 on the first selected line. |
| `-m` | Compile with `MR_FLAG_MULTILINE`. |
| `-s` | Compile with `MR_FLAG_DOTALL`. |
| `-e PATTERN` | Use PATTERN; following positionals are files. |
| `--` | End of options (use PATTERN beginning with `-`, e.g. `mini-regex -- -x`). |
| `--help`, `--version` | Print help or version and exit 0. |

Option precedence: `-q` beats `-c`, which beats `-o` and normal printing. `-o`
and `-v` are mutually exclusive (exit 2). Short flags may be clustered
(`-in`, `-inv`); `-e` may be attached (`-eb`) or separate (`-e b`). Unknown
options and missing arguments exit 2 with a message on stderr.

### Line and byte handling

- Input is split on `\n` (0x0a) only. The terminator is not part of the line.
  A final line without a trailing newline is processed normally.
- A `\r` in CRLF input remains part of the line, as in Unix grep. Thus `$`
  sits after `\r`, `^abc$` does not match the line `abc\r`, and `abc\r$` does.
- NUL bytes are ordinary line content: matching, `-c`, and output all preserve
  them. Input is treated as binary; there is no "binary file matches" mode.
- An empty file has zero lines. A file containing only `\n` has one empty
  line. Output lines are always terminated by `\n`.
- Because processing is line-oriented, `^` and `$` already match at each
  line's boundaries. `-m` is accepted and passed to the engine, but for lines
  (which never contain `\n`) its only practical effect is none; `-s` is
  likewise meaningful only if a line contains no newline (it cannot). They
  are provided so the CLI exposes all engine flags.
- When more than one FILE operand is given, each output line (and count) is
  prefixed with `FILE:`; a stdin operand is displayed as `-`. A single file
  or sole stdin input has no filename prefix.
- `-o` reuses the line prefix for every non-empty match on the line
  (`FILE:LINE:MATCH` when both apply). If a selected line has only empty
  matches (e.g. `-o '^'`), nothing is printed for it, but the line still counts
  as selected for the exit status.
- `-e PATTERN` is limited to one pattern. Duplicate `-e` or `-o` with `-v` is
  an error (exit 2).

### Exit status

| Code | Meaning |
|---|---|
| 0 | At least one line was selected (or inverted-selected with `-v`), or `-q` found one. |
| 1 | No line was selected and no error occurred. |
| 2 | Usage error, invalid/unsupported pattern, unreadable file, or read/write error. |

Unreadable files produce a diagnostic on stderr and processing continues with
the remaining files; the final status is 2. With `-q`, the program exits 0
immediately when a selected line is found, even if an earlier file failed or
later operands are unreadable.

### Examples

```sh
$ printf 'alpha\nbeta\ngamma\n' | ./mini-regex -n '^g'
3:gamma

$ printf 'retry=3 timeout=30\nretry=12 timeout=5\n' | ./mini-regex -o 'timeout=[0-9]+'
timeout=30
timeout=5

$ ./mini-regex -c 'WARN|ERROR' build/bench.log
19330

$ printf 'a\nb\n' | ./mini-regex -q 'b'; echo "exit=$?"
exit=0

$ ./mini-regex '(' </dev/null; echo "exit=$?"
mini-regex: invalid pattern at offset 0: unclosed group: missing ')'
exit=2
```

## Library API

Include `include/miniregex.h` and link `libminiregex.a`.

```c
#include "miniregex.h"
#include <stdio.h>
#include <string.h>

int main(void)
{
    const char *pattern = "([a-z]+)=([0-9]+)";
    mr_error err;
    mr_regex *re = NULL;

    int rc = mr_compile(pattern, strlen(pattern), 0, &re, &err);
    if (rc != MR_OK) {
        fprintf(stderr, "compile error at offset %zu: %s\n",
                err.offset, err.message);
        return 1;
    }

    const char *text = "retry=3 timeout=30";
    mr_match m;
    rc = mr_search(re, text, strlen(text), 0, &m);
    if (rc == 1) {
        printf("whole: '%.*s'\n",
               (int)(m.groups[0].end - m.groups[0].start),
               text + m.groups[0].start);
        for (size_t g = 1; g <= m.ngroups; g++) {
            if (m.groups[g].start != MR_UNSET)
                printf("group %zu: '%.*s'\n", g,
                       (int)(m.groups[g].end - m.groups[g].start),
                       text + m.groups[g].start);
        }
    }
    mr_free(re);
    return 0;
}
```

Output:

```text
whole: 'retry=3'
group 1: 'retry'
group 2: '3'
```

Compile with, for example:

```sh
cc -std=c11 -O2 -Iinclude example.c libminiregex.a -o example
```

### API summary

| Function / type | Purpose |
|---|---|
| `int mr_compile(pattern, len, flags, &out, &err)` | Compile. Returns `MR_OK` or an error code; on error `*out` is `NULL` and `err` (if non-NULL) has `code`, `offset` and `message[160]`. `err` may be `NULL` when diagnostics are not needed. |
| `void mr_free(re)` | Release a compiled pattern. `mr_free(NULL)` is safe. |
| `int mr_search(re, text, len, start, &match)` | Find the leftmost-first match beginning at or after `start` (`0 <= start <= len`). Returns 1 on match, 0 if none, -1 for invalid arguments or allocation failure. |
| `int mr_search_ex(re, text, len, start, search_flags, &match)` | Like `mr_search` with `MR_SEARCH_ADVANCE` or 0. |
| `int mr_fullmatch(re, text, len, &match)` | Match the entire buffer (`start == 0`, `end == len`). Returns 1, 0 or -1. |
| `size_t mr_find_all(re, text, len, callback, ctx)` | Iterate all matches left to right like Python `re.finditer`; returns the number of callbacks or `MR_UNSET` on error. A non-zero callback return stops early (the current match counts). |
| `size_t mr_group_count(re)` / `unsigned mr_flags(re)` | Number of capturing groups / flags (0 for `NULL`). |

`mr_match` contains `ngroups` (capturing groups, excluding group 0) and
`groups[0..ngroups]`. `groups[0]` is the whole match. Each span is half-open
(`[start, end)` in bytes). A capturing group that did not participate has
`start == end == MR_UNSET`. Captures lie inside the whole-match span. On a
no-match search result the match is filled with `MR_UNSET` spans. Groups that
matched in an earlier repetition keep their capture unless a later iteration
overwrites them, matching Python (`((a)|b)*` on `"ab"` keeps group 2 at
`[0,1)`).

Argument notes:

- `text` may be `NULL` only when `len == 0`; `pattern` may be `NULL` only when
  `len == 0`. `match` may be `NULL` for `mr_search`/`mr_fullmatch` when only
  the boolean result is needed.
- `start` is an offset into the full buffer. Anchors, `$`, and capture indices
  always refer to the whole `text[0..len)`; `start` only suppresses attempts
  to begin a match before that offset. `start > len` returns -1. The buffer
  must remain valid and unchanged during the call.
- `mr_regex` is immutable after compilation and has no global mutable state,
  so one compiled pattern may be shared by concurrent threads. Each search
  call allocates its own scratch memory (one allocation sized from the NFA
  state count) and frees it before returning; no scratch is retained in the
  `mr_regex`.
- Unknown flag bits and `search_flags` bits return an error. All failure paths
  release allocations; there are no leaks under LSan/ASan.

### Finding successive matches

Simple callers can call `mr_search()` again from the end of the previous
match. To reproduce Python's `re.finditer()` exactly (including patterns that
prefer an empty match but also have a non-empty alternative at the same
position), use `mr_find_all()` or `mr_search_ex(..., MR_SEARCH_ADVANCE, ...)`:

```c
static int print_span(const mr_match *m, void *ctx)
{
    (void)ctx;
    printf("[%zu,%zu)\n", m->groups[0].start, m->groups[0].end);
    return 0; /* nonzero stops iteration */
}

size_t count = mr_find_all(re, text, len, print_span, NULL);
if (count == MR_UNSET) { /* invalid arguments or out of memory */ }
```

After an empty match at position `p`, the next search starts at `p` with
`MR_SEARCH_ADVANCE`: an empty match at exactly `p` is rejected, but a
higher-priority non-empty alternative at `p` is still allowed, and matches
starting after `p` are unaffected. For example, `a*?` on `"aa"` yields
`[0,0) [0,1) [1,1) [1,2) [2,2)` and `(|a)` on `"a"` yields
`[0,0) [0,1) [1,1)`. An empty match at `len` terminates the iteration. This
progression is implemented in `mr_find_all()`, the test probe, and the CLI's
`-o` mode.

### Error codes

| Code | Meaning |
|---|---|
| `MR_OK` (0) | Success. |
| `MR_ERR_NOMEM` (1) | Allocation failure. |
| `MR_ERR_SYNTAX` (2) | Malformed pattern; `offset` points at the byte that caused it. |
| `MR_ERR_TOO_MANY_GROUPS` (3) | More than 16 capturing groups. |
| `MR_ERR_TOO_MANY_STATES` (4) | NFA would exceed 8192 states. |
| `MR_ERR_UNSUPPORTED` (5) | Recognized-but-unsupported syntax (`\b`, lookaround, `(?i)`, numeric escapes, unknown flags). |
| `MR_ERR_INVALID_ARG` (6) | `NULL` output pointer, `NULL` pattern with nonzero length, etc. |

## Architecture

```text
pattern bytes
   |  recursive-descent parser (src/parse.c)
   v
AST (literals, classes, dot, anchors, groups, concat, alt, repeat)
   |  Thompson construction (src/compile.c)
   v
NFA program: CHAR(bitset) SPLIT JMP SAVE BOL EOL MATCH
   |  Pike VM (src/vm.c)
   v
leftmost-first match + capture slots
```

### Parser and AST

`parse_alt -> parse_concat -> parse_repeat -> parse_atom` is a recursive
descent parser implementing the precedence `alternation < concatenation <
quantifier`. It validates syntax eagerly: unmatched or unclosed groups and
classes, invalid ranges, bad escapes, dangling or repeated quantifiers,
out-of-order or oversized repetitions, group-count and depth limits.
Classes and literals are resolved against flags during parsing (case folding
happens before negation for classes). The parser builds an AST in a flat
growable node array; children of concatenation and alternation nodes live in
per-node growable arrays. All diagnostics carry the byte offset in the
pattern and a human-readable message.

### Thompson NFA

The AST is compiled to a flat array of instructions. Fragments expose a start
state and a list of outgoing holes patched when fragments are linked:

| Instruction | Behavior |
|---|---|
| `CHAR(bits[4])` | Consume one byte if its bit in the 256-bit set is 1; continue at `x`. |
| `SPLIT(x, y)` | Epsilon transition: take `x` first (higher priority), then `y`. |
| `JMP(x)` | Epsilon jump. |
| `SAVE(slot)` | Record the current position in capture slot `slot`; continue. |
| `BOL_START` / `BOL_LINE` | Assert start of buffer, or start of line with `MULTILINE`. |
| `EOL_END` / `EOL_LINE` | Assert end (or before final `\n`), or line end with `MULTILINE`. |
| `MATCH` | Accepting state. |

There is exactly one `CHAR`/class/dot instruction per distinct transition,
carrying a precomputed 256-bit set, so character membership tests are a shift
and mask. Literals become single-bit sets (plus the opposite case for
`ICASE`). Groups are bracketed by two `SAVE` instructions using slots
`2*g` and `2*g+1`; group 0 uses slots 0 and 1. Concatenation patches the
outgoing holes of one fragment to the next. Alternation splits into branches
in order. A counted repeat `{n,m}` expands to `n` copies followed by `m-n`
optional copies; `{n,}` expands to `n` copies followed by a split-self loop.
Greedy optionals prefer the body branch; lazy ones prefer the skip branch.
`{0}` compiles to a single jump. Every emitted instruction is checked against
`MR_MAX_STATES`, and the program is started by `SAVE 0`, the compiled body,
`SAVE 1`, and `MATCH`.

### Pike VM

The VM scans the subject left to right, keeping two thread lists (`clist`,
`nlist`) of at most `nstates` entries. A thread is a pair `(pc, capture
slots)`. Epsilon closure (`addthread`) is an iterative depth-first walk with
an explicit work stack: it follows `SPLIT` branches in priority order,
executes `SAVE`, checks anchors, and appends `CHAR` and `MATCH` states to the
list. A generation-stamped visited array guarantees that each NFA state is
expanded at most once per input position; the first (highest-priority) path
to a state wins, which gives leftmost-first greedy/lazy semantics.

At each byte position:

1. If no match has been accepted yet, a new start thread (`pc = 0`, all slots
   unset) is added after existing threads, so threads that started earlier
   keep higher priority (leftmost).
2. Every `CHAR` thread whose set contains the current byte advances to
   `pos + 1` and is added to `nlist` through the epsilon closure.
3. When a `MATCH` thread is reached in priority order, its captures are saved
   and lower-priority threads are dropped. Higher-priority threads (earlier
   in the list) already moved to `nlist` and keep running, so a greedy
   quantifier that can consume more input overrides a shorter match with a
   longer one from the same start position. Once no higher-priority thread
   survives, the saved match is final.
4. `nlist` becomes `clist`; the scan stops at `pos == len`.

`mr_fullmatch` uses the same engine but starts only at position 0 and ignores
`MATCH` before `len`. `MR_SEARCH_ADVANCE` ignores `MATCH` threads at the initial
position while still trying lower-priority (non-empty) alternatives there.

Worst-case time is `O(len * nstates)` because each of at most `len + 1`
positions visits each state at most once, and each visit does constant work
(plus bounded capture-slot copies). Memory is `O(nstates * groups)` scratch
allocated once per call, independent of input length and independent of
pattern nesting. There is no backtracking stack and no input-dependent
recursion; the epsilon closure uses an explicit heap-allocated stack sized
to `2 * nstates + 2`.

## Semantics and compatibility with Python `re`

For the supported byte-oriented subset, mini-regex implements leftmost-first
semantics: the match with the earliest start wins; among matches at that
start, priority follows alternation order, greedy/lazy choices, and repetition
order, as in a backtracking engine like Python's `re` or Perl. All matches,
captures, and flags (`re.I`, `re.M`, `re.S` on bytes) are compared against
Python in the differential suite.

Intentional differences and limits:

1. **Nullable repetition inside a loop.** Python's backtracking engine stops a
   repetition after an iteration matches the empty string, after executing
   that empty iteration; its capture slots reflect that final empty
   iteration. The Pike VM naturally gives the loop exit lower priority than
   another body iteration, so it has no "last empty iteration" step. Effects:
   - Captures inside a nullable repeated body can differ. For example
     `(a*)*` on `"a"` produces whole `[0,1)` and group 1 `[0,1)` here, while
     Python reports group 1 `(1,1)` (an empty final iteration).
     `(a?)*` on `"b"` leaves group 1 unset here; Python reports `(0,0)`.
   - The whole match can differ when the first alternative of a nullable body
     is empty and another alternative consumes. `(|a)*` on `"a"` matches
     `"a"` here (`[0,1)`) because of the consuming alternative; Python stops
     after the empty iteration and matches `[0,0)`.
   - Non-nullable repeats agree exactly (including captures and greedy/lazy
     behavior). Single optional copies of nullable bodies agree in the common
     cases (`(a?){2}` on `"a"` gives group 1 `(1,1)` in both), and bounded
     repeats such as `{2,3}` work, but Python's empty-iteration stop rule can
     change priority among alternatives in `{n,m}` with `m > n`; the random
     differential generator therefore applies only `?`, `{0}`, `{1}`, or
     nothing to nullable atoms, and covers the remaining cases with curated
     tests above.
2. **Malformed `{...}`.** Python often falls back to treating `{`, `a{`, or
   `a{1,2` as literals. mini-regex treats every `{` in a quantifier position
   as the start of a counted quantifier and reports a syntax error if it is
   not well formed. Escape a literal brace as `\{`.
3. **Unsupported constructs are compile errors.** Python accepts lookaround,
   backreferences, named groups, word boundaries, etc.; mini-regex rejects
   them rather than silently changing meaning. See the unsupported list above.
4. **Finite limits.** More than 16 groups, more than 1000 repetitions, more
   than 8192 NFA states, nesting deeper than 256, or patterns longer than the
   state limit are errors here. Python has different, generally larger limits.
5. **Bytes, not characters.** Python `str` patterns operate on Unicode code
   points; mini-regex and Python `bytes` patterns operate on bytes. ASCII case
   folding and ASCII classes match Python `re` on `bytes`; no Unicode
   case-folding or classes exist here.
6. **`$` and final newline.** Not a difference, but worth stating: like Python,
   `$` matches at end of subject and before a final `\n` even without
   `MULTILINE`. With `MULTILINE`, `$` matches before any `\n` and at end.

The randomized differential generator additionally avoids nested quantifiers
(quantifying a group that already contains a quantifier) because such
patterns make Python's backtracking engine exponential on random small inputs
and would stall the reference implementation; mini-regex itself handles them
in linear time and they are covered by unit and benchmark tests.

## Testing

### Unit tests (`tests/test_unit.c`)

A self-contained C test binary checks compile-time errors (offsets, codes and
messages), literals and all escapes, dot, classes and ranges, negation,
shorthands, greedy and lazy quantifiers, alternation and precedence, capture
groups (nested, optional, repeated, retained), nullable-repeat documented
behavior, anchors with and without `MULTILINE`, `ICASE`/`DOTALL`, `mr_find_all`
zero-length progression, `mr_fullmatch`, search offsets and API edge cases,
limits (groups, states, repetition), reuse, and leak-free compile/free cycles.

It also runs:

- **Catastrophic-backtracking patterns**: `(a+)+$` on 50,000 `a`s plus `!`,
  `(a|aa)+$` on 20,000 `a`s plus `!`, `(a?){25}a{25}`, nested nullable loops
  `((a*)*)*b` on 5,000 `a`s, and `(x+x+)+y` on 3,000 `x`s. The whole group of
  checks completes in about **0.014 s** in the normal build (0.15 s under
  sanitizers); the test asserts it finishes well under a 5 s ceiling.
- **Random robustness**: 3,000 deterministic pseudo-random patterns from a
  meta-character-rich byte pool (0-28 bytes) are compiled, searched at random
  offsets, full-matched and find-all iterated on random binary texts; match
  invariants are validated. Run output: 899 compiled, 2,101 rejected cleanly;
  899 searches, 205 matches, 3,208 find-all matches. A further 800 patterns
  of uniformly random bytes (including NUL) are compiled only (686 compiled,
  114 rejected). No crashes, invalid offsets, hangs, or sanitizer findings.

Current result of `make test` (normal `-O2` build):

```text
unit tests: 18 test functions, 10352 checks, 0 failures
catastrophic-pattern suite finished in 0.0141 s
fuzzish: 3000 generated patterns (899 compiled, 2101 rejected), 899 searches, 205 matches, 3208 find-all matches; raw-byte patterns: 686 compiled, 114 rejected
```

### Differential tests against Python `re` (`tests/difftest.py`)

`tests/rx_probe` exposes the public API through a line protocol (hex-encoded
bytes, decimal flags, JSON responses). `tests/difftest.py` generates cases
with a fixed seed (default `20261225`) and compares:

- `mr_search` from offset 0, `mr_search` with a random nonzero offset,
  `mr_fullmatch`, and `mr_find_all` against Python `re.search`, `re.fullmatch`
  and `re.finditer` on `bytes`, comparing found/not-found, whole spans, and
  every capture span (including `None`/unset groups);
- 110 curated edge cases (anchors, final newline, multiline boundaries,
  alternation priority, lazy quantifiers, empty alternatives, empty-match
  progression, classes, escapes, NUL and high bytes, case folding, dotall);
- 150 randomized **CLI** cases against a Python reference grep
  implementation, comparing stdout bytes and exit status for random patterns,
  files/stdin, and option combinations of `-i -v -n -c -o -q -m -s`, `-e`,
  CRLF, NUL bytes, empty files and missing final newlines.

Random patterns are drawn from a grammar restricted to the supported syntax
(literals, classes/ranges/shorthands, dot, anchors, capturing and
non-capturing groups, alternation, greedy/lazy quantifiers). The generator
enforces the compatibility caveats listed above (no nested quantifiers; only
single optional copies on nullable atoms) and caps generated capture groups
at 8 so both engines accept the pattern. Curated cases include the known
nullable-repeat differences as explicit library tests instead of differential
comparisons.

Current result of `make test`:

```text
engine differential: 2500 random cases + 110 curated cases = 8507 request comparisons, 0 failed (seed 20261225, ~0.2s)
CLI differential: 150 cases, 0 failed (~0.1s)
```

`make fuzz` runs 25,000 random engine cases (plus the same curated and CLI
cases). Result of the checked-in run (seed 424242): 81,629 request
comparisons, 0 failed, in about 1.7 s; CLI 150 cases, 0 failed. Additional
local runs with other seeds (1, 2, 3 and the default seed at 12,000 random
cases each) also passed with zero mismatches. The default `make test` uses
2,500 random engine cases to stay fast; the full differential block finishes
in well under a second.

### CLI tests (`tests/test_cli.py`)

Curated tests cover `--help`, `--version`, every option, flag clustering,
`-e` forms, `--`, usage errors and invalid regex diagnostics (exit 2),
count/quiet/only-matching precedence, empty files and empty lines, final
unterminated lines, CRLF retention, NUL-byte input, multi-file prefixes,
stdin mixed with files, missing files (exit 2 while continuing), directory
operands, and `-q` precedence with errors.

```text
CLI tests: 78 checks, 0 failures
```

### Sanitizer run (`make test-san`)

The same unit, differential and CLI suites run against a separate build with
`-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
-O1 -g`, `detect_leaks=1`, and `halt_on_error=1` for UBSan. Result: all
10,352 unit checks, 8,507 differential request comparisons, 150 CLI
differential cases and 78 curated CLI checks pass with no ASan, UBSan or LSan
reports. The sanitizer run takes about 3.6 s end to end on the development
machine.

## Benchmarks

All numbers below were measured on the development machine (x86_64 Linux,
gcc 16.2.1 `-O2`, Python 3.14.10, single-threaded, no CPU pinning) with the
checked-in scripts:

```sh
make bench
```

`make bench` regenerates the deterministic 8 MiB synthetic log corpus
(`build/bench.log`, SHA-256
`63ab38a680ccc333e0891c5c4e6c21f1f8f3addbf4127ac159414c21cba292b1`), runs
library throughput benchmarks, end-to-end CLI timing, pathological-pattern
scaling in mini-regex, and a Python `re` comparison. Timings are wall-clock
via `timespec_get`; throughput is best and mean of 5 scans after one warm-up
scan; CLI numbers are best of 3. Numbers are indicative and will vary with
hardware and load.

### Throughput on synthetic log lines

Data: 8,388,664 bytes, 69,104 lines. Each line is searched independently
(terminator excluded), matching the CLI's line behavior.

| Pattern (flags) | Matching lines | Best ms | Mean ms | MB/s best | MB/s mean |
|---|---:|---:|---:|---:|---:|
| `status=503` (`-`) | 4,739 | 169.607 | 173.035 | 47.2 | 46.2 |
| `status=5[0-9][0-9]` (`-`) | 14,843 | 159.806 | 161.781 | 50.1 | 49.5 |
| `WARN\|ERROR\|FATAL` (`-`) | 20,788 | 279.641 | 288.938 | 28.6 | 27.7 |
| `error` (`-i`) | 13,530 | 154.816 | 161.023 | 51.7 | 49.7 |
| `^2026-12-25.*user=(alice\|bob)@` (`-`) | 17,329 | 313.415 | 315.104 | 25.5 | 25.4 |

End-to-end CLI (`mini-regex -c PATTERN build/bench.log`, best of 3, including
process start, file I/O and line splitting):

| Command | Count | Best ms | MB/s |
|---|---:|---:|---:|
| `mini-regex -c 'status=503' build/bench.log` | 4,739 | 167.010 | 47.9 |
| `mini-regex -c 'WARN\|ERROR\|FATAL' build/bench.log` | 20,788 | 287.362 | 27.8 |

The engine is a portable byte-at-a-time Pike VM with per-search scratch
allocation, not a SIMD grep implementation; 25-50 MB/s is expected for this
design. The point of the table is reproducible throughput on a few pattern
shapes, not comparison with optimized tools. CLI overhead is small relative to
matching.

### Linear-time scaling on pathological patterns

Text is `a^N` followed by `!` (so both patterns must fail), compiled once per
pattern; each row is best of 3 searches. `ns/byte` is nearly constant as input
grows 1000x, demonstrating linear time:

| N | `(a+)+$` best ms | ns/byte | `(a\|aa)+$` best ms | ns/byte |
|---:|---:|---:|---:|---:|
| 1,000 | 0.1006 | 100.5 | 0.1233 | 123.1 |
| 2,000 | 0.2017 | 100.8 | 0.2463 | 123.1 |
| 4,000 | 0.4563 | 114.1 | 0.4928 | 123.2 |
| 8,000 | 0.8032 | 100.4 | 0.9863 | 123.3 |
| 16,000 | 1.6119 | 100.7 | 1.9782 | 123.6 |
| 32,000 | 3.2475 | 101.5 | 3.9461 | 123.3 |
| 64,000 | 6.4774 | 101.2 | 8.0304 | 125.5 |
| 128,000 | 12.9068 | 100.8 | 16.1924 | 126.5 |
| 256,000 | 26.0239 | 101.7 | 32.0792 | 125.3 |
| 512,000 | 52.6361 | 102.8 | - | - |
| 1,000,000 | 102.3571 | 102.4 | - | - |

The fixed-size bomb `(a?){25}a{25}` on 25 `a`s completes and matches
`[0,25)`; best of 5 rounds of 2,000 searches averages **24.7 microseconds**
per search (total 49.4 ms for 10,000 searches).

### Comparison with Python `re` on the exponential family

`scripts/bench_vs_python.py` times Python's backtracking `re` on
`(a+)+$` against `a^N!` for small N (where Python still finishes):

| N | Python `re` best ms | Growth vs previous |
|---:|---:|---:|
| 8 | 0.029 | - |
| 10 | 0.076 | 2.63x |
| 12 | 0.300 | 3.92x |
| 14 | 1.256 | 4.19x |
| 16 | 5.060 | 4.03x |
| 18 | 20.436 | 4.04x |
| 20 | 82.628 | 4.04x |
| 22 | 327.185 | 3.96x |
| 24 | 1317.258 | 4.03x |

Adding two bytes to the input multiplies Python's time by about 4; at N=24
(25 bytes) it already takes 1.32 s, while mini-regex processes N=1,000,000 in
about 102 ms (linear). On the fixed bomb, Python `re` needed **1.540 s** for
one `(a?){25}a{25}` match on 25 `a`s, versus **24.7 microseconds** here
(about 62,000x faster for this case).

## Limitations and roadmap

- No Unicode/UTF-8 mode, backreferences, lookaround, word boundaries, named
  groups, inline flags, possessive quantifiers or atomic groups; see the
  explicit unsupported list.
- Captures and whole spans for nullable bodies under unbounded or multi-copy
  repetition follow Pike VM semantics and can differ from Python's backtracking
  engine as documented above.
- Hard limits: 16 groups, 8192 NFA states, 1000 counted repetitions, parser
  nesting 256.
- The CLI is line-oriented and supports one pattern at a time; no replacement
  mode, recursion, binary-file heuristics, or context options (`-A/-B/-C`).
- Search scratch is allocated per call. A context/reusable-scratch API or
  first-byte/literal prefilter would improve raw throughput and reduce
  per-line allocation overhead.
- Possible future work: `\b`/`\A`/`\Z`, replacement support with `$n`
  references, a reusable scan context, POSIX classes, and a SIMD literal
  prefilter.

## License

MIT License. Copyright (c) 2026 rotr1926-boop. See [LICENSE](LICENSE).

The LICENSE file is the standard MIT text and is included in this repository.
