// Part of neutrino: the EE side without an SDK. See README.md.
#include <syscallnr.h>

    .set    noreorder

.macro SYSCALL name, number
    .section .text.\name, "ax", @progbits
    .p2align 3
    .globl  \name
    .type   \name, @function
\name:
    li      $3, \number
    syscall
    jr      $31
    nop
    .size   \name, . - \name
.endm

    SYSCALL LoadExecPS2, __NR_LoadExecPS2
    SYSCALL ExecPS2, __NR_ExecPS2
    SYSCALL AddDmacHandler, __NR_AddDmacHandler
    SYSCALL RemoveDmacHandler, __NR_RemoveDmacHandler
    SYSCALL _EnableDmac, __NR__EnableDmac
    SYSCALL _DisableDmac, __NR__DisableDmac
    SYSCALL GetThreadId, __NR_GetThreadId
    SYSCALL SleepThread, __NR_SleepThread
    SYSCALL AddIntcHandler, __NR_AddIntcHandler // NULD: the IGR's thread and VBLANK handler
    SYSCALL _EnableIntc, __NR__EnableIntc
    SYSCALL CreateThread, __NR_CreateThread
    SYSCALL StartThread, __NR_StartThread
    SYSCALL ChangeThreadPriority, __NR_ChangeThreadPriority
    SYSCALL SuspendThread, __NR_SuspendThread
    SYSCALL ResumeThread, __NR_ResumeThread
    SYSCALL _iWakeupThread, __NR__iWakeupThread
    SYSCALL ReferThreadStatus, __NR_ReferThreadStatus
    SYSCALL _iRotateThreadReadyQueue, __NR__iRotateThreadReadyQueue
    SYSCALL iSuspendThread, __NR_iSuspendThread
    SYSCALL iChangeThreadPriority, __NR_iChangeThreadPriority
    SYSCALL _iDisableIntc, __NR__iDisableIntc
    SYSCALL _iDisableDmac, __NR__iDisableDmac
    SYSCALL ResetEE, __NR_ResetEE
    SYSCALL iResetEE, __NR_iResetEE
    SYSCALL Exit, __NR_Exit
    SYSCALL _InitTLB, __NR__InitTLB
    SYSCALL CreateSema, __NR_CreateSema
    SYSCALL DeleteSema, __NR_DeleteSema
    SYSCALL iSignalSema, __NR_iSignalSema
    SYSCALL WaitSema, __NR_WaitSema
    SYSCALL FlushCache, __NR_FlushCache
    SYSCALL SifStopDma, __NR_SifStopDma
    SYSCALL SetSyscall, __NR_SetSyscall
    SYSCALL _print, __NR__print
    SYSCALL SifDmaStat, __NR_SifDmaStat
    SYSCALL iSifDmaStat, __NR_iSifDmaStat
    SYSCALL SifSetDma, __NR_SifSetDma
    SYSCALL iSifSetDma, __NR_iSifSetDma
    SYSCALL SifSetDChain, __NR_SifSetDChain
    SYSCALL iSifSetDChain, __NR_iSifSetDChain
    SYSCALL SifSetReg, __NR_SifSetReg
    SYSCALL SifGetReg, __NR_SifGetReg
