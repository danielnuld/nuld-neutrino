/*
  savetest.c - host check of ra_save.h and rac_check: the clock over many wraps of COP0 Count, a game's unlocks
  against a module that is slow, fails, sees torn blocks and is lost to IOP resets, and damaged compiled sets.
  gcc -Wall -fsanitize=address,undefined -I../../common/include -I../../ee/ee_core/include savetest.c \
      ../../ee/ee_core/src/rac.c -o /tmp/savetest && /tmp/savetest
*/
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ra_save.h"
#include "rac.h"

static struct ra_save s;
static struct ra_block iop; // the module's buffer
static struct ra_pending disk;
static uint32_t last, wrote;

static void module_boot(void) { memset(&iop, 0, sizeof(iop)), last = 0, s.iop[0] = 0x1000, s.iop[1] = 0; }

static void module_run(int fail) // rasave.c's loop, once
{
    if (iop.seq == last)
        return;
    uint32_t r = RA_SAVE_TORN;
    if (iop.sum == ra_save_sum(&iop)) {
        r = fail ? RA_SAVE_FAILED : RA_SAVE_OK;
        if (!fail)
            disk = iop.p, wrote++;
    }
    s.ack[0] = last = iop.seq, s.ack[1] = r;
}

static void start(void)
{
    memset(&s, 0, sizeof(s)), memset(&disk, 0, sizeof(disk)), wrote = 0;
    s.b.p.magic = RA_PENDING_MAGIC, s.b.p.session = 7, s.b.p.game_id = 9;
}

static void clock_check(void)
{
    start();
    uint32_t t0 = 0xfff00000, step = RA_SAVE_HZ / 60;
    uint64_t t = t0;
    ra_save_tick(&s, t);
    for (int i = 1; i <= 60 * 3600 * 5; i++) { // five hours, over a thousand wraps
        ra_save_tick(&s, (uint32_t)(t += step + i % 3));
        assert(s.secs == (t - t0) / RA_SAVE_HZ);
    }
    ra_save_tick(&s, (uint32_t)(t += 0xffffffff)); // the longest gap it can see
    assert(s.secs == (t - t0) / RA_SAVE_HZ);
}

static void save_check(void)
{
    // no file or no module: nothing is sent
    start(), s.b.p.session = 0, module_boot(), ra_save_add(&s, 1);
    assert(!ra_save_due(&s) && s.b.p.count == 1);
    start(), ra_save_add(&s, 1);
    assert(!ra_save_due(&s));
    module_boot();
    // a failed write waits, then goes again
    assert(ra_save_due(&s) && !ra_save_due(&s));
    iop = s.b, module_run(1);
    for (int i = 0; i < RA_SAVE_RETRY; i++)
        assert(!ra_save_due(&s));
    assert(ra_save_due(&s));
    iop = s.b, module_run(0);
    assert(!ra_save_due(&s) && s.saved == 1 && disk.e[0].id == 1);
    // pending (a box waits for it) from the unlock to the answer, but not without a file or module, nor in a retry's wait
    assert(!ra_save_pending(&s)), ra_save_add(&s, 9), assert(ra_save_pending(&s));
    s.b.p.session = 0, assert(!ra_save_pending(&s)), s.b.p.session = 7;
    assert(ra_save_due(&s) && ra_save_pending(&s));
    iop = s.b, module_run(1), assert(ra_save_pending(&s) && !ra_save_due(&s) && !ra_save_pending(&s));
    ra_save_iop_reset(&s), assert(!ra_save_pending(&s)), module_boot(), assert(ra_save_pending(&s));
    start(), module_boot(), ra_save_add(&s, 1), assert(ra_save_due(&s)), iop = s.b, module_run(0), assert(!ra_save_due(&s));
    // an unlock while the block is on its way: torn, never on the disk, sent again at once
    ra_save_add(&s, 2);
    assert(ra_save_due(&s));
    iop = s.b, ra_save_add(&s, 3);
    memcpy(&iop.p.e[2], &s.b.p.e[2], sizeof(iop.p.e[2]));
    module_run(0);
    assert(wrote == 1 && ra_save_due(&s));
    // random: 70 unlocks, a slow and failing module, IOP resets with a late answer from the old one
    for (int seed = 1; seed <= 200; seed++) {
        start(), srand(seed);
        uint32_t n = 0;
        int dma = 0;
        for (int f = 0; f < 400000 && (n < 70 || s.saved < RA_PENDING_MAX); f++) {
            ra_save_tick(&s, f * 4915200u);
            if (n < 70 && rand() % 50 == 0)
                ra_save_add(&s, 100 + n++);
            if (rand() % 1000 == 0)
                ra_save_iop_reset(&s), dma = 0, module_run(rand() % 2);
            if (s.iop[0] == 0 && rand() % 100 == 0)
                module_boot();
            if (rand() % 3 && ra_save_due(&s)) // a third of the VBLANKs the SIF1 is busy
                assert(!dma), iop = s.b, dma = 1;
            if (s.iop[0] && rand() % 6 == 0) {
                if (rand() % 20 == 0 && iop.seq != last)
                    iop.p.e[rand() % 62].id ^= 1u << rand() % 32; // damaged on the way
                module_run(rand() % 4 == 0), dma = 0;
            }
            assert(disk.count <= RA_PENDING_MAX && (disk.count == 0 || disk.session == 7));
            for (uint32_t i = 0; i < disk.count; i++)
                assert(disk.e[i].id == 100 + i && disk.e[i].seconds == s.b.p.e[i].seconds);
        }
        assert(n == 70 && disk.count == RA_PENDING_MAX && !memcmp(&disk, &s.b.p, 512));
    }
}

static uint32_t peek(uint32_t a, uint32_t n) { return a * 7 + n; }

static void blob_check(void) // damaged sets: refused, or run inside their blocks (the sanitizers tell)
{
    struct {
        rac_hdr h;
        rac_mem m[3];
        rac_cond c[3];
        rac_set s[2];
        rac_ach a[2];
        uint16_t r[4];
    } b = {{RAC_MAGIC, 3, 3, 2, 2, 4}, {{0x100000 | 4u << 28}, {0, 5, RAC_M_ADD, RAC_K_MEM | RAC_S_32 << 2, RAC_K_CONST},
           {1, 8, RAC_M_INDIRECT | 2 << 4, RAC_K_MEM | RAC_S_32 << 2, RAC_K_CONST}},
           {{0, RAC_EQ, 0, 3, 0, 1, 0}, {0, RAC_NE, 1, 3, 1, 2, 3}, {0, RAC_GT, 2, 0, 2, 0, 0}},
           {{0, 0, 0, 0, 2, 0}, {0, 0, 0, 0, 1, 2}}, {{11, 0, 1, 1, 0, 2}, {12, 1, 1, 1, 2, 2}}, {0, 1, 2, 0}}, d;
    b.h.off_mem = (uint8_t *)b.m - (uint8_t *)&b, b.h.off_cond = (uint8_t *)b.c - (uint8_t *)&b;
    b.h.off_set = (uint8_t *)b.s - (uint8_t *)&b, b.h.off_ach = (uint8_t *)b.a - (uint8_t *)&b;
    b.h.off_ref = (uint8_t *)b.r - (uint8_t *)&b;
    assert(rac_check(&b, sizeof(b)) && !rac_check(&b, sizeof(b) - 1) && !rac_check(&b, 8));
    int ran = 0, bad = 0;
    for (int i = 0; i < 2000000; i++) {
        d = b;
        for (int k = rand() % 3; k >= 0; k--)
            ((uint8_t *)&d)[4 + rand() % (sizeof(d) - 4)] = rand() % 2 ? rand() : rand() % 4;
        if (!rac_check(&d, sizeof(d))) {
            bad++;
            continue;
        }
        uint8_t *blob = malloc(sizeof(d)), *st = calloc(1, rac_state_size(&d.h)); // their ends are the sanitizer's
        uint32_t ids[4];
        memcpy(blob, &d, sizeof(d));
        for (int f = 0; f < 3; f++)
            rac_frame((rac_hdr *)blob, st, peek, ids, 4);
        free(blob), free(st), ran++;
    }
    assert(ran && bad);
    printf("damaged sets: %d refused, %d ran inside their blocks\n", bad, ran);
}

int main(void)
{
    clock_check();
    save_check();
    blob_check();
    puts("ra_save: ok");
    return 0;
}
