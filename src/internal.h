/* Internal declarations shared by the parser, compiler, VM and API. */
#ifndef MR_INTERNAL_H
#define MR_INTERNAL_H

#include "miniregex.h"

#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Bitsets for character classes (256 bits, one per byte value)       */
/* ------------------------------------------------------------------ */

static inline void mr_bits_set(uint64_t bits[4], unsigned c)
{
    bits[c >> 6] |= UINT64_C(1) << (c & 63u);
}

static inline void mr_bits_clear(uint64_t bits[4], unsigned c)
{
    bits[c >> 6] &= ~(UINT64_C(1) << (c & 63u));
}

static inline int mr_bits_test(const uint64_t bits[4], unsigned c)
{
    return (int)((bits[c >> 6] >> (c & 63u)) & UINT64_C(1));
}

static inline void mr_bits_or(uint64_t dst[4], const uint64_t src[4])
{
    for (int i = 0; i < 4; i++)
        dst[i] |= src[i];
}

static inline void mr_bits_not(uint64_t bits[4])
{
    for (int i = 0; i < 4; i++)
        bits[i] = ~bits[i];
}

/* ASCII-class predicates used by \d, \w and \s (same sets as Python re). */
static inline int mr_is_digit(unsigned c) { return c >= '0' && c <= '9'; }

static inline int mr_is_word(unsigned c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static inline int mr_is_space(unsigned c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
           c == '\v';
}

/* ------------------------------------------------------------------ */
/* Abstract syntax tree produced by the parser                        */
/* ------------------------------------------------------------------ */

typedef enum {
    MR_NODE_EMPTY,   /* empty string */
    MR_NODE_LITERAL, /* one byte (ch) */
    MR_NODE_DOT,     /* any byte except '\n' (or any byte with DOTALL) */
    MR_NODE_CLASS,   /* character class (bits, already flag-resolved) */
    MR_NODE_BOL,     /* ^ */
    MR_NODE_EOL,     /* $ */
    MR_NODE_CONCAT,  /* sequence of children */
    MR_NODE_ALT,     /* alternation of children, first has highest priority */
    MR_NODE_REPEAT,  /* child repeated min..max times (max == -1: unbounded) */
    MR_NODE_GROUP    /* capturing group; child wrapped with SAVE slots */
} mr_node_kind;

typedef struct {
    mr_node_kind kind;
    size_t pos;             /* offset in the pattern (for diagnostics) */
    unsigned char ch;       /* MR_NODE_LITERAL */
    uint64_t bits[4];       /* MR_NODE_CLASS */
    int child;              /* unary nodes: child index, or -1 */
    int min, max;           /* MR_NODE_REPEAT bounds; max < 0 means unbounded */
    int lazy;               /* MR_NODE_REPEAT: 1 for lazy variants */
    int group;              /* MR_NODE_GROUP: 1-based capture number */
    int *kids;              /* MR_NODE_CONCAT / MR_NODE_ALT child indices */
    int nkids;
    int capkids;
} mr_node;

typedef struct {
    mr_node *nodes;
    int nnodes;
    int capnodes;
    int root;     /* index of the root node */
    int ngroups;  /* number of capturing groups */
} mr_ast;

/* ------------------------------------------------------------------ */
/* Thompson NFA program instructions                                  */
/* ------------------------------------------------------------------ */

typedef enum {
    MR_OP_CHAR,      /* consume one byte in bits; x = next */
    MR_OP_SPLIT,     /* epsilon: try x first, then y */
    MR_OP_JMP,       /* epsilon: goto x */
    MR_OP_SAVE,      /* caps[y] = current position; x = next */
    MR_OP_BOL_START, /* ^ without multiline: position == 0 */
    MR_OP_BOL_LINE,  /* ^ with multiline: position == 0 or preceded by '\n' */
    MR_OP_EOL_END,   /* $ without multiline: end, or before a final '\n' */
    MR_OP_EOL_LINE,  /* $ with multiline: end, or before any '\n' */
    MR_OP_MATCH      /* accept */
} mr_op;

typedef struct {
    mr_op op;
    int x;               /* primary successor (or preferred SPLIT branch) */
    int y;               /* secondary successor for SPLIT, slot for SAVE */
    uint64_t bits[4];    /* byte set for MR_OP_CHAR */
} mr_inst;

struct mr_regex {
    int nstates;
    int ngroups;
    unsigned flags;
    mr_inst *prog;
};

/* ------------------------------------------------------------------ */
/* Shared helpers                                                     */
/* ------------------------------------------------------------------ */

/* Format a diagnostic into *err (if err is non-NULL) and return code. */
void mr_set_error(mr_error *err, int code, size_t offset, const char *fmt, ...);

/* parse.c: pattern bytes -> AST (resolves flags into literals/classes). */
int mr_parse(const unsigned char *pat, size_t len, unsigned flags,
             mr_error *err, mr_ast *out);

void mr_ast_free(mr_ast *ast);

/* compile.c: AST -> Thompson NFA program. */
int mr_compile_ast(const mr_ast *ast, unsigned flags, mr_error *err,
                   mr_regex **out);

void mr_free_program(mr_regex *re);

/* Scan flags for mr_vm_run(). */
#define MR_VM_FULLMATCH (1u << 0) /* whole buffer must match */
#define MR_VM_ADVANCE (1u << 1)   /* reject an empty match at exactly start */

/* vm.c: simulate the Pike VM. Returns 1 match, 0 no match, -1 error. */
int mr_vm_run(const mr_regex *re, const char *text, size_t len, size_t start,
              unsigned scan_flags, mr_match *out);

#endif /* MR_INTERNAL_H */
