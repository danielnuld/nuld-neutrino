// Host check of the in-game menu's pure logic: the breakpoint handler's decoding (gsm_decode.h), the beam menu's text
// rows (menu_font.h) and the pad area's signature (padpatterns.h). Run it with test.sh
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gsm_decode.h"
#include "menu_font.h"
#include "padpatterns.h"

#define I(op, rs, rt, imm) ((u32)(op) << 26 | (rs) << 21 | (rt) << 16 | ((imm) & 0xffff))
#define PC 0x00123400u
static ee_registers_t r;

static void set(int n, s64 v) { ((u64 *)&r.gpr[n])[0] = v, ((u64 *)&r.gpr[n])[1] = 0xdeadbeefcafef00dull; } // MMI junk above

static u32 go(u32 pc, u32 b, u32 fcr31, u32 *link)
{
    u32 next = 0;
    assert(gsm_branch(pc, b, &r, fcr31, &next, link));
    return next;
}

static void access_check(u32 op, u32 size, u32 store, u64 reg, u32 addr, u64 want)
{
    gsm_access_t a;
    assert(gsm_access(I(op, 4, 5, 0), &a) && a.size == size && a.store == store);
    if (!store)
        assert((u64)gsm_extract(reg, addr, &a) == want);
}

static void branches(void)
{
    u32 link, next, T = PC + 4 - 8, N = PC + 8; // offset -2: a negative one
    static const struct { u32 op, rt; int neg, zero, pos; u32 link; } t[] = {
        {1, 0, 1, 0, 0, 0}, {1, 2, 1, 0, 0, 0}, {1, 16, 1, 0, 0, 31}, {1, 18, 1, 0, 0, 31}, // bltz, l, al, all
        {1, 1, 0, 1, 1, 0}, {1, 3, 0, 1, 1, 0}, {1, 17, 0, 1, 1, 31}, {1, 19, 0, 1, 1, 31}, // bgez
        {6, 0, 1, 1, 0, 0}, {0x16, 0, 1, 1, 0, 0}, {7, 0, 0, 0, 1, 0}, {0x17, 0, 0, 0, 1, 0}, // blez bgtz
        {4, 0, 0, 1, 0, 0}, {0x14, 0, 0, 1, 0, 0}, {5, 0, 1, 0, 1, 0}, {0x15, 0, 1, 0, 1, 0}}; // beq bne with $zero
    for (u32 i = 0; i < sizeof(t) / sizeof(*t); i++)
        for (int v = -1; v <= 1; v++) {
            set(4, v);
            assert(go(PC, I(t[i].op, 4, t[i].rt, -2), 0, &link) == ((v < 0 ? t[i].neg : v ? t[i].pos : t[i].zero) ? T : N));
            assert(link == t[i].link);
        }
    set(4, 7), set(6, 7), ((u64 *)&r.gpr[6])[1] = 0; // equal in 64 bits, different above
    assert(go(PC, I(4, 4, 6, -2), 0, &link) == T);
    for (u32 c = 0; c < 2; c++)
        for (u32 rt = 0; rt < 4; rt++) // bc1f bc1t bc1fl bc1tl
            assert(go(PC, I(0x11, 8, rt, -2), c << 23, &link) == (c == (rt & 1) ? T : N));
    assert(go(0x80012340, 2u << 26 | 0x4000 >> 2, 0, &link) == 0x80004000 && link == 0); // j, in the kernel's segment
    assert(go(PC, 3u << 26 | 0x4000 >> 2, 0, &link) == 0x4000 && link == 31);
    set(4, 0x200000);
    assert(go(PC, 4 << 21 | 8, 0, &link) == 0x200000 && link == 0);
    assert(go(PC, 4 << 21 | 7 << 11 | 9, 0, &link) == 0x200000 && link == 7); // jalr $a3, $a0
    assert(!gsm_branch(PC, I(0x10, 8, 0, -2), &r, 0, &next, &link)); // bc0f: left to the CPU
    assert(!gsm_branch(PC, 0, &r, 0, &next, &link) && !gsm_branch(PC, I(1, 4, 8, 0), &r, 0, &next, &link)); // nop, tgei
}

static void accesses(void)
{
    gsm_access_t a;
    u64 v = 0x8182838485868788ull;
    access_check(0x37, 8, 0, v, 0, v), access_check(0x1e, 16, 0, v, 0, v);
    access_check(0x23, 4, 0, v, 0, 0xffffffff85868788ull), access_check(0x23, 4, 0, v, 4, 0xffffffff81828384ull);
    access_check(0x27, 4, 0, v, 4, 0x81828384), access_check(0x21, 2, 0, v, 2, 0xffffffffffff8586ull);
    access_check(0x25, 2, 0, v, 2, 0x8586), access_check(0x20, 1, 0, v, 1, 0xffffffffffffff87ull);
    access_check(0x24, 1, 0, v, 1, 0x87);
    access_check(0x3f, 8, 1, 0, 0, 0), access_check(0x1f, 16, 1, 0, 0, 0), access_check(0x2b, 4, 1, 0, 0, 0);
    access_check(0x29, 2, 1, 0, 0, 0), access_check(0x28, 1, 1, 0, 0, 0);
    static const u8 no[] = {0, 1, 0x0f, 0x1a, 0x1b, 0x22, 0x26, 0x2a, 0x2c, 0x2d, 0x2e, 0x2f, 0x31, 0x36, 0x39, 0x3e};
    for (u32 i = 0; i < sizeof(no); i++)
        assert(!gsm_access(I(no[i], 4, 5, 0), &a));
    assert(gsm_merge(v, 0x11223344, 0x70, 4) == 0x8182838411223344ull); // sw of DISPFB1's low half, then the high one
    assert(gsm_merge(v, 0xffffffff11223344ull, 0x74, 4) == 0x1122334485868788ull);
    assert(gsm_merge(v, 0x1ff, 0x71, 1) == 0x818283848586ff88ull && gsm_merge(v, 5, 0x70, 16) == 5);
    assert(gsm_kseg1(0x12000080) == 0xb2000080); // DISPLAY1, uncached: without bit 28 it is not a GS register
}

static void beam(int show)
{
    for (int l = 0; l < 3; l++)
        for (int i = 0; i < M_ITEMS; i++) {
            const char *s = labels[l][i];
            u32 n = strlen(s), left = (BEAM_COLS + 1 - n * 6) / 2;
            assert(n * 6 <= BEAM_COLS);
            for (int y = 0; y < 7; y++) {
                u64 bits = beam_row(s, y);
                assert(bits >> BEAM_COLS == 0); // the text ends inside the line
                for (u32 c = 0; c < BEAM_COLS; c++) { // back from columns to the font
                    u32 k = c - left, want = c >= left && k / 6 < n && k % 6 < 5 && (font[s[k / 6] - 32][k % 6] >> y & 1);
                    assert((bits >> c & 1) == want);
                    if (show)
                        putchar(bits >> c & 1 ? '#' : '.');
                }
                if (show)
                    putchar('\n');
            }
        }
}

static void pad_area(void)
{
    static union { u8 b[256]; u32 w[64]; } p;
    assert(!pad_area_frame(p.b));
    p.b[1] = 0x79, p.b[129] = 0x41, p.b[112] = p.b[240] = 6, p.w[22] = 1000, p.w[54] = 1001;
    assert(pad_area_frame(p.b) == 1001);
    p.w[22] = 1002;
    assert(pad_area_frame(p.b) == 1002);
    p.w[22] = 1003;
    assert(!pad_area_frame(p.b));
    p.w[22] = 1002, p.b[241] = 2; // a request pending
    assert(!pad_area_frame(p.b));
}

int main(int argc, char **argv)
{
    (void)argv;
    branches(), accesses(), beam(argc > 1), pad_area();
    puts("menutest: ok");
    return 0;
}
