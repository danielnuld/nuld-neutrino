# NULD: RetroAchievements agent (phase 16b). Three builds of agent.c:
#   make                raagent.irx, on Neutrino's smap + ministack (games from udpfs, which load those anyway)
#   make RANET=1        ranet.irx, its own minimal SMAP driver and UDP, and no dev9 either (USB, MX4SIO, MMCE)
#   make RANET=1 D9=1   ranet_d9.irx, the same on the dev9 module (games from the HDD, which loads dev9 for ATA)
ifeq ($(RANET),1)
IOP_CFLAGS += -mno-check-zero-division -DRANET $(if $(filter 1,$(D9)),,-DRANET_DEV9)
IOP_OBJS = agent.o net_smap.o
IOP_BIN = $(if $(filter 1,$(D9)),ranet_d9.irx,ranet.irx)
else
IOP_CFLAGS += -mno-check-zero-division -I../smap/include -I../ministack/include
IOP_OBJS = agent.o main.o
endif

include ../Rules.make
