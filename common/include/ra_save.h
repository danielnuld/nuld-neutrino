/*
  ra_save.h - unlocks on their way from ee_core to the disk (ra_pending.h): struct ra_save lives in module storage on
  the EE, uncached; rasave.irx (iop/rasave) gets a copy of its block by SIF DMA and writes the sector. Pure code, so
  tools/rac/savetest.c runs both sides on the PC.

  One block travels at a time: ee_core sends the next one only after an answer to the last or an IOP reset, so the
  module's buffer never changes under fhi_write. seq and sum are in the block's last quadword, which lands last; an
  unlock added while the DMA reads the block breaks the sum, and the block is sent again.
*/
#ifndef RA_SAVE_H
#define RA_SAVE_H

#include "ra_pending.h"

#define RA_SAVE_HZ    294912000 // COP0 Count
#define RA_SAVE_RETRY 300       // VBLANKs before another try after a failed write: each one holds up the game's reads

enum { RA_SAVE_TORN, RA_SAVE_OK, RA_SAVE_FAILED };

struct ra_block {
    struct ra_pending p;
    uint32_t seq, sum, pad[2];
};

struct ra_save { // the loader zeroes it and fills b.p's magic, session and game_id
    volatile uint32_t iop[4]; // the module, once at its start: its buffer's address, 0 = no module (yet)
    volatile uint32_t ack[4]; // the module: the last seq it handled, RA_SAVE_*. A quadword of its own, so an answer
                              // that crosses an IOP reset does not bring the old address back
    uint32_t last, clk, secs; // the clock: Count at the last VBLANK, ticks of the current second, whole seconds
    uint32_t busy, sent, saved, wait; // a block is out, the unlocks it has, those on the disk, VBLANKs to the retry
    uint32_t shown;                   // unlocks already queued as a notice
    struct ra_block b __attribute__((aligned(64)));
    uint32_t ids[RA_PENDING_MAX]; // rac_frame's output
};

_Static_assert(sizeof(struct ra_block) == 528 && __builtin_offsetof(struct ra_save, b) == 64, "whole quadwords, own lines");

static inline uint32_t ra_save_sum(const struct ra_block *b)
{
    const volatile uint32_t *w = (const volatile uint32_t *)b;
    uint32_t s = ~b->seq;
    for (int i = 0; i < 128; i++)
        s = (s << 1 | s >> 31) + w[i];
    return s;
}

static inline void ra_save_tick(struct ra_save *s, uint32_t now) // each VBLANK; Count wraps every 14.5 s
{
    uint32_t d = s->last ? now - s->last : 0;
    s->last = now ? now : 1; // 0 = not started
    s->secs += d / RA_SAVE_HZ, s->clk += d % RA_SAVE_HZ;
    if (s->clk >= RA_SAVE_HZ)
        s->clk -= RA_SAVE_HZ, s->secs++;
}

static inline void ra_save_add(struct ra_save *s, uint32_t id) // past RA_PENDING_MAX: neither kept nor shown
{
    uint32_t n = s->b.p.count;
    if (n >= RA_PENDING_MAX)
        return;
    s->b.p.e[n].id = id, s->b.p.e[n].seconds = s->secs;
    s->b.p.count = n + 1;
}

static inline void ra_save_iop_reset(struct ra_save *s) // the module's buffer is gone, and the block in it
{
    s->iop[0] = 0, s->busy = 0, s->wait = 0;
}

static inline int ra_save_pending(const struct ra_save *s) // an unlock not on the disk yet, and it can get there now
{
    return s->b.p.session && s->iop[0] && !s->wait && s->saved != s->b.p.count;
}

static inline int ra_save_due(struct ra_save *s) // each VBLANK the SIF1 is free: 1 = send b to iop[0] now
{
    if (s->b.p.session == 0 || s->iop[0] == 0) // no file, no module
        return 0;
    if (s->busy) {
        if (s->ack[0] != s->b.seq)
            return 0;
        s->busy = 0;
        if (s->ack[1] == RA_SAVE_OK)
            s->saved = s->sent;
        else if (s->ack[1] != RA_SAVE_TORN)
            s->wait = RA_SAVE_RETRY;
    }
    if (s->wait) {
        s->wait--;
        return 0;
    }
    if (s->saved == s->b.p.count)
        return 0;
    s->sent = s->b.p.count, s->busy = 1;
    s->b.seq++;
    s->b.sum = ra_save_sum(&s->b);
    return 1;
}

#endif
