/*
 * Recursive-descent parser for the supported regular expression syntax.
 *
 * Grammar (lowest to highest precedence):
 *   alt      := concat ('|' concat)*
 *   concat   := repeat*
 *   repeat   := atom quantifier?
 *   quantifier := ('*' | '+' | '?' | '{' n (',' m?)? '}') '?'?
 *   atom     := literal | '.' | class | '^' | '$' | '\' escape
 *             | '(' alt ')' | '(?:' alt ')'
 */
#include "internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MR_MAX_NESTING 256

typedef struct {
    const unsigned char *pat;
    size_t len;
    size_t pos;
    unsigned flags;
    mr_error *err;
    mr_ast ast;
    int ngroups;
    int depth;
    int failed;
} Parser;

typedef struct {
    int is_class;      /* 1 when this item is \d, \w, \s, ... */
    unsigned char ch;  /* literal byte when is_class == 0 */
    unsigned char esc; /* escape letter when is_class == 1 */
} ClassItem;

static int parse_alt(Parser *p);
static int parse_concat(Parser *p);
static int parse_repeat(Parser *p);
static int parse_atom(Parser *p);

static int is_ascii_letter(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int parse_error(Parser *p, int code, size_t offset, const char *fmt, ...)
{
    if (!p->failed) {
        va_list ap;
        p->failed = 1;
        p->err->code = code;
        p->err->offset = offset;
        va_start(ap, fmt);
        vsnprintf(p->err->message, sizeof p->err->message, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static int fail_oom(Parser *p, size_t offset)
{
    return parse_error(p, MR_ERR_NOMEM, offset, "out of memory");
}

static int ast_new(Parser *p, mr_node_kind kind, size_t pos)
{
    mr_ast *a = &p->ast;
    if (a->nnodes == a->capnodes) {
        int ncap = a->capnodes ? a->capnodes * 2 : 32;
        mr_node *nodes = realloc(a->nodes, (size_t)ncap * sizeof *nodes);
        if (!nodes)
            return fail_oom(p, pos);
        a->nodes = nodes;
        a->capnodes = ncap;
    }
    int idx = a->nnodes++;
    mr_node *n = &a->nodes[idx];
    memset(n, 0, sizeof *n);
    n->kind = kind;
    n->pos = pos;
    n->child = -1;
    return idx;
}

static int ast_add_kid(Parser *p, int parent, int kid)
{
    mr_node *n = &p->ast.nodes[parent];
    if (n->nkids == n->capkids) {
        int ncap = n->capkids ? n->capkids * 2 : 4;
        int *kids = realloc(n->kids, (size_t)ncap * sizeof *kids);
        if (!kids)
            return fail_oom(p, n->pos);
        n->kids = kids;
        n->capkids = ncap;
    }
    n->kids[n->nkids++] = kid;
    return 0;
}

static int make_literal(Parser *p, size_t pos, unsigned char ch)
{
    int id = ast_new(p, MR_NODE_LITERAL, pos);
    if (id < 0)
        return -1;
    p->ast.nodes[id].ch = ch;
    return id;
}

/* Fill a 256-bit set for \d, \D, \w, \W, \s, \S (ASCII semantics). */
static void fill_class_escape(uint64_t bits[4], unsigned char esc)
{
    memset(bits, 0, 4 * sizeof *bits);
    switch (esc) {
    case 'd':
    case 'D':
        for (unsigned c = '0'; c <= '9'; c++)
            mr_bits_set(bits, c);
        if (esc == 'D')
            mr_bits_not(bits);
        break;
    case 'w':
    case 'W':
        for (unsigned c = 0; c < 128; c++) {
            if (mr_is_word(c))
                mr_bits_set(bits, c);
        }
        if (esc == 'W')
            mr_bits_not(bits);
        break;
    case 's':
    case 'S':
        for (unsigned c = 0; c < 128; c++) {
            if (mr_is_space(c))
                mr_bits_set(bits, c);
        }
        if (esc == 'S')
            mr_bits_not(bits);
        break;
    default:
        break;
    }
}

/* Parse an escape outside a character class. p->pos is at the backslash. */
static int parse_escape_atom(Parser *p)
{
    size_t esc = p->pos;
    p->pos++;
    if (p->pos >= p->len)
        return parse_error(p, MR_ERR_SYNTAX, esc, "trailing backslash at end of pattern");
    unsigned char c = p->pat[p->pos++];

    if (c == 'd' || c == 'D' || c == 'w' || c == 'W' || c == 's' || c == 'S') {
        int id = ast_new(p, MR_NODE_CLASS, esc);
        if (id < 0)
            return -1;
        fill_class_escape(p->ast.nodes[id].bits, c);
        return id;
    }

    switch (c) {
    case 'n':
        return make_literal(p, esc, '\n');
    case 'r':
        return make_literal(p, esc, '\r');
    case 't':
        return make_literal(p, esc, '\t');
    case 'f':
        return make_literal(p, esc, '\f');
    case 'v':
        return make_literal(p, esc, '\v');
    case 'a':
        return make_literal(p, esc, '\a');
    case 'b':
        return parse_error(p, MR_ERR_UNSUPPORTED, esc,
                           "unsupported escape '\\b': word boundaries are not supported");
    case 'B':
        return parse_error(p, MR_ERR_UNSUPPORTED, esc,
                           "unsupported escape '\\B': word boundaries are not supported");
    case 'A':
        return parse_error(p, MR_ERR_UNSUPPORTED, esc,
                           "unsupported escape '\\A': absolute start anchor is not supported");
    case 'Z':
        return parse_error(p, MR_ERR_UNSUPPORTED, esc,
                           "unsupported escape '\\Z': absolute end anchor is not supported");
    default:
        break;
    }
    if (c >= '0' && c <= '9') {
        return parse_error(p, MR_ERR_UNSUPPORTED, esc,
                           "unsupported escape '\\%c': numeric escapes and backreferences are not supported",
                           c);
    }
    if (is_ascii_letter(c)) {
        return parse_error(p, MR_ERR_SYNTAX, esc, "bad escape '\\%c'", c);
    }
    /* Punctuation, '_', space and non-ASCII bytes escape to themselves. */
    return make_literal(p, esc, c);
}

/* Parse one item inside a character class. p->pos is at the item start. */
static int parse_class_item(Parser *p, ClassItem *it, size_t *item_pos)
{
    *item_pos = p->pos;
    unsigned char c = p->pat[p->pos];
    if (c == '\\') {
        size_t esc = p->pos;
        p->pos++;
        if (p->pos >= p->len)
            return parse_error(p, MR_ERR_SYNTAX, esc, "trailing backslash at end of pattern");
        unsigned char e = p->pat[p->pos++];
        switch (e) {
        case 'd':
        case 'D':
        case 'w':
        case 'W':
        case 's':
        case 'S':
            it->is_class = 1;
            it->ch = 0;
            it->esc = e;
            return 0;
        case 'n':
            it->is_class = 0;
            it->ch = '\n';
            return 0;
        case 'r':
            it->is_class = 0;
            it->ch = '\r';
            return 0;
        case 't':
            it->is_class = 0;
            it->ch = '\t';
            return 0;
        case 'f':
            it->is_class = 0;
            it->ch = '\f';
            return 0;
        case 'v':
            it->is_class = 0;
            it->ch = '\v';
            return 0;
        case 'a':
            it->is_class = 0;
            it->ch = '\a';
            return 0;
        case 'b':
            /* Inside a class \b is a backspace, as in Python. */
            it->is_class = 0;
            it->ch = '\b';
            return 0;
        default:
            break;
        }
        if (e >= '0' && e <= '9') {
            return parse_error(p, MR_ERR_UNSUPPORTED, esc,
                               "unsupported escape '\\%c': numeric escapes are not supported in character classes",
                               e);
        }
        if (is_ascii_letter(e)) {
            return parse_error(p, MR_ERR_SYNTAX, esc, "bad escape '\\%c' in character class", e);
        }
        it->is_class = 0;
        it->ch = e;
        return 0;
    }
    p->pos++;
    it->is_class = 0;
    it->ch = c;
    return 0;
}

/* Parse a character class. p->pos is at '['. */
static int parse_class(Parser *p)
{
    size_t open = p->pos;
    p->pos++;
    int negated = 0;
    if (p->pos < p->len && p->pat[p->pos] == '^') {
        negated = 1;
        p->pos++;
    }

    uint64_t bits[4] = {0, 0, 0, 0};
    int first = 1;
    for (;;) {
        if (p->pos >= p->len)
            return parse_error(p, MR_ERR_SYNTAX, open, "unterminated character class: missing ']'");
        if (p->pat[p->pos] == ']' && !first) {
            p->pos++;
            break;
        }

        ClassItem a;
        size_t apos;
        if (parse_class_item(p, &a, &apos) < 0)
            return -1;

        if (p->pos < p->len && p->pat[p->pos] == '-' &&
            p->pos + 1 < p->len && p->pat[p->pos + 1] != ']') {
            /* Range: item '-' item. Class escapes cannot be endpoints. */
            if (a.is_class) {
                return parse_error(p, MR_ERR_SYNTAX, apos,
                                   "bad character range: a class escape cannot be a range endpoint");
            }
            p->pos++; /* consume '-' */
            ClassItem b;
            size_t bpos;
            if (p->pos >= p->len)
                return parse_error(p, MR_ERR_SYNTAX, open, "unterminated character class: missing ']'");
            if (parse_class_item(p, &b, &bpos) < 0)
                return -1;
            if (b.is_class) {
                return parse_error(p, MR_ERR_SYNTAX, apos,
                                   "bad character range: a class escape cannot be a range endpoint");
            }
            if (b.ch < a.ch) {
                return parse_error(p, MR_ERR_SYNTAX, apos,
                                   "invalid character range: start byte 0x%02x is greater than end byte 0x%02x",
                                   (unsigned)a.ch, (unsigned)b.ch);
            }
            for (unsigned c = a.ch; c <= b.ch; c++)
                mr_bits_set(bits, c);
        } else if (a.is_class) {
            uint64_t tmp[4];
            fill_class_escape(tmp, a.esc);
            mr_bits_or(bits, tmp);
        } else {
            mr_bits_set(bits, a.ch);
        }
        first = 0;
    }

    /* Case folding happens before negation: [^a] with ICASE excludes 'A' too. */
    if (p->flags & MR_FLAG_ICASE) {
        for (unsigned c = 'a'; c <= 'z'; c++) {
            if (mr_bits_test(bits, c))
                mr_bits_set(bits, c - 32);
            if (mr_bits_test(bits, c - 32))
                mr_bits_set(bits, c);
        }
    }
    if (negated)
        mr_bits_not(bits);

    int id = ast_new(p, MR_NODE_CLASS, open);
    if (id < 0)
        return -1;
    memcpy(p->ast.nodes[id].bits, bits, sizeof bits);
    return id;
}

/* Parse {n}, {n,} or {n,m}. p->pos is at '{'. On success p->pos is past '}'. */
static int parse_braces(Parser *p, size_t qpos, int *out_min, int *out_max)
{
    p->pos++; /* consume '{' */
    if (p->pos >= p->len || p->pat[p->pos] < '0' || p->pat[p->pos] > '9') {
        return parse_error(p, MR_ERR_SYNTAX, qpos,
                           "invalid repetition: expected a digit after '{'");
    }
    long lo = 0;
    while (p->pos < p->len && p->pat[p->pos] >= '0' && p->pat[p->pos] <= '9') {
        if (lo <= MR_MAX_REPEAT)
            lo = lo * 10 + (p->pat[p->pos] - '0');
        p->pos++;
    }
    long hi;
    if (p->pos < p->len && p->pat[p->pos] == '}') {
        p->pos++;
        hi = lo;
    } else if (p->pos < p->len && p->pat[p->pos] == ',') {
        p->pos++;
        if (p->pos < p->len && p->pat[p->pos] == '}') {
            p->pos++;
            hi = -1;
        } else {
            if (p->pos >= p->len || p->pat[p->pos] < '0' || p->pat[p->pos] > '9') {
                return parse_error(p, MR_ERR_SYNTAX, qpos,
                                   "invalid repetition: expected a digit or '}' after ','");
            }
            hi = 0;
            while (p->pos < p->len && p->pat[p->pos] >= '0' && p->pat[p->pos] <= '9') {
                if (hi <= MR_MAX_REPEAT)
                    hi = hi * 10 + (p->pat[p->pos] - '0');
                p->pos++;
            }
            if (p->pos >= p->len || p->pat[p->pos] != '}') {
                return parse_error(p, MR_ERR_SYNTAX, qpos,
                                   "invalid repetition: missing '}'");
            }
            p->pos++;
        }
    } else {
        return parse_error(p, MR_ERR_SYNTAX, qpos,
                           "invalid repetition: expected '}' or ','");
    }

    if (lo > MR_MAX_REPEAT || (hi >= 0 && hi > MR_MAX_REPEAT)) {
        return parse_error(p, MR_ERR_SYNTAX, qpos,
                           "repetition count exceeds the limit of %d", MR_MAX_REPEAT);
    }
    if (hi >= 0 && lo > hi) {
        return parse_error(p, MR_ERR_SYNTAX, qpos,
                           "invalid repetition range: minimum %ld exceeds maximum %ld",
                           lo, hi);
    }
    *out_min = (int)lo;
    *out_max = (int)hi;
    return 0;
}

static int is_quant_start(unsigned char c)
{
    return c == '*' || c == '+' || c == '?' || c == '{';
}

/* repeat := atom quantifier? */
static int parse_repeat(Parser *p)
{
    int atom = parse_atom(p);
    if (atom < 0)
        return -1;
    if (p->pos >= p->len || !is_quant_start(p->pat[p->pos]))
        return atom;

    size_t qpos = p->pos;
    mr_node_kind akind = p->ast.nodes[atom].kind;
    if (akind == MR_NODE_BOL || akind == MR_NODE_EOL) {
        return parse_error(p, MR_ERR_SYNTAX, qpos,
                           "quantifier has nothing to repeat: anchors cannot be quantified");
    }

    int min = 0, max = 0;
    unsigned char q = p->pat[p->pos];
    switch (q) {
    case '*':
        min = 0;
        max = -1;
        p->pos++;
        break;
    case '+':
        min = 1;
        max = -1;
        p->pos++;
        break;
    case '?':
        min = 0;
        max = 1;
        p->pos++;
        break;
    case '{':
        if (parse_braces(p, qpos, &min, &max) < 0)
            return -1;
        break;
    default:
        return parse_error(p, MR_ERR_SYNTAX, qpos, "internal error: bad quantifier");
    }

    int lazy = 0;
    if (p->pos < p->len && p->pat[p->pos] == '?') {
        lazy = 1;
        p->pos++;
    }
    if (p->pos < p->len && is_quant_start(p->pat[p->pos])) {
        return parse_error(p, MR_ERR_SYNTAX, p->pos,
                           "multiple repeat: quantifier cannot be applied to a quantified atom");
    }

    int node = ast_new(p, MR_NODE_REPEAT, qpos);
    if (node < 0)
        return -1;
    mr_node *n = &p->ast.nodes[node];
    n->child = atom;
    n->min = min;
    n->max = max;
    n->lazy = lazy;
    return node;
}

/* atom := literal | '.' | class | '^' | '$' | escape | group */
static int parse_atom(Parser *p)
{
    size_t pos = p->pos;
    unsigned char c = p->pat[p->pos];
    switch (c) {
    case '(': {
        p->pos++;
        int capturing = 1;
        if (p->pos < p->len && p->pat[p->pos] == '?') {
            if (p->pos + 1 < p->len && p->pat[p->pos + 1] == ':') {
                capturing = 0;
                p->pos += 2;
            } else {
                return parse_error(p, MR_ERR_UNSUPPORTED, pos,
                                   "unsupported group syntax: only (...) and (?:...) groups are supported");
            }
        }
        int gid = 0;
        if (capturing) {
            if (p->ngroups >= MR_MAX_GROUPS) {
                return parse_error(p, MR_ERR_TOO_MANY_GROUPS, pos,
                                   "too many capture groups (maximum %d)", MR_MAX_GROUPS);
            }
            gid = ++p->ngroups;
        }
        if (p->depth >= MR_MAX_NESTING) {
            return parse_error(p, MR_ERR_SYNTAX, pos,
                               "pattern nesting is too deep (maximum %d)", MR_MAX_NESTING);
        }
        p->depth++;
        int inner = parse_alt(p);
        p->depth--;
        if (inner < 0)
            return -1;
        if (p->pos >= p->len || p->pat[p->pos] != ')')
            return parse_error(p, MR_ERR_SYNTAX, pos, "unclosed group: missing ')'");
        p->pos++;
        if (!capturing)
            return inner;
        int g = ast_new(p, MR_NODE_GROUP, pos);
        if (g < 0)
            return -1;
        p->ast.nodes[g].child = inner;
        p->ast.nodes[g].group = gid;
        return g;
    }
    case '[':
        return parse_class(p);
    case '.':
        p->pos++;
        return ast_new(p, MR_NODE_DOT, pos);
    case '^':
        p->pos++;
        return ast_new(p, MR_NODE_BOL, pos);
    case '$':
        p->pos++;
        return ast_new(p, MR_NODE_EOL, pos);
    case '\\':
        return parse_escape_atom(p);
    case '*':
    case '+':
    case '?':
        return parse_error(p, MR_ERR_SYNTAX, pos,
                           "quantifier '%c' has nothing to repeat", (char)c);
    case '{':
        return parse_error(p, MR_ERR_SYNTAX, pos,
                           "quantifier '{' has nothing to repeat (escape a literal '{' as '\\{')");
    default: {
        /* Literal byte, including ']', '}' and non-ASCII bytes. */
        p->pos++;
        return make_literal(p, pos, c);
    }
    }
}

/* alt := concat ('|' concat)* */
static int parse_alt(Parser *p)
{
    size_t start = p->pos;
    int first = parse_concat(p);
    if (first < 0)
        return -1;
    if (p->pos >= p->len || p->pat[p->pos] != '|')
        return first;

    int alt = ast_new(p, MR_NODE_ALT, start);
    if (alt < 0)
        return -1;
    if (ast_add_kid(p, alt, first) < 0)
        return -1;
    while (p->pos < p->len && p->pat[p->pos] == '|') {
        p->pos++;
        int branch = parse_concat(p);
        if (branch < 0)
            return -1;
        if (ast_add_kid(p, alt, branch) < 0)
            return -1;
    }
    return alt;
}

/* concat := repeat* */
static int parse_concat(Parser *p)
{
    size_t start = p->pos;
    int cat = -1;
    while (p->pos < p->len) {
        unsigned char c = p->pat[p->pos];
        if (c == '|' || c == ')')
            break;
        int item = parse_repeat(p);
        if (item < 0)
            return -1;
        if (cat < 0) {
            cat = ast_new(p, MR_NODE_CONCAT, start);
            if (cat < 0)
                return -1;
        }
        if (ast_add_kid(p, cat, item) < 0)
            return -1;
    }
    if (cat < 0) {
        cat = ast_new(p, MR_NODE_EMPTY, start);
        if (cat < 0)
            return -1;
    }
    return cat;
}

int mr_parse(const unsigned char *pat, size_t len, unsigned flags,
             mr_error *err, mr_ast *out)
{
    Parser p;
    memset(&p, 0, sizeof p);
    p.pat = pat;
    p.len = len;
    p.flags = flags;
    p.err = err;
    memset(out, 0, sizeof *out);

    int root = parse_alt(&p);
    if (root >= 0 && p.pos < p.len) {
        if (p.pat[p.pos] == ')') {
            parse_error(&p, MR_ERR_SYNTAX, p.pos, "unmatched ')'");
        } else {
            parse_error(&p, MR_ERR_SYNTAX, p.pos, "unexpected character '%c'", (char)p.pat[p.pos]);
        }
        root = -1;
    }
    if (root < 0) {
        mr_ast_free(&p.ast);
        return p.err->code;
    }
    out->nodes = p.ast.nodes;
    out->nnodes = p.ast.nnodes;
    out->capnodes = p.ast.capnodes;
    out->root = root;
    out->ngroups = p.ngroups;
    return MR_OK;
}

void mr_ast_free(mr_ast *ast)
{
    if (!ast)
        return;
    for (int i = 0; i < ast->nnodes; i++)
        free(ast->nodes[i].kids);
    free(ast->nodes);
    ast->nodes = NULL;
    ast->nnodes = 0;
    ast->capnodes = 0;
    ast->root = 0;
    ast->ngroups = 0;
}
