// libc/newlib
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <malloc.h>
#include <inttypes.h>
long long lseek64(int fd, long long offset, int whence);
int img_open(int fd); // NULD: ZSO (img.c)
int64_t img_seek(int fd, int64_t off, int whence);
int img_read(int fd, void *buf, int n);

// PS2SDK
#include <kernel.h>
#include <ps2sdkapi.h>
#include <stdint.h>
#include <loadfile.h>
#include <iopcontrol.h>
#include <libcdvd.h>
#include <sifrpc.h>
#include <iopheap.h>
#include <sbv_patches.h>

// Neutrino EE_CORE
#include "../../../common/include/eecore_config.h"

// Neutrino IOP modules
#include "../../../common/include/cdvdman_config.h"
#include "../../../common/include/fakemod_config.h"
#include "../../../common/include/fhi.h"

// Neutrino EE loader
#include "fhi_config.h"
#include "modlist.h"
#include "config.h"

// Neutrino
#include "elf.h"
#include "patch.h"
#include "ioprp.h"
#include "iso_cnf.h"
#include "xparam.h"
#include "tomlc17.h"

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <io_common.h>


struct SModule mod_ee_core;
struct SModule mod_spu2init = {.sFileName = "spu2init.irx"};

void print_usage()
{
    printf("Usage: neutrino.elf options\n");
    printf("\n");
    printf("Options:\n");
    printf("  -bsd=<driver>     Backing store drivers (optional, auto-detected from path prefix), supported are:\n");
    printf("                    - no     (uses cdvd)\n");
    printf("                    - ata    (block device)\n");
    printf("                    - usb    (block device)\n");
    printf("                    - mx4sio (block device)\n");
    printf("                    - udpbd  (block device)\n");
    printf("                    - udpfs  (file system)\n");
    printf("                    - ilink  (block device)\n");
    printf("                    - mmce   (file system)\n");
    printf("                    - smb    (file system, read/write)\n");
    printf("                    - nfs    (file system, read-only)\n");
    printf("                    - dvr    (file system, PSX DVR)\n");
    printf("                    Old names still accepted: ata-net, udpbd-hdd, udpfs-hdd\n");
    printf("                    (= -dev9=share) and usb-debug (= -bsd=usb -log=udp)\n");
    printf("\n");
    printf("  -dev9=<mode>      What the game sees of the DEV9 (network adapter and internal HDD),\n");
    printf("                    when neutrino uses the DEV9 itself (ata, udpbd, udpfs, smb, nfs, -log=udp):\n");
    printf("                    - hide  (game sees no network adapter and no HDD) (default)\n");
    printf("                    - share (game may use the part neutrino does not use)\n");
    printf("                    Default: share with an emulated HDD (-ata0/-ata1) and for\n");
    printf("                    the games in compat.toml that use the HDD or network\n");
    printf("\n");
    printf("  -log=<mode>       Send neutrino's log to:\n");
    printf("                    - no  (default)\n");
    printf("                    - udp (UDP broadcast on port 18194, uses the network adapter)\n");
    printf("\n");
    printf("  -bsdfs=<driver>   Backing store fileystem drivers used for block device, supported are:\n");
    printf("                    - exfat (default)\n");
    printf("                    - hdl   (HD Loader)\n");
    printf("                    - bd    (Block Device)\n");
    printf("                    NOTE: Used only for block devices (see -bsd)\n");
    printf("\n");
    printf("  -dvd=<mode>       DVD emulation mode, supported are:\n");
    printf("                    - no (default)\n");
    printf("                    - esr\n");
    printf("                    - <file>\n");
    printf("\n");
    printf("  -ata0=<mode>      ATA HDD 0 emulation mode, supported are:\n");
    printf("                    - no (default)\n");
    printf("                    - <file>\n");
    printf("                    NOTE: only both emulated, or both real.\n");
    printf("                          mixing not possible\n");
    printf("  -ata0id=<mode>    ATA 0 HDD ID emulation mode, supported are:\n");
    printf("                    - no (default)\n");
    printf("                    - <file>\n");
    printf("                    NOTE: only supported if ata0 is present.\n");
    printf("  -ata1=<mode>      See -ata0=<mode>\n");
    printf("\n");
    printf("  -mc0=<mode>       MC0 emulation mode, supported are:\n");
    printf("                    - no (default)\n");
    printf("                    - <file>\n");
    printf("  -mc1=<mode>       See -mc0=<mode>\n");
    printf("\n");
    printf("  -elf=<file>       ELF file to boot, supported are:\n");
    printf("                    - auto (elf file from cd/dvd) (default)\n");
    printf("                    - <file>\n");
    printf("\n");
    printf("  -gc=<compat>      Game compatibility modes, supported are:\n");
    printf("                    - 0: IOP: Fast reads (sceCdRead)\n");
    printf("                    - 1: dummy\n");
    printf("                    - 3: EE : Unhook syscalls\n");
    printf("                    - 7: IOP: Fix game buffer overrun\n");
    printf("                    Multiple options possible, for example -gc=23\n");
    printf("\n");
    printf("  -gsm=v:c          GS video mode\n");
    printf("\n");
    printf("                    Parameter v = Force video mode to:\n");
    printf("                    -         : don't force (default)  (480i/576i)\n");
    printf("                    - fp1     : force 240p/288p - auto PAL/NTSC\n");
    printf("                    - fp2     : force 480p/576p - auto PAL/NTSC\n");
    printf("                    - 1080ix1 : force 1080i width x1, height x1 (very small!)\n");
    printf("                    - 1080ix2 : force 1080i width x2, height x2\n");
    printf("                    - 1080ix3 : force 1080i width x3, height x3\n");
    printf("\n");
    printf("                    Parameter c = Compatibility mode\n");
    printf("                    -      : no compatibility mode (default)\n");
    printf("                    - 1    : field flipping type 1 (GSM/OPL)\n");
    printf("                    - 2    : field flipping type 2\n");
    printf("                    - 3    : field flipping type 3\n");
    printf("\n");
    printf("                    Examples:\n");
    printf("                    -gsm=fp2      - recommended mode\n");
    printf("                    -gsm=fp2:1    - recommended mode, with compatibility 1\n");
    printf("                    -gsm=1080ix2\n");
    printf("\n");
    printf("  -cwd=<path>       Change working directory\n");
    printf("\n");
    printf("  -cfg=<file>       Load extra user/game specific config file (without .toml extension)\n");
    printf("\n");
    printf("  -dbc              Enable debug colors\n");
    printf("  -logo             Enable logo (adds rom0:PS2LOGO to arguments)\n");
    printf("  -qb               Quick-Boot directly into load environment\n");
    printf("  -igr=<mask>       ORBIT: libpad button mask that returns to -igrexit (0 = off)\n");
    printf("  -igroff=<mask>    ORBIT: libpad button mask that powers the console off\n");
    printf("  -igrexit=<elf>    ORBIT: ELF to run on return, read by the ROM IOP (rom0:OSDSYS = reboot)\n");
    printf("  -igrmenu=<mask>   ORBIT: libpad button mask that opens the in-game menu\n");
    printf("  -ra=<file>        ORBIT: RetroAchievements watch list for raagent.irx (phase 16b)\n");
    printf("  -igrlang=<es|en|pt>  ORBIT: language of the in-game menu (phase 18)\n");
    printf("  -rac=<file>       NULD: compiled achievement set, evaluated in the game\n");
    printf("  -racp=<file>      NULD: file its unlocks are saved to, on the game's device\n");
    printf("\n");
    printf("  --b               Break, all following parameters are passed to the ELF\n");
    printf("\n");
    printf("Usage examples:\n");
    printf("  neutrino.elf -dvd=usb:path/to/filename.iso\n");
    printf("  neutrino.elf -dvd=mx4sio:path/to/filename.iso\n");
    printf("  neutrino.elf -dvd=mmce:path/to/filename.iso\n");
    printf("  neutrino.elf -dvd=ilink:path/to/filename.iso\n");
    printf("  neutrino.elf -dvd=udpbd:path/to/filename.iso\n");
    printf("  neutrino.elf -dvd=udpfs:path/to/filename.iso\n");
    printf("  neutrino.elf -dvd=smb:path/to/filename.iso\n");
    printf("  neutrino.elf -dvd=nfs:path/to/filename.iso\n");
    printf("  neutrino.elf -dvd=ata:path/to/filename.iso\n");
    printf("  neutrino.elf -bsd=ata -bsdfs=hdl -dvd=hdl:filename.iso\n");
    printf("  neutrino.elf -bsd=udpbd -bsdfs=bd -dvd=bdfs:udp0p0\n");
}

/*
 * Parse command-line arguments into sys.* fields.
 * *out_iELFArgcStart is set to the index of the first ELF argument (after --b),
 * or argc if no --b was found.
 * Returns 0 on success, -1 on unknown argument.
 */
static unsigned igr_exit, igr_off, igr_menu; // ORBIT IGR settings, copied into sys.eecore before ee_core starts
static const char *igr_path = "";
static const char *ra_path; // ORBIT phase 16b: watch list file
static int igr_lang;        // ORBIT phase 18: in-game menu in English (1) or Portuguese (2)

#include "../../../common/include/ra_snap.h"
// ORBIT phase 17: the watch list file is read while the boot environment's devices are still there (before the IOP
// reboot into the load environment: without -qb, a nuld game, mass0: is gone by ra_place). Heap, not BSS: a 16 KB
// static array in this loader broke every launch (phase 16b)
static uint8_t *ra_file;
static int ra_file_len;
static void ra_read(const char *path)
{
    int fd = open(path, O_RDONLY), n = fd < 0 ? -1 : lseek(fd, 0, SEEK_END);
    if (n > 0 && n <= 16 + 4 * RA_WATCH_MAX + 8 + 8 * RA_NODE_MAX + 128 * EEC_RA_TITLE + 8 && (ra_file = malloc(n)) != NULL) {
        lseek(fd, 0, SEEK_SET);
        ra_file_len = read(fd, ra_file, n);
    }
    if (fd >= 0)
        close(fd);
    printf("ORBIT ra: %s read, %d bytes\n", path, ra_file_len);
}

// NULD route C prototype: -rac=<file>, a compiled achievement set (ee_core rac.h) and its titles, read before the IOP
// reboot as the watch list, placed after everything else in module storage with its state behind it
#include "../../ee_core/include/rac.h"
#include "../../../common/include/ra_save.h"
static const char *rac_path;
static uint8_t *rac_file;
static int rac_file_len;
static void rac_read(const char *path)
{
    int fd = open(path, O_RDONLY), n = fd < 0 ? -1 : lseek(fd, 0, SEEK_END);
    if (n >= (int)sizeof(rac_hdr) && n <= 256 * 1024 && (rac_file = malloc(n)) != NULL) {
        lseek(fd, 0, SEEK_SET);
        rac_file_len = read(fd, rac_file, n);
        if (rac_file_len != n || !rac_check(rac_file, n))
            free(rac_file), rac_file = NULL;
    }
    if (fd >= 0)
        close(fd);
    printf("NULD rac: %s, %d bytes: %s\n", path, n, rac_file ? "read" : "not a compiled set, no achievements");
}

// -racp=<file>: ra_pending.h. Its module (ra_save.h) is read here, before the IOP reboot; the file is opened after it,
// when the game's device is up. Whatever fails, the game starts without: its unlocks are shown, not saved
static const char *racp_path;
static uint32_t racp_session, racp_game;
static void racp_module(void)
{
    static char args[] = "save=00000000"; // rac_place writes the address
    struct SModule *m = &drv.mod.mod[drv.mod.count];
    if (rac_file == NULL || drv.mod.count >= DRV_MAX_MOD)
        return;
    memset(m, 0, sizeof(*m));
    m->sFileName = "rasave.irx";
    m->args = args, m->arg_len = sizeof(args);
    m->env = MOD_ENV_EE, m->iLoadOrder = 25; // after the fhi modules (10, 20)
    if (module_load(m) == 0)
        drv.mod.count++;
}

static void racp_open(const char *dvd)
{
    struct ra_pending p;
    struct ra_session s;
    struct SModule *m = modlist_get_by_name(&drv.mod, "rasave.irx");
    const char *c = strchr(racp_path, ':');
    int fd = -1, ok = 0;
    if (m == NULL)
        return;
    // the same "device:" as the game: fhi has one device, and adding a file sets which
    if (dvd != NULL && c != NULL && !strncmp(dvd, racp_path, c + 1 - racp_path) && fhi_can_write())
        fd = open(racp_path, O_RDWR);
    if (fd >= 0) {
        ok = lseek(fd, 0, SEEK_END) == sizeof(p) + sizeof(s) && lseek(fd, 0, SEEK_SET) == 0 &&
             read(fd, &p, sizeof(p)) == sizeof(p) && read(fd, &s, sizeof(s)) == sizeof(s) &&
             s.magic == RA_SESSION_MAGIC && s.session != 0 && (p.magic == 0 || p.magic == RA_PENDING_MAGIC) &&
             (p.magic == 0 || p.session != s.session || p.count == 0); // this session's unlocks, not sent: keep them
        if (!ok)
            close(fd);
        else
            ok = fhi_add_file_fd(FHI_FID_RASAVE, fd, racp_path) == 0;
    }
    if (ok)
        racp_session = s.session, racp_game = s.game_id;
    else
        m->env = 0; // not into the game
    printf("NULD racp: %s: unlocks %s\n", racp_path, ok ? "saved" : "NOT saved");
}

static uint8_t *rac_place(irxtab_t *tab, uint8_t *end)
{
    const rac_hdr *h = (const rac_hdr *)rac_file;
    uint8_t *blob = (uint8_t *)(((uint32_t)end + 63) & ~63), *state, *top;
    uint8_t *mark = (uint8_t *)sys.eecore.ModStorageStart + EEC_MOD_CHECKSUM_COUNT * 4096;
    if (rac_file == NULL)
        return end;
    // what changes goes past the checksum of the modules: a sum that differs at an IOP reset stops the console
    struct ra_save *save = (struct ra_save *)(((uint32_t)blob + rac_file_len + 63) & ~63);
    if ((uint8_t *)save < mark)
        save = (struct ra_save *)mark;
    state = (uint8_t *)(((uint32_t)(save + 1) + 63) & ~63);
    top = state + rac_state_size(h);
    if ((uint32_t)top > 0x100000) { // the game's ELF starts there
        printf("NULD rac: no room (%d + %u bytes from %p)\n", rac_file_len, (unsigned)rac_state_size(h), blob);
        return end;
    }
    memcpy(blob, rac_file, rac_file_len);
    memset(save, 0, top - (uint8_t *)save);
    save->b.p.magic = RA_PENDING_MAGIC, save->b.p.session = racp_session, save->b.p.game_id = racp_game;
    for (int i = 0; i < tab->count; i++)
        if (tab->modules[i].arg_len == 14 && !memcmp(tab->modules[i].args, "save=00000000", 14))
            sprintf((char *)tab->modules[i].args, "save=%08x", (unsigned)(uint32_t)save);
    sys.eecore.RacBlob = blob;
    sys.eecore.RacState = state;
    sys.eecore.RaSave = (uint8_t *)save;
    // the notice titles, at the end of the file as in the watch list: EEC_RA_TITLE bytes each, then {count, "RATL"}
    const uint32_t *tail = (const uint32_t *)(blob + (rac_file_len & ~3) - 8);
    uint32_t nt = 0;
    if (!(rac_file_len & 3) && tail[1] == EEC_RA_TITLES_MAGIC && tail[0] <= (rac_file_len - sizeof(*h) - 8) / EEC_RA_TITLE) {
        nt = tail[0];
        uint8_t *t = (uint8_t *)tail - EEC_RA_TITLE * nt;
        sys.eecore.RaTitles = t, sys.eecore.RaTitleCount = nt;
        for (uint32_t i = 0; i < nt; i++, t += EEC_RA_TITLE)
            if (t[EEC_RA_TITLE - 2]) // no NUL before the points: a longer title, cut, and no points
                t[EEC_RA_TITLE - 1] = 0;
    }
    printf("NULD rac: %u achievements, %u conditions, %u titles at %p, unlocks at %p, state %u bytes to %p\n",
           (unsigned)h->n_ach, (unsigned)h->n_cond, (unsigned)nt, blob, save, (unsigned)rac_state_size(h), top);
    return top;
}

// NULD: the most that ra_place or rac_place takes from end on. What changes goes past the modules' checksum
static size_t ra_room(uint8_t *end)
{
    uint8_t *mark = (uint8_t *)sys.eecore.ModStorageStart + EEC_MOD_CHECKSUM_COUNT * 4096;
    size_t n = end < mark ? mark - end : 0;
    if (ra_file != NULL)
        n += ra_file_len + 4096;
    if (rac_file != NULL)
        n += rac_file_len + sizeof(struct ra_save) + rac_state_size((const rac_hdr *)rac_file) + 256;
    return ra_file != NULL || rac_file != NULL ? n : 0;
}

// ORBIT phase 16b: place the watch list at end, the mailbox and snapshot buffer past the module checksum, and write
// the mailbox address into the agent's "mbox=00000000" argument. Returns the new end of module storage.
static uint8_t *ra_place(const char *path, irxtab_t *tab, uint8_t *end)
{
    struct ra_watch_file *h = (struct ra_watch_file *)ra_file;
    uint32_t i, sum = 0, *list = (uint32_t *)(((uint32_t)end + 15) & ~15);
    uint8_t *mbox;
    int k, d;
    if (ra_file == NULL || ra_file_len < (int)sizeof(*h) || h->magic != RA_WATCH_MAGIC || h->count == 0 ||
        h->count > RA_WATCH_MAX || ra_file_len < (int)(sizeof(*h) + 4 * h->count) || h->bytes > 1472 - 256) { // raagent's buffer
        printf("ORBIT ra: %s is not a watch list: no telemetry\n", path);
        return end;
    }
    memcpy(list, ra_file + sizeof(*h), 4 * h->count);
    for (i = 0; i < h->count; i++) {
        uint32_t z = RA_WATCH_SIZE(list[i]);
        if (z != 1 && z != 2 && z != 4)
            break;
        sum += z;
    }
    if (i < h->count || sum != h->bytes) {
        printf("ORBIT ra: %s has bad entries: no telemetry\n", path);
        return end;
    }
    end  = (uint8_t *)(list + h->count);
    mbox = (uint8_t *)sys.eecore.ModStorageStart + EEC_MOD_CHECKSUM_COUNT * 4096;
    if (end > mbox)
        mbox = (uint8_t *)(((uint32_t)end + 63) & ~63);
    memset(mbox, 0, 64 + RA_SNAP_TOTAL_FOR(h->bytes));
    for (i = 0; i < (uint32_t)tab->count; i++) {
        char *a = (char *)tab->modules[i].args;
        for (k = 0; a != NULL && k + 7 <= (int)tab->modules[i].arg_len; k++) // each placeholder within the args
            if (k + 13 <= (int)tab->modules[i].arg_len && !memcmp(a + k, "mbox=00000000", 13))
                for (d = 0; d < 8; d++)
                    a[k + 5 + d] = "0123456789abcdef"[((uint32_t)mbox >> (28 - 4 * d)) & 15];
            else if (!memcmp(a + k, "nb=0000", 7)) // NULD: the agent sizes its buffers to the list's values
                for (d = 0; d < 4; d++)
                    a[k + 3 + d] = '0' + h->bytes / (d == 0 ? 1000 : d == 1 ? 100 : d == 2 ? 10 : 1) % 10;
    }
    sys.eecore.RaWatch = list;
    sys.eecore.RaCount = h->count;
    sys.eecore.RaBytes = h->bytes;
    sys.eecore.RaMbox  = mbox;
    // NULD phase 19: the launcher's tail of notice titles, {count, "RATL"} last, copied after the snapshot buffer
    uint8_t *t = mbox + 64 + RA_SNAP_TOTAL_FOR(h->bytes);
    uint32_t *tail = (uint32_t *)(ra_file + ra_file_len - 8), nt = 0;
    if (!(ra_file_len & 3) && tail[1] == EEC_RA_TITLES_MAGIC && tail[0] <= 128 &&
        ra_file_len >= (int)(sizeof(*h) + 4 * h->count + 8 + EEC_RA_TITLE * tail[0])) {
        nt = tail[0];
        memcpy(t, (uint8_t *)tail - EEC_RA_TITLE * nt, EEC_RA_TITLE * nt);
    }
    sys.eecore.RaTitles = t;
    sys.eecore.RaTitleCount = nt;
    printf("ORBIT ra: %u entries (%u bytes) at %p, mailbox %p, %u titles\n", (unsigned)h->count, (unsigned)h->bytes,
           list, mbox, (unsigned)nt);
    return t + EEC_RA_TITLE * nt;
}

static int parse_cmdline_args(int argc, char *argv[], int *out_iELFArgcStart)
{
    int i;

    *out_iELFArgcStart = argc;

    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "-bsd=", 5))
            sys.sBSD = &argv[i][5];
        else if (!strncmp(argv[i], "-bsdfs=", 7))
            sys.sBSDFS = &argv[i][7];
        else if (!strncmp(argv[i], "-dvd=", 5))
            sys.sDVDMode = &argv[i][5];
        else if (!strncmp(argv[i], "-ata0=", 6))
            sys.sATA0File = &argv[i][6];
        else if (!strncmp(argv[i], "-ata0id=", 8))
            sys.sATA0IDFile = &argv[i][8];
        else if (!strncmp(argv[i], "-ata1=", 6))
            sys.sATA1File = &argv[i][6];
        else if (!strncmp(argv[i], "-mc0=", 5))
            sys.sMC0File = &argv[i][5];
        else if (!strncmp(argv[i], "-mc1=", 5))
            sys.sMC1File = &argv[i][5];
        else if (!strncmp(argv[i], "-elf=", 5))
            sys.sELFFile = &argv[i][5];
        else if (!strncmp(argv[i], "-gc=", 4))
            sys.sGC = &argv[i][4];
        else if (!strncmp(argv[i], "-gsm=", 5))
            sys.sGSM = &argv[i][5];
        else if (!strncmp(argv[i], "-cfg=", 5))
            sys.sCFGFile = &argv[i][5];
        else if (!strncmp(argv[i], "-dev9=", 6))
            sys.sDEV9 = &argv[i][6];
        else if (!strncmp(argv[i], "-log=", 5))
            sys.sLog = &argv[i][5];
        else if (!strncmp(argv[i], "-cwd=", 5))
            continue; // already handled before config loading
        else if (!strncmp(argv[i], "-dbc", 4))
            sys.bDebug = 1;
        else if (!strncmp(argv[i], "-logo", 5))
            sys.bLogo = 1;
        else if (!strncmp(argv[i], "-igr=", 5)) // ORBIT IGR
            igr_exit = strtoul(&argv[i][5], NULL, 0);
        else if (!strncmp(argv[i], "-igroff=", 8))
            igr_off = strtoul(&argv[i][8], NULL, 0);
        else if (!strncmp(argv[i], "-igrexit=", 9))
            igr_path = &argv[i][9];
        else if (!strncmp(argv[i], "-rac=", 5)) // NULD route C prototype
            rac_path = &argv[i][5];
        else if (!strncmp(argv[i], "-racp=", 6))
            racp_path = &argv[i][6];
        else if (!strncmp(argv[i], "-ra=", 4)) // ORBIT phase 16b
            ra_path = &argv[i][4];
        else if (!strncmp(argv[i], "-igrlang=", 9)) // ORBIT phase 18
            igr_lang = !strcmp(&argv[i][9], "en") ? 1 : !strcmp(&argv[i][9], "pt") ? 2 : 0;
        else if (!strncmp(argv[i], "-igrmenu=", 9))
            igr_menu = strtoul(&argv[i][9], NULL, 0);
        else if (!strncmp(argv[i], "-qb", 3))
            sys.bQuickBoot = 1;
        else if (!strncmp(argv[i], "--b", 3)) {
            *out_iELFArgcStart = i + 1;
            break;
        } else {
            printf("ERROR: unknown argv[%d] = %s\n", i, argv[i]);
            print_usage();
            return -1;
        }
    }

    return 0;
}

/*
 * Parse the -gsm= flag string stored in sys.sGSM and populate
 * sys.eecore.GsmVideoMode and sys.eecore.GsmCompMode.
 * Returns 0 on success, -1 on parse error.
 */
static int parse_gsm_flags(void)
{
    char *p = sys.sGSM;

    if (p == NULL || p[0] == 0)
        return 0;

    // Parse video mode
    if (p[0] != ':') {
        if (!strncmp(p, "fp1", 3)) {
            printf("GSM: Force 240p/288p\n");
            sys.eecore.GsmVideoMode = EECORE_GSM_VMODE_FP1;
            p += 3;
        } else if (!strncmp(p, "fp2", 3)) {
            printf("GSM: Force 480p/576p\n");
            sys.eecore.GsmVideoMode = EECORE_GSM_VMODE_FP2;
            p += 3;
        } else if (!strncmp(p, "1080ix1", 7)) {
            printf("GSM: Force 1080i x1 (width x1, height x1)\n");
            sys.eecore.GsmVideoMode = EECORE_GSM_VMODE_1080I_X1;
            p += 7;
        } else if (!strncmp(p, "1080ix2", 7)) {
            printf("GSM: Force 1080i x2 (width x2, height x2)\n");
            sys.eecore.GsmVideoMode = EECORE_GSM_VMODE_1080I_X2;
            p += 7;
        } else if (!strncmp(p, "1080ix3", 7)) {
            printf("GSM: Force 1080i x3 (width x3, height x2)\n");
            sys.eecore.GsmVideoMode = EECORE_GSM_VMODE_1080I_X3;
            p += 7;
        }
    }

    if (p[0] == 0)
        return 0;

    // Parse compatibility mode (after ':')
    if (p[0] != ':') {
        printf("ERROR: gsm flag %s not supported\n", sys.sGSM);
        print_usage();
        return -1;
    }
    p++; // skip ':'

    if (!strncmp(p, "1", 1)) {
        printf("GSM: Compatibility Mode = 1\n");
        sys.eecore.GsmCompMode = EECORE_GSM_COMP_1;
    } else if (!strncmp(p, "2", 1)) {
        printf("GSM: Compatibility Mode = 2\n");
        sys.eecore.GsmCompMode = EECORE_GSM_COMP_2;
    } else if (!strncmp(p, "3", 1)) {
        printf("GSM: Compatibility Mode = 3\n");
        sys.eecore.GsmCompMode = EECORE_GSM_COMP_3;
    } else {
        printf("ERROR: gsm flag %s not supported\n", sys.sGSM);
        print_usage();
        return -1;
    }

    return 0;
}

/*
 * Open, validate, and register a DVD ISO file with the FHI layer.
 * Detects DVD-DL by checking for a second PVD at layer0_lba_size.
 * Returns 0 on success, -1 on error.
 */
static int setup_dvd_iso(const char *path, int64_t *out_iso_size,
                         uint32_t *out_layer1_lba_start)
{
    int fd;
    char buffer[6];
    uint32_t layer0_lba_size;
    int i;

    *out_iso_size        = 0;
    *out_layer1_lba_start = 0;

    printf("Loading %s...\n", path);
    for (i = 0; i < 1000; i++) {
        fd = open(path, O_RDONLY);
        if (fd >= 0)
            break;
        nopdelay();
    }
    if (fd < 0) {
        printf("Unable to open %s\n", path);
        return -1;
    }

    if (img_open(fd))
        printf("- ZSO\n");
    *out_iso_size = img_seek(fd, 0, SEEK_END);
    printf("- size = %dMiB\n", (int)(*out_iso_size / (1024 * 1024)));

    // Validate ISO header (PVD at sector 16)
    img_seek(fd, 16 * 2048, SEEK_SET);
    if (img_read(fd, buffer, sizeof(buffer)) != sizeof(buffer)) {
        printf("Unable to read ISO\n");
        return -1;
    }
    if ((buffer[0x00] != 1) || (strncmp(&buffer[0x01], "CD001", 5))) {
        printf("File is not a valid ISO\n");
        return -1;
    }

    // Get layer0 LBA size
    img_seek(fd, 16 * 2048 + 80, SEEK_SET);
    if (img_read(fd, &layer0_lba_size, sizeof(layer0_lba_size)) != sizeof(layer0_lba_size)) {
        printf("ISO invalid\n");
        return -1;
    }

    // Try to detect DVD-DL by looking for a second PVD at the layer1 boundary
    img_seek(fd, (uint64_t)layer0_lba_size * 2048, SEEK_SET);
    if (img_read(fd, buffer, sizeof(buffer)) == sizeof(buffer)) {
        if ((buffer[0x00] == 1) && (!strncmp(&buffer[0x01], "CD001", 5))) {
            *out_layer1_lba_start = layer0_lba_size - 16;
            printf("- DVD-DL detected\n");
        }
    }

    if (fhi_add_file_fd(FHI_FID_CDVD, fd, path) < 0)
        return -1;

    return 0;
}

/*
 * Allocate and populate the IRX module table in the EE module storage area.
 * Patches IOPRP.img and installs all EE-env modules.
 * Returns a pointer to the end of the written module data, or NULL on error.
 */
static uint8_t *build_irx_table(int dvd_active)
{
    irxtab_t  *irxtable;
    irxptr_t  *irxptr_tab;
    uint8_t   *irxptr;
    int        i, modcount;
    unsigned int ioprp_size;

    // Count modules: IOPRP + EE modules without sIOPRP + optional FAKEMOD
    modcount = 1; // IOPRP always present
    for (i = 0; i < drv.mod.count; i++) {
        struct SModule *pm = &drv.mod.mod[i];
        if ((pm->env & MOD_ENV_EE) && (pm->sIOPRP == NULL)) {
            printf("Module to load: %s\n", pm->sFileName);
            modcount++;
        }
    }
    if (drv.fake.count > 0)
        modcount++; // FAKEMOD

    printf("modstart %p\n", sys.eecore.ModStorageStart);
    irxtable   = (irxtab_t *)sys.eecore.ModStorageStart;
    irxptr_tab = (irxptr_t *)((unsigned char *)irxtable + sizeof(irxtab_t));
    irxptr     = (uint8_t *)((((unsigned int)irxptr_tab + sizeof(irxptr_t) * modcount) + 0xF) & ~0xF);

    irxtable->modules = irxptr_tab;
    irxtable->count   = 0;

    // Patch IOPRP.img with our custom modules (CDVDMAN, CDVDFSV, EESYNC)
    const struct romdir_entry *ioprp_dir = dvd_active ? ioprp_img_full.romdir : ioprp_img_dvd.romdir;
    ioprp_size = patch_IOPRP_image((struct romdir_entry *)irxptr, ioprp_dir, &drv.mod);
    if (skip_zero_word(irxptr, ioprp_size) != irxptr) {
        irxptr     = skip_zero_word(irxptr, ioprp_size);
        ioprp_size = patch_IOPRP_image((struct romdir_entry *)irxptr, ioprp_dir, &drv.mod);
    }
    irxptr_tab->size = ioprp_size;
    irxptr_tab->ptr  = irxptr;
    irxptr_tab++;
    irxptr += ioprp_size;
    irxtable->count++;

    // IMGDRV
    irxptr = module_install(modlist_get_by_func(&drv.mod, "IMGDRV"), irxptr, irxptr_tab++);
    irxtable->count++;

    // UDNL — entry always present, even if there is no custom UDNL module
    if (modlist_get_by_func(&drv.mod, "UDNL") != NULL)
        irxptr = module_install(modlist_get_by_func(&drv.mod, "UDNL"), irxptr, irxptr_tab);
    irxptr_tab++;
    irxtable->count++;

    // IOP modules in load order (IMGDRV=0 and UDNL=1 already installed above)
    for (int order = 0; order <= 40; order++) {
        for (i = 0; i < drv.mod.count; i++) {
            struct SModule *pm = &drv.mod.mod[i];
            if (!(pm->env & MOD_ENV_EE) || pm->sIOPRP != NULL)
                continue;
            if (pm->sFunc != NULL && (strcmp(pm->sFunc, "IMGDRV") == 0 || strcmp(pm->sFunc, "UDNL") == 0))
                continue;
            if (pm->iLoadOrder != order)
                continue;
            irxptr = module_install(pm, irxptr, irxptr_tab++);
            irxtable->count++;
        }
    }

    return irxptr;
}

/*
 * DEV9 (network adapter and internal HDD): the parts neutrino uses itself,
 * and whether the game may use the rest (-dev9=hide|share)
 */
static int dev9_use_ata, dev9_use_net, dev9_use_dvr;

static int dev9_used(void)
{
    return dev9_use_ata || dev9_use_net || dev9_use_dvr;
}

// The old driver variants, now options
static const struct {
    const char *name;
    const char *bsd;
    const char *dev9;
    const char *log;
} bsd_alias[] = {
    {"ata-net",   "ata",   "share", NULL},
    {"udpbd-hdd", "udpbd", "share", NULL},
    {"udpfs-hdd", "udpfs", "share", NULL},
    {"usb-debug", "usb",   NULL,    "udp"},
};

static void bsd_apply_alias(void)
{
    unsigned int i;

    for (i = 0; i < sizeof(bsd_alias) / sizeof(bsd_alias[0]); i++) {
        if (strcmp(sys.sBSD, bsd_alias[i].name) != 0)
            continue;
        printf("INFO: -bsd=%s is now -bsd=%s %s%s\n", bsd_alias[i].name, bsd_alias[i].bsd,
               bsd_alias[i].dev9 ? "-dev9=" : "-log=", bsd_alias[i].dev9 ? bsd_alias[i].dev9 : bsd_alias[i].log);
        sys.sBSD = (char *)bsd_alias[i].bsd;
        if (bsd_alias[i].dev9 != NULL && sys.sDEV9 == NULL)
            sys.sDEV9 = (char *)bsd_alias[i].dev9;
        if (bsd_alias[i].log != NULL && sys.sLog == NULL)
            sys.sLog = (char *)bsd_alias[i].log;
        return;
    }
}

static const char *dev9_mode(int ata_emu)
{
    if (dev9_use_dvr)
        return "share"; // the PSX DVR shares it with the console
    if (sys.sDEV9 != NULL)
        return sys.sDEV9;
    if (ata_emu)
        return "share"; // the game's HDD modules need DEV9 for the emulated HDD
    if (sys.sDEV9Game != NULL) {
        if (!strcmp(sys.sDEV9Game, "hide") || !strcmp(sys.sDEV9Game, "share"))
            return sys.sDEV9Game;
        printf("WARNING: per-game dev9 = \"%s\" not supported\n", sys.sDEV9Game);
    }
    return "hide";
}

// The game's DEV9: neutrino's DEV9 driver, and the game's modules for the
// parts neutrino uses faked
static int dev9_apply(const char *mode)
{
    int hide = !strcmp(mode, "hide");

    printf("DEV9: neutrino uses the %s, %s\n",
           dev9_use_dvr ? "DVR" : (dev9_use_ata && dev9_use_net) ? "HDD and network" : dev9_use_ata ? "HDD" : "network",
           hide ? "the game sees no DEV9" : "the game may use the rest");
    if (hide)
        return load_config_file("dev9-hide", NULL);
    if (load_config_file("dev9-share", NULL) < 0)
        return -1;
    if (dev9_use_ata && load_config_file("dev9-fake-ata", NULL) < 0)
        return -1;
    if (dev9_use_net && load_config_file("dev9-fake-net", NULL) < 0)
        return -1;
    return 0;
}

// dev9-load.toml's DEV9: done after the load environment, the game's DEV9
// config takes its place. The entry stays (other code may point into the
// list), without a name or environment.
static void dev9_load_drop(void)
{
    struct SModule *m = modlist_get_by_name(&drv.mod, "dev9_ns.irx");

    if (m == NULL || m->env != MOD_ENV_LE)
        return;
    free(m->pData);
    m->pData = NULL;
    m->iSize = 0;
    m->env   = 0;
    m->sFileName[0] = '\0';
}

// Modules added after the IOP reboot: read before it, or (QuickBoot) now
static int modules_late_ready(void)
{
    int i;

    config_preload_fill(&drv.mod);
    for (i = 0; i < drv.mod.count; i++) {
        struct SModule *pm = &drv.mod.mod[i];
        if (!(pm->env & MOD_ENV_EE) || pm->pData != NULL)
            continue;
        if (sys.bQuickBoot == 0 || module_load(pm) < 0) {
            printf("ERROR: module %s is not loaded\n", pm->sFileName);
            return -1;
        }
    }
    return 0;
}

/*
 * Main neutrino loader function
 */
/*
 * ExecPS2 from thread 1. The program keeps the number of the thread that calls
 * ExecPS2, and a launcher can have started neutrino in another one. After a
 * boot from disc a game's main thread is thread 1, and some games rely on it:
 * they wake their main thread by that number (Vampire: Darkstalkers Collection).
 */
static struct {
    void *entry;
    int argc;
    char **argv;
} exec_args;

static void exec_thread(void *arg)
{
    (void)arg;
    ExecPS2(exec_args.entry, NULL, exec_args.argc, exec_args.argv);
}

static void exec_as_thread_1(void *entry, int argc, char **argv)
{
    static uint8_t stack[2048] __attribute__((aligned(16)));
    extern uint8_t _gp[];
    ee_thread_t thread = {0};
    int id;

    exec_args.entry = entry;
    exec_args.argc  = argc;
    exec_args.argv  = argv;

    if (GetThreadId() != 1) {
        thread.func             = &exec_thread;
        thread.stack            = stack;
        thread.stack_size       = sizeof(stack);
        thread.gp_reg           = _gp;
        thread.initial_priority = 1;
        // The kernel chooses the number: create threads until it is 1. Only
        // that one starts, and ExecPS2 deletes the others.
        do {
            id = CreateThread(&thread);
        } while (id > 1);
        if (id == 1 && StartThread(id, NULL) == id)
            SleepThread();
        printf("WARNING: thread 1 is not available, the game runs in thread %d\n", GetThreadId());
    }

    exec_thread(NULL);
}

int main(int argc, char *argv[])
{
    int i, j;
    char sGameID[12];
    int fd_system_cnf;
    char system_cnf_data[128] = {0};
    char romver[16];
    int64_t iso_size = 0;
    uint32_t layer1_lba_start = 0;
    int iELFArgcStart;
    int dev9_late = 0;

    printf("--------------------------------\n");
    printf("- Neutrino PS2 Device Emulator\n");
    printf("- Version: %s\n", GIT_TAG);
    printf("- By Maximus32\n");
    printf("--------------------------------\n");

    /*
     * Read ROMVER early for region/version checks
     */
    {
        int fd_ROMVER;
        if ((fd_ROMVER = open("rom0:ROMVER", O_RDONLY)) < 0) {
            printf("ERROR: failed to open rom0:ROMVER\n");
            return -1;
        }
        int bytes_read = read(fd_ROMVER, romver, sizeof(romver));
        close(fd_ROMVER);
        if (bytes_read < 15) {
            printf("ERROR: failed to read rom0:ROMVER\n");
            return -1;
        }
    }
    // ROMVER format: VVVVTCYYYYMMDD\n
    // [0..3]=version, [4]=region, [5]=console type, [6..13]=date YYYYMMDD
    {
        const char *region = "Unknown";
        switch (romver[4]) {
            case 'J': region = "Japan";    break;
            case 'A': region = "America";  break;
            case 'E': region = "Europe";   break;
            case 'C': region = "China";    break;
            case 'H': region = "Asia";     break;
        }
        printf("ROMVER: %.14s (v%.2s.%.2s, %s, %.4s-%.2s-%.2s, type %c)\n",
               romver,
               romver + 0, romver + 2,           // version VV.VV
               region,
               romver + 6, romver + 10, romver + 12,  // date YYYY-MM-DD
               romver[5]);                        // console type
    }

    /*
     * Initialize structures before filling them from config files
     */
    memset(&sys, 0, sizeof(struct SSystemSettings));
    memset(&drv, 0, sizeof(struct SDriver));

    /*
     * Change working directory
     */
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "-cwd=", 5)) {
            if (chdir(&argv[i][5]) != 0) {
                printf("ERROR: failed to change working directory to %s\n", &argv[i][5]);
                return -1;
            }
        }
    }

    /*
     * Detect folder layout: if config/system.toml does not exist, fall back
     * to a flat folder structure compatible with SAS (Save Application System).
     */
    {
        int fd = open("config/system.toml", O_RDONLY);
        if (fd < 0) {
            config_set_config_prefix("");
            modlist_set_modules_prefix("");
            printf("INFO: config/system.toml not found, using flat folder layout (SAS mode)\n");
        } else {
            close(fd);
        }
    }

    /*
     * Load system settings
     */
    if (load_config_file("system", NULL) < 0) {
        printf("ERROR: failed to load system settings\n");
        return -1;
    }

    /*
     * Debugging / testing
     * Becouse PSX2 does not support command line arguments, create a file
     * `config/pcsx2.toml` and put all arguments there. See `config/system.toml`
     * for a list of supported arguments.
     */
    //sys.sCFGFile = "pcsx2";

    /*
     * Parse command-line arguments
     */
    if (parse_cmdline_args(argc, argv, &iELFArgcStart) < 0)
        return -1;

    /*
     * Load default compat settings
     */
    toml_result_t toml_compat = load_config_file_toml("compat", NULL);
    if (!toml_compat.ok) {
        printf("ERROR: failed to load compat file\n");
        return -1;
    }
    if (load_config(toml_compat.toptab) < 0) {
        printf("ERROR: failed to load compat settings\n");
        return -1;
    }
    // Do not free the table, we need it later!

    /*
     * Load user settings
     */
    if (sys.sCFGFile != NULL) {
        if (load_config_file(sys.sCFGFile, NULL) < 0) {
            printf("ERROR: failed to load %s\n", sys.sCFGFile);
            return -1;
        }
    }

    // Check for "file" mode of dvd emulation
    const char *sDVDFile = NULL;
    if (strstr(sys.sDVDMode, ":")) {
        sDVDFile = sys.sDVDMode;
        sys.sDVDMode = "file";
    }

    // Check for "file" mode of ata/mc emulation
    const char *sATAMode = (sys.sATA0File != NULL || sys.sATA1File != NULL) ? "file" : "no";
    const char *sMCMode  = (sys.sMC0File  != NULL || sys.sMC1File  != NULL) ? "file" : "no";

    // Auto-detect BSD driver from path prefix when not explicitly set
    if (!strcmp(sys.sBSD, "no")) {
        const char *detected = NULL;
        if (detected == NULL) detected = bsd_from_path(sDVDFile);
        if (detected == NULL) detected = bsd_from_path(sys.sATA0File);
        if (detected == NULL) detected = bsd_from_path(sys.sATA1File);
        if (detected == NULL) detected = bsd_from_path(sys.sMC0File);
        if (detected == NULL) detected = bsd_from_path(sys.sMC1File);
        if (detected != NULL) {
            sys.sBSD = (char *)detected;
            printf("INFO: auto-detected -bsd=%s from path\n", sys.sBSD);
        }
    }

    // Process command-line game compatibility modes
    if (sys.sGC != NULL) {
        char *c;
        for (c = sys.sGC; *c != 0; c++) {
            switch (*c) {
                case '0': case '1': case '2': case '3': case '4':
                case '5': case '6': case '7': case '8': case '9':
                {
                    const char mode[] = {'M', 'O', 'D', 'E', *c, '\0'};
                    toml_datum_t t_mode = toml_get(toml_compat.toptab, mode);
                    if (t_mode.type != TOML_TABLE) {
                        printf("ERROR: %s not found in compat.toml\n", mode);
                        return -1;
                    }
                    if (load_config(t_mode) < 0) {
                        printf("ERROR: failed to load %s\n", mode);
                        return -1;
                    }
                    break;
                }
                default:
                    printf("ERROR: compat flag %c not supported\n", *c);
                    print_usage();
                    return -1;
            }
        }
    }

    // Process ELF file and game compatibility early (while still in LE) so we can load patch files
    if (strcmp(sys.sELFFile, "auto") != 0) {
        // Not "auto", so the ELF filename should have been provided
        if ((strlen(sys.sELFFile) > 18) && (sys.sELFFile[12] == '_') && (sys.sELFFile[16] == '.')) {
            // Extract GameID from ELF path
            memcpy(sGameID, &sys.sELFFile[8], 11);
            sGameID[11] = '\0';

            toml_datum_t tbl_gc = toml_get(toml_compat.toptab, sGameID);
            if (tbl_gc.type == TOML_TABLE) {
                if (load_config(tbl_gc) < 0) {
                    printf("ERROR: failed to load %s compat\n", sGameID);
                    return -1;
                }
            }
        }
        // Now free the entire compat.toml table, we no longer need it
        toml_free(toml_compat);
    }

    /*
     * Background debug colors
     */
    if (sys.bDebug)
        sys.eecore.flags |= EECORE_FLAG_DBC;

    /*
     * GSM: process user flags
     */
    if (parse_gsm_flags() < 0)
        return -1;

    /*
     * GSM: check for 576p capability
     */
    if (sys.eecore.GsmVideoMode == EECORE_GSM_VMODE_FP2) {
        char romverNum[5];
        strncpy(romverNum, romver, 4);
        romverNum[4] = '\0';
        if (strtoul(romverNum, NULL, 10) < 210) {
            printf("INFO: manually fixing GSM 576p mode on incompatible ps2 model\n");
            sys.eecore.flags |= EECORE_FLAG_GSM_NO_576P;
        }
    }

    /*
     * Load backing store driver settings
     */
    bsd_apply_alias();
    if (sys.sLog != NULL && !strcmp(sys.sLog, "no"))
        sys.sLog = NULL;
    if (sys.sLog != NULL && strcmp(sys.sLog, "udp") != 0) {
        printf("ERROR: -log=%s not supported\n", sys.sLog);
        return -1;
    }
    if (sys.sDEV9 != NULL && strcmp(sys.sDEV9, "hide") != 0 && strcmp(sys.sDEV9, "share") != 0) {
        printf("ERROR: -dev9=%s not supported\n", sys.sDEV9);
        return -1;
    }

    toml_result_t toml_bsd = {0};
    if (strcmp(sys.sBSD, "no") != 0) {
        toml_bsd = load_config_file_toml("bsd", sys.sBSD);
        if (!toml_bsd.ok) {
            printf("ERROR: driver %s failed\n", sys.sBSD);
            return -1;
        }
        // The DEV9 parts it uses
        toml_datum_t use = toml_get(toml_bsd.toptab, "dev9_use");
        if (use.type == TOML_STRING) {
            if (!strcmp(use.u.s, "ata"))
                dev9_use_ata = 1;
            else if (!strcmp(use.u.s, "net"))
                dev9_use_net = 1;
            else if (!strcmp(use.u.s, "dvr"))
                dev9_use_dvr = 1;
            else
                printf("WARNING: dev9_use = \"%s\" not supported\n", use.u.s);
        }
    }
    int log_modules = (sys.sLog != NULL && !dev9_use_net); // a network driver has them already
    if (sys.sLog != NULL)
        dev9_use_net = 1;

    if (strcmp(sATAMode, "no") != 0 && dev9_use_ata) {
        printf("ERROR: HDD emulation (-ata0/-ata1) is not possible with -bsd=ata:\n");
        printf("       the internal HDD is in use by neutrino\n");
        return -1;
    }
    if (strcmp(sATAMode, "no") != 0 && dev9_used() && sys.sDEV9 != NULL && !strcmp(sys.sDEV9, "hide")) {
        printf("ERROR: -dev9=hide: the game would not find the emulated HDD (-ata0/-ata1)\n");
        return -1;
    }

    /*
     * DEV9 first: neutrino's drivers need it. Which DEV9 the game sees depends
     * on the game: without a game ID yet (-elf=auto), the choice is made after
     * the IOP reboot, from the configs read now
     */
    if (dev9_used()) {
        if (strcmp(sys.sELFFile, "auto") != 0) {
            if (dev9_apply(dev9_mode(strcmp(sATAMode, "no") != 0)) < 0)
                return -1;
        } else {
            if (load_config_file("dev9-load", NULL) < 0)
                return -1;
            if (sys.bQuickBoot == 0) {
                config_preload_file("dev9-hide");
                config_preload_file("dev9-share");
                config_preload_file("dev9-fake-ata");
                config_preload_file("dev9-fake-net");
            }
            dev9_late = 1;
        }
    }

    if (!strcmp(sys.sBSD, "no")) {
        // Load nothing
    } else {
        int rv = load_config(toml_bsd.toptab);
        toml_free(toml_bsd);
        if (rv < 0) {
            printf("ERROR: driver %s failed\n", sys.sBSD);
            return -1;
        }

        // mmce, udpfs, smb, nfs and dvr devices don't have a filesystem layer
        if ((!strcmp(sys.sBSD, "mmce")) || (!strcmp(sys.sBSD, "udpfs")) || (!strcmp(sys.sBSD, "smb")) ||
            (!strcmp(sys.sBSD, "nfs")) || (!strcmp(sys.sBSD, "dvr")))
            sys.sBSDFS = "no";

        if (!strcmp(sys.sBSDFS, "no")) {
            // Load nothing
        } else if (load_config_file("bsdfs", sys.sBSDFS) < 0) {
            printf("ERROR: driver %s failed\n", sys.sBSDFS);
            return -1;
        }
    }

    if (log_modules && load_config_file("log", sys.sLog) < 0) {
        printf("ERROR: log %s failed\n", sys.sLog);
        return -1;
    }

    /*
     * Load CD/DVD emulation driver settings
     */
    if (!strcmp(sys.sDVDMode, "no")) {
        // Load nothing
    } else if (load_config_file("emu-dvd", sys.sDVDMode) < 0) {
        printf("ERROR: dvd driver %s failed\n", sys.sDVDMode);
        return -1;
    }

    /*
     * Load ATA emulation driver settings
     */
    if (!strcmp(sATAMode, "no")) {
        // Load nothing
    } else if (load_config_file("emu-ata", sATAMode) < 0) {
        printf("ERROR: ata driver %s failed\n", sATAMode);
        return -1;
    }

    /*
     * Load MC emulation driver settings
     */
    if (!strcmp(sMCMode, "no")) {
        // Load nothing
    } else if (load_config_file("emu-mc", sMCMode) < 0) {
        printf("ERROR: mc driver %s failed\n", sMCMode);
        return -1;
    }

    /*
     * Load all needed files before rebooting the IOP
     */
    // The game ID is read from the disc after the reboot: read the per-game
    // configs and their modules now, for any game
    if (strcmp(sys.sELFFile, "auto") == 0 && sys.bQuickBoot == 0)
        config_preload_compat(toml_compat.toptab);

    if (ra_path != NULL) // ORBIT phase 17: before the IOP reboot, while mass0: is still mounted
        ra_read(ra_path);
    if (rac_path != NULL) // NULD route C prototype, as the watch list
        rac_read(rac_path);
    if (racp_path != NULL)
        racp_module();
    mod_ee_core.sFileName = sys.eecore_elf;
    if (module_load(&mod_ee_core) < 0) {
        printf("ERROR: failed to load ee_core\n");
        return -1;
    }
    if (module_load(&mod_spu2init) < 0)
        printf("WARNING: the SPU2 keeps the launcher's settings\n");
    if (modlist_load(&drv.mod, (sys.bQuickBoot == 0) ? (MOD_ENV_LE | MOD_ENV_EE) : MOD_ENV_EE) < 0) {
        printf("ERROR: failed to load drv.mod\n");
        return -1;
    }

    /*
     * **********************************************************************
     * Changing from Boot Environment (BE) to Load Environment (LE)
     * After this point, modules and configs can no longer be accessed
     * But the BSD's will become accessible
     *
     * Except when using QuickBoot, then BE and LE are the same and all can
     * be accessed.
     * **********************************************************************
     */

    if (sys.bQuickBoot == 0) {
        /*
         * Reboot IOP into Load Environment (LE)
         */
        if (!strcmp(sys.sBSD, "dvr"))
            printf("Switch to PSX mode and reboot IOP into Load Environment (LE)\n");
        else
            printf("Reboot IOP into Load Environment (LE)\n");
        SifExitIopHeap();
        SifLoadFileExit();
        SifExitRpc();
        SifInitRpc(0);
        if (!strcmp(sys.sBSD, "dvr")) {
            // A PSX DVR: an IOP reboot with the OSD's configuration, then
            // S-command 0x29 (the switch to PSX mode, as #228 does it)
            uint8_t in[4] = {0};
            uint8_t out[16];
            while (!SifIopReset("rom0:UDNL rom0:OSDCNF", 0)) {};
            while (!SifIopSync()) {};
            SifInitRpc(0);
            sceCdInit(SCECdINoD);
            sceCdApplySCmd(0x29, in, sizeof(in), out);
            sceCdInit(SCECdEXIT);
        }
        while(!SifIopReset("", 0)){};
        while(!SifIopSync()) {};
        SifInitRpc(0);
        SifInitIopHeap();
        SifLoadFileInit();
        sbv_patch_enable_lmb();

        /*
         * Start load environment modules
         */
        for (i = 0; i < drv.mod.count; i++) {
            struct SModule *pm = &drv.mod.mod[i];
            if (pm->env & MOD_ENV_LE) {
                if (module_start(pm) < 0)
                    return -1;
            }
        }
        if (modlist_get_by_name(&drv.mod, "fileXio.irx") != NULL)
            fileXioInit();
    }

    // An IOP reboot does not reset the SPU2, so it still has the launcher's
    // settings: set it as a boot from disc leaves it. Only once: an IOP reboot by
    // the game keeps the game's settings. The module does not stay resident.
    if (mod_spu2init.pData != NULL) {
        int rv = 0;
        if (sys.bQuickBoot == 1)
            sbv_patch_enable_lmb();
        int id = SifExecModuleBuffer(mod_spu2init.pData, mod_spu2init.iSize, 0, NULL, &rv);
        if (id < 0)
            printf("WARNING: could not start %s (%d)\n", mod_spu2init.sFileName, id);
    }

    // Load EE_CORE settings
    struct ee_core_data *set_ee_core = module_get_settings(&mod_ee_core);

    // Detect active FHI backing store and zero its settings struct
    int fhi_active = (fhi_config_init(&drv.mod) == 0);

    // Load module settings for cdvd emulator
    struct cdvdman_settings_common *set_cdvdman = module_get_settings(modlist_get_by_name(&drv.mod, "cdvdman_emu.irx"));
    if (set_cdvdman != NULL)
        memset((void *)set_cdvdman, 0, sizeof(struct cdvdman_settings_common));

    // Load module settings for module faker
    struct fakemod_data *set_fakemod = module_get_settings(modlist_get_by_name(&drv.mod, "fakemod.irx"));
    if (set_fakemod != NULL)
        memset((void *)set_fakemod, 0, sizeof(struct fakemod_data));

    // QuickBoot requires certain IOP modules to be loaded before starting Neutrino
    if (sys.bQuickBoot == 1) {
        if (fhi_active) {
            if (fileXioInit() < 0) {
                printf("ERROR: failed to initialize fileXio\n");
                return -1;
            }
        }
    }

    /*
     * Enable DVD emulation
     */
    if (sDVDFile != NULL) {
        if (!fhi_active) {
            printf("ERROR: DVD emulator needs FHI backing store!\n");
            return -1;
        }
        if (set_cdvdman == NULL) {
            printf("ERROR: DVD emulator not found!\n");
            return -1;
        }

        if (setup_dvd_iso(sDVDFile, &iso_size, &layer1_lba_start) < 0)
            return -1;

        // Which CDVDMAN version cdvdman_emu stands in for: the one of the
        // game's IOPRP image at each IOP reboot, else the console's own
        sys.eecore.cdvd_ver_rom = rom0_cdvdman_version();
        printf("- rom0 CDVDMAN 0x%x\n", sys.eecore.cdvd_ver_rom);
        sys.eecore.ioprp_count = iso_scan_ioprp(sDVDFile, sys.eecore.ioprp, EEC_IOPRP_MAX);
    }

    /*
     * Figure out the ELF file to start automatically from the SYSTEM.CNF
     */
    if (strcmp(sys.sELFFile, "auto") == 0) {
        if (sDVDFile != NULL) {
            // Read SYSTEM.CNF from ISO file
            fd_system_cnf = read_system_cnf(sDVDFile, system_cnf_data, 128);
            if (fd_system_cnf < 0) {
                printf("ERROR: Unable to read SYSTEM.CNF from ISO\n");
                return -1;
            }
        } else {
            // Read SYSTEM.CNF from CD/DVD
            fd_system_cnf = open("cdrom:\\SYSTEM.CNF;1", O_RDONLY);
            if (fd_system_cnf < 0) {
                printf("ERROR: Unable to open SYSTEM.CNF from disk\n");
                return -1;
            }

            read(fd_system_cnf, system_cnf_data, 128);
            close(fd_system_cnf);
        }

        // Locate and set ELF file name
        sys.sELFFile = strstr(system_cnf_data, "cdrom0:");
        char *fname_end = strstr(system_cnf_data, ";");
        if (sys.sELFFile == NULL || fname_end == NULL) {
            printf("ERROR: file name not found in SYSTEM.CNF\n");
            return -1;
        }
        fname_end[1] = '1';
        fname_end[2] = '\0';

        if ((strlen(sys.sELFFile) > 18) && (sys.sELFFile[12] == '_') && (sys.sELFFile[16] == '.')) {
            memcpy(sGameID, &sys.sELFFile[8], 11);
            sGameID[11] = '\0';
        } else
            sGameID[0] = '\0';

        toml_datum_t tbl_gc = toml_get(toml_compat.toptab, sGameID);
        if (tbl_gc.type == TOML_TABLE) {
            if (load_config(tbl_gc) < 0) {
                printf("ERROR: failed to load per-game config for %s\n", sGameID);
                if (sys.bQuickBoot == 0) {
                    printf("       To enable full per-game config support, re-run with:\n");
                    printf("         -elf='%s'\n", sys.sELFFile);
                }
                return -1;
            }

            // Its modules: preloaded, or (QuickBoot) still readable
            config_preload_fill(&drv.mod);
            for (i = 0; i < drv.mod.count; i++) {
                struct SModule *pm = &drv.mod.mod[i];
                if (!(pm->env & MOD_ENV_EE) || pm->pData != NULL)
                    continue;
                if (sys.bQuickBoot == 0 || module_load(pm) < 0) {
                    printf("ERROR: module %s of the per-game config for %s is not loaded\n", pm->sFileName, sGameID);
                    if (sys.bQuickBoot == 0) {
                        printf("       To enable full per-game config support, re-run with:\n");
                        printf("         -elf='%s'\n", sys.sELFFile);
                    }
                    return -1;
                }
            }
        }

        // The game's DEV9, now that the game is known
        if (dev9_late) {
            dev9_load_drop();
            if (dev9_apply(dev9_mode(strcmp(sATAMode, "no") != 0)) < 0)
                return -1;
            if (modules_late_ready() < 0)
                return -1;
        }

        // Now free the entire compat.toml table, we no longer need it
        toml_free(toml_compat);
    }

    /*
     * Set CDVDMAN settings
     */
    if (sDVDFile != NULL) {
        enum SCECdvdMediaType eMediaType = SCECdNODISC;
        if (sys.cdvdman.media_type != NULL) {
            if (!strncmp(sys.cdvdman.media_type, "cdda", 4)) {
                eMediaType = SCECdPS2CDDA;
            } else if (!strncmp(sys.cdvdman.media_type, "cd", 2)) {
                eMediaType = SCECdPS2CD;
            } else if (!strncmp(sys.cdvdman.media_type, "dvdv", 4)) {
                eMediaType = SCECdDVDV;
            } else if (!strncmp(sys.cdvdman.media_type, "dvd", 3)) {
                eMediaType = SCECdPS2DVD;
            }
        }
        if (eMediaType == SCECdNODISC)
            eMediaType = iso_size <= (333000 * 2048) ? SCECdPS2CD : SCECdPS2DVD;

        set_cdvdman->media        = eMediaType;
        set_cdvdman->layer1_start = layer1_lba_start;
        set_cdvdman->flags        = sys.cdvdman.flags;
        set_cdvdman->fs_sectors   = sys.cdvdman.fs_sectors;
    } else {
        if (sys.cdvdman.flags != 0)
            printf("WARNING: compatibility cannot be changed without emulating the DVD\n");
        if (sys.cdvdman.media_type != SCECdNODISC)
            printf("WARNING: media type cannot be changed without emulating the DVD\n");
        if (sys.cdvdman.ilink_id_int != 0)
            printf("WARNING: ilink_id cannot be changed without emulating the DVD\n");
        if (sys.cdvdman.disk_id_int != 0)
            printf("WARNING: disk_id cannot be changed without emulating the DVD\n");
    }

    /*
     * Set deckard compatibility
     */
    ResetDeckardXParams();
    ApplyDeckardXParam(sGameID);

    /*
     * Enable ATA0 emulation
     */
    if (sys.sATA0File != NULL) {
        if (fhi_add_file(FHI_FID_ATA0, sys.sATA0File, O_RDWR) < 0)
            return -1;
        if (sys.sATA0IDFile != NULL) {
            if (fhi_add_file(FHI_FID_ATA0ID, sys.sATA0IDFile, O_RDONLY) < 0)
                return -1;
        }
    }

    /*
     * Enable ATA1 emulation
     */
    if (sys.sATA1File != NULL) {
        if (fhi_add_file(FHI_FID_ATA1, sys.sATA1File, O_RDWR) < 0)
            return -1;
    }

    /*
     * Enable MC0 emulation
     */
    if (sys.sMC0File != NULL) {
        if (fhi_add_file(FHI_FID_MC0, sys.sMC0File, O_RDWR) < 0)
            return -1;
    }

    /*
     * Enable MC1 emulation
     */
    if (sys.sMC1File != NULL) {
        if (fhi_add_file(FHI_FID_MC1, sys.sMC1File, O_RDWR) < 0)
            return -1;
    }

    if (racp_path != NULL) // NULD: the unlocks' file, last: the game's files have the fragment table first
        racp_open(fhi_active ? sDVDFile : NULL);

    /*
     * Region of the console and of the game: for the video mode at the game's start and for the PS2 logo.
     * Must be done before copying settings so flags are included in *set_ee_core.
     */
    int consoleKnown = (romver[4] == 'E' || romver[4] == 'J' || romver[4] == 'A' ||
                        romver[4] == 'C' || romver[4] == 'H');
    int consolePAL   = (romver[4] == 'E');

    // Determine game region from VMODE in already-loaded SYSTEM.CNF
    int gameKnown = 0, gamePAL = 0;
    char *vmode = strstr(system_cnf_data, "VMODE");
    if (vmode) {
        gamePAL   = (strstr(vmode, "PAL") != NULL);
        gameKnown = 1;
    }
    // Fall back to GameID prefix
    if (!gameKnown && sGameID[0]) {
        if (!strncmp(sGameID, "SLES", 4) || // Sony Licensed Europe
            !strncmp(sGameID, "SCES", 4) || // Sony CE Europe
            !strncmp(sGameID, "SLED", 4) || // Sony Licensed Europe Demo
            !strncmp(sGameID, "SCED", 4)) { // Sony CE Europe Demo
            gamePAL = 1; gameKnown = 1;
        } else if (!strncmp(sGameID, "SLUS", 4) || // Sony Licensed US
                   !strncmp(sGameID, "SCUS", 4) || // Sony CE US
                   !strncmp(sGameID, "SLPS", 4) || // Sony Licensed PS Japan
                   !strncmp(sGameID, "SLPM", 4) || // Sony Licensed PS Media Japan
                   !strncmp(sGameID, "SCPS", 4) || // Sony CE PS Japan
                   !strncmp(sGameID, "SCAJ", 4) || // Sony CE Asia Japan
                   !strncmp(sGameID, "SLAJ", 4) || // Sony Licensed Asia Japan
                   !strncmp(sGameID, "SLKA", 4) || // Sony Licensed Korea
                   !strncmp(sGameID, "PAPX", 4) || // Promotional Asia/Japan (promo, demos)
                   !strncmp(sGameID, "SRPM", 4)) { // Special Retail Promo (limited/special editions)
            gamePAL = 0; gameKnown = 1;
        }
    }

    printf("Region: console=%s game=%s\n",
           consoleKnown ? (consolePAL ? "PAL" : "NTSC") : "unknown",
           gameKnown    ? (gamePAL    ? "PAL" : "NTSC") : "unknown");

    /*
     * Video mode at the game's start: a console's browser leaves the mode of its region set, and some
     * games measure the vsync before they set their own mode (Spyro: Enter the Dragonfly calibrates its
     * clock against it). Start a game of the other region in its own region's mode, as its console would.
     */
    if (consoleKnown && gameKnown && consolePAL != gamePAL) {
        sys.eecore.flags |= gamePAL ? EECORE_FLAG_VMODE_PAL : EECORE_FLAG_VMODE_NTSC;
        printf("Video mode at start: %s\n", gamePAL ? "PAL" : "NTSC");
    }

    /*
     * PS2 Logo: whether a patch is needed.
     */
    if (sys.bLogo) {
        // Enable logo if regions match (no patch needed),
        // or if both are known and differ (patch handles mismatch).
        // Skip logo if region cannot be determined to avoid showing the wrong one.
        if (consolePAL == gamePAL || (consoleKnown && gameKnown)) {
            int patch = (consolePAL != gamePAL);
            if (patch)
                sys.eecore.flags |= EECORE_FLAG_LOGO_PATCH;
            if (gamePAL)
                sys.eecore.flags |= EECORE_FLAG_LOGO_PAL;
            printf("Logo: enabled, %s, patch=%d\n", gamePAL ? "PAL" : "NTSC", patch);
        } else {
            printf("Logo: skipped (region unknown)\n");
            sys.bLogo = 0;
        }
    }

    /*
     * Fill fake module table
     */
    if (drv.fake.count > 0) {
        size_t stringbase = 0;

        if (set_fakemod == NULL) {
            printf("ERROR: fakemod not found!\n");
            return -1;
        }

        printf("Faking modules:\n");
        for (i = 0; i < drv.fake.count; i++) {
            size_t len;

            printf("- %s, %s\n", drv.fake.fake[i].fname, drv.fake.fake[i].name);

            // Copy file name into fakemod data
            len = strlen(drv.fake.fake[i].fname) + 1;
            if ((stringbase + len) > MODULE_SETTINGS_MAX_DATA_SIZE) {
                printf("Too much fake string data\n");
                return -1;
            }
            strcpy((char *)&set_fakemod->data[stringbase], drv.fake.fake[i].fname);
            set_fakemod->fake[i].fname = (char *)(stringbase + 0x80000000);
            stringbase += len;

            // Copy module name into fakemod data
            len = strlen(drv.fake.fake[i].name) + 1;
            if ((stringbase + len) > MODULE_SETTINGS_MAX_DATA_SIZE) {
                printf("Too much fake string data\n");
                return -1;
            }
            strcpy((char *)&set_fakemod->data[stringbase], drv.fake.fake[i].name);
            set_fakemod->fake[i].name = (char *)(stringbase + 0x80000000);
            stringbase += len;

            set_fakemod->fake[i].id          = 0xdead0 + i;
            set_fakemod->fake[i].prop        = drv.fake.fake[i].prop;
            set_fakemod->fake[i].version     = drv.fake.fake[i].version;
            set_fakemod->fake[i].returnLoad  = drv.fake.fake[i].returnLoad;
            set_fakemod->fake[i].returnStart = drv.fake.fake[i].returnStart;
        }
    }

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
#ifndef __clang__
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#endif
    // Clear the entire "free" memory range
    memset((void *)0x00082000, 0, 0x00100000 - 0x00082000);
#pragma GCC diagnostic pop

    /*
     * Build the IRX module table in EE memory
     */
    if (ra_path != NULL) // ORBIT phase 16b: room for the mailbox address in the agent's arguments
        for (i = 0; i < drv.mod.count; i++)
            if (drv.mod.mod[i].args != NULL &&
                (!strcmp(drv.mod.mod[i].sFileName, "raagent.irx") || !strncmp(drv.mod.mod[i].sFileName, "ranet", 5)) &&
                drv.mod.mod[i].arg_len + 14 + 8 <= 256) {
                strcpy(drv.mod.mod[i].args + drv.mod.mod[i].arg_len, "mbox=00000000");
                drv.mod.mod[i].arg_len += 14;
                strcpy(drv.mod.mod[i].args + drv.mod.mod[i].arg_len, "nb=0000"); // NULD: ra_place fills both
                drv.mod.mod[i].arg_len += 8;
            }
    uint8_t *irxptr_end = build_irx_table(sDVDFile != NULL);
    if (irxptr_end == NULL)
        return -1;

    // Where cdvdman_emu's version setting is in the IOPRP image: ee_core sets
    // it at each IOP reboot
    sys.eecore.cdvd_ver_offset = 0;
    if (sDVDFile != NULL && set_cdvdman != NULL) {
        struct SModule *mod = modlist_get_by_name(&drv.mod, "cdvdman_emu.irx");
        const irxtab_t *tab = (const irxtab_t *)sys.eecore.ModStorageStart;
        const struct romdir_entry *img = (const struct romdir_entry *)tab->modules[0].ptr;
        uint32_t file = romdir_file_offset(img, "CDVDMAN");

        if (mod != NULL && file != 0 && modlist_get_by_udnlname(&drv.mod, "CDVDMAN") == mod)
            sys.eecore.cdvd_ver_offset = file + ((uint8_t *)&set_cdvdman->cdvd_ver - (uint8_t *)mod->pData);
    }

    //
    // Set EE_CORE settings before loading into place
    //
    irxtab_t *irxtable = (irxtab_t *)sys.eecore.ModStorageStart;
    strncpy(sys.eecore.GameID, sGameID, 12);
    sys.eecore.CheatList = NULL;

    // Append cheat data after IRX table and point CheatList to it
    if (sys.cheats != NULL && sys.cheats_count > 0) {
        irxptr_end = skip_zero_word(irxptr_end, (sys.cheats_count + 2) * sizeof(uint32_t));
        uint32_t *cheatptr = (uint32_t *)irxptr_end;
        memcpy(cheatptr, sys.cheats, sys.cheats_count * sizeof(uint32_t));
        cheatptr[sys.cheats_count]     = 0;
        cheatptr[sys.cheats_count + 1] = 0;
        sys.eecore.CheatList = (int *)irxptr_end;
        irxptr_end = (uint8_t *)(cheatptr + sys.cheats_count + 2);
    }

    irxptr_end = skip_zero_word(irxptr_end, ra_room(irxptr_end));
    if (ra_path != NULL) // ORBIT phase 16b
        irxptr_end = ra_place(ra_path, irxtable, irxptr_end);
    if (rac_path != NULL) // NULD route C prototype
        irxptr_end = rac_place(irxtable, irxptr_end);
    // Where the kernel's memory clear starts at each LoadExecPS2. Whole quadwords: its sq drops the low address bits
    // and would zero the end of the last block. ee_core looks for this same value to undo the patch (kernel_unpatch)
    irxptr_end = (uint8_t *)(((uint32_t)irxptr_end + 15) & ~15);
    sys.eecore.ModStorageEnd = irxptr_end;
    sys.eecore.IgrLang = igr_lang; // ORBIT phase 18 (the menu's save buffer stays in ee_core: #12)

    // The word between the modules that games expect to be 0
    memset((void *)EEC_ZERO_WORD_2, 0, EEC_ZERO_SIZE);

    // Add simple checksum over the module data
    uint32_t *pms = (uint32_t *)irxtable;
#ifdef DEBUG
    printf("Module memory checksum:\n");
#endif
    for (j = 0; j < EEC_MOD_CHECKSUM_COUNT; j++) {
        uint32_t ssv = 0;
        for (i = 0; i < 1024; i++) {
            ssv += pms[i];
            // Skip imgdrv patch area
            if (pms[i] == 0xDEC1DEC1)
                i += 2;
        }
#ifdef DEBUG
        printf("- 0x%08lx = 0x%08lx\n", (uint32_t)pms, ssv);
#endif
        sys.eecore.mod_checksum_4k[j] = ssv;
        pms += 1024;
    }

    // Copy settings to module memory
    sys.eecore.IgrExitCombo = igr_exit; // ORBIT IGR
    sys.eecore.IgrOffCombo  = igr_off;
    sys.eecore.IgrMenuCombo = igr_menu;
    strncpy(sys.eecore.IgrExitPath, igr_path, sizeof(sys.eecore.IgrExitPath) - 1);
    *set_ee_core = sys.eecore;

    //
    // Load EECORE ELF sections
    //
    uint8_t *boot_elf = (uint8_t *)mod_ee_core.pData;
    elf_header_t  *eh  = (elf_header_t *)boot_elf;
    elf_pheader_t *eph = (elf_pheader_t *)(boot_elf + eh->phoff);
    for (i = 0; i < eh->phnum; i++) {
        if (eph[i].type != ELF_PT_LOAD)
            continue;

        void *pdata = (void *)(boot_elf + eph[i].offset);
        memcpy(eph[i].vaddr, pdata, eph[i].filesz);

        if (eph[i].memsz > eph[i].filesz)
            memset((uint8_t *)eph[i].vaddr + eph[i].filesz, 0, eph[i].memsz - eph[i].filesz);
    }

    // Patch PS2 to use our "ee_core.elf" instead of EELOAD
    sbvpp_replace_eeload((void *)eh->entry);
    // Patch PS2 to not wipe our module buffer
    sbvpp_patch_user_mem_clear(irxptr_end);

    //
    // Create EE_CORE argument string
    //
    char ee_core_arg_string[256];
    char *ee_core_argv[32];
    int ee_core_argc = 0;
    char *psConfig = ee_core_arg_string;
    size_t maxStrLen = sizeof(ee_core_arg_string);
    // PS2 Logo (optional)
    if (sys.bLogo) {
        snprintf(psConfig, maxStrLen, "%s", "rom0:PS2LOGO");
        ee_core_argv[ee_core_argc++] = psConfig;
        maxStrLen -= strlen(psConfig) + 1;
        psConfig  += strlen(psConfig) + 1;
    }
    // ELF path
    snprintf(psConfig, maxStrLen, "%s", sys.sELFFile);
    ee_core_argv[ee_core_argc++] = psConfig;
    maxStrLen -= strlen(psConfig) + 1;
    psConfig  += strlen(psConfig) + 1;
    // ELF args
    for (i = iELFArgcStart; i < argc; i++) {
        snprintf(psConfig, maxStrLen, "%s", argv[i]);
        ee_core_argv[ee_core_argc++] = psConfig;
        maxStrLen -= strlen(psConfig) + 1;
        psConfig  += strlen(psConfig) + 1;
    }

    //
    // Print information
    //
    printf("Starting Emulation Environment\n");
    printf("------------------------------\n");
    printf("GameID = %s\n", set_ee_core->GameID);
    printf("CDVDMAN settings:\n");
    printf("- flags           = 0x%x\n",  set_cdvdman->flags);
    printf("- fs_sectors      = %d\n",    set_cdvdman->fs_sectors);
    const char *sMT;
    switch (set_cdvdman->media) {
        case SCECdPS2CDDA: sMT = "ps2 cdda";  break;
        case SCECdPS2CD:   sMT = "ps2 cd";    break;
        case SCECdDVDV:    sMT = "dvd video"; break;
        case SCECdPS2DVD:  sMT = "ps2 dvd";   break;
        default:           sMT = "unknown";
    }
    printf("- media           = %s\n",    sMT);
    printf("- layer1_start    = %d\n",    set_cdvdman->layer1_start);
    printf("- ilink_id        = %02x-%02x-%02x-%02x-%02x-%02x-%02x-%02x\n"
    , sys.cdvdman.ilink_id[0]
    , sys.cdvdman.ilink_id[1]
    , sys.cdvdman.ilink_id[2]
    , sys.cdvdman.ilink_id[3]
    , sys.cdvdman.ilink_id[4]
    , sys.cdvdman.ilink_id[5]
    , sys.cdvdman.ilink_id[6]
    , sys.cdvdman.ilink_id[7]);
    set_cdvdman->ilink_id_int = sys.cdvdman.ilink_id_int;
    printf("- disk_id         = %02x-%02x-%02x-%02x-%02x\n"
    , sys.cdvdman.disk_id[0]
    , sys.cdvdman.disk_id[1]
    , sys.cdvdman.disk_id[2]
    , sys.cdvdman.disk_id[3]
    , sys.cdvdman.disk_id[4]);
    set_cdvdman->disk_id_int = sys.cdvdman.disk_id_int;
    printf("EE CORE settings:\n");
    printf("- flags     = 0x%" PRIx32 "\n", set_ee_core->flags);
    printf("- iop_rm[0] = %" PRIu32 "\n", set_ee_core->iop_rm[0]);
    printf("- iop_rm[1] = %" PRIu32 "\n", set_ee_core->iop_rm[1]);
    printf("- iop_rm[2] = %" PRIu32 "\n", set_ee_core->iop_rm[2]);
    printf("- mod_base  = 0x%p\n",  set_ee_core->ModStorageStart);
    printf("- args:\n");
    for (int i = 0; i < ee_core_argc; i++) {
        printf("  - [%d] %s\n", i, ee_core_argv[i]);
    }
    if (set_ee_core->CheatList != NULL) {
        printf("- cheats:\n");
        for (int *cht = set_ee_core->CheatList; *cht != 0; cht+=2) {
            printf("  - 0x%08x 0x%08x\n", cht[0], cht[1]);
        }
    }
    printf("------------------------------\n");

    /*
     * **********************************************************************
     * Changing from Load Environment (LE) to Emulation Environment (EE)
     * **********************************************************************
     */

    FlushCache(0); // ORBIT: see patch_neutrino.py
    FlushCache(2);
    exec_as_thread_1((void *)eh->entry, ee_core_argc, ee_core_argv);

    return 0;
}
