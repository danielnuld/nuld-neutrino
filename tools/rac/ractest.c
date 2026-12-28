/*
  ractest.c - racc.c and rac.c on the PC: compiles a set (what the launcher does on the EE), then runs rcheevos' own
  runtime and rac.c side by side over the same simulated memory and compares, frame by frame, which achievements
  unlock and every memref's value. Also prints the compiled size. tools/rac/test.sh runs it over a folder of sets.
  usage: ractest <set.txt: one MemAddr trigger a line> [frames] [seed] [out.rac]
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "racc.c"
int compare_float(uint32_t x, uint32_t y, uint8_t op); // rac.c, built with RACC_TEST
#include "rc_runtime.h"
#include "rc_eval_state.h"

#define MAXA 4096
static const rac_mem *bmem;
static const rac_cond *bcond;
static uint32_t n_mem, n_cond, n_ach;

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

static uint32_t pick_const(void) // a condition whose right side is a constant
{
    uint32_t i = rnd() % n_cond;
    for (uint32_t k = 0; k < n_cond && (bcond[i].o2 & 3) != RAC_K_CONST; k++)
        i = (i + 1) % n_cond;
    return i;
}

static int float_check(void) // compare_float against rcheevos' on random pairs, neighbours, zeros, infinities, NaNs
{
    static const uint32_t edge[] = {0, 0x80000000, 1, 0x7fffff, 0x800000, 0x3f800000, 0x3f7fffff, 0x7f7fffff, 0x7f800000,
                                    0xff800000, 0x7fc00000, 0xbf800000};
    static const uint8_t ops[] = {RC_OPERATOR_EQ, RC_OPERATOR_NE, RC_OPERATOR_LT, RC_OPERATOR_LE, RC_OPERATOR_GT, RC_OPERATOR_GE};
    for (uint32_t i = 0; i < 2000000; i++) {
        rc_typed_value_t a = {0}, b = {0};
        a.type = b.type = RC_VALUE_TYPE_FLOAT;
        a.value.u32 = rnd() % 8 == 0 ? edge[rnd() % 12] : rnd() << 16 ^ rnd();
        b.value.u32 = rnd() % 4 ? a.value.u32 + rnd() % 7 - 3 : rnd() % 2 ? edge[rnd() % 12] : rnd() << 16 ^ rnd();
        uint32_t x = a.value.u32 & 0x7fffffff, y = b.value.u32 & 0x7fffffff, lo = x < y ? x : y;
        if (lo && lo < 24 << 23) // the tolerance itself is a denormal there (values under 1e-31): not worth matching
            continue;
        for (int o = 0; o < 6; o++)
            if (rc_typed_value_compare(&a, &b, ops[o]) != compare_float(a.value.u32, b.value.u32, o))
                return printf("float %08x %08x op %d differs\n", a.value.u32, b.value.u32, o), 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    static char line[65536];
    FILE *f = fopen(argv[1], "r");
    int frames = argc > 2 ? atoi(argv[2]) : 20000;
    uint32_t seed = argc > 3 ? atoi(argv[3]) : 1, total = 0;
    rc_runtime_t *rt = rc_runtime_alloc();
    ram = calloc(1, 1 << 25);
    rnd_s = seed * 2654435761u;
    if (float_check())
        return 1;
    static racc_in in[MAXA + 16];
    static uint8_t taken[MAXA + 16];
    int n_in = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        if (*line && n_in < MAXA)
            in[n_in].id = ++total, in[n_in++].memaddr = strdup(line);
    }
    fclose(f);
    // synthetic achievements: true from the first frame (RAM starts at zero), for WAITING, which the real sets barely
    // reach from random memory; and what those sets use little: OrNext, AddHits / SubHits, ResetNextIf, floats, / and %
    static const char *synth[] = {"0xH000010=0", "0xH000011=0.5.", "0xH000012=0_R:0xH000013=1",
        "0xH000014=0_P:0xH000015=1", "0xH000016=0SR:0xH000017=1S0xH000018=0",
        "O:0xH100010=1_0xH100011=2.3.", "C:0xH100012=1_C:0xH100013=2_0xH100014=3.9._R:0xH100015=7",
        "C:0xH100012=1_D:0xH100013=2_0xH100014=3.4.", "Z:0xH100016=1_0xH100017=2.6.",
        "Z:0xH100016=1_N:0xH100017=2.3._0xH100018=1.2.", "O:0xH100010=1_N:0xH100011=2_C:0xH100018=1.3._M:0xH100019=1.5.",
        "Q:0xH100010=1_M:0xH100011=2.3.", "fF100020>f1.5_fF100020<f2.5", "fF100020=2_dfF100020!=2", "fF100024>=fF100020_0xH100010=1",
        "A:0xH100028/3_0xH100029=2_0xH100010=1", "A:0xH100028%5_0=3_0xH100011=1", "I:0xX100030_fF000008>f10.5"};
    int n_synth = sizeof(synth) / sizeof(*synth), n_ok;
    for (int i = 0; i < n_synth; i++)
        in[n_in].id = 9000 + i, in[n_in++].memaddr = synth[i];
    uint32_t size;
    uint8_t *blob = racc_compile(in, n_in, 1 << 20, &size, &n_ok, taken);
    if (blob == NULL)
        return puts("nothing compiled"), 1;
    for (int i = 0, k = 0; i < n_in; i++)
        if (taken[i])
            rc_runtime_activate_achievement(rt, in[i].id, in[i].memaddr, NULL, 0), k += i >= n_in - n_synth;
        else if (i >= n_in - n_synth)
            return printf("synthetic \"%s\" left out (racc.c:%d)\n", in[i].memaddr, racc_why_last), 1;
    const rac_hdr *hd = (const rac_hdr *)blob;
    bmem = (const rac_mem *)(blob + hd->off_mem), bcond = (const rac_cond *)(blob + hd->off_cond);
    n_mem = hd->n_mem, n_cond = hd->n_cond, n_ach = hd->n_ach;
    void *state = calloc(1, rac_state_size(hd));
    if (getenv("RAC_WHY")) for (int l = 0; l < RACC_WHY; l++) if (racc_why_n[l]) printf("reject at racc.c:%d: %u\n", l, racc_why_n[l]);
    printf("%s: %d of %u achievements compiled, %u memrefs, %u conditions, %u groups: blob %u bytes + state %u\n",
           argv[1], n_ok - n_synth, total, n_mem, n_cond, hd->n_set, size, rac_state_size(hd));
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
            const rac_cond *c = &bcond[rnd() % n_cond];
            if ((c->o1 & 3) == RAC_K_MEM && (c->o2 & 3) == RAC_K_CONST && (bmem[c->a].op & 15) == RAC_M_READ) {
                uint32_t a = bmem[c->a].a & 0x3ffffff, bytes = bmem[c->a].a >> 28, s = c->o1 >> 2;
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
            if ((bmem[m].op & 15) == RAC_M_INDIRECT) {
                if ((bmem[m].o2 & 3) == RAC_K_CONST) q = bmem[m].b;
                while ((bmem[i].op & 15) != RAC_M_READ && (bmem[i].o1 & 3) != RAC_K_CONST && i != bmem[i].a)
                    i = bmem[i].a; // down the parents to the memory the pointer is read from
                if ((bmem[i].op & 15) == RAC_M_READ) {
                    uint32_t a = bmem[i].a & 0x3ffffff, ptr = (0x100000 + rnd() % 0xe00000) & ~3u, t;
                    for (uint32_t b = 0; b < (bmem[i].a >> 28); b++)
                        ram[(a + b) & 0x1ffffff] = ptr >> 8 * b;
                    t = ptr + q, ram[t & 0x1ffffff] = n_cond ? bcond[pick_const()].b : rnd();
                }
            }
        }
        for (int k = 0; k < changes && n_mem; k++) {
            uint32_t m = rnd() % n_mem, a = bmem[m].a & 0x3ffffff, r = rnd() % 8, v;
            if ((bmem[m].op & 15) != RAC_M_READ)
                continue;
            if (r < 4 && n_cond) v = bcond[pick_const()].b;
            else if (r < 6) v = peek_rac(a, 4) + (rnd() % 3) - 1;
            else v = rnd();
            for (uint32_t b = 0; b < (bmem[m].a >> 28); b++)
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
                    printf("frame %d: memref %u (op %u) rac %08x rcheevos %08x\n", fr, i, bmem[i].op,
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
