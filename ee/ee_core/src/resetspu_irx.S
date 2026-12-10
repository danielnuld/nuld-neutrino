// NULD: iop/resetspu's module, embedded for the IGR (igr.c), as ps2sdk's bin2c names it
    .section .rodata.resetspu_irx, "a"
    .globl  resetspu_irx
    .p2align 4
resetspu_irx:
    .incbin RESETSPU_IRX
resetspu_irx_end:
    .p2align 2
    .globl  size_resetspu_irx
size_resetspu_irx:
    .word   resetspu_irx_end - resetspu_irx
