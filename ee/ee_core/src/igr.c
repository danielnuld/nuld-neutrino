/*
  igr.c - In Game Reset for Neutrino (ORBIT launcher fork, phase 12)

  Ported from Open PS2 Loader ee_core/src/padhook.c (commit 3e3f34e):
  Copyright 2009-2010, Ifcaro, jimmikaelkael & Polo
  Copyright 2006-2008 Polo
  Licenced under Academic Free License version 3.0
  PadOpen hooking inspired from ps2rd:
  Copyright (C) 2009 jimmikaelkael <jimmikaelkael@wanadoo.fr>
  Copyright (C) 2009 misfire <misfire@xploderfreax.de>

  Changes from OPL: the two combos are 16-bit libpad button masks passed by the frontend (eec.IgrExitCombo,
  eec.IgrOffCombo) instead of fixed L1+L2+R1+R2 + START+SELECT / L3+R3; exit resets the IOP to ROM, runs OPL's
  resetspu.irx, undoes Neutrino's kernel patches and LoadExecPS2s eec.IgrExitPath (the frontend passes rom0:OSDSYS:
  a reboot, FMCB then autoboots it); power off sends CDVD S-command 0x0F (the one cdvdman's sceCdPowerOff sends)
  straight from the VBLANK handler; the return shows its stage as the screen colour; no IGS screenshot.
*/

#include <kernel.h>
#include <iopcontrol.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include "iopmgr.h"
#include <sifrpc.h>
#include "ee_debug.h"
#include "util.h"
#include "eecore_config.h"
#include "cheat_api.h"
#include "gsm_api.h"
#include "igr.h"
#include "padpatterns.h"

void DisableGSM(void); // gsm_api.c
void Remove_Kernel_Hooks(void); // iopmgr.c
extern unsigned char resetspu_irx[]; // resetspu/, built by tools/build_neutrino.sh
extern unsigned int size_resetspu_irx;

// EE registers (the local ee_regs.h shadows ps2sdk's): DMA enable, control, channel CHCRs, GS CSR
#define R_D_ENABLER ((vu32 *)0x1000f520)
#define R_D_ENABLEW ((vu32 *)0x1000f590)
#define R_D_CTRL    ((vu32 *)0x1000e000)
#define R_D_STAT    ((vu32 *)0x1000e010)
#define R_GS_CSR    ((vu64 *)0x12001000)
#define R_I_MASK    ((vu32 *)0x1000f010)
static vu32 *const dma_chcr[] = {(vu32 *)0x10008000, (vu32 *)0x10009000, (vu32 *)0x1000a000, (vu32 *)0x1000b000,
                                 (vu32 *)0x1000b400, (vu32 *)0x1000d000, (vu32 *)0x1000d400}; // not SIF 5-7

// CDVD registers, as OPL padhook.h
#define CDVD_R_NDIN ((volatile u8 *)0xBF402005)
#define CDVD_R_POFF ((volatile u8 *)0xBF402008)
#define CDVD_R_SCMD ((volatile u8 *)0xBF402016)
#define CDVD_R_SDIN ((volatile u8 *)0xBF402017) // write: S-command parameter; read: S-command status
#define CDVD_R_SDOUT ((volatile u8 *)0xBF402018) // S-command result
#define CDVD_S_BUSY 0x80
#define CDVD_S_NODATA 0x40

// Return progress, shown as the screen colour (the GS is reset, so its background is all that is displayed):
// blue thread awake, magenta RPC up, green IOP reset sent, yellow IOP rebooted, light blue its RPC answers, orange
// resetspu being run, white LoadExecPS2 of the exit ELF, red LoadExecPS2 returned (then the browser)
#define STAGE(c) (*GS_REG_PMODE = 0, *GS_REG_BGCOLOR = (c))

typedef struct
{
    u32 option;
    int port;
    int slot;
    int number;
    u8 name[16];
} pad2socketparam_t;

typedef struct
{
    u32 *pattern;
    u32 *mask;
    int size;
    u16 type;
    u16 version;
} pattern_t;

#define IGR_LIBPAD  1
#define IGR_LIBPAD2 2
#define IGR_PAD_STABLE_V1 0x06
#define IGR_PAD_STABLE_V2 0x01
#define NB_PADOPEN_PATTERN 7

enum { IGR_NONE = 0, IGR_EXIT, IGR_POWEROFF, IGR_MENU };

static int (*scePadPortOpen)(int port, int slot, void *addr);
static int (*scePad2CreateSocket)(pad2socketparam_t *SocketParam, void *addr);

static struct
{
    u16 libpad, libversion;
    u8 *pad_buf;
    int vb_count, pos_buttons, pos_state, pos_frame; // buttons: 2 bytes, low byte first (libpad's active-low data)
    int action;
    u8 prev_frame;
} pad;

static struct
{
    int press, vb_count;
} power_button;

int padOpen_hooked = 0;
static int IGR_Thread_ID = -1, IGR_Intc_ID = -1;
// Not ee_core's main stack (0x94000), as it was: the game's IOP resets run on that one (asm.S _SifSetDma), over this
// thread's saved registers. The menu takes 2.3 KB (menu.c vram_write), and the kernel saves registers here too
#define IGR_STACK_SIZE (4 * 1024)
static u8 IGR_Stack[IGR_STACK_SIZE] __attribute__((aligned(16)));
static volatile int vb_alive; // the VBLANK handler ran
extern void *_gp;

int IGR_Enabled(void) { return eec.IgrExitCombo || eec.IgrOffCombo || eec.IgrMenuCombo || eec.RaMbox || eec.RacBlob; } // RaMbox: phase 16b runs in this handler too

static int pad_stable(const u8 *b)
{
    u8 state = b[pad.pos_state];
    return (pad.libpad == IGR_LIBPAD && state == IGR_PAD_STABLE_V1) || (pad.libpad == IGR_LIBPAD2 && state == IGR_PAD_STABLE_V2);
}

// libpad's area holds two pad_data copies that padman writes in turn; the newer frame counter wins (ps2sdk libpad.c
// padGetDmaStrNew / Old: 128-byte copies, 64 for rom0's old padman). Reading only the first froze the menu with an
// 8BitDo adapter (#11). libpad2: one copy as before
static const u8 *pad_now(void)
{
    const u8 *b = (const u8 *)UNCACHED_SEG(pad.pad_buf); // the IOP's padman fills it over SIF DMA, behind the cache
    if (pad.libpad == IGR_LIBPAD) {
        const u8 *b2 = b + (pad.libversion >= 0x0160 ? 128 : 64);
        if (*(const u32 *)(b + pad.pos_frame) < *(const u32 *)(b2 + pad.pos_frame))
            return b2;
    }
    return b;
}

u16 IGR_Buttons(void)
{
    const u8 *b = pad_now();
    if (pad.pad_buf == NULL || !pad_stable(b))
        return 0;
    return ~(b[pad.pos_buttons] | b[pad.pos_buttons + 1] << 8) & 0xFFFF;
}

// ---- Pause for the in-game menu (phase 13): the game's threads stop and its interrupts are held, nothing is reset.
// The SIF stays up (SBUS, DMA channels 5-7), so padman keeps filling the pad buffer the menu reads ----
static volatile int menu_open; // 1 the menu, 2 an achievement notice
static int box_want, box_wait; // phase 19: a menu (1, at once) or a notice (2) waiting for an idle GS, VBLANKs waited
static int menu_rearmed = 1;
static u32 paused_threads[8], intc_mask, dmac_mask; // what the pause took away, to give it back
static const u8 dmac_held[] = {0, 1, 2, 3, 4, 8, 9}; // not SIF 5-7

static void hold_interrupts(void) // interrupt handler context
{
    int i;
    intc_mask = *R_I_MASK;
    for (i = 0; i <= 14; i++)
        if (i != INTC_SBUS && (intc_mask & (1 << i)))
            iDisableIntc(i);
    dmac_mask = (*R_D_STAT >> 16) & 0x3ff;
    for (i = 0; i < (int)sizeof(dmac_held); i++)
        if (dmac_mask & (1 << dmac_held[i]))
            iDisableDmac(dmac_held[i]);
}

// From the IGR thread, at priority 0, when no game thread is running. Suspending the thread the VBLANK interrupted
// from the handler (iSuspendThread) left it READY but never scheduled again after ResumeThread (PCSX2: Black's main
// thread, ResumeThread -1); OPL does that too, but it never resumes
static void suspend_threads(void)
{
    int i;
    for (i = 1; i < 256; i++) {
        paused_threads[i / 32] &= ~(1 << (i % 32));
        if (i != IGR_Thread_ID && SuspendThread(i) >= 0)
            paused_threads[i / 32] |= 1 << (i % 32);
    }
}

static void game_resume(void) // the IGR thread, in reverse order
{
    int i;
    for (i = 0; i < (int)sizeof(dmac_held); i++)
        if (dmac_mask & (1 << dmac_held[i]))
            EnableDmac(dmac_held[i]);
    for (i = 0; i <= 14; i++)
        if (i != INTC_SBUS && (intc_mask & (1 << i)))
            EnableIntc(i);
    for (i = 1; i < 256; i++)
        if (paused_threads[i / 32] & (1 << (i % 32)))
            ResumeThread(i);
}

// iResetEE: ResetEE from an interrupt handler, syscall -1 (OPL asm.S): a stub in ee/mini syscalls.S, not inline asm
// that would have to name every register the kernel may change
// Called from the interrupt handler, so it needs neither the SIF nor the IGR thread. S-command 0x0F with no
// parameter, as cdvdman's sceCdPowerOff (a stray parameter byte makes the mechacon reject it)
static void power_off(void)
{
    ee_kmode_enter();
    while (*CDVD_R_SDIN & CDVD_S_BUSY) // the IOP's cdvdman may be mid-command
        ;
    while (!(*CDVD_R_SDIN & CDVD_S_NODATA)) // drop a previous command's unread result
        (void)*CDVD_R_SDOUT;
    *CDVD_R_SCMD = 0x0F;
    for (;;)
        ;
}

// Undo the two kernel patches of Neutrino's loader (ee/loader/src/patch.c). Left in place, the LoadExecPS2 of
// OSDSYS / FMCB would start ee_core again instead of EELOAD, and the user memory clear would start at our modules
static void kernel_unpatch(void)
{
    u32 *p;
    DI();
    ee_kmode_enter();
    for (p = (u32 *)0x80001000; p < (u32 *)0x80030000; p++) // sbvpp_replace_eeload: lui s2 / ori s2 / li a3, 0
        if (p[0] == 0x8FA30010 && (p[1] >> 16) == 0x3C12 && (p[2] >> 16) == 0x3652 && p[3] == 0x24070000 &&
            p[4] == 0x18E00009) {
            p[1] = 0x0240302D; // daddu a2, s2, zero
            p[2] = 0x8FA50014; // lw    a1, 0x0014(sp)
            p[3] = 0x8C67000C; // lw    a3, 0x000C(v1)
            break;
        }
    for (p = (u32 *)0x80001000; p < (u32 *)0x80080000; p++) // sbvpp_patch_user_mem_clear: a0 = ModStorageEnd
        if ((p[0] >> 16) == 0x3C04 && (p[1] & 0xFC000000) == 0x0C000000 && (p[2] >> 16) == 0x3484 &&
            (p[0] << 16 | (p[2] & 0xFFFF)) == (u32)eec.ModStorageEnd) {
            p[0] = 0x3C040008; // lui a0, 0x0008
            p[2] = 0x34842000; // ori a0, a0, 0x2000
            break;
        }
    ee_kmode_exit();
    EI();
}


// Before the reboot, from the handler or the menu thread: stop every DMA but SIF (5, 6, 7) and reset the GS. Then
// (i)ResetEE(0x7E): OPL uses 0x7F, but bit 0 resets the whole DMAC, SIF included; a SIF transfer in flight then
// leaves the kernel's SIF queue stuck and the IOP reset never goes out
static void stop_dma_and_gs(void)
{
    int i;
    asm volatile("sync.l\n");
    u32 en = *R_D_ENABLER;
    *R_D_ENABLEW = en | 0x10000;
    (void)*R_D_CTRL;
    (void)*R_D_STAT;
    for (i = 0; i < (int)(sizeof(dma_chcr) / sizeof(dma_chcr[0])); i++)
        *dma_chcr[i] = 0;
    *R_D_ENABLEW = en;
    asm volatile("sync.l\n");
    *R_GS_CSR = 0x100;
    asm volatile("sync.l\n");
    while (*R_GS_CSR & 0x100)
        ;
}

// ---- the reboot's IOP: does it start and answer, and if not, why ----
static int waited(u32 start, u32 ms)
{
    u32 now;
    asm volatile("mfc0 %0, $9" : "=r"(now));
    return now - start > ms * 294912;
}

static int iop_answers(void)
{
    const u32 up = SIF_STAT_BOOTEND | SIF_STAT_CMDINIT;
    u32 start;
    asm volatile("mfc0 %0, $9" : "=r"(start));
    while ((SifGetReg(SIF_REG_SMFLAG) & up) != up)
        if (waited(start, 5000))
            return 0;
    STAGE(COLOR_YELLOW);
    // The game was talking to the IOP: a packet the reset cut in half leaves the channel waiting for its rest, and it
    // would take the new IOP's answer for it. So stop it
    SifStopDma();
    return SifTryInitRpc(294912000); // 1 s
}

// The colour tells it on the screen for 4 s. The packet's first byte is its size: the IOP's SIFCMD clears it as it
// reads the packet
static u32 iop_fault(void)
{
    u32 start, color = COLOR_GREEN; // it never started
    u32 buf = SifGetReg(SIF_SYSREG_SUBADDR);
    if (*(vu32 *)0x1000c400 & 0x100) // D6_CHCR.STR
        color = COLOR_RED; // our packets do not leave the EE
    else if (buf) {
        ee_kmode_enter();
        color = *(vu8 *)((buf & 0x1fffff) + 0xbc000000) ? COLOR_MAGENTA : COLOR_BLUE; // there, unread : read, no answer
        ee_kmode_exit();
    }
    STAGE(color);
    asm volatile("mfc0 %0, $9" : "=r"(start));
    while (!waited(start, 4000))
        ;
    return color;
}

// A reset the IOP need not read a packet for: its exception vector becomes a jump to its ROM, for its next interrupt
static void iop_kick(void)
{
    vu32 *vector = (vu32 *)0xbc000080;
    _iop_reboot_count++;
    SifStopDma();
    SifSetReg(SIF_REG_SMFLAG, SIF_STAT_BOOTEND);
    SifSetReg(SIF_REG_SMFLAG, SIF_STAT_SIFINIT);
    SifSetReg(SIF_REG_SMFLAG, SIF_STAT_CMDINIT);
    SifSetReg(SIF_SYSREG_RPCINIT, 0);
    SifSetReg(SIF_SYSREG_SUBADDR, 0);
    ee_kmode_enter();
    vector[2] = 0;
    vector[1] = 0x03400008; // jr k0
    vector[0] = 0x3c1abfc0; // lui k0, 0xbfc0
    ee_kmode_exit();
}

static void IGR_Thread(void *arg)
{
    (void)arg;
    for (;;) { // woken by the interrupt handler: the menu (game paused), or the reboot combo
        SleepThread();
#ifdef NULD_TEST
        void RAC_Report(void); // ra.c: the route C prototype's cost, from a thread
        RAC_Report();
#endif
        if (!menu_open)
            break;
        suspend_threads();
        int item = MENU_CANCEL;
        if (menu_open == 2)
            Notice_Run(ra_note_id, ra_note_points);
        else
            item = Menu_Run();
#ifdef NULD_TEST
        _print("NULD_TEST menu %d closed: item %d\n", menu_open, item);
#endif
        if (item == MENU_OFF)
            power_off();
        if (item == MENU_REBOOT) { // as the reboot combo: the game stays paused, its interrupts held
            stop_dma_and_gs();
            ResetEE(0x7E);
            break;
        }
        game_resume();
        menu_open = 0;
        ChangeThreadPriority(IGR_Thread_ID, 127);
    }
    STAGE(COLOR_BLUE);

    SifInitRpc(0);
    STAGE(COLOR_MAGENTA);
    Remove_Kernel_Hooks(); // our SifSetDma hook must not catch this reset
    DisableGSM(); // also its capture-only mode, armed for the menu

    if (eec.CheatList != NULL)
        DisableCheats();
    // The game's SIF handler answers the IOP's requests for data (sceSifGetOtherData: Tekken 5's sound), and one that
    // comes while the IOP shuts down is cut for ever, with all that is sent after it. So no more answers; what is on
    // its way goes before the reset
    DisableDmac(DMAC_SIF0);
    while (!SifIopReset("", 0))
        ;
    STAGE(COLOR_GREEN);
    InitTLB(); // some games change the memory map (OPL: GT4, GTA)

    u32 perf; // stop the performance counters some games start (GT4): their overflow raises an exception
    __asm__ __volatile__("mfc0 %0, $25" : "=r"(perf));
    if (perf & 0x80000000)
        __asm__ __volatile__("mfc0 $3, $25\n lui $2, 0x8000\n or $3, $3, $2\n xor $3, $3, $2\n mtc0 $3, $25\n sync.p" ::: "$2", "$3");

    if (!iop_answers()) { // once more, then off: never a screen that stays (Tekken 5 on a console)
        if (iop_fault() == COLOR_BLUE)
            while (!SifIopReset("", 0))
                ;
        else
            iop_kick();
        STAGE(COLOR_TEAL);
        if (!iop_answers()) {
            iop_fault();
            power_off();
        }
    }
    // Finish the SIF handshake with the new IOP (EELOAD cannot use it otherwise), and stop the game's SPU2 DMA (the
    // looping sound): left running, it hangs the BIOS's CLEARSPU when OSDSYS starts. Both as OPL
    services_start();
    STAGE(COLOR_LBLUE);
    sbv_patch_enable_lmb();
    STAGE(GSCOLOR32(255, 128, 0));
    SifExecModuleBuffer(resetspu_irx, size_resetspu_irx, 0, NULL, NULL);
    services_exit();
    // Leave as any program does: LoadExecPS2 drops the game's threads and handlers, and the BIOS's EELOAD loads the
    // exit ELF (rom0:OSDSYS: a reboot, FMCB then autoboots ORBIT). OSDSYS hangs when started by a bare ExecPS2
    kernel_unpatch();
    FlushCache(0);
    FlushCache(2); // the kernel code just changed
    STAGE(COLOR_WHITE);
#ifdef NULD_TEST
    _print("NULD_TEST exit: IOP rebooted, resetspu run, LoadExecPS2 %s\n", eec.IgrExitPath);
#endif
    LoadExecPS2(eec.IgrExitPath, 0, NULL);
    STAGE(COLOR_RED);
    Exit(0);
}

// NULD: a game whose libpad open no pattern knows (or loaded, unpacked after the IOP reset) gets no pad hook. Its pad
// area is looked for in RAM instead, read only: 16 KB a VBLANK (256 uncached loads, ~0.1 ms; all the RAM in ~30 s),
// until a whole pass after one is found. An area counts once its frame counter moved in 60 VBLANKs, and it becomes the
// pad when one of our combos is pressed on it: so port 1's or 2's, whichever asks
#define PAD_AREAS 4
static struct { u32 b, frame; u8 age, stall; } area[PAD_AREAS];
static u32 area_next, area_left; // the next address to look at (0: the pad was hooked, no search), bytes to go

static int is_combo(u16 b) { return b && (b == eec.IgrMenuCombo || b == eec.IgrExitCombo || b == eec.IgrOffCombo); }

static void pad_search(void) // VBLANK handler, kernel mode: kseg1, a game's TLB may lack the 0x20000000 mirror
{
    int i, slot = -1, found = 0;
    for (i = 0; i < PAD_AREAS; i++) {
        if (area[i].b == 0) {
            slot = i;
            continue;
        }
        const vu8 *b = (const vu8 *)(area[i].b | 0xa0000000);
        u32 f = pad_area_frame(b);
        if (f && f != area[i].frame) {
            area[i].frame = f, area[i].stall = 0;
            if (area[i].age < 60)
                area[i].age++;
        } else if (++area[i].stall > (area[i].age < 60 ? 8 : 200)) { // not a pad, closed or unplugged
            if (pad.pad_buf == (u8 *)area[i].b)
                pad.pad_buf = NULL;
            area[i].b = 0;
            continue;
        }
        if (area[i].age < 60)
            continue;
        found = 1;
        b += *(const vu32 *)(b + 88) < *(const vu32 *)(b + 128 + 88) ? 128 : 0;
        if (f && is_combo(~(b[2] | b[3] << 8) & 0xFFFF) && pad.pad_buf != (u8 *)area[i].b) {
            pad.libpad = IGR_LIBPAD, pad.libversion = 0x0210;
            pad.pos_buttons = 2, pad.pos_state = 112, pad.pos_frame = 88;
            pad.pad_buf = (u8 *)area[i].b;
        }
    }
    if (!found)
        area_left = 0x01f00000;
    if (slot < 0 || area_left == 0)
        return;
    for (i = 0; i < 256; i++, area_next += 64) {
        if (area_next > 0x02000000 - 256)
            area_next = 0x00100000;
        const vu8 *b = (const vu8 *)(area_next | 0xa0000000);
        if ((*(const vu32 *)(b + 112) & 0xffff) != 6 || !pad_area_frame(b))
            continue;
        int known = 0;
        for (int j = 0; j < PAD_AREAS; j++)
            known |= area[j].b == area_next;
        if (!known) {
            area[slot].b = area_next, area[slot].frame = 0, area[slot].age = area[slot].stall = 0;
            area_next += 64;
            break;
        }
    }
    area_left -= 0x4000;
}

static int IGR_Intc_Handler(int cause)
{
    static int fired;
    (void)cause;
    vb_alive = 1;
    if (fired) { // the return is under way: running again would reset the DMAC under the thread's SIF transfers
        ExitHandler();
        return 0;
    }
    if (pad.pad_buf != NULL) {
        const u8 *b = pad_now();
        u8 frame = b[pad.pos_frame];
        u16 pressed = ~(b[pad.pos_buttons] | b[pad.pos_buttons + 1] << 8) & 0xFFFF;

        if (pad_stable(b)) {
            // the frame counter moving means the buffer is alive; if it stops, ask for the hook again
            if (pad.vb_count++ >= 10) {
                if (!area_next) // a pad found by pad_search is no hook: the next IOP reset must look for libpad again
                    padOpen_hooked = frame != pad.prev_frame;
                pad.prev_frame = frame;
                pad.vb_count = 0;
            }
            if (eec.IgrMenuCombo && pressed == eec.IgrMenuCombo) { // exact: no other button held
                if (menu_rearmed) // once per press: a menu that closes at once must not open again
                    pad.action = IGR_MENU, menu_rearmed = 0;
            } else if (eec.IgrExitCombo && pressed == eec.IgrExitCombo)
                pad.action = IGR_EXIT;
            else if (eec.IgrOffCombo && pressed == eec.IgrOffCombo)
                pad.action = IGR_POWEROFF;
            if (pressed != eec.IgrMenuCombo)
                menu_rearmed = 1;
        }
    }

#ifdef NULD_TEST // `make NULD_TEST=1` (PCSX2 without keys): the menu 30 s after the pad hook, the exit 30 s later
    static u32 test_vb;
    if (pad.pad_buf != NULL && ++test_vb == 1800)
        pad.action = IGR_MENU;
    else if (test_vb == 3600)
        pad.action = IGR_EXIT;
#endif

    ee_kmode_enter();
    if (area_next)
        pad_search();
    if ((*CDVD_R_NDIN & 0x20) && (*CDVD_R_POFF & 0x04)) { // power button: once = power off, twice = exit (OPL)
        power_button.press++;
        *CDVD_R_SDIN = 0x00;
        *CDVD_R_SCMD = 0x1B; // cancel the power off to catch a second press
    }
    if (power_button.press && power_button.vb_count++ >= 50)
        pad.action = power_button.press == 1 ? IGR_POWEROFF : IGR_EXIT;
    ee_kmode_exit();

    if (pad.action == IGR_POWEROFF)
        power_off();

    if (pad.action == IGR_MENU) {
        pad.action = IGR_NONE;
        if (!menu_open && box_want != 1)
            box_want = 1, box_wait = 0; // before a waiting notice
    }
    GSM_Capture(box_want);
    // A box goes over an idle GS, once the unlocks so far are on the disk (1 s at most: the console may be turned off
    // with it open). The menu waits half a second for that, then pauses the game anyway and finds out how it can draw
    // (menu.c); a notice waits 10 s at most, with the achievements still running below
    int box_go = box_want && (box_wait >= 60 || !RA_Saving()) && ((GSM_Fresh() && Box_Drawable()) || (box_want == 1 && box_wait >= 30));
    if (box_want && !box_go && ++box_wait > 600)
        box_want = 0;

    if (pad.action == IGR_NONE && !menu_open)
        RAC_OnVblank(); // every VBLANK, also while a box waits for the GS: a frame it misses is a hit it misses

    if (pad.action != IGR_NONE) {
        int i;
        fired = 1;
        for (i = 0; i <= 14; i++) // silence the game's interrupts (GS, VBLANK, timers...); SBUS stays for the SIF
            if (i != INTC_SBUS)
                iDisableIntc(i);
        stop_dma_and_gs();
        iResetEE(0x7E);
        for (i = 1; i < 256; i++)
            if (i != IGR_Thread_ID)
                iSuspendThread(i);
        iChangeThreadPriority(IGR_Thread_ID, 0);
        iWakeupThread(IGR_Thread_ID);
    } else if (box_go) {
        if (iChangeThreadPriority(IGR_Thread_ID, 0) >= 0) { // else the thread died with a program the game replaced
            menu_open = box_want;
            hold_interrupts(); // this handler's VBLANK too: the menu thread reads the pad itself
            iWakeupThread(IGR_Thread_ID);
            _iRotateThreadReadyQueue(0); // a game that runs at priority 0 too would keep the CPU
        }
        box_want = 0;
    } else if (!menu_open && RA_OnVblank(box_want)) // phase 16b: telemetry, one snapshot a frame.
        box_want = 2, box_wait = 0;         // phase 19: an unlock to show
    ExitHandler();
    return 0;
}

static void Set_libpad_Params(void *addr)
{
    DI();
    area_next = 0;
    pad.pad_buf = addr;
    if (pad.libpad == IGR_LIBPAD) {
        if (pad.libversion >= 0x0160)
            pad.pos_buttons = 2, pad.pos_state = 112, pad.pos_frame = 88;
        else
            pad.pos_buttons = 10, pad.pos_state = 4, pad.pos_frame = 0;
    } else if (pad.libpad == IGR_LIBPAD2)
        pad.pos_buttons = 28, pad.pos_state = 4, pad.pos_frame = 124;
    EI();
}

static int thread_alive(void) // a game of several ELFs (LoadExecPS2, ExecPS2) loses our thread at each
{
    u32 info[12] = {0};
    // by its $gp: info[1] is where the thread stopped, not its entry, so every pad open started one more on this stack
    return IGR_Thread_ID >= 0 && ReferThreadStatus(IGR_Thread_ID, info) > 0 && info[4] == (u32)&_gp;
}

static void Install_IGR(void)
{
    ee_thread_t t = {0}; // attr and option too: CreateThread reads the whole struct
    power_button.press = power_button.vb_count = 0;
    pad.pad_buf = NULL;
    pad.vb_count = 0;
    pad.action = IGR_NONE;
    pad.prev_frame = 0;
    if (!thread_alive()) {
        menu_open = box_want = 0;
        t.gp_reg = &_gp;
        t.func = IGR_Thread;
        t.stack = (void *)IGR_Stack;
        t.stack_size = IGR_STACK_SIZE;
        t.initial_priority = 127;
        IGR_Thread_ID = CreateThread(&t);
        StartThread(IGR_Thread_ID, NULL);
        if (IGR_Intc_ID >= 0) { // the thread was lost: does the handler still run? 50 ms are 2 VBLANKs
            u32 t0, t1;
            vb_alive = 0;
            EnableIntc(INTC_VBLANK_E);
            asm volatile("mfc0 %0, $9" : "=r"(t0));
            do
                asm volatile("mfc0 %0, $9" : "=r"(t1));
            while (!vb_alive && t1 - t0 < 50 * 294912);
            if (!vb_alive)
                IGR_Intc_ID = -1;
        }
    }
    if (IGR_Intc_ID < 0) {
        IGR_Intc_ID = AddIntcHandler(INTC_VBLANK_E, IGR_Intc_Handler, 0);
        EnableIntc(INTC_VBLANK_E);
    }
}

// iopmgr.c, after an IOP reset by a game without a pad hook: the thread and the handler, looking for its pad area
void IGR_Search(void)
{
    if (pad.pad_buf != NULL && thread_alive()) // the pad was hooked, and may come back in the same place
        return;
    Install_IGR();
    area_next = 0x00100000;
}

// main.c, asm.S: a game whose libpad is not known as it loads. It may never reset the IOP (as homebrew started from a disc), so the search starts before its first instruction. After a reset or a hook it goes on as before
void *igr_entry; // the game's own entry point
void IGR_Boot(void)
{
    GSM_Restart();
    IGR_Search();
}

static int Hook_scePadPortOpen(int port, int slot, void *addr)
{
    int ret;
    if (port == 0 && slot == 0)
        Install_PadOpen_Hook(0x00100000, 0x01ff0000, PADOPEN_CHECK);
    ret = scePadPortOpen(port, slot, addr);
    if (port == 0 && slot == 0) {
        Install_IGR();
        Set_libpad_Params(addr);
    }
    return ret;
}

static int Hook_scePad2CreateSocket(pad2socketparam_t *SocketParam, void *addr)
{
    int ret;
    if (SocketParam == NULL || (SocketParam->port == 0 && SocketParam->slot == 0))
        Install_PadOpen_Hook(0x00100000, 0x01ff0000, PADOPEN_CHECK);
    ret = scePad2CreateSocket(SocketParam, addr);
    if (SocketParam == NULL || (SocketParam->port == 0 && SocketParam->slot == 0)) {
        Install_IGR();
        Set_libpad_Params(addr);
    }
    return ret;
}

static u32 *scan_word(u32 *p, u32 *end, u32 val, u32 mask) // the next word w in [p, end) with (w & mask) == val
{
    for (; p < end; p++)
        if ((*p & mask) == val)
            return p;
    return NULL;
}

static int pattern_at(const u32 *p, const pattern_t *pt)
{
    for (int j = 0; j < (int)(pt->size >> 2); j++)
        if ((p[j] & pt->mask[j]) != pt->pattern[j])
            return 0;
    return 1;
}

#define PADOPEN_HITS 2 // copies of one libpad function a game may hold (the list is on the caller's stack: a game's)

// Find the game's libpad open function and redirect its callers (J/JAL, else stored pointers) to our hook. It runs
// at game load, on IOP resets and from the hooks: one pass over the 31 MB finds every pattern (each begins with
// "addiu sp, sp, -n", 0x27bdffxx, unmasked), instead of OPL's pass per pattern
int Install_PadOpen_Hook(u32 mem_start, u32 mem_end, int mode)
{
    u32 *ptr, *ptr2, inst, *hits[NB_PADOPEN_PATTERN][PADOPEN_HITS];
    int i, h, nh[NB_PADOPEN_PATTERN] = {0}, found = 0, patched = 0;
#ifdef NULD_TEST
    u32 t0;
    asm volatile("mfc0 %0, $9" : "=r"(t0));
#endif
    pattern_t pats[NB_PADOPEN_PATTERN] = {
        {padPortOpenpattern0, padPortOpenpattern0_mask, sizeof(padPortOpenpattern0), IGR_LIBPAD, 0x0211},
        {pad2CreateSocketpattern0, pad2CreateSocketpattern0_mask, sizeof(pad2CreateSocketpattern0), IGR_LIBPAD2, 0x0200},
        {pad2CreateSocketpattern1, pad2CreateSocketpattern1_mask, sizeof(pad2CreateSocketpattern1), IGR_LIBPAD2, 0x0200},
        {pad2CreateSocketpattern2, pad2CreateSocketpattern2_mask, sizeof(pad2CreateSocketpattern2), IGR_LIBPAD2, 0x0200},
        {padPortOpenpattern1, padPortOpenpattern1_mask, sizeof(padPortOpenpattern1), IGR_LIBPAD, 0x0210},
        {padPortOpenpattern2, padPortOpenpattern2_mask, sizeof(padPortOpenpattern2), IGR_LIBPAD, 0x0160},
        {padPortOpenpattern3, padPortOpenpattern3_mask, sizeof(padPortOpenpattern3), IGR_LIBPAD, 0x0150}};

    if (!IGR_Enabled())
        return 0;
    u32 *start = (u32 *)mem_start, *end = (u32 *)mem_end, *last = end - 64; // the longest pattern fits before end
    for (ptr = start; ptr < last; ptr++) {
        u32 w = *ptr;
        if ((w >> 8) != 0x27bdff) // not "addiu sp, sp, -n": no pattern starts here
            continue;
        for (i = 0; i < NB_PADOPEN_PATTERN; i++)
            if (w == pats[i].pattern[0] && nh[i] < PADOPEN_HITS && pattern_at(ptr, &pats[i]))
                hits[i][nh[i]++] = ptr;
    }
    for (i = 0; i < NB_PADOPEN_PATTERN; i++) { // OPL's order of preference
        for (h = 0; h < nh[i]; h++) {
            ptr = hits[i][h];
            found = 1;
            if (pats[i].type == IGR_LIBPAD)
                scePadPortOpen = (void *)ptr;
            else
                scePad2CreateSocket = (void *)ptr;
            if (mode != PADOPEN_HOOK)
                break;
            u32 hook = pats[i].type == IGR_LIBPAD ? (u32)Hook_scePadPortOpen : (u32)Hook_scePad2CreateSocket;
            u32 jal = 0x08000000 | (0x03ffffff & ((u32)ptr >> 2)); // J or JAL to it (bit 26 masked)
            for (ptr2 = start; (ptr2 = scan_word(ptr2, end, jal, 0xfbffffff)); ptr2++) {
                inst = (ptr2[0] & 0xfc000000) | (0x03ffffff & (hook >> 2));
                _sw(inst, (u32)ptr2);
                patched = 1;
                pad.libpad = pats[i].type, pad.libversion = pats[i].version;
            }
            if (!patched) // called through a pointer (JALR): replace the stored address
                for (ptr2 = start; (ptr2 = scan_word(ptr2, end, (u32)ptr, 0xffffffff)); ptr2++) {
                    _sw(hook, (u32)ptr2);
                    patched = 1;
                    pad.libpad = pats[i].type, pad.libversion = pats[i].version;
                }
        }
        if (patched || (mode == PADOPEN_CHECK && found))
            break;
    }
#ifdef NULD_TEST
    u32 t1;
    asm volatile("mfc0 %0, $9" : "=r"(t1));
    _print("NULD_TEST pad hook mode %d: patched %d libpad %d v%x, %u ms\n", mode, patched, pad.libpad, pad.libversion,
           (t1 - t0) / 294912);
#endif
    return patched;
}
