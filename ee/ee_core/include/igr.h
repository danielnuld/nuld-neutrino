/*
  igr.h - In Game Reset for Neutrino (ORBIT launcher fork)

  Ported from Open PS2 Loader ee_core padhook.h:
  Copyright 2009-2010, Ifcaro, jimmikaelkael & Polo
  Copyright 2006-2008 Polo
  Licenced under Academic Free License version 3.0
*/

#ifndef IGR_H
#define IGR_H

#include <tamtypes.h>

#define PADOPEN_HOOK  0
#define PADOPEN_CHECK 1

extern int padOpen_hooked;

int Install_PadOpen_Hook(u32 mem_start, u32 mem_end, int mode);
int IGR_Enabled(void);
void IGR_Search(void); // no pad hook: look for the pad area in RAM from the VBLANK handler
void IGR_Start(void); // asm.S: the same, from before the game's first instruction
extern void *igr_entry;
u16 IGR_Buttons(void); // buttons held now (PAD_* bits), 0 while the pad is not stable
enum { MENU_CANCEL, MENU_REBOOT, MENU_OFF };
int Menu_Run(void);    // menu.c: runs over the paused game, returns the item chosen
void Notice_Run(u32 id, u32 points); // menu.c (phase 19): an achievement notice over the paused game, ~2.5 s
int Box_Drawable(void); // menu.c: the GS is idle, an image can go in now
int RA_OnVblank(int box); // ra.c (phase 16b): one telemetry snapshot, from the VBLANK handler; 1 = a new unlock
extern u32 ra_note_id, ra_note_points; // ra.c: the unlock RA_OnVblank reported

void RAC_OnVblank(void); // ra.c: NULD route C prototype
int RA_Saving(void); // ra.c: an unlock is on its way to the disk
void RA_IopReset(void);  // ra.c: before each IOP reset, the game's or ours

#endif
