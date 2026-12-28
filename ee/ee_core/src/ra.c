/*
  ra.c - RetroAchievements telemetry for the ORBIT fork of Neutrino (phase 16b).

  Every VBLANK (from the IGR handler, igr.c) the watched addresses are read into the snapshot buffer and the buffer
  is SIF-DMA'd to the IOP agent (raagent.irx), which sends it to xeRAbora's client. Everything lives in the watch
  block the loader placed in module storage (-ra=): the list, a 64-byte mailbox at ModStorageStart + 128 KB (past
  the module checksum) and the snapshot buffer after it. The agent writes its IOP buffer address into mailbox[0].
  Data path and snapshot layout from xeRAbora's OPL agent (ee_core/src/ra.c, AFL-3.0) and its protocol ra_snap.h.
  Direct addresses only: the list's pointer-chain tail is not resolved (design decision, phase-16b-ra-agent).
*/

#include <kernel.h>
#include <sifdma.h>
#include "eecore_config.h"
#include "ee_asm.h"
#include "igr.h"
#include "ra_snap.h"
#include "ra_save.h"

#define isceSifSetDma iSifSetDma // the BIOS's interrupt-safe calls (ee/mini sifdma.h)
#define isceSifDmaStat iSifDmaStat

#define RA_START_DELAY 600 // frames before the first read: the game loads its own ELF first (xeRAbora RA_START_DELAY)
#define RA_RAM_LOW  0x00080000
#define RA_RAM_HIGH 0x02000000

static u32 frames, seq, skip, fail, last_ticks, note_seen;
u32 ra_note_id, ra_note_points;
static int dma_id;

static inline u32 ticks(void) { u32 t; asm volatile("mfc0 %0, $9" : "=r"(t)); return t; }

#define SAVE ((struct ra_save *)UNCACHED_SEG(eec.RaSave)) // the IOP writes to it: never through the cache
#define SIF1_BUSY (*(volatile u32 *)0x1000C400 & 0x100) // D6_CHCR.STR (0x1000C000 is SIF0, always running)

static int rac_note(void) // the next unlock to show, with the points from its title's last byte
{
    if (eec.RaSave == NULL || SAVE->shown >= SAVE->b.p.count)
        return 0;
    ra_note_id = SAVE->b.p.e[SAVE->shown++].id, ra_note_points = 0;
    for (u32 i = 0; i < eec.RaTitleCount; i++)
        if (*(u32 *)(eec.RaTitles + i * EEC_RA_TITLE) == ra_note_id)
            ra_note_points = eec.RaTitles[i * EEC_RA_TITLE + EEC_RA_TITLE - 1];
    return 1;
}

void RA_IopReset(void) // the modules' buffers die with the IOP: no DMA to them until the new modules say where
{
    if (eec.RaMbox != NULL)
        *(volatile u32 *)UNCACHED_SEG(eec.RaMbox) = 0;
    if (eec.RaSave != NULL)
        ra_save_iop_reset(SAVE);
}

int RA_Saving(void) // a box stops the VBLANK handler, and the saving with it: igr.c waits for this first
{
    return eec.RaSave != NULL && ra_save_pending(SAVE);
}

int RA_OnVblank(int box) // interrupt context: no waiting. box: one waits already, the next notice stays queued
{
    u32 now = ticks(), frame_ticks = now - last_ticks, iop;
    last_ticks = now;
    if (!box && rac_note()) // route C: its unlocks one by one, each once the notice before it has closed
        return 1;
    if (eec.RaMbox == NULL || ++frames <= RA_START_DELAY)
        return 0;
    volatile u32 *mb = (volatile u32 *)UNCACHED_SEG(eec.RaMbox);
    iop = mb[0];
    if (iop == 0) // the agent has not said where its buffer is
        return 0;
    if (!box && mb[1] != note_seen) { // phase 19: the client's RAU1, passed on by the agent
        note_seen = mb[1], ra_note_id = mb[2], ra_note_points = mb[3];
        return 1;
    }
    // the last copy still runs, or the game's own SIF1 chain does (scene loads): skip, never wait. Joining the
    // game's chain from this handler froze Tekken 5 at scene loads (2026-11-07)
    if ((dma_id != 0 && isceSifDmaStat(dma_id) >= 0) || SIF1_BUSY) {
        skip++;
        return 0;
    }
    u8 *buf = eec.RaMbox + 64;
    struct ra_snap *s = (struct ra_snap *)UNCACHED_SEG(buf);
    u8 *v = (u8 *)UNCACHED_SEG(buf + RA_SNAP_HDR);
    u32 n = eec.RaCount, bytes = eec.RaBytes, off = 0, i, j;
    if (seq == 0) { // the fields that never change, once (the buffer is not touched by anyone else)
        s->magic = RA_SNAP_MAGIC;
        s->count = n;
        s->bytes = bytes;
        for (i = 0; i < sizeof(s->game_id); i++)
            s->game_id[i] = i < sizeof(eec.GameID) ? eec.GameID[i] : 0;
    }
    s->seq = ++seq;
    s->frames = frames;
    s->dma_skip = skip;
    s->dma_fail = fail;
    // The D-cache is write-back: a value the game wrote may still sit in a dirty line, and RAM would hold the old
    // one. Hit write-back (CACHE 0x1C, DHWOIN) writes such a line to RAM and keeps it in the cache; a miss does
    // nothing. So the uncached reads below see the game's values without evicting its lines (a cached read of
    // hundreds of addresses would empty its 8 KB D-cache every frame). Kernel mode: this runs in the VBLANK handler
    for (i = 0; i < n; i++) {
        u32 a = RA_WATCH_ADDR(eec.RaWatch[i]);
        if (a >= RA_RAM_LOW && a < RA_RAM_HIGH)
            asm volatile("cache 0x1c, 0(%0)" : : "r"(a) : "memory"); // a wider value in the next line: see below
    }
    asm volatile("sync.l" : : : "memory");
    for (i = 0; i < n; i++) { // uncached reads: RAM as is, without pulling the game's data through the D-cache
        u32 e = eec.RaWatch[i], a = RA_WATCH_ADDR(e), z = RA_WATCH_SIZE(e);
        if (off + z > bytes)
            break;
        if (a < RA_RAM_LOW || a + z > RA_RAM_HIGH) // outside the game's RAM: zero, never read
            for (j = 0; j < z; j++) v[off++] = 0;
        else if (z == 4 && !(a & 3)) {
            u32 x = *(volatile u32 *)UNCACHED_SEG(a);
            v[off++] = x, v[off++] = x >> 8, v[off++] = x >> 16, v[off++] = x >> 24;
        } else if (z == 2 && !(a & 1)) {
            u16 x = *(volatile u16 *)UNCACHED_SEG(a);
            v[off++] = x, v[off++] = x >> 8;
        } else { // a byte, or an unaligned wider value: byte loads (an unaligned word load faults in a handler)
            if (z > 1 && ((a ^ (a + z - 1)) & ~63)) // it crosses into the next cache line: write that back too
                asm volatile("cache 0x1c, 0(%0)\n\tsync.l" : : "r"(a + z - 1) : "memory");
            for (j = 0; j < z; j++) v[off++] = *(volatile u8 *)UNCACHED_SEG(a + j);
        }
    }
    s->read_cycles = ticks() - now;
    s->frame_cycles = frame_ticks;
    s->seq_end = seq;
    *(volatile u32 *)UNCACHED_SEG(buf + RA_SNAP_TRAILER_OFF(bytes)) = seq; // last word to land: the tear check
    SifDmaTransfer_t t = {buf, (void *)iop, RA_SNAP_DMA_SIZE(bytes), 0};
    if ((dma_id = isceSifSetDma(&t, 1)) == 0)
        fail++;
    return 0;
}

// ---- NULD route C prototype: the achievements evaluated here, on the EE (rac.h), timed with COP0 Count ----
#include "rac.h"

static u32 rac_frames;
#ifdef NULD_TEST
static u32 rac_n, rac_sum, rac_max, rac_ids[8], rac_at[8], rac_unlocks; // printed by RAC_Report, not here: _print
#endif                                                                     // from the VBLANK handler broke the kernel

static int rac_in_ram(u32 addr, u32 bytes) // outside the game's RAM it reads 0, never touched: a TLB miss here, in
{                                          // the VBLANK handler, takes the game down
    return addr >= RA_RAM_LOW && addr <= RA_RAM_HIGH - bytes; // a computed address may be 0xffffffff
}

static void rac_wb(u32 a, u32 z) // the line(s) of z bytes at a: hit write-back without invalidate
{
    asm volatile("cache 0x1c, 0(%0)" : : "r"(a) : "memory");
    if ((a ^ (a + z - 1)) & ~63)
        asm volatile("cache 0x1c, 0(%0)" : : "r"(a + z - 1) : "memory");
}

// As the snapshot above: the game's dirty lines written back, then read uncached. The table's addresses all first
// and one sync.l, not one per memref; an address known only this frame (AddAddress) does its own
static void rac_writeback(const rac_hdr *h)
{
    const rac_mem *m = (const rac_mem *)((const u8 *)h + h->off_mem);
    for (u32 i = 0; i < h->n_mem; i++) {
        u32 a = m[i].a & 0x3ffffff, z = m[i].a >> 28;
        if ((m[i].op & 15) == RAC_M_READ && rac_in_ram(a, z))
            rac_wb(a, z);
    }
    asm volatile("sync.l" : : : "memory");
}

static u32 rac_peek(u32 addr, u32 bytes) // aligned: one load; else byte by byte (an unaligned load faults here)
{
    u32 v = 0, i, indirect = bytes & RAC_PEEK_INDIRECT;
    bytes &= ~RAC_PEEK_INDIRECT;
    if (!rac_in_ram(addr, bytes))
        return 0;
    if (indirect) {
        rac_wb(addr, bytes);
        asm volatile("sync.l" : : : "memory");
    }
    if (bytes == 4 && !(addr & 3))
        return *(volatile u32 *)UNCACHED_SEG(addr);
    if (bytes == 2 && !(addr & 1))
        return *(volatile u16 *)UNCACHED_SEG(addr);
    for (i = 0; i < bytes; i++)
        v |= (u32) * (volatile u8 *)UNCACHED_SEG(addr + i) << 8 * i;
    return v;
}

void RAC_OnVblank(void) // interrupt context
{
    int n;
    if (eec.RacBlob == NULL)
        return;
    struct ra_save *s = SAVE;
    ra_save_tick(s, ticks());
    if (++rac_frames <= RA_START_DELAY)
        return;
#ifdef NULD_TEST
    u32 t0 = ticks(), dt;
#endif
    rac_writeback((const rac_hdr *)eec.RacBlob);
    n = rac_frame((const rac_hdr *)eec.RacBlob, eec.RacState, rac_peek, s->ids, RA_PENDING_MAX);
#ifdef NULD_TEST
    dt = ticks() - t0;
    rac_sum += dt, rac_n++;
    if (dt > rac_max)
        rac_max = dt;
    for (int i = 0; i < n && i < RA_PENDING_MAX; i++, rac_unlocks++)
        if (rac_unlocks < 8)
            rac_ids[rac_unlocks] = s->ids[i], rac_at[rac_unlocks] = rac_frames;
#endif
    for (int i = 0; i < n && i < RA_PENDING_MAX; i++)
        ra_save_add(s, s->ids[i]);
    if (!SIF1_BUSY && ra_save_due(s)) { // never into the game's chain, as the snapshot
        SifDmaTransfer_t t = {eec.RaSave + __builtin_offsetof(struct ra_save, b), (void *)s->iop[0], sizeof(s->b), 0};
        if (isceSifSetDma(&t, 1) == 0)
            s->busy = 0; // not queued: again at the next VBLANK
    }
}

#ifdef NULD_TEST
void RAC_Report(void) // a thread (the IGR's): the cost so far (COP0 Count runs at the EE clock, 294.912 MHz)
{
    if (eec.RacBlob == NULL || rac_n == 0)
        return;
    const rac_hdr *h = (const rac_hdr *)eec.RacBlob;
    _print("NULD_TEST rac: %u achievements, %u conditions, %u memrefs: %u frames, avg %u us, max %u us, %u unlocks\n",
           h->n_ach, h->n_cond, h->n_mem, rac_n, rac_sum / rac_n / 295, rac_max / 295, rac_unlocks);
    for (u32 i = 0; i < rac_unlocks && i < 8; i++)
        _print("NULD_TEST rac: unlocked %u at frame %u\n", rac_ids[i], rac_at[i]);
    _print("NULD_TEST rasave: module %x, seq %u, ack %u (%u), %u of %u on the disk, %u s\n", SAVE->iop[0], SAVE->b.seq,
           SAVE->ack[0], SAVE->ack[1], SAVE->saved, SAVE->b.p.count, SAVE->secs);
}
#endif
