/*
  ractest.c - route C prototype on the PC: compiles a set with rcheevos' parser into rac.h's form (what the launcher
  would do on the EE), then runs rcheevos' own runtime and rac.c side by side over the same simulated memory and
  compares, frame by frame, which achievements unlock. Also prints the compiled size.
  usage: ractest <set.txt: one MemAddr trigger a line> [frames] [seed] [out.rac]
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "rc_runtime.h"
#include "rc_trigger.h" // rcheevos' src/runtime: the parsed trigger, its condsets, conditions, operands, memrefs
#include "rc_condset.h"
#include "rc_condition.h"
#include "rc_operand.h"
#include "rc_memref.h"
#include "rc_modified_memref.h"
#include "rc_typed_value.h"
#include "rc_eval_state.h"
#include "rc_operator.h"
#include "rac.h"

#define MAXA 4096
#define MAXM 8192
#define MAXC 65536
#define MAXS 8192

static rac_mem mem[MAXM];
static uint32_t mem_rc[MAXM]; // rcheevos memref sizes, to match a memref to its index
static rac_cond cond[MAXC];
static rac_set set[MAXS];
static rac_ach ach[MAXA];
static uint32_t n_mem, n_cond, n_set, n_ach, n_ref;
static uint16_t ref[MAXC]; // per achievement, the memrefs it reads
static uint32_t consts[MAXC], n_consts;

static int operand(const rc_operand_t *o, uint8_t *code, uint32_t *v);

static uint32_t why_n[2000];
static int why(int line) { if (line < 2000) why_n[line]++; return -1; }
static const rc_memref_t *map_rc[MAXM]; // per entry, an rcheevos memref of the parse it came from
static rc_trigger_t *trig_rc[MAXA + 16];  // the parsed triggers, kept: their memrefs are compared every frame
static const rc_memref_t *adding;

static int add_mem(const rac_mem *e) // an equal entry is reused
{
    for (uint32_t i = 0; i < n_mem; i++)
        if (!memcmp(&mem[i], e, sizeof(*e)))
            return i;
    if (n_mem >= MAXM)
        return why(49);
    mem[n_mem] = *e, map_rc[n_mem] = adding;
    return n_mem++;
}

static int memref_index(const rc_memref_t *m) // a memref per (address, read size), or a derived one
{
    static const uint8_t bytes[] = {[RC_MEMSIZE_8_BITS] = 1, [RC_MEMSIZE_16_BITS] = 2, [RC_MEMSIZE_24_BITS] = 3,
                                    [RC_MEMSIZE_32_BITS] = 4};
    rac_mem e = {0};
    if (m->value.size > RC_MEMSIZE_32_BITS || !bytes[m->value.size] || m->value.type != RC_VALUE_TYPE_UNSIGNED)
        return why(60);
    if (m->value.memref_type == RC_MEMREF_TYPE_MEMREF) {
        if (m->address >= 0x2000000)
            return why(63);
        e.op = RAC_M_READ, e.a = m->address | (uint32_t)bytes[m->value.size] << 28;
        adding = m;
        return add_mem(&e);
    }
    if (m->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF)
        return why(69);
    const rc_modified_memref_t *mm = (const rc_modified_memref_t *)m; // its parts first: they come before it
    switch (mm->modifier_type) {
        case RC_OPERATOR_ADD_ACCUMULATOR: case RC_OPERATOR_ADD: e.op = RAC_M_ADD; break; // 32-bit wrap either way
        case RC_OPERATOR_SUB_ACCUMULATOR: case RC_OPERATOR_SUB: e.op = RAC_M_SUB; break;
        case RC_OPERATOR_SUB_PARENT: e.op = RAC_M_SUB_PARENT; break;
        case RC_OPERATOR_AND: e.op = RAC_M_AND; break;
        case RC_OPERATOR_XOR: e.op = RAC_M_XOR; break;
        case RC_OPERATOR_MULT: e.op = RAC_M_MULT; break;
        case RC_OPERATOR_INDIRECT_READ: e.op = RAC_M_INDIRECT | bytes[m->value.size] << 4; break;
        default: return why(79);
    }
    if (operand(&mm->parent, &e.o1, &e.a) || operand(&mm->modifier, &e.o2, &e.b))
        return why(82);
    adding = m;
    return add_mem(&e);
}

static int operand(const rc_operand_t *o, uint8_t *code, uint32_t *v)
{
    static const int8_t sizes[] = {[RC_MEMSIZE_8_BITS] = RAC_S_8 + 1, [RC_MEMSIZE_16_BITS] = RAC_S_16 + 1,
        [RC_MEMSIZE_24_BITS] = RAC_S_24 + 1, [RC_MEMSIZE_32_BITS] = RAC_S_32 + 1,
        [RC_MEMSIZE_BIT_0] = RAC_S_BIT0 + 1, [RC_MEMSIZE_BIT_1] = RAC_S_BIT0 + 2, [RC_MEMSIZE_BIT_2] = RAC_S_BIT0 + 3,
        [RC_MEMSIZE_BIT_3] = RAC_S_BIT0 + 4, [RC_MEMSIZE_BIT_4] = RAC_S_BIT0 + 5, [RC_MEMSIZE_BIT_5] = RAC_S_BIT0 + 6,
        [RC_MEMSIZE_BIT_6] = RAC_S_BIT0 + 7, [RC_MEMSIZE_BIT_7] = RAC_S_BIT0 + 8, [RC_MEMSIZE_LOW] = RAC_S_LOW + 1,
        [RC_MEMSIZE_HIGH] = RAC_S_HIGH + 1, [RC_MEMSIZE_BITCOUNT] = RAC_S_BITCOUNT + 1};
    int kind, i;
    switch (o->type) {
        case RC_OPERAND_CONST:
            *code = RAC_K_CONST, *v = o->value.num;
            if (n_consts < MAXC) consts[n_consts++] = o->value.num;
            return 0;
        case RC_OPERAND_ADDRESS: kind = RAC_K_MEM; break;
        case RC_OPERAND_DELTA: kind = RAC_K_DELTA; break;
        case RC_OPERAND_PRIOR: kind = RAC_K_PRIOR; break;
        default: return why(104);
    }
    if (o->memref_access_type != o->type)
        return why(1001);
    if (o->size >= sizeof(sizes) || !sizes[o->size])
        return why(1002 + 0 * o->size);
    if ((i = memref_index(o->value.memref)) < 0)
        return why(1003);
    *code = kind | (sizes[o->size] - 1) << 2, *v = i;
    return 0;
}

static int compile_set(rc_condset_t *cs)
{
    static const int8_t ops[] = {[RC_OPERATOR_EQ] = RAC_EQ + 1, [RC_OPERATOR_NE] = RAC_NE + 1,
        [RC_OPERATOR_LT] = RAC_LT + 1, [RC_OPERATOR_LE] = RAC_LE + 1, [RC_OPERATOR_GT] = RAC_GT + 1,
        [RC_OPERATOR_GE] = RAC_GE + 1};
    rc_condition_t *c = rc_condset_get_conditions(cs);
    uint32_t n = cs->num_pause_conditions + cs->num_reset_conditions + cs->num_hittarget_conditions +
                 cs->num_measured_conditions + cs->num_other_conditions;
    if (n_set >= MAXS || n_cond + n > MAXC) // AddSource / SubSource / AddAddress: the derived memrefs
        return why(122);
    rac_set *s = &set[n_set++];
    s->n_pause = cs->num_pause_conditions, s->n_reset = cs->num_reset_conditions;
    s->n_hit = cs->num_hittarget_conditions, s->n_meas = cs->num_measured_conditions;
    s->n_other = cs->num_other_conditions, s->first = n_cond;
    for (uint32_t i = 0; i < n; i++, c++) {
        rac_cond *d = &cond[n_cond++];
        switch (c->type) {
            case RC_CONDITION_STANDARD: case RC_CONDITION_MEASURED: case RC_CONDITION_TRIGGER:
                d->type = RAC_C_STANDARD; break;
            case RC_CONDITION_PAUSE_IF: d->type = RAC_C_PAUSE_IF; break;
            case RC_CONDITION_RESET_IF: d->type = RAC_C_RESET_IF; break;
            case RC_CONDITION_AND_NEXT: d->type = RAC_C_AND_NEXT; break;
            default: return why(135);
        }
        if (c->oper >= sizeof(ops) || !ops[c->oper] || operand(&c->operand1, &d->o1, &d->a) ||
            operand(&c->operand2, &d->o2, &d->b))
            return why(139);
        d->op = ops[c->oper] - 1, d->hits = c->required_hits;
    }
    return 0;
}

static int compile(uint32_t id, const char *memaddr) // 0 = in, -1 = not supported (nothing kept)
{
    uint32_t m0 = n_mem, c0 = n_cond, s0 = n_set;
    int size = rc_trigger_size(memaddr);
    char *buf = size > 0 ? malloc(size) : NULL;
    rc_trigger_t *t = buf ? rc_parse_trigger(buf, memaddr, NULL, 0) : NULL;
    rac_ach *a = &ach[n_ach];
    if (t == NULL || n_ach >= MAXA)
        return why(153);
    a->id = id, a->first_set = n_set, a->has_core = t->requirement != NULL;
    int bad = t->requirement && compile_set(t->requirement);
    for (rc_condset_t *cs = t->alternative; cs && !bad; cs = cs->next)
        bad = compile_set(cs);
    if (bad) {
        n_mem = m0, n_cond = c0, n_set = s0;
        free(buf);
        return why(161);
    }
    a->n_set = n_set - a->first_set;
    trig_rc[n_ach] = t;
    a->first_ref = n_ref, a->n_ref = 0;
    for (uint32_t i = c0; i < n_cond; i++) // the memrefs it reads, each once
        for (int o = 0; o < 2; o++) {
            uint8_t code = o ? cond[i].o2 : cond[i].o1;
            uint32_t idx = o ? cond[i].b : cond[i].a, k;
            if ((code & 3) == RAC_K_CONST)
                continue;
            for (k = a->first_ref; k < n_ref && ref[k] != idx; k++)
                ;
            if (k == n_ref)
                ref[n_ref++] = idx, a->n_ref++;
        }
    n_ach++;
    return 0;
}

static uint8_t *ram; // 32 MB of simulated EE RAM

static uint32_t peek_rac(uint32_t addr, uint32_t bytes) // as ee_core: 0 outside the game's RAM (0x80000-32 MB)
{
    uint32_t v = 0;
    bytes &= ~RAC_PEEK_INDIRECT;
    if (addr < 0x80000 || addr + bytes > 0x2000000)
        return 0;
    for (uint32_t i = 0; i < bytes; i++)
        v |= (uint32_t)ram[(addr + i) & 0x1ffffff] << 8 * i;
    return v;
}

static uint32_t peek_rc(uint32_t addr, uint8_t *buf, uint32_t bytes, void *ud) // rcheevos' read: into buf
{
    (void)ud;
    uint32_t v = peek_rac(addr, bytes);
    for (uint32_t i = 0; i < bytes; i++)
        buf[i] = v >> 8 * i;
    return bytes;
}

static uint32_t rc_hits[MAXA], n_rc_hits;
static void on_event(const rc_runtime_event_t *e)
{
    if (e->type == RC_RUNTIME_EVENT_ACHIEVEMENT_TRIGGERED && n_rc_hits < MAXA)
        rc_hits[n_rc_hits++] = e->id;
}

static uint32_t rnd_s = 1;
static uint32_t rnd(void)
{
    rnd_s = rnd_s * 1103515245 + 12345;
    return rnd_s >> 8;
}

int main(int argc, char **argv)
{
    static char line[65536];
    static uint8_t in_rac[MAXA + 1];
    FILE *f = fopen(argv[1], "r");
    int frames = argc > 2 ? atoi(argv[2]) : 20000;
    uint32_t seed = argc > 3 ? atoi(argv[3]) : 1, total = 0;
    rc_runtime_t *rt = rc_runtime_alloc();
    ram = calloc(1, 1 << 25);
    rnd_s = seed * 2654435761u;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        if (!*line) continue;
        uint32_t id = ++total;
        if (compile(id, line) == 0) {
            in_rac[id] = 1;
            rc_runtime_activate_achievement(rt, id, line, NULL, 0); // only the ones both run
        }
    }
    fclose(f);
    // synthetic achievements true from the first frame (RAM starts at zero): they exercise WAITING, which the real
    // sets barely reach from random memory
    static const char *synth[] = {"0xH000010=0", "0xH000011=0.5.", "0xH000012=0_R:0xH000013=1",
                                  "0xH000014=0_P:0xH000015=1", "0xH000016=0SR:0xH000017=1S0xH000018=0"};
    for (uint32_t i = 0; i < sizeof(synth) / sizeof(*synth); i++) {
        uint32_t id = 9000 + i;
        if (compile(id, synth[i]) == 0)
            in_rac[id % (MAXA + 1)] = 1, rc_runtime_activate_achievement(rt, id, synth[i], NULL, 0);
    }
    uint32_t off = sizeof(rac_hdr), size;
    rac_hdr h = {RAC_MAGIC, n_mem, n_cond, n_set, n_ach, n_ref};
    h.off_mem = off, off += n_mem * sizeof(rac_mem);
    h.off_cond = off, off += n_cond * sizeof(rac_cond);
    h.off_set = off, off += n_set * sizeof(rac_set);
    h.off_ach = off, off += n_ach * sizeof(rac_ach);
    h.off_ref = off, off += (n_ref * 2 + 3) & ~3;
    size = off;
    uint8_t *blob = calloc(1, size);
    memcpy(blob, &h, sizeof(h));
    memcpy(blob + h.off_mem, mem, n_mem * sizeof(rac_mem));
    memcpy(blob + h.off_cond, cond, n_cond * sizeof(rac_cond));
    memcpy(blob + h.off_set, set, n_set * sizeof(rac_set));
    memcpy(blob + h.off_ach, ach, n_ach * sizeof(rac_ach));
    memcpy(blob + h.off_ref, ref, n_ref * 2);
    void *state = calloc(1, rac_state_size((rac_hdr *)blob));
    if (getenv("RAC_WHY")) for (int l = 0; l < 2000; l++) if (why_n[l]) printf("reject at line %d: %u\n", l, why_n[l]);
    printf("%s: %u of %u achievements compiled, %u memrefs, %u conditions, %u groups: blob %u bytes + state %u\n",
           argv[1], n_ach, total, n_mem, n_cond, n_set, size, rac_state_size((rac_hdr *)blob));
    if (argc > 4) {
        FILE *o = fopen(argv[4], "wb");
        fwrite(blob, 1, size, o);
        fclose(o);
    }

    if (argc > 5 && !strcmp(argv[5], "bench")) { // time each evaluator alone over the same frames
        struct timespec t0, t1;
        double us_rc, us_rac;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int fr = 0; fr < frames; fr++)
            rc_runtime_do_frame(rt, on_event, peek_rc, NULL, NULL), n_rc_hits = 0, ram[0x100000 + fr % 4096] = fr;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        us_rc = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e3 / frames;
        uint32_t ids[16];
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int fr = 0; fr < frames; fr++)
            rac_frame((rac_hdr *)blob, state, peek_rac, ids, 16), ram[0x100000 + fr % 4096] = fr;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        us_rac = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e3 / frames;
        printf("bench: rcheevos %.2f us/frame, rac %.2f us/frame\n", us_rc, us_rac);
        return 0;
    }
    // the memory moves towards the values the conditions compare with, so achievements do fire
    uint32_t unlocked = 0, mismatches = 0, mem_bad = 0;
    for (int fr = 0; fr < frames; fr++) {
        int changes = rnd() % 4;
        if (n_cond && rnd() % 2) { // guided: make one condition (memory against a constant) true
            const rac_cond *c = &cond[rnd() % n_cond];
            if ((c->o1 & 3) == RAC_K_MEM && (c->o2 & 3) == RAC_K_CONST && (mem[c->a].op & 15) == RAC_M_READ) {
                uint32_t a = mem[c->a].a & 0x3ffffff, bytes = mem[c->a].a >> 28, s = c->o1 >> 2;
                uint32_t want = c->b + (c->op == RAC_NE || c->op == RAC_GT ? 1 : c->op == RAC_LT ? -1 : 0);
                uint32_t v = peek_rac(a, bytes);
                if (s >= RAC_S_BIT0 && s <= RAC_S_BIT7)
                    v = (v & ~(1u << (s - RAC_S_BIT0))) | (want & 1) << (s - RAC_S_BIT0);
                else if (s == RAC_S_LOW) v = (v & ~0xfu) | (want & 0xf);
                else if (s == RAC_S_HIGH) v = (v & ~0xf0u) | (want & 0xf) << 4;
                else v = want;
                for (uint32_t b = 0; b < bytes; b++)
                    ram[(a + b) & 0x1ffffff] = v >> 8 * b;
            }
        }
        if (n_mem && rnd() % 2) { // a pointer chain (AddAddress): a plausible pointer, a constant where it points
            uint32_t m = rnd() % n_mem, q = 0, i = m;
            if ((mem[m].op & 15) == RAC_M_INDIRECT) {
                if ((mem[m].o2 & 3) == RAC_K_CONST) q = mem[m].b;
                while ((mem[i].op & 15) != RAC_M_READ && (mem[i].o1 & 3) != RAC_K_CONST && i != mem[i].a)
                    i = mem[i].a; // down the parents to the memory the pointer is read from
                if ((mem[i].op & 15) == RAC_M_READ) {
                    uint32_t a = mem[i].a & 0x3ffffff, ptr = (0x100000 + rnd() % 0xe00000) & ~3u, t;
                    for (uint32_t b = 0; b < (mem[i].a >> 28); b++)
                        ram[(a + b) & 0x1ffffff] = ptr >> 8 * b;
                    t = ptr + q, ram[t & 0x1ffffff] = n_consts ? consts[rnd() % n_consts] : rnd();
                }
            }
        }
        for (int k = 0; k < changes && n_mem; k++) {
            uint32_t m = rnd() % n_mem, a = mem[m].a & 0x3ffffff, r = rnd() % 8, v;
            if ((mem[m].op & 15) != RAC_M_READ)
                continue;
            if (r < 4 && n_consts) v = consts[rnd() % n_consts];
            else if (r < 6) v = peek_rac(a, 4) + (rnd() % 3) - 1;
            else v = rnd();
            for (uint32_t b = 0; b < (mem[m].a >> 28); b++)
                ram[(a + b) & 0x1ffffff] = v >> 8 * b;
            if (rnd() % 16 == 0) ram[rnd() % (1 << 25)] = rnd(); // noise
        }
        uint32_t ours[MAXA];
        n_rc_hits = 0;
        rc_runtime_do_frame(rt, on_event, peek_rc, NULL, NULL);
        int n = rac_frame((rac_hdr *)blob, state, peek_rac, ours, MAXA);
        { // every memref's value against rcheevos' own update of the parsed triggers' memrefs
            static uint32_t bad;
            rc_eval_state_t es = {0};
            es.read_memory = peek_rc;
            for (uint32_t k = 0; k < n_ach; k++)
                rc_update_memref_values(rc_trigger_get_memrefs(trig_rc[k]), &es);
            for (uint32_t i = 0; i < n_mem; i++)
                if (((uint32_t *)state)[2 * i] != map_rc[i]->value.value && bad++ < 5)
                    printf("frame %d: memref %u (op %u) rac %08x rcheevos %08x\n", fr, i, mem[i].op,
                           ((uint32_t *)state)[2 * i], map_rc[i]->value.value);
            mismatches += bad > mem_bad, mem_bad = bad;
        }
        unlocked += n;
        int same = n == (int)n_rc_hits;
        for (int i = 0; same && i < n; i++) {
            int found = 0;
            for (uint32_t j = 0; j < n_rc_hits; j++) found |= rc_hits[j] == ours[i];
            same = found;
        }
        if (!same && mismatches++ < 5) {
            printf("frame %d: rcheevos", fr);
            for (uint32_t j = 0; j < n_rc_hits; j++) printf(" %u", rc_hits[j]);
            printf(" | rac");
            for (int i = 0; i < n; i++) printf(" %u", ours[i]);
            printf("\n");
        }
    }
    printf("%d frames: %u unlocks, %u mismatching frames\n", frames, unlocked, mismatches);
    return mismatches != 0;
}
