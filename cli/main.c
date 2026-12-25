/*
 * mini-regex command line tool: a small grep-like line matcher.
 *
 * Lines are split on '\n' (the terminator is stripped). '\r' and NUL bytes
 * are ordinary line content. Each line is searched independently with the
 * library engine.
 */
#include "miniregex.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROG_NAME "mini-regex"

typedef struct {
    int icase;
    int invert;
    int line_number;
    int count;
    int only_matching;
    int quiet;
    int multiline;
    int dotall;
    const char *const *files;
    int nfiles;
} Options;

typedef struct {
    FILE *fp;
    unsigned char buf[1u << 16];
    size_t pos;
    size_t len;
} Reader;

typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} Line;

static void print_usage(FILE *out)
{
    fputs("Usage: " PROG_NAME " [OPTION]... PATTERN [FILE]...\n"
          "Search for PATTERN in each FILE or standard input (line oriented).\n"
          "\n"
          "  -i            ignore case (ASCII)\n"
          "  -v            select lines that do not contain a match\n"
          "  -n            print the 1-based line number of each selected line\n"
          "  -c            print only the count of selected lines per input\n"
          "  -o            print every non-empty match on its own line\n"
          "  -q            quiet: print nothing, exit 0 on the first selected line\n"
          "  -m            multiline flag: ^ and $ also match at line boundaries\n"
          "  -s            dotall flag: '.' also matches newline\n"
          "  -e PATTERN    use PATTERN (at most one -e; positionals are then files)\n"
          "      --help    display this help and exit\n"
          "      --version display version information and exit\n"
          "      --        end of options\n"
          "\n"
          "With no FILE, or when FILE is -, read standard input. When more than\n"
          "one FILE is given, every output line is prefixed with 'FILE:'.\n"
          "\n"
          "Exit status: 0 if a selected line was found, 1 if none was found,\n"
          "2 on error (invalid pattern, bad option, unreadable file).\n",
          out);
}

static void usage_error(const char *fmt, const char *arg)
{
    fputs(PROG_NAME ": ", stderr);
    fprintf(stderr, fmt, arg);
    fputc('\n', stderr);
    fputs("Try '" PROG_NAME " --help' for more information.\n", stderr);
}

static int line_reserve(Line *ln, size_t need)
{
    if (need <= ln->cap)
        return 0;
    size_t ncap = ln->cap ? ln->cap : 256;
    while (ncap < need) {
        if (ncap > ((size_t)-1) / 2) {
            ncap = need;
            break;
        }
        ncap *= 2;
    }
    unsigned char *data = realloc(ln->data, ncap);
    if (!data)
        return -1;
    ln->data = data;
    ln->cap = ncap;
    return 0;
}

static void reader_init(Reader *r, FILE *fp)
{
    r->fp = fp;
    r->pos = 0;
    r->len = 0;
}

/*
 * Read the next line (without its trailing '\n') into ln.
 * Returns 1 for a line, 0 at end of file, -1 on a read error.
 * The final line is returned even when it has no trailing newline.
 */
static int reader_next(Reader *r, Line *ln)
{
    ln->len = 0;
    int got_any = 0;
    for (;;) {
        if (r->pos < r->len) {
            unsigned char *start = r->buf + r->pos;
            size_t avail = r->len - r->pos;
            unsigned char *nl = memchr(start, '\n', avail);
            size_t take = nl ? (size_t)(nl - start) : avail;
            if (take > 0) {
                if (line_reserve(ln, ln->len + take) < 0)
                    return -1;
                memcpy(ln->data + ln->len, start, take);
                ln->len += take;
                got_any = 1;
            }
            if (nl) {
                r->pos += take + 1;
                return 1;
            }
            r->pos = r->len;
        }
        size_t got = fread(r->buf, 1, sizeof r->buf, r->fp);
        r->pos = 0;
        r->len = got;
        if (got == 0) {
            if (ferror(r->fp))
                return -1;
            return got_any ? 1 : 0;
        }
    }
}

static void print_prefix(const Options *o, FILE *out, const char *name,
                         int print_name, size_t lineno)
{
    if (print_name) {
        fwrite(name, 1, strlen(name), out);
        fputc(':', out);
    }
    if (o->line_number)
        fprintf(out, "%zu:", lineno);
}

/*
 * Process one input stream. Returns:
 *   0  finished normally
 *   1  -q found a selected line (stop everything, exit 0)
 *  -1  error (diagnostic already printed)
 */
static int process_stream(const Options *o, const mr_regex *re, FILE *fp,
                          const char *name, int print_name,
                          unsigned long *total_selected)
{
    Reader *r = malloc(sizeof *r);
    if (!r) {
        fprintf(stderr, PROG_NAME ": out of memory\n");
        return -1;
    }
    reader_init(r, fp);
    Line ln;
    ln.data = NULL;
    ln.len = 0;
    ln.cap = 0;

    size_t lineno = 0;
    unsigned long selected_count = 0;
    int result = 0;

    for (;;) {
        int rr = reader_next(r, &ln);
        if (rr == 0)
            break;
        if (rr < 0) {
            fprintf(stderr, PROG_NAME ": %s: read error: %s\n", name,
                    strerror(errno));
            result = -1;
            break;
        }
        lineno++;
        const char *data = (const char *)(ln.data ? ln.data : (unsigned char *)"");
        mr_match m;
        int rc = mr_search(re, data, ln.len, 0, &m);
        if (rc < 0) {
            fprintf(stderr, PROG_NAME ": out of memory while matching\n");
            result = -1;
            break;
        }
        int matched = (rc == 1);
        int selected = o->invert ? !matched : matched;
        if (!selected)
            continue;

        if (o->quiet) {
            result = 1;
            break;
        }
        selected_count++;
        if (o->count)
            continue;

        if (o->only_matching) {
            /* -v is rejected for -o, so selected lines contain a match. */
            size_t pos = 0;
            unsigned scan_flags = 0;
            while (pos <= ln.len) {
                mr_match mm;
                int r2 = mr_search_ex(re, data, ln.len, pos, scan_flags, &mm);
                if (r2 <= 0) {
                    if (r2 < 0) {
                        fprintf(stderr, PROG_NAME ": out of memory while matching\n");
                        result = -1;
                    }
                    break;
                }
                size_t s = mm.groups[0].start;
                size_t e = mm.groups[0].end;
                if (e > s) {
                    print_prefix(o, stdout, name, print_name, lineno);
                    fwrite(ln.data + s, 1, e - s, stdout);
                    fputc('\n', stdout);
                }
                /* Python-compatible iteration: after an empty match, try
                 * the same position again without accepting another empty
                 * match there; non-empty matches at that position still
                 * count, then advance normally. */
                if (s == e && e == ln.len)
                    break;
                pos = e;
                scan_flags = (s == e) ? MR_SEARCH_ADVANCE : 0;
            }
        } else {
            print_prefix(o, stdout, name, print_name, lineno);
            if (ln.len > 0)
                fwrite(ln.data, 1, ln.len, stdout);
            fputc('\n', stdout);
        }
        if (result < 0)
            break;
    }

    if (o->count && result == 0) {
        if (print_name) {
            fwrite(name, 1, strlen(name), stdout);
            fputc(':', stdout);
        }
        fprintf(stdout, "%lu\n", selected_count);
    }

    free(ln.data);
    free(r);
    if (result == 0)
        *total_selected += selected_count;
    return result;
}

int main(int argc, char **argv)
{
    Options o;
    memset(&o, 0, sizeof o);
    const char *pattern = NULL;
    int have_pattern = 0;

    const char **files = malloc((size_t)(argc > 0 ? argc : 1) * sizeof *files);
    if (!files) {
        fputs(PROG_NAME ": out of memory\n", stderr);
        return 2;
    }
    int nfiles = 0;

    int i = 1;
    for (; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "--") == 0) {
            i++;
            break;
        }
        if (strcmp(arg, "--help") == 0) {
            print_usage(stdout);
            free(files);
            return 0;
        }
        if (strcmp(arg, "--version") == 0) {
            printf(PROG_NAME " " MR_VERSION "\n");
            free(files);
            return 0;
        }
        if (arg[0] != '-' || arg[1] == '\0')
            break;
        if (arg[1] == '-') {
            usage_error("unrecognized option '%s'", arg);
            free(files);
            return 2;
        }
        for (size_t j = 1; arg[j] != '\0'; j++) {
            char c = arg[j];
            switch (c) {
            case 'i':
                o.icase = 1;
                break;
            case 'v':
                o.invert = 1;
                break;
            case 'n':
                o.line_number = 1;
                break;
            case 'c':
                o.count = 1;
                break;
            case 'o':
                o.only_matching = 1;
                break;
            case 'q':
                o.quiet = 1;
                break;
            case 'm':
                o.multiline = 1;
                break;
            case 's':
                o.dotall = 1;
                break;
            case 'e': {
                if (have_pattern) {
                    usage_error("%s", "only one pattern is supported");
                    free(files);
                    return 2;
                }
                if (arg[j + 1] != '\0') {
                    pattern = &arg[j + 1];
                    j += strlen(&arg[j + 1]); /* consume the rest as PATTERN */
                } else if (i + 1 < argc) {
                    pattern = argv[++i];
                } else {
                    usage_error("%s", "option requires an argument -- 'e'");
                    free(files);
                    return 2;
                }
                have_pattern = 1;
                break;
            }
            default: {
                char opt[2] = {c, '\0'};
                usage_error("invalid option -- '%s'", opt);
                free(files);
                return 2;
            }
            }
        }
    }

    if (!have_pattern) {
        if (i >= argc) {
            usage_error("%s", "missing PATTERN");
            free(files);
            return 2;
        }
        pattern = argv[i++];
        have_pattern = 1;
    }
    for (; i < argc; i++)
        files[nfiles++] = argv[i];

    if (o.only_matching && o.invert) {
        usage_error("%s", "options -o and -v are mutually exclusive");
        free(files);
        return 2;
    }

    unsigned flags = 0;
    if (o.icase)
        flags |= MR_FLAG_ICASE;
    if (o.multiline)
        flags |= MR_FLAG_MULTILINE;
    if (o.dotall)
        flags |= MR_FLAG_DOTALL;

    mr_regex *re = NULL;
    mr_error err;
    int rc = mr_compile(pattern, strlen(pattern), flags, &re, &err);
    if (rc != MR_OK) {
        fprintf(stderr, PROG_NAME ": invalid pattern at offset %zu: %s\n",
                err.offset, err.message);
        free(files);
        return 2;
    }
    o.files = files;
    o.nfiles = nfiles;

    int had_error = 0;
    unsigned long total_selected = 0;

    if (nfiles == 0) {
        int r = process_stream(&o, re, stdin, "(standard input)", 0,
                               &total_selected);
        if (r == 1) {
            mr_free(re);
            free(files);
            return 0;
        }
        if (r < 0)
            had_error = 1;
    } else {
        for (int f = 0; f < nfiles; f++) {
            const char *name = files[f];
            int is_stdin = (strcmp(name, "-") == 0);
            FILE *fp = is_stdin ? stdin : fopen(name, "rb");
            if (!fp) {
                fprintf(stderr, PROG_NAME ": %s: %s\n", name, strerror(errno));
                had_error = 1;
                continue;
            }
            int print_name = nfiles > 1 ? 1 : 0;
            int r = process_stream(&o, re, fp, name, print_name,
                                   &total_selected);
            if (!is_stdin)
                fclose(fp);
            if (r == 1) {
                mr_free(re);
                free(files);
                return 0;
            }
            if (r < 0)
                had_error = 1;
        }
    }

    int write_failed = fflush(stdout) != 0 || ferror(stdout);
    if (write_failed) {
        fprintf(stderr, PROG_NAME ": write error: %s\n", strerror(errno));
        had_error = 1;
    }

    mr_free(re);
    free(files);
    if (had_error)
        return 2;
    return total_selected > 0 ? 0 : 1;
}
