/*
  agent.h - the RetroAchievements agent's protocol side (agent.c), shared by its two network backends:
    main.c     raagent.irx, on Neutrino's smap + ministack (games from udpfs, which load those anyway)
    net_smap.c ranet.irx, its own minimal SMAP driver and UDP (every other source: ~8 KB less IOP RAM)
*/
#ifndef AGENT_H
#define AGENT_H

#include <stdint.h>

#define CLIENT_PORT 18194
#define AGENT_PORT  18195
#define PAYLOAD     1472 // 1500 MTU - IP - UDP
#define HEAD_MAX    256  // the RA15 text header fits in this
#define AGENT_BYTES (PAYLOAD - HEAD_MAX) // values in one packet; the loader caps the list to it

// the backend
int net_init(uint32_t srv_ip, const char *me, uint32_t payload_max); // _start: the packet for payload_max bytes
void net_start(void);    // in the agent's thread, before anything is sent (link, the client's MAC)
uint8_t *net_payload(void); // the outgoing packet's UDP payload
void net_send(int len);  // send len bytes of the payload to the client's CLIENT_PORT
void net_poll(void);     // hand what arrived to agent_rx (a no-op where frames come by callback)

// the agent
void agent_rx(const char *t, int len); // a datagram for AGENT_PORT, its first bytes (up to 30)

#endif
