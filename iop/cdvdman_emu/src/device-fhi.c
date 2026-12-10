#include <stdint.h>

#include "internal.h"
#include "device.h"
#include "fhi.h"
#include "ioplib.h"
#include "zso.h"

// FHI exported function pointer
uint32_t (*fp_fhi_size)(int file_handle);
int (*fp_fhi_read)(int file_handle, void *buffer, unsigned int sector_start, unsigned int sector_count);

static uint32_t iso_lsn = 0;

// NULD: the game as a ZSO (zso.h). Only cdvdman_read_thread reads (cdvdman_read.c, bounce path included). The
// decoder's 5 KB are allocated for a ZSO only, not kept in .bss by every game
static zso *z;
static int is_zso;

static int fhi_raw(void *f, uint64_t off, void *buf, unsigned n)
{
    (void)f;
    return fp_fhi_read(FHI_FID_CDVD, buf, off / 512, n / 512) == (int)(n / 512);
}

uint32_t fhi_get_lsn()
{
    uint64_t iso_size;
    iop_library_t *lib;

    if (iso_lsn)
        return iso_lsn;

    // Connect to FHI functions
    lib = ioplib_getByName("fhi\0\0\0\0\0");
    fp_fhi_size = lib->exports[4];
    fp_fhi_read = lib->exports[5];

    M_DEBUG("Waiting for device...\n");

    while (1) {
        iso_size = fp_fhi_size(FHI_FID_CDVD);
        if (iso_size > 0)
            break;
        DelayThread(100 * 1000); // 100ms
    }
    uint32_t lsn = (iso_size + 3) / 4;
    // NULD: is it a ZSO? The header is read into a decoder allocated for the test and freed when it is not. Both
    // statics are set either way: after the game's IOP reset this module's .bss was found not zero (is_zso stale)
    is_zso = 0;
    z = AllocSysMemory(ALLOC_FIRST, sizeof(zso), NULL);
    if (z != NULL) {
        for (int i = 0; i < 50 && fp_fhi_read(FHI_FID_CDVD, z->in, 0, 1) != 1; i++) // up to 5 s
            DelayThread(100 * 1000);
        is_zso = zso_open(z, fhi_raw, NULL);
        if (is_zso) {
            lsn = z->nblk;
            M_DEBUG("ZSO: %u blocks, index shift %d\n", (unsigned int)z->nblk, z->shift);
        } else {
            FreeSysMemory(z);
            z = NULL;
        }
    }
    iso_lsn = lsn;

    M_DEBUG("Waiting for device...done! connected to %dMiB iso\n", iso_lsn/512);

    return iso_lsn;
}

int fhi_read_sectors(uint32_t vlsn, void *buffer, unsigned int sectors)
{
    int rv = SCECdErNO;
    uint32_t fid = vlsn >> 23;
    uint32_t lsn = vlsn & ((1U << 23) - 1);

    // Late binding
    fhi_get_lsn();

    // M_DEBUG("%s(%u-%u, 0x%p, %u)\n", __func__, (unsigned int)fid, (unsigned int)lsn, buffer, sectors);

    if (is_zso && fid == FHI_FID_CDVD) // NULD
        return zso_read(z, lsn, buffer, sectors * 2048) ? SCECdErNO : SCECdErREAD;

    if (fp_fhi_read(fid, buffer, lsn * 4, sectors * 4) != (sectors * 4)) {
#ifdef DEBUG
        M_DEBUG("%s(%u-%u, 0x%p, %u) FAILED!\n", __func__, (unsigned int)fid, (unsigned int)lsn, buffer, sectors);
        while(1){}
#endif
        rv = SCECdErREAD;
    }

    return rv;
}
