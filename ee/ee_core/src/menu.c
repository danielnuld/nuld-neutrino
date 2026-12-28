/*
  menu.c - in-game menu for the ORBIT fork of Neutrino (phase 13): Reiniciar / Apagar / Cancelar over the paused game.

  The game's GS drawing state is write-only, so it is never touched: only image transfers. The menu is a solid panel
  rendered on the EE in the shown frame's own format and uploaded (host->local) through VIF1 DIRECT (PATH2) after
  FLUSHA, leaving the game's PATH3 mask alone (OPL unmasks it, but then reboots). The pixels under it are not saved:
  the game's next frames draw over it. Saving them took 16 KB, in ee_core (phase 13/17: its BSS then ended right under
  the stack at 0x94000) or in module storage (phase 18: USB games stopped booting on the console, #12).

  NULD: where the panel cannot go (the GS paths never idle, no shown frame captured, a format it cannot draw) the menu
  is painted with the beam instead: both read circuits off, so the screen is the background colour alone, and BGCOLOR
  changed in time with the scan. It needs neither VRAM nor the GIF.
*/

#include <kernel.h>
#include "eecore_config.h"
#include "ee_asm.h"
#include "igr.h"
#include "menu_font.h"
#include <gs_privileged.h>

// 1 = when no DISPFB was captured, draw into Black's frame (FBP 0, 640 wide, CT16S). Only for PCSX2, which has no
// data breakpoints: tools/build_neutrino.sh sets it with MENU_TEST=1. In a real game a guess could hit its textures
#ifndef MENU_TEST // NULD_TEST builds set it (ee_core Makefile)
#define MENU_TEST 0
#endif
// `make NULD_BEAM=1`: always the beam menu, to try it on a console
#ifndef NULD_BEAM
#define NULD_BEAM 0
#endif

void GSM_GetDisplay(u64 out[7]); // gsm_api.c (patch_neutrino.py step 5)

#define D1_CHCR   ((vu32 *)0x10009000)
#define D1_MADR   ((vu32 *)0x10009010)
#define D1_QWC    ((vu32 *)0x10009020)
#define D2_CHCR   ((vu32 *)0x1000a000)
#define D_CTRL    ((vu32 *)0x1000e000)
#define D_STAT    ((vu32 *)0x1000e010)
#define D_ENABLER ((vu32 *)0x1000f520)
#define D_ENABLEW ((vu32 *)0x1000f590)
#define GIF_STAT  ((vu32 *)0x10003020)
#define VIF1_STAT ((vu32 *)0x10003c00)
#define CHCR_STR  0x100
#define VIF_FQC   0x1f000000
#define GIF_BUSY  0x1f000c00 // FQC and APATH
// Idle for good, not between two parts of a transfer. VIF1: FQC, FDR (reading the GS back), VIS VFS VSS (stalled: on an
// i-bit whose interrupt the pause holds, or by the game), VGW, VEW (VU1 runs), VPS (inside a command). GIF: FQC, DIR,
// APATH, OPH, P1Q P2Q P3Q (a path waits), IP3 (PATH3 cut in an image), PSE (paused by GIF_CTRL). PATH3 masked with
// nothing queued (M3R, M3P) is idle: PATH2 goes through
#define VIF_NOT_IDLE 0x1f80070f
#define GIF_NOT_IDLE 0x1f001fe8

#define VIF_NOP          0
#define VIF_FLUSHA       (0x13 << 24)
#define VIF_DIRECT(n)    ((0x50 << 24) | (n))
#define GIFTAG(nloop, eop, flg, nreg) ((u64)(nloop) | (u64)(eop) << 15 | (u64)(flg) << 58 | (u64)(nreg) << 60)
#define GIF_AD    0xe
#define GS_BITBLTBUF 0x50
#define GS_TRXPOS    0x51
#define GS_TRXREG    0x52
#define GS_TRXDIR    0x53

#define PAD_START  0x0008
#define PAD_UP     0x0010
#define PAD_DOWN   0x0040
#define PAD_CIRCLE 0x2000
#define PAD_CROSS  0x4000

// 144 x 54: three items in the 5x7 font at 2x (12x16 cells), 17 px apart
#define BOX_W  144 // a multiple of 16: one line is whole qwords at 2, 3 and 4 bytes a pixel
#define BOX_H  54
#define TEXT_X 28
#define MARK_X 10
#define ROW_Y(i) (3 + (i) * 17) // a glyph's 8th row is blank: the last row clears the border
// phase 19: the achievement notice, two rows of 5x7 ASCII at 2x: "LOGRO DESBLOQUEADO  5 PTS" and the title
#define NOTE_CHARS 31
#define NOTE_W_MAX ((20 + NOTE_CHARS * 12 + 15) & ~15) // box_w is a multiple of 16 (see BOX_W)
#define NOTE_TICKS (5u * 147456000u) // 2.5 s of EE clock
// one line per upload, its packet on the IGR thread's stack (vram_write): not 3 KB of .bss in ee_core's region
#define PACKET_WORDS ((7 * 16 + NOTE_W_MAX * 4) / 4)
static u32 box_w, box_h, box_bp, box_bw, box_psm, box_x, box_y, box_bpc, box_done; // the box shown now
static int notice;
static char note_text[2][NOTE_CHARS + 1];

#define label labels[eec.IgrLang < 3 ? eec.IgrLang : 0]

// NULD colours (R, G, B): panel, border (the acid accent), item, selected item
static const u8 rgb[4][3] = {{12, 14, 18}, {200, 255, 46}, {138, 145, 156}, {230, 232, 236}};
enum { C_PANEL, C_BORDER, C_ITEM, C_SEL };

// no new press for this long: resume the game (an 8BitDo adapter is not read while paused, #11)
#define IDLE_TICKS (10u * 294912000u) // COP0 Count runs at the EE clock: 10 s

static inline u32 ticks(void) { u32 t; asm volatile("mfc0 %0, $9" : "=r"(t)); return t; }

static int bpp; // bytes per pixel of the shown frame: 4 (CT32), 3 (CT24), 2 (CT16 / CT16S)
static int sel;

#define WAIT_TICKS (50u * 294912u) // 50 ms: as long as any wait for the hardware lasts

static int wait_clear(vu32 *reg, u32 bits) // bounded: a stuck path must not hang the pause forever
{
    u32 t0 = ticks();
    while (*reg & bits)
        if (ticks() - t0 > WAIT_TICKS)
            return 0;
    return 1;
}

static int vif1_send(void *p, u32 qwc) // 0: it never ended (the DMAC is off for this channel): taken back
{
    FlushCache(0);
    *D1_QWC = qwc;
    *D1_MADR = (u32)p;
    *D1_CHCR = 0x101; // from memory, normal mode, start
    asm volatile("sync.l");
    if (wait_clear(D1_CHCR, CHCR_STR))
        return 1;
    u32 en = *D_ENABLER; // STR may only be cleared by hand with the DMAC suspended
    *D_ENABLEW = en | 0x10000;
    *D1_CHCR = 0;
    *D_ENABLEW = en;
    return 0;
}

// VIF codes + GIF A+D setup for an upload (host -> local) of data_qw qwords; returns the qwords written at p
static u32 xfer_setup(u32 *p, u64 bitbltbuf, u32 x, u32 y, u32 w, u32 h, u32 data_qw)
{
    u64 *q = (u64 *)(p + 4);
    p[0] = VIF_NOP;
    p[1] = VIF_NOP; // no MSKPATH3: the game's PATH3 mask is its own state (its GIF DMA is idle; FLUSHA waits)
    p[2] = VIF_FLUSHA;
    p[3] = VIF_DIRECT(6 + data_qw); // qwords after the DIRECT code
    q[0] = GIFTAG(4, 0, 0, 1);
    q[1] = GIF_AD;
    q[2] = bitbltbuf;
    q[3] = GS_BITBLTBUF;
    q[4] = (u64)x << 32 | (u64)y << 48; // TRXPOS: destination
    q[5] = GS_TRXPOS;
    q[6] = (u64)w | (u64)h << 32;
    q[7] = GS_TRXREG;
    q[8] = 0; // host -> local
    q[9] = GS_TRXDIR;
    q[10] = GIFTAG(data_qw, 1, 2, 0); // IMAGE
    q[11] = 0;
    return 7;
}

static int ascii_pixel(const char *s, u32 x, u32 y) // a string at 2x, (x, y) relative to its top left
{
    if (y >= 16)
        return 0;
    for (; *s; s++, x -= 12)
        if (x < 12) {
            u32 c = (u8)*s - 32, cx = x / 2, cy = y / 2;
            return c < 64 && cx < 5 && cy < 7 && (font[c][cx] >> cy & 1);
        }
    return 0;
}

static int notice_colour(u32 x, u32 y)
{
    if (x == 0 || y == 0 || x == box_w - 1 || y == box_h - 1)
        return C_BORDER;
    for (int i = 0; i < 2; i++)
        if (x >= 10 && ascii_pixel(note_text[i], x - 10, y - ROW_Y(i)))
            return i ? C_SEL : C_BORDER;
    return C_PANEL;
}

static int menu_colour(u32 x, u32 y)
{
    if (notice)
        return notice_colour(x, y);
    if (x == 0 || y == 0 || x == BOX_W - 1 || y == BOX_H - 1)
        return C_BORDER;
    for (int i = 0; i < M_ITEMS; i++) {
        u32 ty = y - ROW_Y(i);
        if (ty >= 16)
            continue;
        if (i == sel && x >= MARK_X && ascii_pixel(">", x - MARK_X, ty))
            return C_SEL;
        if (x >= TEXT_X && ascii_pixel(label[i], x - TEXT_X, ty))
            return i == sel ? C_SEL : C_ITEM;
    }
    return C_PANEL;
}

static void render_line(u8 *d, u32 y) // box line y into d
{
    for (u32 x = 0; x < box_w; x++, d += bpp) {
        const u8 *c = rgb[menu_colour(x, y)];
        if (bpp == 2) {
            u32 p = c[0] >> 3 | (c[1] >> 3) << 5 | (c[2] >> 3) << 10 | 0x8000;
            d[0] = p, d[1] = p >> 8;
        } else {
            d[0] = c[0], d[1] = c[1], d[2] = c[2];
            if (bpp == 4)
                d[3] = 0x80;
        }
    }
}

static int vram_write(void) // on the IGR thread (IGR_STACK_SIZE): the packet is ~1.7 KB of its stack
{
    u32 packet[PACKET_WORDS] __attribute__((aligned(64)));
    u32 chcr = *D1_CHCR, madr = *D1_MADR, qwc = *D1_QWC;
    u32 line = box_w * bpp, qw = line / 16;
    int ok = 1;
    for (u32 y = 0; ok && y < box_h; y++) {
        u32 n = xfer_setup(packet, (u64)box_bp << 32 | (u64)box_bw << 48 | (u64)box_psm << 56, box_x, box_y + y,
                           box_w, 1, qw);
        render_line((u8 *)(packet + n * 4), y);
        ok = vif1_send(packet, n + qw);
    }
    *D1_MADR = madr;
    *D1_QWC = qwc; // what a stuck upload left would go out before the game's next chain
    *D1_CHCR = chcr;
    asm volatile("sync.l");
    return ok;
}

// no transfer of the game's to the GS under way (its paths idle), the DMAC runs, and stall control (D_CTRL STD) does not
// hold channel 1
int Box_Drawable(void)
{
    return !(*D1_CHCR & CHCR_STR) && !(*D2_CHCR & CHCR_STR) && !(*VIF1_STAT & VIF_NOT_IDLE) &&
           !(*GIF_STAT & GIF_NOT_IDLE) && (*D_CTRL & 1) && (*D_CTRL & 0xc0) != 0x40 && !(*D_ENABLER & 0x10000);
}

// box_w x box_h over the shown frame, centred (top: near its top). 0 when it cannot be drawn. The game is paused: what
// its DMA had left to do ends in a few ms, or never does (it waits for an interrupt or for the game's next step)
static int box_open(int top)
{
    u64 gs[7]; // DISPFB1, DISPFB2, PMODE, DISPLAY1, DISPLAY2, SMODE2, BGCOLOR
    for (u32 t0 = ticks(); !Box_Drawable();)
        if (ticks() - t0 > WAIT_TICKS)
            return 0;
    GSM_GetDisplay(gs);
    if (gs[2] && !(gs[2] & 3)) // both circuits off: the frame is not on screen
        return 0;
    int c1 = gs[2] ? gs[2] & 1 : gs[0] != 0; // circuit 1 first, as the PCRTC shows it on top
    u64 fb = c1 ? gs[0] : gs[1], disp = c1 ? gs[3] : gs[4];
#if MENU_TEST
    if (!fb)
        fb = 10 << 9 | 10 << 15;
#endif
    u32 psm = (fb >> 15) & 0x1f;
    bpp = psm == 0 ? 4 : psm == 1 ? 3 : (psm == 2 || psm == 10) ? 2 : 0;
    if (!fb || !bpp)
        return 0; // no DISPFB seen (GSM unhooked), or a format the menu cannot draw

    u32 bw = (fb >> 9) & 0x3f;
    u32 w = bw * 64, h = 224; // frame lines shown: DISPLAY height over its vertical magnification
    if (disp)
        h = (((u32)(disp >> 44) & 0x7ff) + 1) / (((u32)(disp >> 27) & 3) + 1); // u32: a u64 divide pulls 6 KB of libgcc
    if ((gs[5] & 3) == 3) // interlaced FRAME mode: the buffer holds one field, half the lines
        h /= 2;
    if (w < box_w || h < box_h) // it would spill out of the frame
        return 0;
    box_bp = (fb & 0x1ff) * 32, box_bw = bw, box_psm = psm;
    box_x = ((fb >> 32) & 0x7ff) + (w - box_w) / 2;
    box_y = ((fb >> 43) & 0x7ff) + (top && h > box_h + 32 ? 16 : (h - box_h) / 2);

    box_bpc = _ee_disable_bpc(); // our own register accesses must not trap into GSM
    // the game's own transfers are over now; a channel 1 completion it has not handled yet stays for its handler
    box_done = *D_STAT & 2;
    return 1;
}

static void box_close(void)
{
    // DMA done is not the end: the VIF1 FIFO and the GIF may still be moving our image
    wait_clear(VIF1_STAT, VIF_FQC);
    wait_clear(GIF_STAT, GIF_BUSY);
    // our VIF1 transfers flagged channel 1 done; left set, the game's VIF1 handler would run for a transfer it never
    // started. Write 1 clears it (the mask bits stay)
    if (!box_done)
        *D_STAT = 2;
    _ee_enable_bpc(box_bpc);
}

// ---- The beam menu ----
// Each item is a band across the whole screen, the selected one in the accent colour, so it reads even if the text's
// horizontal timing is off. Positions are parts of a field and of a line, both measured: any video mode
#define BEAM_TOP   28 // % of the field from its VSYNC to the first band
#define BEAM_BAND  15 // % of the field: a band
#define BEAM_LEFT  27 // % of the line from its HSYNC to the text. The picture is ~9-16 % to 96-98 %
#define BEAM_WIDTH 62 // % of the line: BEAM_COLS columns
#define BEAM_RGB(c) (rgb[c][0] | rgb[c][1] << 8 | rgb[c][2] << 16)
#define CSR_HSINT 4
#define CSR_VSINT 8

static u32 beam_line, beam_lines; // EE cycles a line, x256; lines a field

static u32 csr_edge(u32 bit) // waits for the next HSYNC / VSYNC; its time (odd), 0 if there is none
{
    u32 t0 = ticks();
    *GS_REG_CSR = bit; // clears this flag only
    asm volatile("sync.l");
    while (!(*GS_REG_CSR & bit))
        if (ticks() - t0 > WAIT_TICKS)
            return 0;
    return ticks() | 1;
}

static void beam_close(void) // the game's PMODE and BGCOLOR back (write only: as captured)
{
    u64 gs[7];
    GSM_GetDisplay(gs);
    *GS_REG_BGCOLOR = gs[6];
    // PMODE never seen: the circuits whose DISPFB was (one at least: beam_open), blended as Sony's libgraph does
    *GS_REG_PMODE = gs[2] ? gs[2] : gs[0] ? 0xff65 | (gs[1] ? 2 : 0) : 0x66;
    _ee_enable_bpc(box_bpc);
}

static int beam_open(void) // 0: no sync signals, so no picture either, or nothing captured to give the picture back with
{
    u32 v, h = 1, t = 0;
    u64 gs[7];
    GSM_GetDisplay(gs);
    if (!(gs[0] | gs[1] | gs[2]))
        return 0;
    box_bpc = _ee_disable_bpc();
    *GS_REG_PMODE = 0;
    int en = DIntr(); // the SIF's interrupts would stretch a line
    v = csr_edge(CSR_VSINT);
    for (int i = 0; h && i < 64; i++) // past the vertical blank
        h = csr_edge(CSR_HSINT);
    for (int i = 0; h && i < 128; i++)
        t = csr_edge(CSR_HSINT);
    beam_line = (t - h) * 2; // 128 lines, x256
    t = csr_edge(CSR_VSINT);
    if (en)
        EIntr();
    beam_lines = beam_line < 256 * 1000 ? 0 : ((t - v) << 4) / (beam_line >> 4);
    if (v && h && t && beam_lines >= 200) // a field has 262 lines or more
        return 1;
    beam_close();
    return 0;
}

static inline void wait_until(u32 t) { while ((s32)(ticks() - t) < 0); }

static void beam_field(void) // paints one field, then leaves the rest of it for the SIF and the pad
{
    u64 rows[M_ITEMS][7];
    for (int i = 0; i < M_ITEMS; i++)
        for (int r = 0; r < 7; r++)
            rows[i][r] = beam_row(label[i], r);
    u32 band = beam_lines * BEAM_BAND / 100, px = band / 8, top = (band - px * 7) / 2; // px lines a font row
    u32 y = beam_lines * BEAM_TOP / 100, left = (beam_line >> 8) * BEAM_LEFT / 100;
    u32 col = (beam_line >> 8) * BEAM_WIDTH / (100 * BEAM_COLS);

    int en = DIntr();
    csr_edge(CSR_VSINT);
    *GS_REG_BGCOLOR = BEAM_RGB(C_PANEL);
    u32 t0 = csr_edge(CSR_HSINT); // one HSYNC a field: the picture may shift a little, but its verticals stay straight
    for (int i = 0; t0 && i < M_ITEMS; i++) {
        u32 paper = i == sel ? BEAM_RGB(C_BORDER) : 0x383028, ink = i == sel ? BEAM_RGB(C_PANEL) : BEAM_RGB(C_SEL);
        for (u32 l = 0; l < band; l++, y++) {
            u32 t = t0 + (y * beam_line >> 8), r = (l - top) / px; // y * beam_line: a field is < 2^24 cycles
            wait_until(t);
            if (l < px / 2 + 1) { // a gap between bands
                *GS_REG_BGCOLOR = BEAM_RGB(C_PANEL);
                continue;
            }
            *GS_REG_BGCOLOR = paper;
            if (r >= 7) // also above the text: l - top wraps
                continue;
            u64 bits = rows[i][r];
            u32 lit = 0;
            for (t += left; bits || lit; bits >>= 1, t += col)
                if (lit != (u32)(bits & 1)) {
                    lit ^= 1;
                    wait_until(t);
                    *GS_REG_BGCOLOR = lit ? ink : paper;
                }
        }
    }
    if (t0)
        wait_until(t0 + (y * beam_line >> 8));
    *GS_REG_BGCOLOR = BEAM_RGB(C_PANEL);
    if (en)
        EIntr();
}

// The game is paused by the caller. Returns MENU_CANCEL, MENU_REBOOT or MENU_OFF
int Menu_Run(void)
{
    int panel, draw = 1;
    box_w = BOX_W, box_h = BOX_H;
    panel = !NULD_BEAM && box_open(0);
    if (!panel && !beam_open())
        return MENU_CANCEL;

    sel = M_CANCEL;
    u16 held = IGR_Buttons(), now; // the combo is still held: only new presses count
    u32 last = ticks();
    for (;;) {
        if (!panel)
            beam_field();
        else if (draw && !vram_write()) { // the upload stuck: the beam goes on from here
            box_close();
            panel = 0;
            if (!beam_open())
                return MENU_CANCEL;
        }
        draw = 0;
        now = IGR_Buttons();
        u16 pressed = now & ~held;
        if (now != held)
            last = ticks();
        held = now;
        if (ticks() - last > IDLE_TICKS) { // the pad says nothing (or is stuck): give the game back
            sel = M_CANCEL;
            break;
        }
        if (pressed & (PAD_UP | PAD_DOWN)) {
            sel = (sel + (pressed & PAD_UP ? M_ITEMS - 1 : 1)) % M_ITEMS;
            draw = 1;
        } else if (pressed & (PAD_CIRCLE | PAD_START)) {
            sel = M_CANCEL;
            break;
        } else if (pressed & PAD_CROSS)
            break;
    }
    for (last = ticks(); IGR_Buttons() && ticks() - last < IDLE_TICKS;) // the game must not see the closing button
        ;
    if (panel)
        box_close();
    else
        beam_close();
    return sel == M_REBOOT ? MENU_REBOOT : sel == M_OFF ? MENU_OFF : MENU_CANCEL;
}

static u32 put(char *d, u32 n, const char *s) // s at d[n] (bounded by note_text's rows); the new length
{
    while (*s && n < NOTE_CHARS)
        d[n++] = *s++;
    d[n] = 0;
    return n;
}

// phase 19: an unlock over the paused game for ~2.5 s, its title from the launcher's list (in module storage)
void Notice_Run(u32 id, u32 points)
{
    char num[8], *q = num + sizeof(num);
    *--q = 0;
    do
        *--q = '0' + points % 10;
    while ((points /= 10) && q > num);
    u32 n = put(note_text[0], 0, eec.IgrLang == 1 ? "ACHIEVEMENT UNLOCKED  " : eec.IgrLang == 2 ? "CONQUISTA DESBLOQUEADA  " : "LOGRO DESBLOQUEADO  ");
    n = put(note_text[0], put(note_text[0], n, q), " PTS");
    u32 m = 0;
    note_text[1][0] = 0;
    for (u32 i = 0; i < eec.RaTitleCount; i++)
        if (*(u32 *)(eec.RaTitles + i * EEC_RA_TITLE) == id)
            m = put(note_text[1], 0, (const char *)eec.RaTitles + i * EEC_RA_TITLE + 4);
    box_w = (20 + 12 * (n > m ? n : m) + 15) & ~15; // whole qwords per line at 2, 3 and 4 bytes a pixel
    box_h = m ? 40 : 22;                         // two rows, or the first only
    notice = 1;
    if (box_open(1)) { // else not shown: never the beam, which blacks the game out
        if (vram_write())
            for (u32 t0 = ticks(); ticks() - t0 < NOTE_TICKS;)
                ;
        box_close();
    }
    notice = 0;
}
