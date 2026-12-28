/*
  rasave.c - the unlocks of a game to the disk (ra_save.h). The loader adds this module for -racp=<file>, with
  save=<hex>, the address of struct ra_save. It says where its buffer is, then writes every whole block that ee_core
  DMAs there to sector 0 of the file and answers. Loaded again after each IOP reset of the game: every static is set
  in _start, as the .bss may not be zero then.
*/

#include <irx.h>
#include <loadcore.h>
#include <thbase.h>
#include <intrman.h>
#include <sifman.h>
#include <sysclib.h>
#include "fhi.h"
#include "ra_save.h"

IRX_ID("rasave", 1, 0);

static struct ra_block b __attribute__((aligned(16))); // ee_core DMAs here
static uint32_t word[4] __attribute__((aligned(16)));
static uint32_t save;

static void tell(uint32_t to, uint32_t w0, uint32_t w1) // a quadword to the EE
{
    SifDmaTransfer_t d = {word, (void *)to, 16, 0};
    int st, id;
    word[0] = w0, word[1] = w1;
    for (;;) {
        CpuSuspendIntr(&st);
        id = sceSifSetDma(&d, 1);
        CpuResumeIntr(st);
        if (id != 0)
            return;
        DelayThread(1000); // the queue is full
    }
}

static void save_thread(void *arg)
{
    uint32_t last = 0, seq, r;
    (void)arg;
    for (tell(save, (uint32_t)&b, 0);; DelayThread(100 * 1000)) {
        if ((seq = *(volatile uint32_t *)&b.seq) == last)
            continue;
        r = RA_SAVE_TORN;
        // ponytail: one 512-byte sector; a drive with larger ones fails here, but no game runs from one either (2048)
        if (*(volatile uint32_t *)&b.sum == ra_save_sum(&b))
            r = fhi_write(FHI_FID_RASAVE, &b, 0, 1) == 1 ? RA_SAVE_OK : RA_SAVE_FAILED;
        tell(save + 16, last = seq, r);
    }
}

int _start(int argc, char *argv[])
{
    // priority 9: under cdvdman's and the drivers' threads (7, 8), not under any of the game's. This thread holds the
    // backing store's semaphore while it writes: below a busy thread of the game, cdvdman would wait for that one
    iop_thread_t th = {TH_C, 0, save_thread, 0x800, 9};
    int tid;
    memset(&b, 0, sizeof(b));
    save = argc > 1 && !strncmp(argv[1], "save=", 5) ? strtoul(argv[1] + 5, NULL, 16) : 0;
    if (save == 0 || (tid = CreateThread(&th)) < 0 || StartThread(tid, NULL) < 0)
        return MODULE_NO_RESIDENT_END;
    return MODULE_RESIDENT_END;
}
