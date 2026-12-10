/*
  rac.c - the console-side achievement evaluator (route C prototype, rac.h). A port of rcheevos' rc_test_trigger,
  rc_test_condset, rc_condset_evaluate_* and rc_update_memref_value (MIT) to the compiled form, for the subset
  racc.c accepts. Pure: memory comes through a callback, so the same file runs in ee_core and in tools/rac.
*/
#include "rac.h"

enum { ST_WAITING, ST_ACTIVE, ST_TRIGGERED };

typedef struct {
    uint32_t value, prior;
} mem_state;

#define MEMS(h, st)  ((mem_state *)(st))
#define CHG(h, st)   ((uint8_t *)(st) + 8 * (h)->n_mem)                   // a byte per memref: changed this frame
#define HITS(h, st)  ((uint32_t *)((uint8_t *)(st) + 8 * (h)->n_mem + (((h)->n_mem + 3) & ~3)))
#define TRIG(h, st)  ((uint8_t *)(HITS(h, st) + (h)->n_cond))           // state | has_hits << 4, per achievement

typedef struct {
    uint8_t is_true, is_paused, was_reset, has_hits, and_next, stop;
} eval;

static const uint8_t bits4[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};

static uint32_t operand(const rac_hdr *h, void *st, uint8_t o, uint32_t a)
{
    uint32_t v;
    switch (o & 3) {
        case RAC_K_CONST:
            return a;
        case RAC_K_MEM:
            v = MEMS(h, st)[a].value;
            break;
        case RAC_K_DELTA: // the value the frame before: the prior one if it changed this frame
            v = CHG(h, st)[a] ? MEMS(h, st)[a].prior : MEMS(h, st)[a].value;
            break;
        default:
            v = MEMS(h, st)[a].prior;
            break;
    }
    switch (o >> 2) { // rc_transform_memref_value
        case RAC_S_8: return v & 0xff;
        case RAC_S_16: return v & 0xffff;
        case RAC_S_24: return v & 0xffffff;
        case RAC_S_32: return v;
        case RAC_S_LOW: return v & 0x0f;
        case RAC_S_HIGH: return (v >> 4) & 0x0f;
        case RAC_S_BITCOUNT: return bits4[v & 0x0f] + bits4[(v >> 4) & 0x0f];
        default: return (v >> ((o >> 2) - RAC_S_BIT0)) & 1;
    }
}

static int compare(uint32_t x, uint32_t y, uint8_t op)
{
    switch (op) {
        case RAC_EQ: return x == y;
        case RAC_NE: return x != y;
        case RAC_LT: return x < y;
        case RAC_LE: return x <= y;
        case RAC_GT: return x > y;
        default: return x >= y;
    }
}

// rc_condset_evaluate_condition_no_add_hits (no ResetNextIf, OrNext or AddHits in this subset)
static int condition(const rac_hdr *h, void *st, const rac_cond *c, uint32_t *hits, eval *e)
{
    int v = compare(operand(h, st, c->o1, c->a), operand(h, st, c->o2, c->b), c->op) & e->and_next;
    if (v) {
        e->has_hits = 1;
        if (c->hits == 0)
            ++*hits;
        else if (*hits < c->hits)
            v = ++*hits == c->hits;
    } else if (*hits > 0) {
        e->has_hits = 1;
        v = *hits == c->hits;
    }
    e->and_next = 1;
    return v;
}

static void conditions(const rac_hdr *h, void *st, uint32_t first, uint32_t n, eval *e, int short_circuit)
{
    const rac_cond *c = (const rac_cond *)((const uint8_t *)h + h->off_cond) + first;
    uint32_t *hits = HITS(h, st) + first;
    for (uint32_t i = 0; i < n; i++, c++, hits++) {
        int v;
        switch (c->type) {
            case RAC_C_AND_NEXT:
                e->and_next = condition(h, st, c, hits, e);
                break;
            case RAC_C_PAUSE_IF:
                if ((v = condition(h, st, c, hits, e)))
                    e->is_paused = 1, e->is_true = 0, e->stop = 1;
                else if (c->hits == 0)
                    *hits = 0;
                break;
            case RAC_C_RESET_IF:
                if (condition(h, st, c, hits, e))
                    e->is_true = 0, e->was_reset = 1, e->stop = 1;
                break;
            default:
                e->is_true &= condition(h, st, c, hits, e);
                break;
        }
        if (e->stop && short_circuit)
            break;
    }
}

// rc_test_condset with can_short_circuit 0, as rc_runtime runs it
static int condset(const rac_hdr *h, void *st, const rac_set *s, eval *e)
{
    uint32_t at = s->first;
    e->is_true = 1, e->is_paused = 0, e->and_next = 1, e->stop = 0;
    if (s->n_pause) {
        conditions(h, st, at, s->n_pause, e, 1);
        if (e->is_paused)
            return 0;
        at += s->n_pause;
    }
    if (s->n_reset) {
        conditions(h, st, at, s->n_reset, e, 0);
        at += s->n_reset;
    }
    if (s->n_hit) {
        if (!e->was_reset)
            conditions(h, st, at, s->n_hit, e, 0);
        at += s->n_hit;
    }
    if (s->n_meas) {
        if (e->was_reset)
            for (uint32_t i = 0; i < s->n_meas; i++)
                HITS(h, st)[at + i] = 0;
        conditions(h, st, at, s->n_meas, e, 0);
        at += s->n_meas;
    }
    if (s->n_other && (e->is_true || !e->was_reset))
        conditions(h, st, at, s->n_other, e, 0);
    return e->is_true;
}

static void reset_hits(const rac_hdr *h, void *st, const rac_ach *a)
{
    const rac_set *s = (const rac_set *)((const uint8_t *)h + h->off_set) + a->first_set;
    for (int k = 0; k < a->n_set; k++, s++)
        for (uint32_t i = 0; i < (uint32_t)s->n_pause + s->n_reset + s->n_hit + s->n_meas + s->n_other; i++)
            HITS(h, st)[s->first + i] = 0;
}

int rac_frame(const rac_hdr *h, void *st, rac_peek_fn peek, uint32_t *out, int max)
{
    const rac_mem *m = (const rac_mem *)((const uint8_t *)h + h->off_mem);
    const rac_ach *a = (const rac_ach *)((const uint8_t *)h + h->off_ach);
    uint8_t *trig = TRIG(h, st);
    int n = 0;
    for (uint32_t i = 0; i < h->n_mem; i++) { // rc_update_memref_value
        uint32_t v = peek(m[i].addr & 0x3ffffff, m[i].addr >> 28);
        mem_state *ms = &MEMS(h, st)[i];
        if ((CHG(h, st)[i] = v != ms->value))
            ms->prior = ms->value, ms->value = v;
    }
    for (uint32_t k = 0; k < h->n_ach; k++, a++) { // rc_test_trigger
        uint8_t state = trig[k] & 15, has_hits = trig[k] >> 4;
        if (state == ST_TRIGGERED)
            continue;
        eval e = {0};
        const rac_set *s = (const rac_set *)((const uint8_t *)h + h->off_set) + a->first_set;
        int ret = 1, is_paused = 0, j = 0;
        if (a->has_core)
            ret = condset(h, st, s, &e), is_paused = e.is_paused, j = 1;
        if (j < a->n_set) {
            int sub = 0, sub_paused = 1;
            for (; j < a->n_set; j++)
                sub |= condset(h, st, s + j, &e), sub_paused &= e.is_paused;
            ret &= sub;
            is_paused |= sub_paused;
        }
        (void)is_paused; // PAUSED / PRIMED / ACTIVE are all "not waiting" here
        if (e.was_reset) {
            reset_hits(h, st, a);
            if (has_hits) { // hits were cleared: the state stays (WAITING stays WAITING)
                trig[k] = state;
                continue;
            }
            e.has_hits = 0;
        } else if (ret) {
            if (state == ST_WAITING) { // rc_reset_trigger: true while still waiting does not count
                reset_hits(h, st, a);
                trig[k] = ST_WAITING;
                continue;
            }
            trig[k] = ST_TRIGGERED;
            if (n < max)
                out[n] = a->id;
            n++;
            continue;
        }
        trig[k] = ST_ACTIVE | (e.has_hits ? 0x10 : 0);
    }
    return n;
}
