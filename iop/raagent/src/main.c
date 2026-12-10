/*
  raagent.irx - RetroAchievements agent for the NULD fork of Neutrino (phase 16b), on Neutrino's ministack.

  Loaded into the game by the launcher's -cfg=ra (smap, ministack ip=<ps2 ip>, raagent srv=<client> me=<ps2 ip>);
  the loader appends mbox=<hex>, the EE mailbox in module storage, and nb=<bytes>, the watch list's values. The
  agent announces the console to xeRAbora's client (RAP1 until RAO1); once the client answers it DMAs the address
  of its snapshot buffer into mailbox[0], and ee_core (ra.c) then DMAs one snapshot per frame into that buffer. The
  agent sends every new, untorn snapshot as an RA15 packet and a heartbeat (RAH1) every ten seconds. Wire format:
  xeRAbora protocol/PROTOCOL.md and OPL modules/network/raudp (AFL-3.0): fixed-width text fields, "id=" last, the
  values after it.

  Memory: the snapshot buffer and the packet are allocated for the list's size (nb=), not for the largest list.
  The module is loaded again after every IOP reset the game makes, and its .bss is then not zero (cdvdman_emu's
  is_zso, 2026-12-10): every static is set in _start.
*/

#include <irx.h>
#include <loadcore.h>
#include <thbase.h>
#include <intrman.h>
#include <sifman.h>
#include <sysmem.h>
#include <sysclib.h>
#include <stdio.h>
#include "smap.h"
#include "ministack_udp.h"
#include "ra_snap.h"

IRX_ID("raagent", 1, 1);

#define CLIENT_PORT 18194
#define AGENT_PORT  18195
#define PAYLOAD     1472 // 1500 MTU - IP - UDP
#define HEAD_MAX    256  // the RA15 text header fits in this
#define AGENT_BYTES (PAYLOAD - HEAD_MAX) // values in one packet; the loader caps the list to it

typedef struct {
    eth_header_t eth;
    ip_header_t ip;
    udp_header_t udp;
    uint8_t payload[];
} __attribute__((packed, aligned(4))) ra_pkt_t;

static ra_pkt_t *pkt;  // headers + HEAD_MAX + nb
static uint8_t *snap;  // RA_SNAP_TOTAL_FOR(nb), ee_core DMAs here
static uint32_t nb;    // bytes of values in a snapshot
static udp_socket_t *sock;
static uint32_t srv_ip, mbox;
static char me[16];
static volatile int answered;
static uint32_t rx, sent, torn;
static volatile uint32_t note_n, note_id, note_pts; // phase 19: unlocks the client announced (RAU1)

// the RA15 header, built once per game id; then only its numbers change (sprintf cost ~0.1 ms of IOP a frame)
static int head_len;
static char head_id[16];
static uint16_t at_seq, at_sz, at_sq, at_ds, at_bad, at_n, at_vb, at_rc, at_fc;

static uint32_t parse_ip(const char *s)
{
    uint32_t ip = 0, part = 0;
    for (; *s; s++)
        if (*s == '.')
            ip = ip << 8 | part, part = 0;
        else
            part = part * 10 + (*s - '0');
    return ip << 8 | part;
}

static uint32_t num(const char **p)
{
    uint32_t v = 0;
    while (**p == ' ')
        (*p)++;
    while (**p >= '0' && **p <= '9')
        v = v * 10 + *(*p)++ - '0';
    return v;
}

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
    t[len < 30 ? len : 30] = 0;
    rx++;
    if (!strncmp(t, "RAO1", 4))
        answered = 1;
    else if (!strncmp(t, "RAU1 ", 5)) { // repeats of one unlock: shown once
        const char *p = t + 5;
        uint32_t id = num(&p), pts = num(&p);
        if (id != 0 && id != note_id)
            note_id = id, note_pts = pts, note_n++;
    }
    return -1; // done with the frame: smap moves the RX FIFO read pointer past it
}

static void send_text(const char *t)
{
    int n = strlen(t);
    memcpy(pkt->payload, t, n);
    head_len = 0; // the RA15 header template shares the payload: built again for the next snapshot
    udp_packet_send(sock, (udp_packet_t *)pkt, n);
}

static void __attribute__((noinline)) put_dec(int at, uint32_t v, int w) // w digits of v (mod 10^w) at payload[at]
{
    char *p = (char *)pkt->payload + at + w;
    while (w--)
        *--p = '0' + v % 10, v /= 10;
}

static uint16_t field(const char *h, const char *key) // where key's digits start in the header template
{
    return (uint16_t)(strstr(h, key) - h + strlen(key));
}

static void __attribute__((noinline)) build_head(const char *id)
{
    char *h = (char *)pkt->payload;
    head_len = sprintf(h,
                       "RA15 seq=000000 sz=0000 us=00000 mx=00000 rxq=000 fail=000000 err=+000 sk=000000 lk=0000 "
                       "sq=000000 ds=000000 bad=0000 n=0000 vb=0000 pt=0 np=1 rc=0000000 fc=0000000 id=%s ",
                       id);
    at_seq = field(h, "RA15 seq="), at_sz = field(h, " sz="), at_sq = field(h, " sq="), at_ds = field(h, " ds=");
    at_bad = field(h, " bad="), at_n = field(h, " n="), at_vb = field(h, " vb="), at_rc = field(h, " rc=");
    at_fc = field(h, " fc=");
    strcpy(head_id, id);
}

// the header is written in place, then the values are copied straight after it; the trailer check after the copy
// tells a snapshot ee_core overwrote meanwhile (the packet is then not sent)
static uint32_t pkt_seq; // RA15 packets sent, as the client's seq=

static int send_snapshot(const volatile struct ra_snap *s, uint32_t sq)
{
    char id[16];
    int i;
    for (i = 0; i < 15; i++) { // the serial padded with '~' (serials hold '_')
        char c = s->game_id[i];
        id[i] = c >= 0x20 && c < 0x7f ? c : '~';
    }
    id[15] = 0;
    if (head_len == 0 || strcmp(id, head_id))
        build_head(id);
    memcpy(pkt->payload + head_len, snap + RA_SNAP_HDR, nb);
    if (*(volatile uint32_t *)(snap + RA_SNAP_TRAILER_OFF(nb)) != sq || s->seq != sq) // overwritten mid-copy
        return 0;
    put_dec(at_seq, pkt_seq++, 6);
    put_dec(at_sz, head_len + nb, 4);
    put_dec(at_sq, sq, 6);
    put_dec(at_ds, s->dma_skip, 6);
    put_dec(at_bad, torn, 4);
    put_dec(at_n, s->count, 4);
    put_dec(at_vb, nb, 4);
    put_dec(at_rc, s->read_cycles > 9999999 ? 9999999 : s->read_cycles, 7);
    put_dec(at_fc, s->frame_cycles > 9999999 ? 9999999 : s->frame_cycles, 7);
    udp_packet_send(sock, (udp_packet_t *)pkt, head_len + nb);
    sent++;
    return 1;
}

// the mailbox (ra_snap.h): the snapshot buffer's address, then the unlock notices (count, achievement id, points)
static void mbox_write(void)
{
    static uint32_t word[4] __attribute__((aligned(16)));
    SifDmaTransfer_t d;
    int st;
    if (mbox == 0)
        return;
    word[0] = (uint32_t)snap, word[1] = note_n, word[2] = note_id, word[3] = note_pts;
    d.src = word, d.dest = (void *)mbox, d.size = 16, d.attr = 0;
    CpuSuspendIntr(&st);
    sceSifSetDma(&d, 1);
    CpuResumeIntr(st);
}

static void agent_thread(void *arg)
{
    const volatile struct ra_snap *s = (const volatile struct ra_snap *)snap;
    uint32_t last = 0, tick, note_sent = 0;
    char t[64];
    (void)arg;
    udp_packet_init((udp_packet_t *)pkt, srv_ip, CLIENT_PORT); // ARP for the client's MAC: a thread may wait
    // no client, no work: ee_core does not read or DMA anything until the mailbox has the buffer's address
    for (tick = 0; !answered; DelayThread(100 * 1000), tick++)
        if (tick % 10 == 0) // once a second
            sprintf(t, "RAP1 %s %d", me, AGENT_PORT), send_text(t);
    mbox_write(); // tell ee_core where to DMA the snapshots
    for (tick = 0;; DelayThread(8000), tick++) { // 8 ms: still catches every 16.7 ms snapshot once
        if (note_n != note_sent) // phase 19: an unlock for ee_core to show
            note_sent = note_n, mbox_write();
        if (tick % 1250 == 0) // ten seconds
            // the badge fields (unused, PROTOCOL.md) carry the agent's view, logged by the client: the snapshot
            // sequence in its buffer, the buffer's magic, the EE mailbox (0 = the loader placed no watch block)
            sprintf(t, "RAH1 %u %u %06u %08x %x", (unsigned)rx, (unsigned)note_n, (unsigned)(s->seq % 1000000),
                    (unsigned)s->magic, (unsigned)mbox), send_text(t);
        uint32_t sq = s->seq;
        if (s->magic != RA_SNAP_MAGIC || sq == last || s->bytes != nb)
            continue;
        if (send_snapshot(s, sq))
            last = sq;
        else
            torn++;
    }
}

int _start(int argc, char *argv[])
{
    iop_thread_t th;
    int i;
    // every static, as the .bss is not zero after the game's IOP reset (see the top)
    pkt = NULL, snap = NULL, sock = NULL, srv_ip = 0, mbox = 0, nb = AGENT_BYTES;
    answered = 0, rx = sent = torn = pkt_seq = 0, note_n = note_id = note_pts = 0, head_len = 0, head_id[0] = 0;
    strcpy(me, "0.0.0.0");
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "srv=", 4))
            srv_ip = parse_ip(argv[i] + 4);
        else if (!strncmp(argv[i], "me=", 3))
            strncpy(me, argv[i] + 3, sizeof(me) - 1);
        else if (!strncmp(argv[i], "mbox=", 5))
            mbox = strtoul(argv[i] + 5, NULL, 16);
        else if (!strncmp(argv[i], "nb=", 3))
            nb = strtoul(argv[i] + 3, NULL, 10);
    if (nb == 0 || nb > AGENT_BYTES)
        nb = AGENT_BYTES;
    snap = AllocSysMemory(ALLOC_FIRST, RA_SNAP_TOTAL_FOR(nb), NULL); // 256-byte aligned: a cache line for the DMA
    pkt  = AllocSysMemory(ALLOC_FIRST, sizeof(ra_pkt_t) + HEAD_MAX + nb, NULL);
    printf("raagent: client %08x, me %s, mailbox %08x, %u bytes, buffer %p\n", (unsigned)srv_ip, me, (unsigned)mbox,
           (unsigned)nb, snap);
    if (snap == NULL || pkt == NULL || srv_ip == 0 || (sock = udp_bind(AGENT_PORT, rx_handler, NULL)) == NULL)
        return MODULE_NO_RESIDENT_END;
    memset(snap, 0, RA_SNAP_TOTAL_FOR(nb));
    th.attr = TH_C;
    th.thread = agent_thread;
    th.priority = 0x50;
    th.stacksize = 0x800;
    th.option = 0;
    int tid = CreateThread(&th);
    if (tid < 0 || StartThread(tid, NULL) < 0)
        return MODULE_NO_RESIDENT_END;
    return MODULE_RESIDENT_END;
}
