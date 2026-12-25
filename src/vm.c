/*
 * Pike VM: a Thompson NFA simulated in lock-step over the input.
 *
 * At each input position the VM holds at most one thread per NFA state,
 * ordered by priority (leftmost-first). Each thread carries its own capture
 * slots. Epsilon transitions are followed depth-first in priority order;
 * the first thread to reach a state in a given closure owns it, so every
 * state is expanded at most once per input byte. This gives O(len * states)
 * worst-case running time with no backtracking.
 */
#include "internal.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t slots[2 * (MR_MAX_GROUPS + 1)];
} Caps;

typedef struct {
    int pc;
    Caps caps;
} Thread;

typedef struct {
    int pc;
    Caps caps;
} Work;

typedef struct {
    const mr_inst *prog;
    unsigned *visited;
    Work *stack;
    size_t caps_bytes;
    const unsigned char *text;
    size_t len;
} Vm;

static void push_work(Vm *vm, int *top, int pc, const Caps *caps)
{
    vm->stack[*top].pc = pc;
    memcpy(vm->stack[*top].caps.slots, caps->slots, vm->caps_bytes);
    (*top)++;
}

/*
 * Follow epsilon transitions from start_pc, appending CHAR and MATCH states
 * to `list` in priority order. `caps` already reflects any SAVE executed on
 * the path that led to start_pc.
 */
static void addthread(Vm *vm, Thread *list, int *list_n, int start_pc,
                      const Caps *caps, size_t pos, unsigned gen)
{
    int top = 0;
    push_work(vm, &top, start_pc, caps);

    while (top > 0) {
        Work *w = &vm->stack[--top];
        int pc = w->pc;
        if (vm->visited[pc] == gen)
            continue;
        vm->visited[pc] = gen;

        Caps cur;
        memcpy(cur.slots, w->caps.slots, vm->caps_bytes);
        const mr_inst *in = &vm->prog[pc];

        switch (in->op) {
        case MR_OP_CHAR:
        case MR_OP_MATCH:
            list[*list_n].pc = pc;
            memcpy(list[*list_n].caps.slots, cur.slots, vm->caps_bytes);
            (*list_n)++;
            break;
        case MR_OP_JMP:
            push_work(vm, &top, in->x, &cur);
            break;
        case MR_OP_SPLIT:
            /* Push the lower-priority branch first so x is popped first. */
            push_work(vm, &top, in->y, &cur);
            push_work(vm, &top, in->x, &cur);
            break;
        case MR_OP_SAVE:
            cur.slots[in->y] = pos;
            push_work(vm, &top, in->x, &cur);
            break;
        case MR_OP_BOL_START:
            if (pos == 0)
                push_work(vm, &top, in->x, &cur);
            break;
        case MR_OP_BOL_LINE:
            if (pos == 0 || vm->text[pos - 1] == '\n')
                push_work(vm, &top, in->x, &cur);
            break;
        case MR_OP_EOL_END:
            /* Like Python: $ also matches just before a final '\n'. */
            if (pos == vm->len ||
                (pos + 1 == vm->len && vm->text[pos] == '\n'))
                push_work(vm, &top, in->x, &cur);
            break;
        case MR_OP_EOL_LINE:
            if (pos == vm->len || vm->text[pos] == '\n')
                push_work(vm, &top, in->x, &cur);
            break;
        default:
            break;
        }
    }
}

static void store_match(const mr_regex *re, const Caps *caps, mr_match *out)
{
    if (!out)
        return;
    out->ngroups = (size_t)re->ngroups;
    for (int g = 0; g <= re->ngroups; g++) {
        size_t s = caps->slots[2 * g];
        size_t e = caps->slots[2 * g + 1];
        if (s == MR_UNSET || e == MR_UNSET || s > e) {
            out->groups[g].start = MR_UNSET;
            out->groups[g].end = MR_UNSET;
        } else {
            out->groups[g].start = s;
            out->groups[g].end = e;
        }
    }
}

static void store_no_match(const mr_regex *re, mr_match *out)
{
    if (!out)
        return;
    out->ngroups = (size_t)re->ngroups;
    for (int g = 0; g <= re->ngroups; g++) {
        out->groups[g].start = MR_UNSET;
        out->groups[g].end = MR_UNSET;
    }
}

int mr_vm_run(const mr_regex *re, const char *text, size_t len, size_t start,
              unsigned scan_flags, mr_match *out)
{
    int fullmatch = (scan_flags & MR_VM_FULLMATCH) != 0;
    int advance = (scan_flags & MR_VM_ADVANCE) != 0;
    if (!re || !re->prog || re->nstates <= 0)
        return -1;
    if (start > len || (text == NULL && len != 0))
        return -1;
    if (fullmatch && start != 0)
        return -1;
    if ((scan_flags & ~(MR_VM_FULLMATCH | MR_VM_ADVANCE)) != 0)
        return -1;

    int n = re->nstates;
    size_t nslots = 2 * ((size_t)re->ngroups + 1);
    size_t caps_bytes = nslots * sizeof(size_t);
    size_t nwork = 2 * (size_t)n + 2;

    /*
     * One allocation holds: visited generation stamps, two thread lists
     * and the explicit DFS work stack. At most n states are visited per
     * closure and each visited state pushes at most two work items.
     */
    size_t align = _Alignof(Thread);
    size_t visit_bytes = ((size_t)n * sizeof(unsigned) + align - 1) &
                         ~(align - 1);
    size_t list_bytes = (size_t)n * sizeof(Thread);
    size_t work_bytes = nwork * sizeof(Work);
    unsigned char *mem = malloc(visit_bytes + 2 * list_bytes + work_bytes);
    if (!mem)
        return -1;

    unsigned *visited = (unsigned *)(void *)mem;
    Thread *clist = (Thread *)(void *)(mem + visit_bytes);
    Thread *nlist = (Thread *)(void *)(mem + visit_bytes + list_bytes);
    Work *stack = (Work *)(void *)(mem + visit_bytes + 2 * list_bytes);
    memset(visited, 0, (size_t)n * sizeof(unsigned));

    Vm vm;
    vm.prog = re->prog;
    vm.visited = visited;
    vm.stack = stack;
    vm.caps_bytes = caps_bytes;
    vm.text = (const unsigned char *)text;
    vm.len = len;

    Caps init;
    for (size_t i = 0; i < nslots; i++)
        init.slots[i] = MR_UNSET;
    Caps best;
    for (size_t i = 0; i < nslots; i++)
        best.slots[i] = MR_UNSET;

    int cn = 0;
    int nn = 0;
    int matched = 0;
    unsigned gen = 1;
    size_t pos = fullmatch ? 0 : start;
    size_t text_len = vm.len;

    for (;;) {
        /* Unanchored search: a new start thread is born at every position. */
        if (!matched && (!fullmatch || pos == 0))
            addthread(&vm, clist, &cn, 0, &init, pos, gen);

        unsigned next_gen = gen + 1;
        if (next_gen == 0) {
            /* Generation wrap-around (inputs above 4 billion bytes). */
            memset(visited, 0, (size_t)n * sizeof(unsigned));
            next_gen = 1;
        }
        nn = 0;

        for (int i = 0; i < cn; i++) {
            Thread *t = &clist[i];
            const mr_inst *in = &vm.prog[t->pc];
            if (in->op == MR_OP_MATCH) {
                if (fullmatch) {
                    if (pos != text_len) {
                        /* A match before the end is not a full match. */
                        continue;
                    }
                } else if (advance && pos == start) {
                    /*
                     * Find-all after an empty match: an empty match at the
                     * same start position is skipped, but lower-priority
                     * (non-empty) alternatives starting here are still tried.
                     */
                    continue;
                }
                matched = 1;
                memcpy(best.slots, t->caps.slots, caps_bytes);
                /* Lower-priority threads cannot beat this match. */
                break;
            }
            if (pos < text_len) {
                unsigned ch = (unsigned)vm.text[pos];
                if (mr_bits_test(in->bits, ch)) {
                    addthread(&vm, nlist, &nn, in->x, &t->caps, pos + 1,
                              next_gen);
                }
            }
        }

        if (pos == text_len)
            break;

        Thread *tmp = clist;
        clist = nlist;
        nlist = tmp;
        cn = nn;
        gen = next_gen;
        /* Once a match is recorded, only higher-priority threads remain. */
        if (cn == 0 && matched)
            break;
        pos++;
    }

    free(mem);

    if (!matched) {
        store_no_match(re, out);
        return 0;
    }
    store_match(re, &best, out);
    return 1;
}
