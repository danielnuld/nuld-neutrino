/*
  net_smap.c - ranet.irx's backend (agent.h): the agent's own network, for every game source but udpfs.

  Replaces smap.irx + ministack.irx + their threads with what the agent needs: one UDP destination (the client),
  one UDP port to receive on, ARP to find the client's MAC and to answer for our IP. No interrupt thread: the
  agent's thread polls the receive descriptors (every 8 ms while sending, 100 ms before the client answers) and
  sends from its own buffer. The hardware setup, the PHY negotiation and the TX path are Neutrino's smap (iop/smap,
  from ps2sdk's smap, AFL-3.0) cut down; dev9 (dev9_hidden) still powers the expansion bay and moves the DMA.
*/

#include <defs.h>
#include <dev9.h>
#include <dmacman.h>
#include <intrman.h>
#include <sysmem.h>
#include <sysclib.h>
#include <thbase.h>
#include <stdio.h>
#include <smapregs.h>
#include <speedregs.h>
#include "agent.h"

#define SMAP_ALL_INTR (SMAP_INTR_EMAC3 | SMAP_INTR_RXEND | SMAP_INTR_TXEND | SMAP_INTR_RXDNV | SMAP_INTR_TXDNV)

#ifdef RANET_DEV9
/*
  ranet.irx: no dev9 module either. Only for the expansion bay (CXD9611: every fat with the network adapter and
  every slim) already powered: the launcher just used the network to ask the client, and neither its net_down nor
  Neutrino's IOP reboot powers it off. What dev9's expbay_init and dev9_init then do (iop/dev9/src/ps2dev9.c) is
  done here: the SSBUS timings, the DEV9 DMA channel, all SPEED interrupts off, the MAC from the EEPROM. The DMA is
  dev9DmaTransfer without its lock: nothing else uses the device. The game's DEV9.IRX and its users stay faked by
  fakemod (the launcher's ra.toml carries i_dev9_hidden's [[fake]] entries).
  ponytail: an unpowered bay (or a PCMCIA CXD9566, SCPH-10000..18000) means no achievements rather than a copy of
  dev9's power-on and SMAP self test; the launcher picks ranet_d9.irx + dev9 there
*/
#include <dev9regs.h>
#undef dev9GetEEPROM   // dev9.h maps them to the module's SCE names: here they are ours
#undef dev9DmaTransfer

static int has_dvr;

static int dev9_up(void)
{
    USE_DEV9_REGS;
    USE_SPD_REGS;
    int st;
    if ((DEV9_REG(DEV9_R_REV) & 0xf0) != 0x30 || !(DEV9_REG(DEV9_R_POWER) & 0x04))
        return -1;
    _sw(0x51011, 0xbf801420); // SSBUS timings, as expbay_init
    _sw(0xe01a3043, 0xbf801418);
    _sw(0xef1a3043, 0xbf80141c);
    has_dvr = (SPD_REG16(SPD_R_REV_3) & SPD_CAPS_DVR) != 0;
    CpuSuspendIntr(&st);
    dmac_set_dpcr2(dmac_get_dpcr2() | 0x80); // the DEV9 DMAC channel
    CpuResumeIntr(st);
    DEV9_REG(DEV9_R_1464) = 0x103 & 0x3f; // dev9_set_stat(0x103)
    SPD_REG16(SPD_R_INTR_MASK) = 0;      // dev9IntrDisable(0xffff): we poll
    DEV9_REG(DEV9_R_1466) = 0;
    return 0;
}

static int dev9GetEEPROM(u16 *ee) // read_eeprom_data: the MAC address and its checksum, bit by bit
{
    USE_SPD_REGS;
    int i, j, res = -1;
    SPD_REG8(SPD_R_PIO_DIR) = 0xe0 | (has_dvr ? 7 : 1);
    DelayThread(1);
    SPD_REG8(SPD_R_PIO_DATA) = 0x80;
    DelayThread(1);
    for (i = 0; i < 2; i++) {
        SPD_REG8(SPD_R_PIO_DATA) = 0xa0;
        DelayThread(1);
        SPD_REG8(SPD_R_PIO_DATA) = 0xe0;
        DelayThread(1);
    }
    for (i = 0; i < 7; i++) {
        SPD_REG8(SPD_R_PIO_DATA) = 0x80;
        DelayThread(1);
        SPD_REG8(SPD_R_PIO_DATA) = 0xc0;
        DelayThread(1);
    }
    SPD_REG8(SPD_R_PIO_DATA) = 0xc0;
    DelayThread(1);
    if (!(SPD_REG8(SPD_R_PIO_DATA) & 0x10)) {
        DelayThread(1);
        SPD_REG8(SPD_R_PIO_DATA) = 0x80;
        DelayThread(1);
        for (i = 0; i < 4; i++)
            for (ee[i] = 0, j = 15; j >= 0; j--) {
                SPD_REG8(SPD_R_PIO_DATA) = 0xc0;
                DelayThread(1);
                if (SPD_REG8(SPD_R_PIO_DATA) & 0x10)
                    ee[i] |= 1 << j;
                SPD_REG8(SPD_R_PIO_DATA) = 0x80;
                DelayThread(1);
            }
        res = 0;
    }
    SPD_REG8(SPD_R_PIO_DATA) = 0;
    DelayThread(1);
    SPD_REG8(SPD_R_PIO_DIR) = has_dvr ? 7 : 1;
    SPD_REG8(SPD_R_PIO_DATA) = 1; // the LED off (dev9LEDCtl(0); bit 0 on a DVR model too)
    return res;
}

static void dma_pre(int bcr, int dir);
static void dma_post(int bcr, int dir);

static int dev9DmaTransfer(int device, void *buf, int bcr, int dir) // device 1 (SMAP), no lock: the only user
{
    USE_SPD_REGS;
    volatile iop_dmac_chan_t *ch = (iop_dmac_chan_t *)DEV9_DMAC_BASE;
    int st;
    (void)device;
    SPD_REG16(SPD_R_DMA_CTRL) = SPD_REG16(SPD_R_REV_1) < 17 ? 1 | 0x04 : 1 | 0x06;
    dma_pre(bcr, dir);
    ch->madr = (u32)buf;
    CpuSuspendIntr(&st);
    ch->bcr = bcr;
    ch->chcr = DMAC_CHCR_30 | DMAC_CHCR_TR | DMAC_CHCR_CO | (dir & DMAC_CHCR_DR);
    CpuResumeIntr(st);
    while (ch->chcr & DMAC_CHCR_TR)
        ;
    dma_post(bcr, dir);
    return 0;
}
#endif

typedef struct {
    uint8_t dst[6], src[6];
    uint16_t type;
    uint8_t vhl, tos;
    uint16_t len, id, frag;
    uint8_t ttl, proto;
    uint16_t csum;
    uint8_t ip_src[4], ip_dst[4];
    uint16_t sport, dport, ulen, ucsum;
    uint8_t payload[];
} __attribute__((packed, aligned(4))) frame_t; // 42 bytes before the payload

static frame_t *pkt; // the one outgoing frame
static uint8_t my_mac[6], srv_mac[6];
static uint32_t my_ip, srv_ip;
static int srv_known, poll_n;
static uint32_t tx_space;
static uint8_t tx_bd_i, tx_done_i, tx_n, rx_bd_i;

static inline uint16_t be16(uint16_t v) { return v << 8 | v >> 8; }
static void put_ip(uint8_t *d, uint32_t ip) { d[0] = ip >> 24, d[1] = ip >> 16, d[2] = ip >> 8, d[3] = ip; }
static uint32_t get_ip(const uint8_t *s) { return (uint32_t)s[0] << 24 | s[1] << 16 | s[2] << 8 | s[3]; }

// ---- PHY (smap.c InitPHY, without its verbose output and stop flag) ----

static void phy_write(unsigned int reg, u16 value)
{
    USE_SMAP_EMAC3_REGS;
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_STA_CTRL, (reg & SMAP_E3_PHY_REG_ADDR_MSK) | SMAP_E3_PHY_WRITE |
                     ((SMAP_DsPHYTER_ADDRESS & SMAP_E3_PHY_ADDR_MSK) << SMAP_E3_PHY_ADDR_BITSFT) | (u32)value << SMAP_E3_PHY_DATA_BITSFT);
    for (int i = 0; i < 100 && !(SMAP_EMAC3_GET32(SMAP_R_EMAC3_STA_CTRL) & SMAP_E3_PHY_OP_COMP); i++)
        DelayThread(1000);
}

static u16 phy_read(unsigned int reg)
{
    USE_SMAP_EMAC3_REGS;
    u32 v;
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_STA_CTRL, (reg & SMAP_E3_PHY_REG_ADDR_MSK) | SMAP_E3_PHY_READ |
                     ((SMAP_DsPHYTER_ADDRESS & SMAP_E3_PHY_ADDR_MSK) << SMAP_E3_PHY_ADDR_BITSFT));
    for (int i = 0; i < 100; i++) {
        if ((v = SMAP_EMAC3_GET32(SMAP_R_EMAC3_STA_CTRL)) & SMAP_E3_PHY_OP_COMP)
            return (u16)(v >> SMAP_E3_PHY_DATA_BITSFT);
        DelayThread(1000);
    }
    return 0;
}

static int link_wait(int tries, int us) // 1 once the PHY reports a link
{
    for (int i = 0; i < tries; i++) {
        if (phy_read(SMAP_DsPHYTER_BMSR) & SMAP_PHY_BMSR_LINK)
            return 1;
        DelayThread(us);
    }
    return 0;
}

static void phy_init(void)
{
    USE_SMAP_EMAC3_REGS;
    u16 r[6], v;
    u32 conf = 0x5E0, mode;
    int tries;

    phy_write(SMAP_DsPHYTER_BMCR, SMAP_PHY_BMCR_RST);
    for (int i = 0; i < 100 && (phy_read(SMAP_DsPHYTER_BMCR) & SMAP_PHY_BMCR_RST); i++)
        DelayThread(1000);
again:
    // advertise what the PHY can do, then auto-negotiate; three tries, then 100 and 10 Mbps half duplex by hand
    phy_write(SMAP_DsPHYTER_BMCR, 0);
    v = phy_read(SMAP_DsPHYTER_BMSR);
    if (!(v & 0x4000)) conf &= ~0x100u;
    if (!(v & 0x2000)) conf &= ~0x80u;
    if (!(v & 0x1000)) conf &= ~0x40u;
    if (!(v & 0x0800)) conf &= ~0x20u;
    phy_write(SMAP_DsPHYTER_ANAR, (conf & 0x5E0) | (phy_read(SMAP_DsPHYTER_ANAR) & 0x1F));
    phy_write(SMAP_DsPHYTER_BMCR, SMAP_PHY_BMCR_ANEN | SMAP_PHY_BMCR_RSAN);
    for (tries = 0; tries < 3; tries++) {
        DelayThread(3000000);
        v = phy_read(SMAP_DsPHYTER_BMSR);
        if ((v & (SMAP_PHY_BMSR_ANCP | 0x10)) == SMAP_PHY_BMSR_ANCP && link_wait(20, 200000))
            break;
        phy_write(SMAP_DsPHYTER_BMCR, SMAP_PHY_BMCR_ANEN | SMAP_PHY_BMCR_RSAN);
    }
    if (tries == 3) {
        phy_write(SMAP_DsPHYTER_BMCR, SMAP_PHY_BMCR_100M);
        DelayThread(1000000);
        if (!link_wait(30, 100000)) {
            phy_write(SMAP_DsPHYTER_BMCR, SMAP_PHY_BMCR_10M);
            DelayThread(1000000);
            if (!link_wait(30, 100000))
                goto again;
        }
    }
    for (int i = 0; i < 6; i++)
        r[i] = phy_read(i);
    // National Semiconductor DP83846A: its error counters, the 10 Mbps loopback and revision 0's fixups (smap.c)
    if (r[SMAP_DsPHYTER_PHYIDR1] == SMAP_PHY_IDR1_VAL && (r[SMAP_DsPHYTER_PHYIDR2] & SMAP_PHY_IDR2_MSK) == SMAP_PHY_IDR2_VAL) {
        phy_read(SMAP_DsPHYTER_FCSCR);
        phy_read(SMAP_DsPHYTER_RECR);
        DelayThread(500000);
        u16 fcscr = phy_read(SMAP_DsPHYTER_FCSCR), recr = phy_read(SMAP_DsPHYTER_RECR); // smap's order
        if (recr != 0 || fcscr >= 0x11) {
            phy_write(SMAP_DsPHYTER_BMCR, 0);
            link_wait(1000, 200000);
        }
        if ((r[SMAP_DsPHYTER_ANAR] & (SMAP_PHY_ANAR_TX_FD | SMAP_PHY_ANAR_TX | SMAP_PHY_ANAR_10_FD | SMAP_PHY_ANAR_10)) == SMAP_PHY_ANAR_10)
            phy_write(SMAP_DsPHYTER_10BTSCR, SMAP_PHY_10BTSCR_LOOPBACK_10_DIS | SMAP_PHY_10BTSCR_2);
        if ((r[SMAP_DsPHYTER_PHYIDR2] & SMAP_PHY_IDR2_REV_MSK) == 0) {
            phy_write(0x13, 1);
            phy_write(SMAP_DsPHYTER_PHYCTRL, 0x1898);
            phy_write(0x1F, 0);
            phy_write(0x1D, 0x5040);
            phy_write(0x1E, 0x8C);
            phy_write(0x13, 0);
        }
    }
    // the negotiated duplex and flow control into the EMAC
    int fdx, flow = 0;
    if (r[SMAP_DsPHYTER_BMCR] & SMAP_PHY_BMCR_ANEN) {
        v = r[SMAP_DsPHYTER_ANAR] & r[SMAP_DsPHYTER_ANLPAR];
        fdx = (v & 0x140) != 0;
        flow = fdx && (v & 0x400);
    } else
        fdx = r[SMAP_DsPHYTER_BMCR] >> 8 & 1;
    mode = SMAP_EMAC3_GET32(SMAP_R_EMAC3_MODE1) & 0x67FFFFFF;
    if (fdx)
        mode |= SMAP_E3_FDX_ENABLE;
    if (flow)
        mode |= SMAP_E3_FLOWCTRL_ENABLE | SMAP_E3_ALLOW_PF;
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_MODE1, mode);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_MODE0, SMAP_E3_TXMAC_ENABLE | SMAP_E3_RXMAC_ENABLE);
    DelayThread(10000);
}

// ---- transmit (smap xfer.c) ----

static void dma_pre(int bcr, int dir)
{
    USE_SMAP_REGS;
    if (dir != DMAC_TO_MEM) {
        SMAP_REG16(SMAP_R_TXFIFO_SIZE) = bcr >> 16;
        SMAP_REG8(SMAP_R_TXFIFO_CTRL) = SMAP_TXFIFO_DMAEN;
    }
}

static void dma_post(int bcr, int dir)
{
    USE_SMAP_REGS;
    (void)bcr;
    if (dir != DMAC_TO_MEM)
        while (SMAP_REG8(SMAP_R_TXFIFO_CTRL) & SMAP_TXFIFO_DMAEN)
            ;
}

static void frame_send(const void *f, unsigned int len) // f: 4-byte aligned, readable to len rounded up to 4
{
    USE_SMAP_REGS;
    USE_SMAP_EMAC3_REGS;
    USE_SMAP_TX_BD;
    unsigned int size = (len + 3) & ~3, i = 0, blocks;
    while (tx_n > 0 && !(tx_bd[tx_done_i % SMAP_BD_MAX_ENTRY].ctrl_stat & SMAP_BD_TX_READY)) { // sent: room again
        tx_space += (tx_bd[tx_done_i % SMAP_BD_MAX_ENTRY].length + 3) & ~3;
        tx_done_i++, tx_n--;
    }
    if (tx_n >= SMAP_BD_MAX_ENTRY || tx_space < size) // the link is slower than us: drop this one
        return;
    volatile smap_bd_t *bd = &tx_bd[tx_bd_i % SMAP_BD_MAX_ENTRY];
    u16 at = SMAP_REG16(SMAP_R_TXFIFO_WR_PTR) + SMAP_TX_BASE;
    if ((blocks = size >> 6) > 0 && dev9DmaTransfer(1, (void *)f, blocks << 16 | 0x10, DMAC_FROM_MEM) >= 0)
        i = blocks << 6;
    for (; i < size; i += 4)
        SMAP_REG32(SMAP_R_TXFIFO_DATA) = ((const u32 *)f)[i / 4];
    bd->length = len;
    bd->pointer = at;
    SMAP_REG8(SMAP_R_TXFIFO_FRAME_INC) = 0;
    bd->ctrl_stat = SMAP_BD_TX_READY | SMAP_BD_TX_GENFCS | SMAP_BD_TX_GENPAD;
    tx_bd_i++, tx_n++, tx_space -= size;
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_TxMODE0, SMAP_E3_TX_GNP_0);
}

static void arp_send(int oper, const uint8_t *mac, uint32_t ip) // 1 request (broadcast), 2 reply to mac
{
    uint32_t w[11]; // 42 bytes, padded to the minimum frame by the hardware
    uint8_t *f = (uint8_t *)w;
    static const uint8_t head[8] = {0, 1, 8, 0, 6, 4, 0, 0}; // Ethernet, IPv4, 6, 4, oper
    memset(f, 0, sizeof(w));
    memset(f, 0xff, 6);
    if (oper == 2)
        memcpy(f, mac, 6), memcpy(f + 32, mac, 6);
    memcpy(f + 6, my_mac, 6);
    f[12] = 0x08, f[13] = 0x06;
    memcpy(f + 14, head, 8);
    f[21] = oper;
    memcpy(f + 22, my_mac, 6);
    put_ip(f + 28, my_ip);
    put_ip(f + 38, ip);
    frame_send(f, 42);
}

// ---- receive: polled ----

static void link_check(void)
{
    if (!(phy_read(SMAP_DsPHYTER_BMSR) & SMAP_PHY_BMSR_LINK)) // lost (a cable out): negotiate again
        phy_init();
}

void net_poll(void)
{
    USE_SMAP_REGS;
    USE_SMAP_RX_BD;
    uint32_t w[19]; // the first 76 bytes: ETH + IP + UDP + "RAU1 <id> <points>"
    uint8_t *f = (uint8_t *)w;
    if ((++poll_n & 255) == 0) // ~2 s while sending, ~25 s before the client answers
        link_check();
    while (SMAP_REG8(SMAP_R_RXFIFO_FRAME_CNT) > 0) {
        volatile smap_bd_t *bd = &rx_bd[rx_bd_i % SMAP_BD_MAX_ENTRY];
        u16 st = bd->ctrl_stat, len = bd->length, at = bd->pointer, n;
        if (st & SMAP_BD_RX_EMPTY)
            break;
        if (!(st & (SMAP_BD_RX_INRANGE | SMAP_BD_RX_OUTRANGE | SMAP_BD_RX_FRMTOOLONG | SMAP_BD_RX_BADFCS |
                    SMAP_BD_RX_ALIGNERR | SMAP_BD_RX_SHORTEVNT | SMAP_BD_RX_RUNTFRM | SMAP_BD_RX_OVERRUN)) && len >= 42) {
            n = len < sizeof(w) ? (len + 3) & ~3 : sizeof(w);
            SMAP_REG16(SMAP_R_RXFIFO_RD_PTR) = at; // from the frame's start: word aligned
            for (int i = 0; i < n / 4; i++)
                w[i] = SMAP_REG32(SMAP_R_RXFIFO_DATA);
            if (f[12] == 0x08 && f[13] == 0x06) { // ARP: learn the client's MAC, answer for our IP
                uint32_t sender = get_ip(f + 28), target = get_ip(f + 38);
                if (sender == srv_ip)
                    memcpy(srv_mac, f + 22, 6), srv_known = 1;
                if (f[21] == 1 && target == my_ip)
                    arp_send(2, f + 22, sender);
            } else if (f[12] == 0x08 && f[13] == 0x00 && f[23] == 17 && get_ip(f + 30) == my_ip &&
                       (f[36] << 8 | f[37]) == AGENT_PORT) { // UDP to us
                int ulen = (f[38] << 8 | f[39]) - 8;
                if (ulen > 0)
                    agent_rx((const char *)f + 42, ulen < (int)n - 42 ? ulen : (int)n - 42);
            }
        }
        SMAP_REG16(SMAP_R_RXFIFO_RD_PTR) = at + ((len + 3) & ~3); // past the frame
        SMAP_REG8(SMAP_R_RXFIFO_FRAME_DEC) = 0;
        bd->ctrl_stat = SMAP_BD_RX_EMPTY;
        rx_bd_i++;
    }
}

// ---- the backend ----

int net_init(uint32_t srv, const char *me, uint32_t payload_max)
{
    USE_SPD_REGS;
    USE_SMAP_REGS;
    USE_SMAP_EMAC3_REGS;
    USE_SMAP_TX_BD;
    USE_SMAP_RX_BD;
    u16 ee[4] = {0}, sum = 0;
    int i;
    const char *p;
    // every static: see agent.c on this module's .bss
    srv_ip = srv, srv_known = 0, poll_n = 0, tx_space = SMAP_TX_BUFSIZE, tx_bd_i = tx_done_i = tx_n = rx_bd_i = 0;
    for (my_ip = 0, i = 0, p = me; *p; p++) // dotted quad
        if (*p == '.')
            my_ip = my_ip << 8 | i, i = 0;
        else
            i = i * 10 + *p - '0';
    my_ip = my_ip << 8 | i;
    if ((pkt = AllocSysMemory(ALLOC_FIRST, sizeof(frame_t) + payload_max + 4, NULL)) == NULL)
        return -1;

    // smap.c smap_init without its thread and interrupts
#ifdef RANET_DEV9
    if (dev9_up() < 0)
        return -1;
#endif
    if (!(SPD_REG16(SPD_R_REV_3) & SPD_CAPS_SMAP) || SPD_REG16(SPD_R_REV_1) < 0x11)
        return -1;
#ifndef RANET_DEV9
    dev9IntrDisable(SMAP_ALL_INTR);
#endif
    SMAP_REG8(SMAP_R_TXFIFO_CTRL) = SMAP_TXFIFO_RESET;
    for (i = 0; i < 10 && (SMAP_REG8(SMAP_R_TXFIFO_CTRL) & SMAP_TXFIFO_RESET); i++)
        DelayThread(1000);
    SMAP_REG8(SMAP_R_RXFIFO_CTRL) = SMAP_RXFIFO_RESET;
    for (i = 0; i < 10 && (SMAP_REG8(SMAP_R_RXFIFO_CTRL) & SMAP_RXFIFO_RESET); i++)
        DelayThread(1000);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_MODE0, SMAP_E3_SOFT_RESET);
    for (i = 0; i < 10 && (SMAP_EMAC3_GET32(SMAP_R_EMAC3_MODE0) & SMAP_E3_SOFT_RESET); i++)
        DelayThread(1000);
    SMAP_REG8(SMAP_R_BD_MODE) = 0;
    for (i = 0; i < SMAP_BD_MAX_ENTRY; i++) {
        tx_bd[i].ctrl_stat = 0, tx_bd[i].reserved = 0, tx_bd[i].length = 0, tx_bd[i].pointer = 0;
        rx_bd[i].ctrl_stat = SMAP_BD_RX_EMPTY, rx_bd[i].reserved = 0, rx_bd[i].length = 0, rx_bd[i].pointer = 0;
    }
    SMAP_REG16(SMAP_R_INTR_CLR) = SMAP_ALL_INTR;
    if (dev9GetEEPROM(ee) < 0) // the MAC address and its checksum
        return -1;
    for (i = 0; i < 3; i++)
        sum += ee[i];
    if ((ee[0] == 0 && ee[1] == 0 && ee[2] == 0) || sum != ee[3])
        return -1;
    for (i = 0; i < 3; i++)
        my_mac[2 * i] = ee[i], my_mac[2 * i + 1] = ee[i] >> 8;
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_MODE1, SMAP_E3_FDX_ENABLE | SMAP_E3_IGNORE_SQE | SMAP_E3_MEDIA_100M | SMAP_E3_RXFIFO_2K |
                                         SMAP_E3_TXFIFO_1K | SMAP_E3_TXREQ0_MULTI | SMAP_E3_TXREQ1_SINGLE);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_TxMODE1, (7 & SMAP_E3_TX_LOW_REQ_MSK) << SMAP_E3_TX_LOW_REQ_BITSFT |
                                           (15 & SMAP_E3_TX_URG_REQ_MSK) << SMAP_E3_TX_URG_REQ_BITSFT);
    // our address and broadcasts only (ARP)
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_RxMODE, SMAP_E3_RX_STRIP_PAD | SMAP_E3_RX_STRIP_FCS | SMAP_E3_RX_INDIVID_ADDR | SMAP_E3_RX_BCAST);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_INTR_STAT, SMAP_E3_INTR_TX_ERR_0 | SMAP_E3_INTR_SQE_ERR_0 | SMAP_E3_INTR_DEAD_0);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_ADDR_HI, my_mac[0] << 8 | my_mac[1]);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_ADDR_LO, (u32)my_mac[2] << 24 | my_mac[3] << 16 | my_mac[4] << 8 | my_mac[5]);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_PAUSE_TIMER, 0xFFFF);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_GROUP_HASH1, 0);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_GROUP_HASH2, 0);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_GROUP_HASH3, 0);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_GROUP_HASH4, 0);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_INTER_FRAME_GAP, 4);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_TX_THRESHOLD, (12 & SMAP_E3_TX_THRESHLD_MSK) << SMAP_E3_TX_THRESHLD_BITSFT);
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_RX_WATERMARK, (16 & SMAP_E3_RX_LO_WATER_MSK) << SMAP_E3_RX_LO_WATER_BITSFT |
                                                (128 & SMAP_E3_RX_HI_WATER_MSK) << SMAP_E3_RX_HI_WATER_BITSFT);
#ifndef RANET_DEV9
    dev9RegisterPreDmaCb(1, &dma_pre);
    dev9RegisterPostDmaCb(1, &dma_post);
#endif
    return 0;
}

void net_start(void) // the link, then the client's MAC (asked every second until it answers)
{
    phy_init();
    for (int i = 0; !srv_known; i++) {
        if (i % 10 == 0)
            arp_send(1, NULL, srv_ip);
        DelayThread(100 * 1000);
        net_poll();
    }
    // the outgoing frame's fixed part
    memcpy(pkt->dst, srv_mac, 6);
    memcpy(pkt->src, my_mac, 6);
    pkt->type = be16(0x0800);
    pkt->vhl = 0x45, pkt->tos = 0, pkt->id = 0, pkt->frag = 0, pkt->ttl = 64, pkt->proto = 17;
    put_ip(pkt->ip_src, my_ip);
    put_ip(pkt->ip_dst, srv_ip);
    pkt->sport = be16(AGENT_PORT), pkt->dport = be16(CLIENT_PORT), pkt->ucsum = 0; // no UDP checksum (allowed on IPv4)
}

uint8_t *net_payload(void) { return pkt->payload; }

void net_send(int len)
{
    const uint8_t *h = (const uint8_t *)pkt + 14;
    uint32_t sum = 0;
    pkt->len = be16(20 + 8 + len);
    pkt->ulen = be16(8 + len);
    pkt->csum = 0;
    for (int i = 0; i < 20; i += 2)
        sum += h[i] << 8 | h[i + 1];
    sum = (sum >> 16) + (sum & 0xffff);
    sum += sum >> 16;
    pkt->csum = be16(~sum & 0xffff);
    frame_send(pkt, 42 + len);
}
