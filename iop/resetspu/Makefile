# resetspu.irx: Open PS2 Loader modules/iopcore/resetspu (AFL-3.0), with interrupt handlers. NULD: run by the IGR after the IOP
# reset, it stops the game's SPU2 DMA, which otherwise hangs the BIOS's CLEARSPU when OSDSYS starts. Embedded in
# ee_core (ee/ee_core/src/resetspu_irx.S)
IOP_OBJS = resetspu.o

include ../Rules.make
