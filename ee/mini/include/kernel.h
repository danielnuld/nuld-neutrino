// Part of neutrino: the EE side without an SDK. See README.md.
#ifndef KERNEL_H
#define KERNEL_H

#include <tamtypes.h>

#define UNCACHED_SEG(x) ((void *)((u32)(x) | 0x20000000))

// FlushCache
#define WRITEBACK_DCACHE  0
#define INVALIDATE_ICACHE 2

#define DMAC_SIF0 5

typedef struct
{
    int count;
    int max_count;
    int init_count;
    int wait_threads;
    u32 attr;
    u32 option;
} ee_sema_t;

// NULD: a thread, as the BIOS takes it (CreateThread)
typedef struct
{
    int status;
    void *func;
    void *stack;
    int stack_size;
    void *gp_reg;
    int initial_priority;
    int current_priority;
    u32 attr;
    u32 option;
} ee_thread_t;

#define INTC_VBLANK_S 2
#define INTC_VBLANK_E 3

// The BIOS's system calls
void LoadExecPS2(const char *filename, int argc, char **argv) __attribute__((noreturn));
int ExecPS2(void *entry, void *gp, int argc, char **argv);
int AddDmacHandler(int channel, int (*handler)(int channel), int next);
int RemoveDmacHandler(int channel, int id);
int _EnableDmac(int channel);
int _DisableDmac(int channel);
int GetThreadId(void);
int SleepThread(void);
int CreateSema(ee_sema_t *sema);
int DeleteSema(int id);
int iSignalSema(int id);
int WaitSema(int id);
void FlushCache(int operation);
void SetSyscall(int number, void *handler);
void _print(const char *fmt, ...);
// NULD: the IGR's thread and VBLANK handler (igr.c)
int AddIntcHandler(int cause, int (*handler)(int cause), int next);
int _EnableIntc(int cause);
int CreateThread(ee_thread_t *thread);
int StartThread(int id, void *arg);
int ChangeThreadPriority(int id, int priority);
int SuspendThread(int id);
int ResumeThread(int id);
int _iWakeupThread(int id);
int iSuspendThread(int id);
int ReferThreadStatus(int id, void *info); // info: 12 words, [1] the thread's function; > 0 if the thread exists
int _iRotateThreadReadyQueue(int priority);
int iChangeThreadPriority(int id, int priority);
int _iDisableIntc(int cause);
int _iDisableDmac(int channel);
#define iDisableIntc _iDisableIntc // from a handler: interrupts are already off
#define iDisableDmac _iDisableDmac
void ResetEE(u32 init_bitfield);
void iResetEE(u32 init_bitfield); // NULD: from an interrupt handler
void Exit(int code) __attribute__((noreturn));
int _InitTLB(void);
// ponytail: the BIOS's own TLB reset; kernels 1.00/1.01 (SCPH-10000/15000) lack it, ps2sdk patches one in
#define InitTLB() ((void)_InitTLB())
#define INTC_SBUS 1
#define iWakeupThread _iWakeupThread // from a handler, never on the running thread (SCE's hack not needed)
#define ExitHandler() __asm__ __volatile__("sync\n\tei" : : : "memory") // stores before it stay before it

// Interrupts: DIntr returns if they were enabled
int DIntr(void);
int EIntr(void);
int EnableDmac(int channel);
#define DI() __asm__ volatile("di\n\tsync.p" : : : "memory")
#define EI() __asm__ volatile("ei" : : : "memory")
int DisableDmac(int channel);
int EnableIntc(int cause); // NULD

// Write back and invalidate the data cache's lines: [start, end]
void SyncDCache(void *start, void *end);

// The handler of a system call, from the BIOS's table
void *GetSyscallHandler(int number);

static inline u32 ee_get_status(void)
{
    u32 status;
    __asm__ volatile("mfc0 %0, $12" : "=r"(status));
    return status;
}

static inline void ee_set_status(u32 status)
{
    __asm__ volatile("mtc0 %0, $12\n\tsync.p" : : "r"(status) : "memory");
}

// Kernel mode and back to user mode, with interrupts disabled
static inline void ee_kmode_enter(void) { ee_set_status(ee_get_status() & ~0x18); }
static inline void ee_kmode_exit(void) { ee_set_status(ee_get_status() | 0x10); }

static inline void nopdelay(void)
{
    for (int i = 0x100000; i > 0; i--)
        __asm__ volatile("nop\n\tnop\n\tnop\n\tnop\n\tnop");
}

#endif
