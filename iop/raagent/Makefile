# NULD: RetroAchievements agent (phase 16b). Two builds of agent.c:
#   make           raagent.irx, on Neutrino's smap + ministack (games from udpfs, which load those anyway)
#   make RANET=1   ranet.irx, with its own minimal SMAP driver and UDP (every other source: no smap / ministack)
ifeq ($(RANET),1)
IOP_CFLAGS += -mno-check-zero-division -DRANET
IOP_OBJS = agent.o net_smap.o
IOP_BIN = ranet.irx
else
IOP_CFLAGS += -mno-check-zero-division -I../smap/include -I../ministack/include
IOP_OBJS = agent.o main.o
endif

include ../Rules.make
