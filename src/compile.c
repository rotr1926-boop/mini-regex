/*
 * Thompson NFA construction from the AST.
 *
 * Every fragment has a start state and a list of "outgoing holes"
 * (instruction index + field x/y) that must be patched to the next
 * fragment. Character tests are compiled to 256-bit sets so the VM tests a
 * byte in constant time.
 */
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int state;
    int field; /* 0 = instruction x, 1 = instruction y */
} PatchRef;

typedef struct {
    PatchRef *items;
    int n;
    int cap;
} PatchList;

typedef struct {
    int start;
    PatchList out;
} Frag;

typedef struct {
    const mr_ast *ast;
    unsigned flags;
    mr_error *err;
    mr_inst *prog;
    int n;
    int cap;
    int failed;
    int code;
    size_t cur_pos; /* pattern offset of the node being compiled */
} Comp;

static Frag compile_node(Comp *c, int node_idx);

static Frag no_frag(void)
{
    Frag f;
    f.start = -1;
    f.out.items = NULL;
    f.out.n = 0;
    f.out.cap = 0;
    return f;
}

static int comp_fail(Comp *c, int code, size_t pos, const char *msg)
{
    if (!c->failed) {
        c->failed = 1;
        c->code = code;
        mr_set_error(c->err, code, pos, "%s", msg);
    }
    return -1;
}

static void free_patchlist(PatchList *l)
{
    free(l->items);
    l->items = NULL;
    l->n = 0;
    l->cap = 0;
}

/* Append a new instruction. Returns its index or -1 on failure. */
static int emit(Comp *c, mr_op op, int x, int y)
{
    if (c->failed)
        return -1;
    if (c->n >= MR_MAX_STATES) {
        if (!c->failed) {
            c->failed = 1;
            c->code = MR_ERR_TOO_MANY_STATES;
            mr_set_error(c->err, c->code, c->cur_pos,
                         "pattern is too large: exceeds the limit of %d NFA states",
                         MR_MAX_STATES);
        }
        return -1;
    }
    if (c->n == c->cap) {
        int ncap = c->cap ? c->cap * 2 : 64;
        if (ncap > MR_MAX_STATES)
            ncap = MR_MAX_STATES;
        mr_inst *prog = realloc(c->prog, (size_t)ncap * sizeof *prog);
        if (!prog) {
            comp_fail(c, MR_ERR_NOMEM, c->cur_pos, "out of memory");
            return -1;
        }
        c->prog = prog;
        c->cap = ncap;
    }
    mr_inst *in = &c->prog[c->n];
    memset(in, 0, sizeof *in);
    in->op = op;
    in->x = x;
    in->y = y;
    return c->n++;
}

static int push_patch(Comp *c, PatchList *l, int state, int field)
{
    if (l->n == l->cap) {
        int ncap = l->cap ? l->cap * 2 : 4;
        PatchRef *items = realloc(l->items, (size_t)ncap * sizeof *items);
        if (!items) {
            comp_fail(c, MR_ERR_NOMEM, c->cur_pos, "out of memory");
            return -1;
        }
        l->items = items;
        l->cap = ncap;
    }
    l->items[l->n].state = state;
    l->items[l->n].field = field;
    l->n++;
    return 0;
}

static void patch_list(Comp *c, PatchList *l, int target)
{
    for (int i = 0; i < l->n; i++) {
        mr_inst *in = &c->prog[l->items[i].state];
        if (l->items[i].field == 0)
            in->x = target;
        else
            in->y = target;
    }
    free_patchlist(l);
}

/*
 * Append fragment `next` after `cur`. Takes ownership of next->out in all
 * cases (on success it becomes cur->out, on failure it is freed).
 */
static void append_frag(Comp *c, Frag *cur, int *have, Frag *next)
{
    if (!*have) {
        *cur = *next;
        next->out.items = NULL;
        next->out.n = 0;
        next->out.cap = 0;
        *have = 1;
        return;
    }
    patch_list(c, &cur->out, next->start);
    cur->out = next->out;
    next->out.items = NULL;
    next->out.n = 0;
    next->out.cap = 0;
}

/* Wrap a single-out instruction (already emitted) as a fragment. */
static Frag single_out_frag(Comp *c, int state)
{
    Frag f = no_frag();
    if (state < 0)
        return f;
    f.start = state;
    if (push_patch(c, &f.out, state, 0) < 0) {
        free_patchlist(&f.out);
        f.start = -1;
    }
    return f;
}

/* Compile an atom to a fragment with one CHAR instruction. */
static Frag compile_char(Comp *c, const uint64_t bits[4])
{
    int s = emit(c, MR_OP_CHAR, -1, 0);
    if (s < 0)
        return no_frag();
    memcpy(c->prog[s].bits, bits, 4 * sizeof(uint64_t));
    return single_out_frag(c, s);
}

static Frag compile_empty(Comp *c)
{
    int s = emit(c, MR_OP_JMP, -1, 0);
    if (s < 0)
        return no_frag();
    return single_out_frag(c, s);
}

/* Compile one optional copy (for {min,max} with max finite). */
static Frag compile_optional(Comp *c, int child, int lazy)
{
    Frag body = compile_node(c, child);
    if (body.start < 0)
        return no_frag();
    /* Greedy prefers the body (x); lazy prefers skipping (x = continuation). */
    int sp = emit(c, MR_OP_SPLIT, lazy ? -1 : body.start,
                  lazy ? body.start : -1);
    if (sp < 0) {
        free_patchlist(&body.out);
        return no_frag();
    }
    if (push_patch(c, &body.out, sp, lazy ? 0 : 1) < 0) {
        free_patchlist(&body.out);
        return no_frag();
    }
    Frag f = no_frag();
    f.start = sp;
    f.out = body.out;
    body.out.items = NULL;
    body.out.n = 0;
    body.out.cap = 0;
    return f;
}

/* Compile an unbounded tail: child* (or child*? when lazy). */
static Frag compile_star(Comp *c, int child, int lazy)
{
    Frag body = compile_node(c, child);
    if (body.start < 0)
        return no_frag();
    int sp = emit(c, MR_OP_SPLIT, lazy ? -1 : body.start,
                  lazy ? body.start : -1);
    if (sp < 0) {
        free_patchlist(&body.out);
        return no_frag();
    }
    /* Loop back from the end of the body to the split. */
    patch_list(c, &body.out, sp);
    Frag f = no_frag();
    f.start = sp;
    /* The loop exit is the continuation to be patched by our caller. */
    if (push_patch(c, &f.out, sp, lazy ? 0 : 1) < 0) {
        free_patchlist(&f.out);
        return no_frag();
    }
    return f;
}

static Frag compile_node(Comp *c, int node_idx)
{
    const mr_node *node = &c->ast->nodes[node_idx];
    if (c->failed)
        return no_frag();
    c->cur_pos = node->pos;

    switch (node->kind) {
    case MR_NODE_EMPTY:
        return compile_empty(c);

    case MR_NODE_LITERAL: {
        uint64_t bits[4] = {0, 0, 0, 0};
        unsigned ch = node->ch;
        mr_bits_set(bits, ch);
        if (c->flags & MR_FLAG_ICASE) {
            if (ch >= 'a' && ch <= 'z')
                mr_bits_set(bits, ch - ('a' - 'A'));
            else if (ch >= 'A' && ch <= 'Z')
                mr_bits_set(bits, ch + ('a' - 'A'));
        }
        return compile_char(c, bits);
    }

    case MR_NODE_DOT: {
        uint64_t bits[4] = {0, 0, 0, 0};
        for (unsigned ch = 0; ch < 256; ch++) {
            if (ch != '\n' || (c->flags & MR_FLAG_DOTALL))
                mr_bits_set(bits, ch);
        }
        return compile_char(c, bits);
    }

    case MR_NODE_CLASS:
        return compile_char(c, node->bits);

    case MR_NODE_BOL: {
        mr_op op = (c->flags & MR_FLAG_MULTILINE) ? MR_OP_BOL_LINE
                                                  : MR_OP_BOL_START;
        return single_out_frag(c, emit(c, op, -1, 0));
    }

    case MR_NODE_EOL: {
        mr_op op = (c->flags & MR_FLAG_MULTILINE) ? MR_OP_EOL_LINE
                                                  : MR_OP_EOL_END;
        return single_out_frag(c, emit(c, op, -1, 0));
    }

    case MR_NODE_CONCAT: {
        Frag cur = no_frag();
        int have = 0;
        for (int i = 0; i < node->nkids; i++) {
            Frag f = compile_node(c, node->kids[i]);
            if (f.start < 0) {
                free_patchlist(&cur.out);
                return no_frag();
            }
            append_frag(c, &cur, &have, &f);
        }
        if (!have)
            return compile_empty(c);
        return cur;
    }

    case MR_NODE_ALT: {
        if (node->nkids <= 0)
            return compile_empty(c);
        Frag cur = compile_node(c, node->kids[0]);
        if (cur.start < 0)
            return no_frag();
        for (int i = 1; i < node->nkids; i++) {
            Frag next = compile_node(c, node->kids[i]);
            if (next.start < 0) {
                free_patchlist(&cur.out);
                return no_frag();
            }
            /* Early alternatives get priority through SPLIT's x branch. */
            int sp = emit(c, MR_OP_SPLIT, cur.start, next.start);
            if (sp < 0) {
                free_patchlist(&cur.out);
                free_patchlist(&next.out);
                return no_frag();
            }
            for (int k = 0; k < next.out.n; k++) {
                if (push_patch(c, &cur.out, next.out.items[k].state,
                               next.out.items[k].field) < 0) {
                    free_patchlist(&cur.out);
                    free_patchlist(&next.out);
                    return no_frag();
                }
            }
            free_patchlist(&next.out);
            cur.start = sp;
        }
        return cur;
    }

    case MR_NODE_REPEAT: {
        Frag cur = no_frag();
        int have = 0;
        for (int i = 0; i < node->min; i++) {
            Frag f = compile_node(c, node->child);
            if (f.start < 0) {
                free_patchlist(&cur.out);
                return no_frag();
            }
            append_frag(c, &cur, &have, &f);
        }
        if (node->max < 0) {
            Frag star = compile_star(c, node->child, node->lazy);
            if (star.start < 0) {
                free_patchlist(&cur.out);
                return no_frag();
            }
            append_frag(c, &cur, &have, &star);
        } else {
            for (int i = 0; i < node->max - node->min; i++) {
                Frag opt = compile_optional(c, node->child, node->lazy);
                if (opt.start < 0) {
                    free_patchlist(&cur.out);
                    return no_frag();
                }
                append_frag(c, &cur, &have, &opt);
            }
        }
        if (!have)
            return compile_empty(c); /* e.g. a{0} */
        return cur;
    }

    case MR_NODE_GROUP: {
        /* Start marker: SAVE slot 2*g, then the child. */
        int s0 = emit(c, MR_OP_SAVE, -1, 2 * node->group);
        if (s0 < 0)
            return no_frag();
        Frag inner = compile_node(c, node->child);
        if (inner.start < 0)
            return no_frag();
        c->prog[s0].x = inner.start;
        /* End marker: SAVE slot 2*g+1 after the child. */
        int s1 = emit(c, MR_OP_SAVE, -1, 2 * node->group + 1);
        if (s1 < 0) {
            free_patchlist(&inner.out);
            return no_frag();
        }
        patch_list(c, &inner.out, s1);
        Frag res = no_frag();
        res.start = s0;
        if (push_patch(c, &res.out, s1, 0) < 0) {
            free_patchlist(&res.out);
            return no_frag();
        }
        return res;
    }

    default:
        comp_fail(c, MR_ERR_SYNTAX, node->pos, "internal error: unknown AST node");
        return no_frag();
    }
}

int mr_compile_ast(const mr_ast *ast, unsigned flags, mr_error *err,
                   mr_regex **out)
{
    *out = NULL;
    Comp c;
    memset(&c, 0, sizeof c);
    c.ast = ast;
    c.flags = flags;
    c.err = err;
    c.cur_pos = 0;

    /* Whole-match group 0 uses slots 0 and 1. */
    int s0 = emit(&c, MR_OP_SAVE, -1, 0);
    if (s0 < 0)
        goto fail;
    Frag body = compile_node(&c, ast->root);
    if (body.start < 0) {
        free_patchlist(&body.out);
        goto fail;
    }
    c.prog[s0].x = body.start;

    int s1 = emit(&c, MR_OP_SAVE, -1, 1);
    if (s1 < 0) {
        free_patchlist(&body.out);
        goto fail;
    }
    patch_list(&c, &body.out, s1);

    int accept = emit(&c, MR_OP_MATCH, -1, -1);
    if (accept < 0)
        goto fail;
    c.prog[s1].x = accept;

    mr_regex *re = calloc(1, sizeof *re);
    if (!re) {
        comp_fail(&c, MR_ERR_NOMEM, 0, "out of memory");
        goto fail;
    }
    re->prog = c.prog;
    re->nstates = c.n;
    re->ngroups = ast->ngroups;
    re->flags = flags;
    *out = re;
    return MR_OK;

fail:
    free(c.prog);
    if (!c.failed) {
        comp_fail(&c, MR_ERR_NOMEM, 0, "out of memory");
    }
    return c.failed ? c.code : MR_ERR_NOMEM;
}

void mr_free_program(mr_regex *re)
{
    if (!re)
        return;
    free(re->prog);
    free(re);
}
