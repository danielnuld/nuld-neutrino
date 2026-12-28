#ifndef EECORE_CONFIG_H
#define EECORE_CONFIG_H


#include <stdint.h>

#include "module_config.h"

// Pointer to IRX module in hidden EE RAM area
typedef struct
{
    const void *ptr;
    unsigned int size;

    unsigned int arg_len;
    const char *args;
} irxptr_t;

// Table pointing to all IRX modules
typedef struct
{
    irxptr_t *modules;
    int count;
} irxtab_t;

// Compatibility flags
#define EECORE_FLAG_UNHOOK      (1<<0) // Unhook syscalls, keep value the same as in asm.S!
#define EECORE_FLAG_DBC         (1<<1) // Debug colors
#define EECORE_FLAG_GSM_NO_576P (1<<2) // GSM: BIOS < 2.10 = no 576p support
#define EECORE_FLAG_LOGO_PATCH  (1<<3) // PS2LOGO: apply region patch (console region ≠ game region)
#define EECORE_FLAG_LOGO_PAL    (1<<4) // PS2LOGO: force PAL mode (only meaningful if LOGO_PATCH set)

enum EECORE_GSM_VMODE
{
    EECORE_GSM_VMODE_NONE = 0,
    EECORE_GSM_VMODE_FP1, // 240p/288p
    EECORE_GSM_VMODE_FP2, // 480p/576p
    EECORE_GSM_VMODE_1080I_X1, // 1080i x1
    EECORE_GSM_VMODE_1080I_X2, // 1080i x2
    EECORE_GSM_VMODE_1080I_X3, // 1080i x3
};

enum EECORE_GSM_COMP_MODE
{
    EECORE_GSM_COMP_NONE = 0,
    EECORE_GSM_COMP_1, // Compatibility mode 1
    EECORE_GSM_COMP_2, // Compatibility mode 2
    EECORE_GSM_COMP_3, // Compatibility mode 3
};

// Interface to loader
#define EEC_MOD_CHECKSUM_COUNT 32
struct ee_core_data
{
    // Magic number to find
    uint32_t magic;

    uint32_t flags;
    uint32_t iop_rm[3];
    char GameID[12];

    enum EECORE_GSM_VMODE GsmVideoMode;
    enum EECORE_GSM_COMP_MODE GsmCompMode;

    int *CheatList;

    void *ModStorageStart;
    void *ModStorageEnd;
    // Checksums for modules at: 0x95000 - 0xb5000 = 128KiB
    uint32_t mod_checksum_4k[EEC_MOD_CHECKSUM_COUNT];

    // ORBIT: In Game Reset (0 = off). libpad button masks (PAD_* bits), and the ELF to return to
    uint16_t IgrExitCombo;
    uint16_t IgrOffCombo;
    char IgrExitPath[64];
    uint16_t IgrMenuCombo; // phase 13: opens the in-game menu
    // ORBIT phase 16b: achievements telemetry (ra.c), the watch block in module storage; RaMbox NULL = off
    uint32_t *RaWatch;
    uint32_t RaCount;
    uint32_t RaBytes;
    uint8_t *RaMbox;
    // NULD phase 19: titles for the unlock notice, EEC_RA_TITLE bytes each (u32 id, title + NUL)
    uint8_t *RaTitles;
    uint32_t RaTitleCount;
    // ORBIT phase 18: the in-game menu's language
    uint8_t IgrLang; // 0 Spanish, 1 English, 2 Portuguese
    // NULD route C prototype: a compiled achievement set (rac.h) and its state, in module storage; NULL = off
    uint8_t *RacBlob;
    uint8_t *RacState;
    uint8_t *RaSave; // its unlocks (struct ra_save, ra_save.h), next to them
} __attribute__((packed, aligned(4)));

#define EEC_RA_TITLE 32 // NULD phase 19: one notice title in the watch list's tail, or the compiled set's: there the
                        // title takes up to 26 characters and a NUL, and the last byte is the points
#define EEC_RA_TITLES_MAGIC 0x4C544152 // "RATL": the tail's last word, after its count

extern struct ee_core_data eec;


#endif
