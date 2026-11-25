/* c2pasmtest.c - checks src/c2p.s (C2PRow) against a naive conversion, run under vamos:
 *   m68k-amigaos-gcc -O2 -m68020 -noixemul -o out/c2pasmtest tools/c2pasmtest.c obj/c2p.o
 *   vamos out/c2pasmtest
 * Rows of random pixels (some blocks left equal to the shadow, which must be skipped) are converted
 * into 8 planes given as a pointer table (here in reverse order, with a gap); the planes, the shadow and the changed-block count are checked. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned long ULONG;
typedef unsigned char UBYTE;
int C2PRow(const ULONG *src, ULONG *shadow, long offset, UBYTE **planes, long nblocks);

#define W 640
#define STRIDE (W / 8 + 12)                /* bytes between planes (a gap, as an odd layout would have) */

static ULONG naive(const UBYTE *px, int p)
{
    ULONG v = 0;
    int i;
    for (i = 0; i < 32; i++) v = v << 1 | ((px[i] >> p) & 1);
    return v;
}

int main(void)
{
    static ULONG src[W / 4], sh[W / 4];
    static UBYTE planes[8 * STRIDE + 16];
    UBYTE *pl[8];
    int t, fails = 0, total = 0;
    for (t = 0; t < 8; t++) pl[t] = planes + (7 - t) * STRIDE;   /* planes in reverse order, at offset 8 */
    srand(7);
    for (t = 0; t < 200; t++) {
        int b, p, n, want = 0;
        UBYTE *px = (UBYTE *)src;
        for (b = 0; b < W; b++) px[b] = rand() & 255;
        memset(planes, 0xAA, sizeof planes);
        for (b = 0; b < W / 32; b++) {             /* about a third of the blocks unchanged */
            if (rand() % 3 == 0) memcpy(&sh[b * 8], &src[b * 8], 32);
            else { memset(&sh[b * 8], 0x55, 32); want++; }
        }
        n = C2PRow(src, sh, 8, pl, W / 32);
        if (n != want) { printf("test %d: %d changed blocks reported, %d expected\n", t, n, want); fails++; }
        if (memcmp(src, sh, sizeof src)) { printf("test %d: shadow not updated\n", t); fails++; }
        for (b = 0; b < W / 32; b++)
            for (p = 0; p < 8; p++) {
                ULONG got = *(ULONG *)(pl[p] + 8 + b * 4);
                ULONG chk = naive(px + b * 32, p);
                total++;
                /* unchanged blocks were not written: they still hold the fill pattern */
                if (got != chk && got != 0xAAAAAAAAUL) { if (fails < 10) printf("test %d block %d plane %d: %08lX, want %08lX\n", t, b, p, got, chk); fails++; }
            }
    }
    /* and one row where every block changed: every plane long must match */
    {
        UBYTE *px = (UBYTE *)src;
        int b, p;
        for (b = 0; b < W; b++) px[b] = (b * 37 + 11) & 255;
        memset(sh, 0, sizeof sh);
        memset(planes, 0, sizeof planes);
        if (C2PRow(src, sh, 8, pl, W / 32) != W / 32) { printf("full row: wrong count\n"); fails++; }
        for (b = 0; b < W / 32; b++)
            for (p = 0; p < 8; p++)
                if (*(ULONG *)(pl[p] + 8 + b * 4) != naive(px + b * 32, p)) { printf("full row block %d plane %d wrong\n", b, p); fails++; }
    }
    printf("%s: %d plane longs checked, %d failures\n", fails ? "FAILED" : "OK", total, fails);
    return fails ? 20 : 0;
}
