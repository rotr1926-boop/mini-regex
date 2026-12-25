/* Public API entry points. */
#include "internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void mr_set_error(mr_error *err, int code, size_t offset, const char *fmt, ...)
{
    if (!err)
        return;
    err->code = code;
    err->offset = offset;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err->message, sizeof err->message, fmt, ap);
    va_end(ap);
}

int mr_compile(const char *pattern, size_t len, unsigned flags, mr_regex **out,
               mr_error *err)
{
    mr_error local;
    if (!err)
        err = &local;
    memset(err, 0, sizeof *err);
    if (out)
        *out = NULL;

    if (!out || (pattern == NULL && len != 0)) {
        mr_set_error(err, MR_ERR_INVALID_ARG, 0, "invalid argument to mr_compile");
        return MR_ERR_INVALID_ARG;
    }
    if (flags & ~MR_FLAG_ALL) {
        mr_set_error(err, MR_ERR_UNSUPPORTED, 0,
                     "unknown compile flags 0x%x", flags & ~MR_FLAG_ALL);
        return MR_ERR_UNSUPPORTED;
    }

    mr_ast ast;
    memset(&ast, 0, sizeof ast);
    const unsigned char *bytes = (const unsigned char *)(pattern ? pattern : "");
    int rc = mr_parse(bytes, len, flags, err, &ast);
    if (rc != MR_OK)
        return rc;

    mr_regex *re = NULL;
    rc = mr_compile_ast(&ast, flags, err, &re);
    mr_ast_free(&ast);
    if (rc != MR_OK)
        return rc;
    *out = re;
    return MR_OK;
}

void mr_free(mr_regex *re)
{
    mr_free_program(re);
}

int mr_search(const mr_regex *re, const char *text, size_t len, size_t start,
              mr_match *match)
{
    return mr_vm_run(re, text, len, start, 0, match);
}

int mr_search_ex(const mr_regex *re, const char *text, size_t len, size_t start,
                 unsigned search_flags, mr_match *match)
{
    if ((search_flags & ~MR_SEARCH_ADVANCE) != 0)
        return -1;
    unsigned vm_flags = (search_flags & MR_SEARCH_ADVANCE) ? MR_VM_ADVANCE : 0;
    return mr_vm_run(re, text, len, start, vm_flags, match);
}

int mr_fullmatch(const mr_regex *re, const char *text, size_t len,
                 mr_match *match)
{
    return mr_vm_run(re, text, len, 0, MR_VM_FULLMATCH, match);
}

size_t mr_find_all(const mr_regex *re, const char *text, size_t len,
                   mr_match_fn fn, void *ctx)
{
    if (!re || !fn || (text == NULL && len != 0))
        return MR_UNSET;
    size_t pos = 0;
    unsigned flags = 0;
    size_t count = 0;
    for (;;) {
        mr_match m;
        int r = mr_vm_run(re, text, len, pos,
                          flags ? MR_VM_ADVANCE : 0, &m);
        if (r < 0)
            return MR_UNSET;
        if (r == 0)
            break;
        count++;
        if (fn(&m, ctx) != 0)
            break;
        size_t s = m.groups[0].start;
        size_t e = m.groups[0].end;
        /* An empty match at the very end cannot be followed by another. */
        if (s == e && e == len)
            break;
        pos = e;
        flags = (s == e) ? 1u : 0u;
    }
    return count;
}

size_t mr_group_count(const mr_regex *re)
{
    return re ? (size_t)re->ngroups : 0;
}

unsigned mr_flags(const mr_regex *re)
{
    return re ? re->flags : 0u;
}
