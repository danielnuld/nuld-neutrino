/*
  main.c - raagent.irx's backend (agent.h): UDP through Neutrino's smap + ministack. For games from udpfs, whose
  bsd-udpfs config loads those two anyway; every other source uses ranet.irx (net_smap.c), which needs neither.
*/

#include <sysmem.h>
#include <sysclib.h>
#include "smap.h"
#include "ministack_udp.h"
#include "agent.h"

typedef struct {
    eth_header_t eth;
    ip_header_t ip;
    udp_header_t udp;
    uint8_t payload[];
} __attribute__((packed, aligned(4))) ra_pkt_t;

static ra_pkt_t *pkt;
static udp_socket_t *sock;
static uint32_t client;

static int rx_handler(udp_socket_t *s, void *arg, const uint8_t *hdr, uint16_t hdr_len) // smap receive context
{
    uint32_t w[9];
    char *t = (char *)w + 2;
    (void)s, (void)arg;
    // the payload starts at 42 (ETH + IP + UDP), but the SMAP RX FIFO is read in 32-bit words: from 42 the console
    // returned the bytes from 40 (PCSX2 honoured 42), so RAO1 never matched there. Read from 40, the tag at byte 2.
    // No further than the datagram (UDP length, frame bytes 38-39) and 32 bytes: "RAU1 <id> <points>" fits
    int len = hdr_len >= 40 ? (hdr[38] << 8 | hdr[39]) - 8 : 4, n = len + 2 > 32 ? 32 : (len + 2 + 3) & ~3;
    smap_fifo_read(40, w, n < 8 ? 8 : n);
    agent_rx(t, len < 30 ? len : 30);
    return -1; // done with the frame: smap moves the RX FIFO read pointer past it
}

int net_init(uint32_t srv_ip, const char *me, uint32_t payload_max)
{
    (void)me;
    client = srv_ip;
    pkt = AllocSysMemory(ALLOC_FIRST, sizeof(ra_pkt_t) + payload_max, NULL);
    sock = pkt == NULL ? NULL : udp_bind(AGENT_PORT, rx_handler, NULL);
    return sock == NULL ? -1 : 0;
}

void net_start(void) { udp_packet_init((udp_packet_t *)pkt, client, CLIENT_PORT); } // ARP for the client's MAC

uint8_t *net_payload(void) { return pkt->payload; }

void net_send(int len) { udp_packet_send(sock, (udp_packet_t *)pkt, len); }

void net_poll(void) {} // frames come through rx_handler, on smap's thread
