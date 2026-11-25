/* sanetest.c - check sane.c's conversions and arithmetic (run with vamos). Build in WSL:
 *   m68k-amigaos-gcc -O2 -m68020 -noixemul -fno-auto-inc-dec -Isrc -o out/sanetest tools/sanetest.c -lm
 * Prints one line per check and FAIL for any wrong one. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <exec/types.h>
#include "../src/sane.c"
UWORD SetCCR, CCRValue;
void Log(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); }
void SetTB(UWORD t, TBProc p) { }

static int Bad;
static void Check(const char *what, int ok) { printf("%-44s %s\n", what, ok ? "ok" : "FAIL"); if (!ok) Bad++; }
static int Bytes(const UBYTE *b, const char *hex)
{
    char s[64]; int i;
    for (i = 0; i < 10; i++) sprintf(s + i * 2, "%02X", b[i]);
    return !strcmp(s, hex);
}

/* call the trap handler the way the Mac does: opword, dst, src on a fake stack */
static void Op(UWORD op, void *dst, void *src)
{
    static UBYTE stk[32];
    struct Regs r;
    memset(&r, 0, sizeof r);
    *(UWORD *)stk = op; *(ULONG *)(stk + 2) = (ULONG)dst; *(ULONG *)(stk + 6) = (ULONG)src;
    T_FP68K(&r, (ULONG)stk);
}

int main(void)
{
    UBYTE x[10], y[10];
    double d;
    float f;
    WORD i16; LONG i32;
    /* 1.0 = 3FFF 8000000000000000; -2.5 = C000 A000000000000000; 0.1 (rounded to double) */
    DToExt(1.0, (ULONG)x); Check("1.0 -> extended", Bytes(x, "3FFF8000000000000000"));
    DToExt(-2.5, (ULONG)x); Check("-2.5 -> extended", Bytes(x, "C000A000000000000000"));
    Check("extended -2.5 -> double", ExtToD((ULONG)x) == -2.5);
    DToExt(0.1, (ULONG)x); Check("0.1 round trip", ExtToD((ULONG)x) == 0.1);
    DToExt(65536.0, (ULONG)x); Check("65536 -> extended", Bytes(x, "400F8000000000000000"));
    /* FOZ2X single 0.75 -> ext, then FOX2Z to int16 and int32 */
    f = 0.75f; Op(0x100E, x, &f); Check("FOZ2X single 0.75", ExtToD((ULONG)x) == 0.75);
    i16 = 1234; Op(0x200E, x, &i16); Check("FOZ2X int16 1234", ExtToD((ULONG)x) == 1234);
    DToExt(2.5, (ULONG)y); Op(0x2010, &i16, y); Check("FOX2Z 2.5 -> int16 (ties to even) = 2", i16 == 2);
    DToExt(-3.5, (ULONG)y); Op(0x2810, &i32, y); Check("FOX2Z -3.5 -> int32 = -4", i32 == -4);
    DToExt(1.5, (ULONG)x); d = 0.25; Op(0x0800, x, &d); Check("FOADD 1.5 + double 0.25", ExtToD((ULONG)x) == 1.75);
    DToExt(7, (ULONG)x); i16 = 2; Op(0x2006, x, &i16); Check("FODIV 7 / int16 2", ExtToD((ULONG)x) == 3.5);
    DToExt(2, (ULONG)x); Op(0x0012, x, 0); Check("FOSQRT 2", ExtToD((ULONG)x) > 1.41421356 && ExtToD((ULONG)x) < 1.41421357);
    DToExt(1, (ULONG)x); DToExt(2, (ULONG)y); Op(0x0008, x, y); Check("FOCMP 1 vs 2: less (N set)", SetCCR && (CCRValue & 8)); SetCCR = 0;
    Op(0x0008, y, y); Check("FOCMP 2 vs 2: equal (Z set)", SetCCR && (CCRValue & 4)); SetCCR = 0;
    {   /* FOB2D float 4 digits of 1234.5678 -> sig "1235" exp 0 */
        UBYTE rec[30], form[4] = { 0, 0, 0, 4 };
        UBYTE *pa;
        DToExt(1234.5678, (ULONG)x);
        { static UBYTE stk[16]; struct Regs r; memset(&r, 0, sizeof r);
          *(UWORD *)stk = 0x000B; *(ULONG *)(stk + 2) = (ULONG)rec; *(ULONG *)(stk + 6) = (ULONG)x; *(ULONG *)(stk + 10) = (ULONG)form;
          T_FP68K(&r, (ULONG)stk); }
        pa = rec + 4;
        Check("FOB2D 1234.5678, 4 digits = 1235e0", pa[0] == 4 && !memcmp(pa + 1, "1235", 4) && *(WORD *)(rec + 2) == 0);
        /* FOD2B back: "1235" e-2 -> 12.35 */
        *(WORD *)(rec + 2) = -2;
        Op(0x0009, x, rec); Check("FOD2B 1235e-2 = 12.35", ExtToD((ULONG)x) > 12.3499 && ExtToD((ULONG)x) < 12.3501);
    }
    printf(Bad ? "%d FAILED\n" : "all passed\n", Bad);
    return Bad ? 20 : 0;
}
