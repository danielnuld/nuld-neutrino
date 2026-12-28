// Part of neutrino: the EE side without an SDK. See README.md.
// Numbers of the BIOS's system calls. Negative: from an interrupt handler.
#ifndef SYSCALLNR_H
#define SYSCALLNR_H

#define __NR_ResetEE          0x01 // NULD
#define __NR_iResetEE         (-0x01) // NULD
#define __NR_SetGsCrt         0x02
#define __NR_Exit             0x04 // NULD
#define __NR_LoadExecPS2      0x06
#define __NR_ExecPS2          0x07
#define __NR_AddDmacHandler   0x12
#define __NR_RemoveDmacHandler 0x13
#define __NR_AddIntcHandler   0x10 // NULD: the IGR's (igr.c)
#define __NR__EnableIntc      0x14
#define __NR__EnableDmac      0x16
#define __NR__DisableDmac     0x17
#define __NR__iDisableIntc    (-0x1b) // NULD
#define __NR__iDisableDmac    (-0x1d) // NULD
#define __NR_CreateThread     0x20 // NULD
#define __NR_StartThread      0x22 // NULD
#define __NR_ChangeThreadPriority 0x29 // NULD
#define __NR_iChangeThreadPriority (-0x2a) // NULD
#define __NR_GetThreadId      0x2f
#define __NR_ReferThreadStatus 0x30 // NULD
#define __NR__iRotateThreadReadyQueue (-0x2c) // NULD
#define __NR_SleepThread      0x32
#define __NR__iWakeupThread   (-0x34) // NULD
#define __NR_SuspendThread    0x37 // NULD
#define __NR_iSuspendThread   (-0x38) // NULD
#define __NR_ResumeThread     0x39 // NULD
#define __NR_SetupThread      0x3c
#define __NR_CreateSema       0x40
#define __NR_DeleteSema       0x41
#define __NR_iSignalSema      (-0x43)
#define __NR_WaitSema         0x44
#define __NR_FlushCache       0x64
#define __NR_SifStopDma       0x6b
#define __NR_SetSyscall       0x74
#define __NR__print           0x75
#define __NR_SifDmaStat       0x76
#define __NR_iSifDmaStat      (-0x76) // NULD: ra.c, from the VBLANK handler
#define __NR_SifSetDma        0x77
#define __NR_iSifSetDma       (-0x77)
#define __NR_SifSetDChain     0x78
#define __NR_iSifSetDChain    (-0x78)
#define __NR_SifSetReg        0x79
#define __NR_SifGetReg        0x7a
#define __NR__InitTLB         0x82 // NULD

#endif
