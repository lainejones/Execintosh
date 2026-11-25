/* c2ptest.c - host test of Execintosh's c2p merge sequence (display.c) against a naive conversion.
 * Build and run on the PC: gcc -O2 -o c2ptest tools/c2ptest.c && ./c2ptest */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MERGE(a, b, s, m) { uint32_t t = (((a) >> (s)) ^ (b)) & (m); (b) ^= t; (a) ^= t << (s); }

/* 32 chunky pixels -> 8 plane longs (plane p in out[p]; bit 31 = pixel 0) */
static void c2p32(const uint8_t *px, uint32_t *out)
{
    uint32_t a[8];
    int l;
    for (l = 0; l < 8; l++) {                       /* a[l] = chunky long 7-l (big-endian) */
        const uint8_t *q = px + (7 - l) * 4;
        a[l] = (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | q[2] << 8 | q[3];
    }
    MERGE(a[0], a[4], 16, 0x0000FFFF); MERGE(a[1], a[5], 16, 0x0000FFFF);
    MERGE(a[2], a[6], 16, 0x0000FFFF); MERGE(a[3], a[7], 16, 0x0000FFFF);
    MERGE(a[0], a[2], 8, 0x00FF00FF); MERGE(a[1], a[3], 8, 0x00FF00FF);
    MERGE(a[4], a[6], 8, 0x00FF00FF); MERGE(a[5], a[7], 8, 0x00FF00FF);
    MERGE(a[0], a[1], 4, 0x0F0F0F0F); MERGE(a[2], a[3], 4, 0x0F0F0F0F);
    MERGE(a[4], a[5], 4, 0x0F0F0F0F); MERGE(a[6], a[7], 4, 0x0F0F0F0F);
    MERGE(a[0], a[4], 2, 0x33333333); MERGE(a[1], a[5], 2, 0x33333333);
    MERGE(a[2], a[6], 2, 0x33333333); MERGE(a[3], a[7], 2, 0x33333333);
    MERGE(a[0], a[2], 1, 0x55555555); MERGE(a[1], a[3], 1, 0x55555555);
    MERGE(a[4], a[6], 1, 0x55555555); MERGE(a[5], a[7], 1, 0x55555555);
    /* plane p ends up in long ((p >> 1) & 1) << 2 | (p & 1) << 1 | p >> 2 */
    for (l = 0; l < 8; l++) out[l] = a[((l >> 1) & 1) << 2 | (l & 1) << 1 | l >> 2];
}

static void naive(const uint8_t *px, uint32_t *out)
{
    int p, i;
    for (p = 0; p < 8; p++) {
        uint32_t v = 0;
        for (i = 0; i < 32; i++) v = v << 1 | ((px[i] >> p) & 1);
        out[p] = v;
    }
}

int main(void)
{
    uint8_t px[32];
    uint32_t a[8], b[8];
    int n, i, bad = 0;
    for (n = 0; n < 100000; n++) {
        for (i = 0; i < 32; i++) px[i] = rand();
        c2p32(px, a);
        naive(px, b);
        if (memcmp(a, b, sizeof a)) { bad++; if (bad < 3) { for (i = 0; i < 8; i++) printf("%08X/%08X ", a[i], b[i]); printf("\n"); } }
    }
    printf("%s (%d bad of %d)\n", bad ? "FAIL" : "OK", bad, n);
    return bad != 0;
}
