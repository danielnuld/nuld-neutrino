// PS2SDK
#include <tamtypes.h>
#include <kernel.h>
#include <syscallnr.h>
#include <ee_debug.h>
#include <gs_privileged.h>

// Neutrino
#include "util.h"
#include "ee_debug.h"
#include "eecore_config.h"
#include "ee_asm.h"
#include "ee_regs.h"
#include "ee_debug.h"
#include "ee_exception_l2.h"
#include "gsm_decode.h"

#define MAKE_J(func) (u32)((0x02 << 26) | (((u32)func) / 4)) // Jump (MIPS instruction)
#define NOP          0x00000000                              // No Operation (MIPS instruction)

#define _TO_KSEG0(x) ((void *)(((u32)(x) & 0x0fffffff) | 0x80000000))


// Registers from interrupted program
u8 el2_stack[256] __attribute__ ((aligned(128)));

// Registers from interrupted program
ee_registers_t el2_regs __attribute__ ((aligned(128)));

typedef void (*fp_SetGsCrt)(short int interlace, short int mode, short int ffmd);

struct video_mode {
    u32 mode      : 7;
    u32 interlace : 1; // 0 = non-interlaced, 1 = interlaced
    u32 ffmd      : 1; // 0 = field, 1 = frame
    u32 vck       : 3;
    u32 reserved  : 20;

    u16 FBHeight; // 240/480/960 = 1/2/4
    u16 DPHeight;   // 240/480/960 = 1/2/4

    int x_center_vck;
    int y_center;
};

// GSM state
struct gsm_state {
    fp_SetGsCrt org_SetGsCrt;

    enum EECORE_GSM_VMODE GsmVideoMode;
    enum EECORE_GSM_COMP_MODE GsmCompMode;
    u32 flags;

    struct video_mode game;
    struct video_mode gsm;

    u32 VSINTCount :  4;
    u32 VSINTPrev  :  1;
    u32 VCKDiv     :  3; // VCK    devide   (1x, 2x     or 4x)
    u32 MAGHMul    :  3; // Width  multiply (1x, 2x, 3x or 4x)

    u32 FBMul    :  3; // Height multiply (1x, 2x     or 4x)
    u32 FBDiv    :  3; // Height devide   (1x or 2x)

    u32 DPMul      :  3; // Height multiply (1x, 2x     or 4x)
    u32 DPDiv      :  3; // Height devide   (1x or 2x)

    u64 last_display1;
    u64 last_display2;
    u64 last_dispfb1; // ORBIT: the shown frame, for the in-game menu
    u64 last_dispfb2;
    u64 last_pmode;
    u64 last_smode2;
    u64 last_bgcolor; // NULD: the beam menu paints with it
    u32 lost; // NULD: an access the handler does not emulate disarmed the breakpoints (GSM_Capture)
    u32 fresh; // NULD: a DISPFB was written since the capture began
    u32 off; // NULD: capture only, and no box wants it: the breakpoints are off (GSM_Capture)
    u32 wait; // NULD: VBLANKs left for a new game to show its first frame (GSM_Restart)
};
// In cache lines of its own: el2_regs, before it, is written uncached, and a dirty line of ours written back in between
// would put old values over the game's saved HI and LO
static struct gsm_state state __attribute__((aligned(64))) = {NULL};

/*
 * MAGH is 2x smaller for 480p/576p
 *
 * BufferWidth  MAGH+1 (old)      MAGH+1 (new)
 * --------------------------------------------
 * 256          * 10 / 4 = 640    * 5 / 2 = 640    ->    perfect
 * 320          *  8 / 4 = 640    * 4 / 2 = 640    ->    perfect
 * 384          *  7 / 4 = 640    * 3 / 2 = 576    ->    too small, perhaps not bad when stretched on a modern 16:9 TV
 * 512          *  5 / 4 = 640    * 2 / 2 = 512    ->    too small, perhaps not bad when stretched on a modern 16:9 TV
 * 640          *  4 / 4 = 640    * 2 / 2 = 640    ->    perfect
 *
 * 
 * MAGH is 4x smaller for 1080i, but twice as wide, so effectively 2x smaller
 * More stretch options available
 * 
 * Also the Pixel Aspect Ratio has to be taken into account:
 *      4:3   16:9
 * ---------------
 * PAL  1,09  1,45
 * NTSC 0,91  1,21
 * 
 * Resulting in ideal widths of:
 *      4:3   16:9
 * ---------------
 * PAL  1396  1862
 * NTSC 1164  1552
 *
 * BufferWidth  MAGH+1 (old)      MAGH+1 (new) x1.6  x2    x2.4  x3
 * ------------------------------------------------------------------
 * 512          *  5 / 4 = 640    * 2 =        1024,       1536
 * 640          *  4 / 4 = 640    * 2 =              1280,       1920
 * 
 */
static u64 mod_DISPLAY(struct gsm_state *pstate, u64 r)
{
    int dx   = (r      ) & 0xfff;
    int dy   = (r >> 12) & 0x7ff;
    int magh = (r >> 23) & 0x00f;
    int magv = (r >> 27) & 0x003;
    int dw   = (r >> 32) & 0xfff;
    int dh   = (r >> 44) & 0x7ff;

    // Normalize values
    magh += 1;
    magv += 1;
    dw   += 1;
    dh   += 1;

    // Change width
    int magh_new = magh * pstate->MAGHMul / pstate->VCKDiv;
    int dw_new   = dw * magh_new / magh;
    int dx_new   = pstate->gsm.x_center_vck - (dw_new / 2);

    // Change height
    int magv_new = magv * pstate->FBMul / pstate->FBDiv;
    int dh_new   = dh   * pstate->DPMul / pstate->DPDiv;
    int dy_new   = pstate->gsm.y_center - (dh_new / 2);

    (void)dx; // Unused
    (void)dy; // Unused

    // Add game offset
    //int dx_off_vck = dx - (pstate->game.x_center_vck - (dw / 2));
    //int dy_off     = dy - (pstate->game.y_center     - (dh / 2));
    //dx_new += dx_off_vck * magh_new / magh;
    //dy_new += dy_off     * magv_new / magv;

    // Do not change even/odd order
    //dy_new = (dy_new & ~1) | (dy & 1);

    // Registers are zero-based
    magh_new -= 1;
    magv_new -= 1;
    dw_new   -= 1;
    dh_new   -= 1;

    return GS_SET_DISPLAY(dx_new, dy_new, magh_new, magv_new, dw_new, dh_new);
}

// mode, interlace and ffmd must be set before calling this function
static void update_scaling_center(struct video_mode *mode)
{
    int display_width;  // pixel units
    int display_height; // pixel units
    int display_xoff;   // pixel units
    int display_yoff;   // pixel units

    switch(mode->mode) {
        case 0x02: // 480i
        case 0x50: // 480p
            display_width  = 720;
            display_height = 480;
            display_xoff   = 123;
            display_yoff   =  34;
            mode->vck      = (mode->mode == 0x02) ? 4 : 2;
            mode->FBHeight = 2; // 480
            mode->DPHeight = 2; // 480
            break;
        case 0x03: // 576i
        case 0x53: // 576p
            display_width  = 720;
            display_height = 576;
            display_xoff   = 130;
            display_yoff   =  40;
            mode->vck      = (mode->mode == 0x03) ? 4 : 2;
            mode->FBHeight = 2; // 480
            mode->DPHeight = 2; // 480
            break;
        case 0x51: // 1080i
            display_width  = 1920;
            display_height = 1080;
            display_xoff   =  236;
            display_yoff   =   38;
            mode->vck      =    1;
            mode->FBHeight = 4; // 960
            mode->DPHeight = 4; // 960
            break;
        default:
            // Unsupported mode
            return;
    }

    if (mode->interlace == 1 && mode->ffmd == 1) {
        // interlaced FRAME mode uses half height framebuffer
        // 960 -> 480
        // 480 -> 240
        mode->FBHeight /= 2;
    }

    if ((mode->mode == 0x02 || mode->mode == 0x03) && mode->interlace == 0) {
        // non-interlaced PAL/NTSC video mode is only half the height
        mode->FBHeight /= 2; // 480 -> 240
        mode->DPHeight /= 2; // 480 -> 240
        display_height /= 2; // 480 -> 240
        display_yoff   /= 2;
    }

    mode->x_center_vck = (display_xoff + (display_width  / 2)) * mode->vck;
    mode->y_center     =  display_yoff + (display_height / 2);
}

static void update_scaling(struct gsm_state *pstate)
{
    // Get center positions
    update_scaling_center(&pstate->game);
    update_scaling_center(&pstate->gsm);

    // Multiplication factors assume the mimimum video mode of 240p/288p or 480i/576i FRAME mode:
    //   WidthMul  x1 = 640
    //   HeightMul x1 = 224 (240p) / 256 (288p)
    if (pstate->GsmVideoMode == EECORE_GSM_VMODE_FP1) {
        // 240p/288p mode
        pstate->MAGHMul = 1; // 640 * 1 = 640
    } else if (pstate->GsmVideoMode == EECORE_GSM_VMODE_FP2) {
        // 480p/576p mode
        pstate->MAGHMul = 1; // 640 * 1 = 640
    } else if (pstate->GsmVideoMode == EECORE_GSM_VMODE_1080I_X1) {
        // 1080i mode
        pstate->MAGHMul = 1; // 640 * 1 = 640
        pstate->gsm.FBHeight /= 2;
        pstate->gsm.DPHeight /= 2;
    } else if (pstate->GsmVideoMode == EECORE_GSM_VMODE_1080I_X2) {
        // 1080i mode
        pstate->MAGHMul = 2; // 640 * 2 = 1280
    } else if (pstate->GsmVideoMode == EECORE_GSM_VMODE_1080I_X3) {
        // 1080i mode
        pstate->MAGHMul = 3; // 640 * 3 = 1920
    }

    // How much larger/smaller is the framebuffer
    if (pstate->game.FBHeight > pstate->gsm.FBHeight) {
        pstate->FBMul = 1;
        pstate->FBDiv = pstate->game.FBHeight / pstate->gsm.FBHeight;
    } else {
        pstate->FBMul = pstate->gsm.FBHeight / pstate->game.FBHeight;
        pstate->FBDiv = 1;
    }
    // How much larger/smaller is the display
    if (pstate->game.DPHeight > pstate->gsm.DPHeight) {
        pstate->DPMul = 1;
        pstate->DPDiv = pstate->game.DPHeight / pstate->gsm.DPHeight;
    } else {
        pstate->DPMul = pstate->gsm.DPHeight / pstate->game.DPHeight;
        pstate->DPDiv = 1;
    }
    pstate->VCKDiv = pstate->game.vck / pstate->gsm.vck;
}

static inline void gsm_arm(struct gsm_state *pstate)
{
    // For FIELD flipping we need to also set a breakpoint for reading (NULD: not in capture-only mode)
    u32 dre = pstate->GsmCompMode != EECORE_GSM_COMP_NONE && pstate->GsmVideoMode != EECORE_GSM_VMODE_NONE ? EE_BPC_DRE : 0;
    // NULD: with UNHOOK SetGsCrt is not hooked, so the BIOS's own writes must not trap: the game's (user mode) only
    u32 dke = pstate->flags & EECORE_FLAG_UNHOOK ? 0 : EE_BPC_DKE;
    _ee_enable_bpc(dre | EE_BPC_DWE | EE_BPC_DUE | dke);
}

/*
 * Exception Level 2 handler
 *   Status.ERL = 1
 *   kuseg region is unmapped uncached !!! - 2048MiB, offset 0
 *   kseg0 region is unmapped cached       -  512MiB, offset 0x80000000
 *   kseg1 region is unmapped uncached     -  512MiB, offset 0xA0000000
 *
 *   Things to watch out for:
 *   - code is compiled for: useg   !FIXME! for now just don't use global data in this function.
 *   - code runs in:         kseg0
 *   - stack located at:     kseg0
 */
void el2_c_handler(ee_registers_t *regs)
{
    struct gsm_state *pstate = _TO_KSEG0(&state);
    u32 cause = _ee_mfc0(EE_COP0_Cause);
    u32 epc   = _ee_mfc0(EE_COP0_ErrorEPC);
    int bd    = (cause & EE_CAUSE_BD2) != 0;

    // Disable breakpoint while handling GS registers
    u32 bpc_save = _ee_disable_bpc();

    // Decode the instruction, and the branch whose delay slot it is in
    const u32 *code = (const u32 *)(epc & 0x80000000 ? epc : epc & 0x1fffffff); // kuseg is unmapped here
    gsm_access_t a;
    u32 new_pc = epc + 4, link = 0;
    if (M_EE_GET_CAUSE_EXC2(cause) != EE_EXC2_DBG || !gsm_access(code[bd], &a) ||
        (bd && !gsm_branch(epc, code[0], regs, code[0] >> 26 == 0x11 ? _ee_cfc1_r31() : 0, &new_pc, &link))) {
        if (pstate->GsmVideoMode != EECORE_GSM_VMODE_NONE)
            BGERROR(COLOR_FUNC_GSM, 2);
        // NULD: capture only: nothing changed yet, so the CPU runs it again, with the breakpoints off until GSM_Capture
        pstate->lost = 1;
        return;
    }
    if (link)
        GPR(regs, link) = (s32)(epc + 8);

    u32 rt   = (code[bd] >> 16) & 31;
    u32 addr = ((u32)GPR(regs, (code[bd] >> 21) & 31) + (s16)code[bd]) & 0x1fffffff & (a.size == 16 ? ~15 : ~0);
    vu64 *reg = (void *)gsm_kseg1(addr & ~7);

    if (!a.store) {
        u64 v = *reg;
        if ((addr & ~7) == (u32)GS_REG_CSR) {
            // Emulate field flipping
            u32 VSINT = (v >> 3) & 1;
            u32 FIELD_emu = (v >> 13) & 1;

            if (pstate->GsmCompMode == EECORE_GSM_COMP_1) {
                //
                // mode 1: FIELD flips at VSYNC interrupt with forced ACK
                //
                if (VSINT == 1) {
                    pstate->VSINTCount++;
                    // ACK the VSYNC interrupt
                    // Normally the game would do this!
                    *reg = (1 << 3);
                }
                FIELD_emu = pstate->VSINTCount & 1;
            } else if (pstate->GsmCompMode == EECORE_GSM_COMP_2) {
                //
                // mode 2: FIELD flips at VSYNC interrupt rising edge
                //
                if (VSINT == 1 && pstate->VSINTPrev == 0) {
                    pstate->VSINTCount++;
                }
                FIELD_emu = pstate->VSINTCount & 1;
            } else if (pstate->GsmCompMode == EECORE_GSM_COMP_3) {
                //
                // mode 3: invert FIELD
                //
                //FIELD_emu = !FIELD_emu;
            }

            // Insert emulated FIELD bit
            v = (v & ~(1ull<<13)) | FIELD_emu << 13;
            // Store old value
            pstate->VSINTPrev = VSINT;
        }
        if (rt) {
            GPR(regs, rt) = gsm_extract(v, addr, &a);
            if (a.size == 16) // lq: a register has no upper half
                (&GPR(regs, rt))[1] = 0;
        }
    } else {
        u64 val = GPR(regs, rt), *last = NULL, *shown = NULL;
        int gsm = pstate->GsmVideoMode != EECORE_GSM_VMODE_NONE; // else capture only
        switch (addr & ~7) {
            case (u32)GS_REG_PMODE:    last = &pstate->last_pmode; break;
            case (u32)GS_REG_SMODE2:   last = &pstate->last_smode2; break;
            case (u32)GS_REG_DISPFB1:  last = &pstate->last_dispfb1; break;
            case (u32)GS_REG_DISPFB2:  last = &pstate->last_dispfb2; break;
            case (u32)GS_REG_DISPLAY1: last = shown = &pstate->last_display1; break;
            case (u32)GS_REG_DISPLAY2: last = shown = &pstate->last_display2; break;
            case (u32)GS_REG_BGCOLOR:  last = &pstate->last_bgcolor; break;
            case (u32)GS_REG_CSR:
                // Detect ACK of VSINT interrupt
                if (gsm_merge(0, val, addr, a.size) & (1 << 3))
                    pstate->VSINTPrev = 0;
                break;
        }
        if (last)
            *last = gsm_merge(*last, val, addr, a.size);
        if (last == &pstate->last_dispfb1 || last == &pstate->last_dispfb2)
            pstate->fresh = 1;

        if (gsm && shown) {
            *reg = mod_DISPLAY(pstate, *shown);
        } else if (gsm && last == &pstate->last_smode2) {
            // Store game requested mode
            pstate->game.interlace = (*last     ) & 1; // Switching modes is only possible using SetGsCrt ???
            pstate->game.ffmd      = (*last >> 1) & 1;
            if (pstate->game.interlace == 1) {
                pstate->gsm.ffmd = pstate->game.ffmd;
            }
            update_scaling(pstate);
            // Re-process last DISPLAY register writes
            if (pstate->last_display1 != 0)
                *GS_REG_DISPLAY1 = mod_DISPLAY(pstate, pstate->last_display1);
            if (pstate->last_display2 != 0)
                *GS_REG_DISPLAY2 = mod_DISPLAY(pstate, pstate->last_display2);

            *reg = GS_SET_SMODE2(pstate->gsm.interlace, pstate->gsm.ffmd, 0);
        } else if (a.size >= 8) // as the game wrote it, in its own width
            *reg = val;
        else if (a.size == 4)
            *(vu32 *)(void *)gsm_kseg1(addr) = val;
        else if (a.size == 2)
            *(vu16 *)(void *)gsm_kseg1(addr) = val;
        else
            *(vu8 *)(void *)gsm_kseg1(addr) = val;
    }

    // Make sure data is written to RAM
    _mem_barrier();

    // Restore breakpoints
    _ee_enable_bpc(bpc_save);

    _ee_mtc0(EE_COP0_ErrorEPC, new_pc);
    _ee_sync_p();
}

/*
 * Kernel replacement function
 *
 *   Things to watch out for:
 *   - code is compiled for: useg   !FIXME! for now just don't use global data in this function.
 *   - code runs in:         kseg0
 *   - stack located at:     kseg0
 */
static void hook_SetGsCrt(short int interlace, short int mode, short int ffmd)
{
    struct gsm_state *pstate = _TO_KSEG0(&state);

    //printf("%s(%d, 0x%x, %d)\n", __FUNCTION__, interlace, mode, ffmd);

    // Set game state
    pstate->game.interlace = interlace;
    pstate->game.ffmd      = ffmd;
    pstate->game.mode      = mode;

    // Set GSM state (default game state)
    pstate->gsm = pstate->game;

    // NULD: capture only: every mode reaches the BIOS as it came in, also the ones GSM does not handle (an in-game
    // 480p switch), with the breakpoints off: trapped, the BIOS's writes lost the picture (launcher issue 87)
    if (pstate->GsmVideoMode == EECORE_GSM_VMODE_NONE) {
        _ee_disable_bpc();
        pstate->org_SetGsCrt(interlace, mode, ffmd);
        pstate->last_smode2 = GS_SET_SMODE2(interlace, ffmd, 0); // what the BIOS just wrote
        if (!pstate->off)
            gsm_arm(pstate);
        return;
    }

    // Only NTSC(2) and PAL(3) modes are supported
    if ((pstate->game.mode != 2) && (pstate->game.mode != 3))
        return;
    
    // Set GSM state
    if (pstate->GsmVideoMode == EECORE_GSM_VMODE_FP1) {
        // 240p/288p non-interlaced FRAME mode -> no change
        // 480i/576i     interlaced FRAME mode -> 240p/288p (can look ugly if it was true interlaced)
        // 480i/576i     interlaced FIELD mode -> no change
        if (pstate->game.interlace == 1 && pstate->game.ffmd == 1) {
            pstate->gsm.interlace = 0; // non-interlaced
            pstate->gsm.ffmd      = 1; // FRAME mode
        }
    } else if (pstate->GsmVideoMode == EECORE_GSM_VMODE_FP2) {
        // 240p/288p non-interlaced FRAME mode -> 480p/576p (line-double)
        // 480i/576i     interlaced FRAME mode -> 480p/576p (line-double, can look ugly if it was true interlaced)
        // 480i/576i     interlaced FIELD mode -> 480p/576p (show all lines! output quality x2!)
        pstate->gsm.interlace = 0; // non-interlaced
        pstate->gsm.ffmd      = 1; // FRAME mode
        if (pstate->game.mode == 2) {
            pstate->gsm.mode = 0x50; // 480p
        } else {
            pstate->gsm.mode = 0x53; // 576p
        }
    } else if (pstate->GsmVideoMode == EECORE_GSM_VMODE_1080I_X1 ||
               pstate->GsmVideoMode == EECORE_GSM_VMODE_1080I_X2 ||
               pstate->GsmVideoMode == EECORE_GSM_VMODE_1080I_X3) {
        // 240p/288p non-interlaced FRAME mode -> 1080i FRAME (line 4x)
        // 480i/576i     interlaced FRAME mode -> 1080i FRAME (line 4x, can look ugly if it was true interlaced)
        // 480i/576i     interlaced FIELD mode -> 1080i FIELD (line 2x, output quality x2!)
        pstate->gsm.interlace = 1; // interlaced
        pstate->gsm.ffmd      = pstate->game.ffmd; // keep game setting
        pstate->gsm.mode      = 0x51; // 1080i
    }

    update_scaling(pstate);

    // Set GSM video mode (without triggering a breakpoint)
    _ee_disable_bpc();
    if (pstate->gsm.mode == 0x53 && (pstate->flags & EECORE_FLAG_GSM_NO_576P)) {
        // Pre-DECKARD: BIOS doesn't support 576p (mode 0x53)
        // Set mode to 480p to configure DVE and most CRTC register correctly
        // Then manually set the minimum needed register to 576p mode
        pstate->org_SetGsCrt(pstate->gsm.interlace, 0x50, pstate->gsm.ffmd);
        *GS_REG_SYNCH1 = 0x000402E02003C827ULL;
        *GS_REG_SYNCH2 = 0x000000000019CA67ULL;
        *GS_REG_SYNCHV = 0x00A9000002700005ULL;
    } else {
        // All other cases: let the BIOS set the mode, then fix up CRTC where needed.
        pstate->org_SetGsCrt(pstate->gsm.interlace, pstate->gsm.mode, pstate->gsm.ffmd);
    }

    // Enable breakpoints
    gsm_arm(pstate);
}

void EnableGSM(void)
{
    struct gsm_state *pstate = &state;
    vu32 *v_debug = (vu32 *)0x80000100;

    pstate->GsmVideoMode = eec.GsmVideoMode;
    pstate->GsmCompMode  = eec.GsmCompMode;
    pstate->flags        = eec.flags;

    if (pstate->flags & EECORE_FLAG_UNHOOK) { // NULD: capture only, whatever -gsm says
        pstate->GsmVideoMode = EECORE_GSM_VMODE_NONE;
        pstate->GsmCompMode  = EECORE_GSM_COMP_NONE;
        pstate->last_smode2  = 3; // the BIOS's value is not seen: interlaced FRAME, the smallest buffer (menu.c)
    } else { // Hook SetGsCrt
        pstate->org_SetGsCrt = GetSyscallHandler(__NR_SetGsCrt);
        SetSyscall(__NR_SetGsCrt, (void *)(((u32)(hook_SetGsCrt) & ~0xE0000000) | 0x80000000));
    }

    // Make sure no exceptions are generated
    _ee_disable_bpc();

    // Install level 2 exception handler
    ee_kmode_enter();
    v_debug[0] = MAKE_J((int)el2_asm_handler);
    v_debug[1] = NOP;
    ee_kmode_exit();
    FlushCache(WRITEBACK_DCACHE);
    FlushCache(INVALIDATE_ICACHE);

    // Set breakpoint for:
    //   0x12000000 = GS_REG_PMODE    (unwanted)
    //   0x12000020 = GS_REG_SMODE2   (write only)
    //   0x12000080 = GS_REG_DISPLAY1 (write only)
    //   0x120000a0 = GS_REG_DISPLAY2 (write only)
    //   0x12001000 = GS_REG_CSR      (read / write) - only when FIELD flipping
    //   0x12001080 = GS_REG_SIGLBLID (unwanted)     - only when FIELD flipping
    //   0x1fffff5f = mask
    //   0x1fffef5f = mask + CSR
    _ee_mtdab(0x12000000);
    if (pstate->GsmCompMode != EECORE_GSM_COMP_NONE) {
        // For FIELD flipping we need to also set a breakpoint for CSR register
        _ee_mtdabm(0x1fffef0f); // ORBIT: was 0x1fffef5f
    } else {
        _ee_mtdabm(0x1fffff0f); // ORBIT: was 0x1fffff5f
    }
    if (pstate->GsmVideoMode == EECORE_GSM_VMODE_NONE) // NULD: capture from the start, not from the first SetGsCrt
        gsm_arm(pstate);
}

void DisableGSM(void)
{
    struct gsm_state *pstate = &state;

    // Make sure no exceptions are generated
    _ee_disable_bpc();
    // Restore syscalls
    if (pstate->org_SetGsCrt != NULL) // NULD: only if EnableGSM ran
        SetSyscall(__NR_SetGsCrt, pstate->org_SetGsCrt);
}

// NULD: igr.c, every VBLANK. Capture only: the breakpoints are on from the boot to the first VBLANK here, then only
// while a box waits (want): with them on all the time Tekken 5's intro froze on the console
void GSM_Capture(int want)
{
    if (state.GsmVideoMode != EECORE_GSM_VMODE_NONE || !eec.IgrMenuCombo) // no menu: no handler installed either
        return;
    if (!want && state.wait && !(state.fresh && state.last_pmode))
        state.wait--, want = 1;
    if (!want) {
        _ee_disable_bpc();
        state.off = 1, state.wait = 0;
    } else if (state.off || state.lost) {
        if (state.off)
            state.fresh = 0;
        state.off = state.lost = 0;
        gsm_arm(&state);
    }
}

// The VBLANK handler runs before the game does (IGR_Boot): capture until it set its display up, 10 s at most
void GSM_Restart(void)
{
    if (state.GsmVideoMode != EECORE_GSM_VMODE_NONE || !eec.IgrMenuCombo)
        return;
    state.last_dispfb1 = state.last_dispfb2 = state.last_pmode = state.last_display1 = state.last_display2 = 0;
    state.fresh = state.off = state.lost = 0, state.wait = 600;
    gsm_arm(&state);
}

// the shown frame is known as of now. A game that writes DISPFB once, at its start, gets the beam menu
int GSM_Fresh(void) { return state.fresh || state.GsmVideoMode != EECORE_GSM_VMODE_NONE; }

int GSM_Captures(void) { return (state.last_dispfb1 | state.last_dispfb2) != 0; } // NULD: a shown frame was seen

// ORBIT: the game's latest writes (0 = not seen yet): DISPFB1, DISPFB2, PMODE, DISPLAY1, DISPLAY2, SMODE2, BGCOLOR
void GSM_GetDisplay(u64 out[7])
{
    out[0] = state.last_dispfb1;
    out[1] = state.last_dispfb2;
    out[2] = state.last_pmode;
    out[3] = state.last_display1;
    out[4] = state.last_display2;
    out[5] = state.last_smode2;
    out[6] = state.last_bgcolor;
}
