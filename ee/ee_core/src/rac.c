/*
  rac.c - the console-side achievement evaluator (route C prototype, rac.h). A port of rcheevos' rc_test_trigger,
  rc_test_condset, rc_condset_evaluate_* and rc_update_memref_value (MIT) to the compiled form, for the subset
  racc.c accepts. Pure: memory comes through a callback, so the same file runs in ee_core and in tools/rac.

  Skipping: evaluating an achievement is a function of its state and of the values it reads. When the last
  evaluation left its state as it was (for a hit count without target only 0 or not matters, not its value) and
  none of its memrefs changed this frame or the one before (the delta reads the latter), this frame would leave it
  as it is too, so it is not run.
*/
#include "rac.h"

enum { ST_WAITING, ST_ACTIVE, ST_TRIGGERED };
#define T_HAS_HITS 0x10
#define T_STABLE   0x20

typedef struct {
    uint32_t value, prior;
} mem_state;

#define MEMS(h, st)  ((mem_state *)(st))
#define CHG(h, st)   ((uint8_t *)(st) + 8 * (h)->n_mem)                   // bit 0 changed now, bit 1 the frame before
#define HITS(h, st)  ((uint32_t *)((uint8_t *)(st) + 8 * (h)->n_mem + (((h)->n_mem + 3) & ~3)))
#define TRIG(h, st)  ((uint8_t *)(HITS(h, st) + (h)->n_cond))           // state | T_HAS_HITS | T_STABLE

typedef struct {
    uint8_t is_true, is_paused, was_reset, has_hits, and_next, stop, dirty; // dirty: the state changed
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
            v = (CHG(h, st)[a] & 1) ? MEMS(h, st)[a].prior : MEMS(h, st)[a].value;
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
        uint32_t old = *hits;
        switch (c->type) {
            case RAC_C_AND_NEXT:
                e->and_next = condition(h, st, c, hits, e);
                break;
            case RAC_C_PAUSE_IF:
                if (condition(h, st, c, hits, e))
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
        if (c->hits ? *hits != old : (*hits != 0) != (old != 0)) // a count without target: only 0 or not matters
            e->dirty = 1;
        if (e->stop && short_circuit)
            break;
    }
}

static void zero_hits(uint32_t *hits, uint32_t n, eval *e)
{
    for (uint32_t i = 0; i < n; i++)
        if (hits[i])
            hits[i] = 0, e->dirty = 1;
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
            zero_hits(HITS(h, st) + at, s->n_meas, e);
        conditions(h, st, at, s->n_meas, e, 0);
        at += s->n_meas;
    }
    if (s->n_other && (e->is_true || !e->was_reset))
        conditions(h, st, at, s->n_other, e, 0);
    return e->is_true;
}

static void reset_hits(const rac_hdr *h, void *st, const rac_ach *a, eval *e)
{
    const rac_set *s = (const rac_set *)((const uint8_t *)h + h->off_set) + a->first_set;
    for (int k = 0; k < a->n_set; k++, s++)
        zero_hits(HITS(h, st) + s->first, (uint32_t)s->n_pause + s->n_reset + s->n_hit + s->n_meas + s->n_other, e);
}

static int quiet(const rac_hdr *h, void *st, const rac_ach *a) // none of its memrefs changed, now or the frame before
{
    const uint16_t *r = (const uint16_t *)((const uint8_t *)h + h->off_ref) + a->first_ref;
    for (uint32_t i = 0; i < a->n_ref; i++)
        if (CHG(h, st)[r[i]] & 3)
            return 0;
    return 1;
}

int rac_frame(const rac_hdr *h, void *st, rac_peek_fn peek, uint32_t *out, int max)
{
    const rac_mem *m = (const rac_mem *)((const uint8_t *)h + h->off_mem);
    const rac_ach *a = (const rac_ach *)((const uint8_t *)h + h->off_ach);
    uint8_t *trig = TRIG(h, st);
    int n = 0;
    for (uint32_t i = 0; i < h->n_mem; i++) { // rc_update_memref_values: a derived one after what it derives from
        uint32_t v, p, q;
        if ((m[i].op & 15) == RAC_M_READ)
            v = peek(m[i].a & 0x3ffffff, m[i].a >> 28);
        else { // rc_get_modified_memref_value, unsigned
            p = operand(h, st, m[i].o1, m[i].a), q = operand(h, st, m[i].o2, m[i].b);
            switch (m[i].op & 15) {
                case RAC_M_ADD: v = p + q; break;
                case RAC_M_SUB: v = p - q; break;
                case RAC_M_SUB_PARENT: v = q - p; break;
                case RAC_M_AND: v = p & q; break;
                case RAC_M_XOR: v = p ^ q; break;
                case RAC_M_MULT: v = p * q; break;
                default: v = peek(p + q, (m[i].op >> 4) | RAC_PEEK_INDIRECT); break; // AddAddress
            }
        }
        mem_state *ms = &MEMS(h, st)[i];
        uint8_t now = v != ms->value;
        CHG(h, st)[i] = now | (CHG(h, st)[i] & 1) << 1;
        if (now)
            ms->prior = ms->value, ms->value = v;
    }
    for (uint32_t k = 0; k < h->n_ach; k++, a++) { // rc_test_trigger
        uint8_t old = trig[k], state = old & 15, nt;
        if (state == ST_TRIGGERED || ((old & T_STABLE) && quiet(h, st, a)))
            continue;
        eval e = {0};
        const rac_set *s = (const rac_set *)((const uint8_t *)h + h->off_set) + a->first_set;
        int ret = 1, j = 0;
        if (a->has_core)
            ret = condset(h, st, s, &e), j = 1;
        if (j < a->n_set) { // PAUSED / PRIMED / ACTIVE are all "not waiting" here: no need for the paused state
            int sub = 0;
            for (; j < a->n_set; j++)
                sub |= condset(h, st, s + j, &e);
            ret &= sub;
        }
        if (e.was_reset) {
            reset_hits(h, st, a, &e);
            nt = (old & T_HAS_HITS) ? state : ST_ACTIVE; // hits were cleared: the state stays (WAITING stays)
        } else if (ret && state == ST_WAITING) { // rc_reset_trigger: true while still waiting does not count
            reset_hits(h, st, a, &e);
            nt = ST_WAITING;
        } else if (ret) {
            trig[k] = ST_TRIGGERED;
            if (n < max)
                out[n] = a->id;
            n++;
            continue;
        } else
            nt = ST_ACTIVE | (e.has_hits ? T_HAS_HITS : 0);
        trig[k] = nt | (!e.dirty && nt == (old & ~T_STABLE) ? T_STABLE : 0);
    }
    return n;
}
