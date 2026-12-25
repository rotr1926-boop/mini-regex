/*
 * Benchmarks for mini-regex.
 *
 *   bench throughput FILE   scan lines of FILE with several patterns
 *   bench patho             linear-time scaling on backtracking-hostile inputs
 */
#include "miniregex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_sec(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static unsigned char *read_file(const char *path, size_t *out_len)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "bench: cannot open %s\n", path);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    size_t len = (size_t)sz;
    unsigned char *data = malloc(len ? len : 1);
    if (!data) {
        fclose(fp);
        return NULL;
    }
    if (len && fread(data, 1, len, fp) != len) {
        fprintf(stderr, "bench: read error on %s\n", path);
        free(data);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *out_len = len;
    return data;
}

/*
 * Scan the buffer line by line, exactly like the CLI: lines are split on
 * '\n', the terminator is excluded, the final unterminated line counts.
 */
static size_t scan_lines(const mr_regex *re, const unsigned char *data,
                         size_t len, size_t *lines_out)
{
    size_t pos = 0;
    size_t matches = 0;
    size_t lines = 0;
    while (pos < len) {
        const unsigned char *p = data + pos;
        const unsigned char *nl = memchr(p, '\n', len - pos);
        size_t llen = nl ? (size_t)(nl - p) : len - pos;
        mr_match m;
        if (mr_search(re, (const char *)p, llen, 0, &m) == 1)
            matches++;
        lines++;
        pos += llen + (nl ? 1 : 0);
    }
    if (lines_out)
        *lines_out = lines;
    return matches;
}

static int cmd_throughput(const char *path)
{
    size_t len = 0;
    unsigned char *data = read_file(path, &len);
    if (!data)
        return 1;

    static const struct {
        const char *pattern;
        unsigned flags;
        const char *flag_text;
    } cases[] = {
        {"status=503", 0, "-"},
        {"status=5[0-9][0-9]", 0, "-"},
        {"WARN|ERROR|FATAL", 0, "-"},
        {"error", MR_FLAG_ICASE, "-i"},
        {"^2026-12-25.*user=(alice|bob)@", 0, "-"},
    };
    const int repeats = 5;

    size_t total_lines = 0;
    /* First pass over the first pattern also gives the line count; report
     * the input size before the table by measuring it up front. */
    for (size_t i = 0; i < len; i++) {
        if (data[i] == '\n')
            total_lines++;
    }
    if (len > 0 && data[len - 1] != '\n')
        total_lines++;
    printf("input: %s (%zu bytes, %zu lines, %.2f MiB)\n",
           path, len, total_lines, (double)len / (1024.0 * 1024.0));
    printf("pattern                        fl   matches    best_ms    mean_ms       MB/s(best) MB/s(mean)\n");
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        mr_regex *re = NULL;
        mr_error err;
        if (mr_compile(cases[i].pattern, strlen(cases[i].pattern),
                       cases[i].flags, &re, &err) != MR_OK) {
            fprintf(stderr, "bench: compile failed for %s: %s\n",
                    cases[i].pattern, err.message);
            free(data);
            return 1;
        }
        /* Warm up (also faults in pages and validates the expected count). */
        size_t matches = scan_lines(re, data, len, NULL);
        double best = 0.0;
        double sum = 0.0;
        for (int r = 0; r < repeats; r++) {
            double t0 = now_sec();
            size_t m2 = scan_lines(re, data, len, NULL);
            double dt = now_sec() - t0;
            if (m2 != matches) {
                fprintf(stderr, "bench: nondeterministic count for %s\n",
                        cases[i].pattern);
                mr_free(re);
                free(data);
                return 1;
            }
            if (r == 0 || dt < best)
                best = dt;
            sum += dt;
        }
        double mean = sum / repeats;
        double mb = (double)len / (1024.0 * 1024.0);
        printf("%-30s %-4s %10zu %10.3f %10.3f %10.1f %10.1f\n",
               cases[i].pattern, cases[i].flag_text, matches,
               best * 1000.0, mean * 1000.0, mb / best, mb / mean);
        mr_free(re);
    }
    free(data);
    return 0;
}

static int time_no_match(const char *pattern, const size_t *sizes,
                         size_t nsizes, int repeats)
{
    mr_regex *re = NULL;
    mr_error err;
    if (mr_compile(pattern, strlen(pattern), 0, &re, &err) != MR_OK) {
        fprintf(stderr, "bench: compile failed for %s: %s\n", pattern,
                err.message);
        return 1;
    }
    size_t maxn = 0;
    for (size_t i = 0; i < nsizes; i++)
        if (sizes[i] > maxn)
            maxn = sizes[i];
    unsigned char *text = malloc(maxn + 1);
    if (!text) {
        mr_free(re);
        return 1;
    }
    memset(text, 'a', maxn);
    printf("pattern: %s   text: a^N + \"!\"   expected: no match\n", pattern);
    printf("%10s %10s %12s %12s\n", "N", "result", "best_ms", "ns/byte");
    for (size_t i = 0; i < nsizes; i++) {
        size_t n = sizes[i];
        text[n] = '!';
        mr_match m;
        if (mr_search(re, (const char *)text, n + 1, 0, &m) != 0) {
            fprintf(stderr, "bench: unexpected match for %s at N=%zu\n",
                    pattern, n);
            free(text);
            mr_free(re);
            return 1;
        }
        double best = 0.0;
        for (int r = 0; r < repeats; r++) {
            double t0 = now_sec();
            int rc = mr_search(re, (const char *)text, n + 1, 0, &m);
            double dt = now_sec() - t0;
            if (rc != 0) {
                fprintf(stderr, "bench: unexpected match for %s\n", pattern);
                free(text);
                mr_free(re);
                return 1;
            }
            if (r == 0 || dt < best)
                best = dt;
        }
        printf("%10zu %10s %12.4f %12.2f\n", n, "no match", best * 1000.0,
               best * 1e9 / (double)(n + 1));
    }
    printf("\n");
    free(text);
    mr_free(re);
    return 0;
}

static int cmd_patho(void)
{
    static const size_t sizes_long[] = {
        1000, 2000, 4000, 8000, 16000, 32000, 64000, 128000, 256000, 512000,
        1000000
    };
    static const size_t sizes_alt[] = {
        1000, 2000, 4000, 8000, 16000, 32000, 64000, 128000, 256000
    };
    if (time_no_match("(a+)+$", sizes_long,
                      sizeof sizes_long / sizeof sizes_long[0], 3) != 0)
        return 1;
    if (time_no_match("(a|aa)+$", sizes_alt,
                      sizeof sizes_alt / sizeof sizes_alt[0], 3) != 0)
        return 1;

    /* Fixed-size classic backtracking bomb: (a?){25}a{25} on 25 a's. */
    {
        mr_regex *re = NULL;
        mr_error err;
        const int iters = 2000;
        const char *bomb = "(a?){25}a{25}";
        if (mr_compile(bomb, strlen(bomb), 0, &re, &err) != MR_OK) {
            fprintf(stderr, "bench: compile failed: %s\n", err.message);
            return 1;
        }
        char text[25];
        memset(text, 'a', sizeof text);
        mr_match m;
        int rc = mr_search(re, text, sizeof text, 0, &m);
        if (rc != 1 || m.groups[0].start != 0 || m.groups[0].end != 25) {
            fprintf(stderr, "bench: unexpected result for fixed bomb\n");
            mr_free(re);
            return 1;
        }
        double best = 0.0;
        for (int round = 0; round < 5; round++) {
            double t0 = now_sec();
            for (int i = 0; i < iters; i++)
                mr_search(re, text, sizeof text, 0, &m);
            double dt = now_sec() - t0;
            if (round == 0 || dt < best)
                best = dt;
        }
        printf("pattern: (a?){25}a{25}   text: \"a\" x 25   expected: match [0,25)\n");
        printf("best of 5 x %d searches: average %.3f us per search (total %.3f ms)\n\n",
               iters, best * 1e6 / iters, best * 1000.0);
        mr_free(re);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "throughput") == 0)
        return cmd_throughput(argv[2]);
    if (argc == 2 && strcmp(argv[1], "patho") == 0)
        return cmd_patho();
    fprintf(stderr, "usage: %s throughput FILE | patho\n", argv[0]);
    return 2;
}
