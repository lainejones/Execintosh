/* Thr68: threads of an ordinary 68k program; mk68.sh builds it. Writes Result.txt: a letter for each turn of a thread, their answers,
 * the switchers and terminator called (8 8 1), two calls for a thread that is gone (-618 -618), and how many of 300 failed (0) */
typedef unsigned long ulong;
struct S { char trail[4000]; long n; long ins, outs, ends; ulong ids[32]; struct P { struct S *s; long c, k; ulong res; } p[32]; };
asm(".text\n .globl _start\n_start: jbsr _go\n .word 0xA9F4\n"          /* ExitToShell */
    "_tproc: move.l 4(sp),-(sp)\n jbsr _body\n addq.l #4,sp\n move.l (sp)+,a0\n addq.l #4,sp\n move.l d0,(sp)\n jmp (a0)\n"
    "_swin: move.l 4(sp),a0\n addq.l #1,4004(a0)\n move.l (sp)+,a0\n addq.l #8,sp\n jmp (a0)\n"
    "_swout: move.l 4(sp),a0\n addq.l #1,4008(a0)\n move.l (sp)+,a0\n addq.l #8,sp\n jmp (a0)\n"
    "_tend: move.l 4(sp),a0\n addq.l #1,4012(a0)\n move.l (sp)+,a0\n addq.l #8,sp\n jmp (a0)\n");
extern void tproc(), swin(), swout(), tend();
#define ADDR(f) ({ ulong a_; asm("lea _" #f "(pc),%0" : "=a"(a_)); a_; })
#define L(x) asm volatile("move.l %0,-(sp)" :: "g"((ulong)(x)) : "sp")
static short __attribute__((noinline)) td(long sel, int n, ulong *a)
{
    short e; asm volatile("clr.w -(sp)\n move.l %1,a0\n move.l %2,d1\n subq.l #1,d1\n 1: move.l (a0)+,-(sp)\n dbra d1,1b\n move.l %3,d0\n .word 0xABF2\n move.w (sp)+,%0" : "=d"(e) : "d"(a), "d"(n), "d"(sel) : "d0","d1","d2","a0","a1","cc","memory"); return e;
}
static short New(ulong f, void *p, long size, long opt, void *res, ulong *id) { ulong a[7]; a[0]=1; a[1]=f; a[2]=(ulong)p; a[3]=size; a[4]=opt; a[5]=(ulong)res; a[6]=(ulong)id; return td(0x0E03, 7, a); }
static short Yield(ulong id) { return td(0x0205, 1, &id); }
static short tdb(long sel, ulong x, ulong y, ulong z, short b, int n)
{
    short e; asm volatile("clr.w -(sp)\n move.l %1,-(sp)\n move.l %2,-(sp)\n cmp.l #2,%5\n beq.s 1f\n move.l %3,-(sp)\n1: move.w %4,-(sp)\n move.l %6,d0\n .word 0xABF2\n move.w (sp)+,%0" : "=d"(e) : "d"(x), "d"(y), "d"(z), "d"(b), "d"(n), "d"(sel) : "d0","d1","a0","a1","cc","memory"); return e;
}
static void SetSw(ulong id, ulong f, void *p, int in) { tdb(0x070A, id, f, (ulong)p, in ? 0x100 : 0, 3); }
static short Dispose(ulong id, ulong res) { return tdb(0x0504, id, res, 0, 0, 2); }
static short State(ulong id, short st) { short e; asm volatile("clr.w -(sp)\n move.l %1,-(sp)\n move.w %2,-(sp)\n clr.l -(sp)\n move.l #0x508,d0\n .word 0xABF2\n move.w (sp)+,%0" : "=d"(e) : "d"(id), "d"(st) : "d0","d1","a0","a1","cc","memory"); return e; }
static void put(struct S *s, int c) { if (s->n < 3990) s->trail[s->n++] = c; }
ulong __attribute__((used)) body(struct P *p) { long i; double x = p->c; for (i = 0; i < p->k; i++) { put(p->s, p->c); x = x * 1.5 + 1; Yield(0); } put(p->s, '.'); return (ulong)(long)x; }
static short pb(int trap, void *p) { register void *a0 asm("a0") = p; register long d0 asm("d0"); if (trap == 0) asm volatile(".word 0xA008" : "=d"(d0) : "a"(a0) : "a1","d1","cc","memory"); else if (trap == 1) asm volatile(".word 0xA000" : "=d"(d0) : "a"(a0) : "a1","d1","cc","memory"); else if (trap == 2) asm volatile(".word 0xA003" : "=d"(d0) : "a"(a0) : "a1","d1","cc","memory"); else asm volatile(".word 0xA001" : "=d"(d0) : "a"(a0) : "a1","d1","cc","memory"); return d0; }
static void num(struct S *s, long v) { char t[12]; int i = 0; put(s, ' '); if (v < 0) { put(s, '-'); v = -v; } do t[i++] = '0' + v % 10; while (v /= 10); while (i) put(s, t[--i]); }
void __attribute__((used)) go(void)
{
    struct S s_, *s = &s_; long i, k; ulong tp = ADDR(tproc), id; char q[128]; static const char name[] = "\012Result.txt";
    for (i = 0; i < sizeof *s; i++) ((char *)s)[i] = 0;
    for (i = 0; i < 20; i++) { s->p[i].s = s; s->p[i].c = 'a' + i; s->p[i].k = 3 + i % 5; New(tp, &s->p[i], i & 1 ? 0 : 20000, 0, &s->p[i].res, &s->ids[i]); }
    SetSw(s->ids[4], ADDR(swin), s, 1); SetSw(s->ids[4], ADDR(swout), s, 0); { ulong a[3]; a[0] = s->ids[4]; a[1] = ADDR(tend); a[2] = (ulong)s; td(0x0611, 3, a); }
    State(s->ids[6], 1); num(s, Dispose(s->ids[7], 5)); put(s, '\r');
    for (i = 0; i < 12; i++) { Yield(0); put(s, '|'); } State(s->ids[6], 0); for (i = 0; i < 12; i++) Yield(0); put(s, '\r');
    for (i = 0; i < 20; i++) num(s, s->p[i].res); put(s, '\r'); num(s, s->ins); num(s, s->outs); num(s, s->ends); num(s, State(s->ids[3], 0)); num(s, Dispose(s->ids[3], 0));
    for (k = i = 0; i < 300; i++) { s->p[0].k = 0; s->p[0].res = 0; if (New(tp, &s->p[0], 0, 0, &s->p[0].res, &id)) k++; Yield(id); if (s->p[0].res != 'a') k++; s->n--; } num(s, k); put(s, '\r');
    for (i = 0; i < 128; i++) q[i] = 0; *(const char **)(q + 18) = name; pb(0, q); q[27] = 3; pb(1, q); *(char **)(q + 32) = s->trail; *(long *)(q + 36) = s->n; *(short *)(q + 44) = 1; pb(2, q); pb(3, q);
}
