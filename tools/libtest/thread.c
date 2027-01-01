/* ThrTest: threads of a PowerPC program (ThreadsLib). Writes Result.txt */
#include "mac.h"
typedef void *(*entry)(void *); typedef void (*switcher)(ulong, void *);
short NewThread(ulong style, entry f, void *param, long size, ulong options, void *result, ulong *made); short DisposeThread(ulong id, void *result, unsigned char recycle);
short YieldToThread(ulong id); short YieldToAnyThread(void); short GetCurrentThread(ulong *id); short GetThreadState(ulong id, short *state); short SetThreadState(ulong id, short state, ulong next);
short SetThreadSwitcher(ulong id, switcher f, void *param, unsigned char in); short SetThreadTerminator(ulong id, switcher f, void *param); short ThreadCurrentStackSpace(ulong id, ulong *n);
short GetDefaultThreadStackSize(ulong style, long *n); short GetFreeThreadCount(ulong style, short *n);
short Gestalt(long what, long *v); void Microseconds(ulong *t); void *NewRoutineDescriptor(void *f, ulong info, char isa); void InitGraf(void *p); void DeviceLoop(void *rgn, void *upp, long data, long flags); void *NewRgn(void); void RectRgn(void *r, const short *q);
void InsTime(void *t); void PrimeTime(void *t, long ms); void RmvTime(void *t);
static short ref; static int good, bad;
static void out(const char *s) { long n = 0; while (s[n]) n++; FSWrite(ref, &n, s); }
static void num(long v) { char t[12]; int i = 11; ulong u = v < 0 ? -v : v; t[11] = 0; do t[--i] = '0' + u % 10; while (u /= 10); if (v < 0) t[--i] = '-'; out(t + i); }
static void is(const char *what, long v, long want) { if (v == want) good++; else bad++; out(v == want ? "ok     " : "WRONG  "); out(what); out(": "); num(v); if (v != want) { out(", not "); num(want); } out("\n"); }

static char trail[64]; static int nt; static volatile int alive;
static void mark(char c) { if (nt < 63) trail[nt++] = c; }
static int same(const char *a) { int i = 0; while (a[i] && trail[i] == a[i]) i++; return !a[i] && i == nt; }
static void *letters(void *p) { char *q = p; int i, n = q[1] - '0'; alive++; for (i = 0; i < n; i++) { mark(q[0]); YieldToAnyThread(); } alive--; return p; }
/* what must survive a switch: whole and floating registers, the stack, the TOC */
static double wave(double x, int d) { double a = x * 1.5, b = x + d, c = x * x; int i = d * 7; if (d) { YieldToAnyThread(); return wave(x + 1, d - 1) + a * b - c + i; } YieldToAnyThread(); return x; }
static double plain(double x, int d) { double a = x * 1.5, b = x + d, c = x * x; int i = d * 7; return d ? plain(x + 1, d - 1) + a * b - c + i : x; }
static int differ; static void *waves(void *p) { long n = (long)p; int k; alive++; for (k = 0; k < 4; k++) if (wave(n + k, 5 + n % 9) != plain(n + k, 5 + n % 9)) differ++; alive--; return (void *)(n * 3); }
static int ins, outs, wrongid, ends; static void *endp; static ulong watched;
static void in(ulong id, void *p) { ulong c; GetCurrentThread(&c); if (id != watched || c != id || p != &ins) wrongid++; ins++; }
static void outw(ulong id, void *p) { if (id != watched || p != &outs) wrongid++; outs++; }
static void term(ulong id, void *p) { ends++; endp = p; }
static void *sleeper(void *p) { mark('s'); SetThreadState(1, 1, 0); mark('w'); return 0; }           /* 1: stop myself */
static void *space(void *p) { ThreadCurrentStackSpace(1, p); return 0; }
/* a switch while Mac OS is calling us back: the other thread runs, calls Mac OS too, and may end first */
static void *upp; static short box[4] = { 10, 10, 60, 60 }; static void *rgn; static int calls;
static void draw(short depth, short flags, void *dev, long data) { calls++; mark(data); YieldToAnyThread(); mark(data - 32); if (data == 'a') { YieldToAnyThread(); mark('1'); } }
static void *looper(void *p) { alive++; DeviceLoop(rgn, upp, (long)p, 0); alive--; return p; }
static struct { long link; short type; void *proc; long count, wake, more; } __attribute__((packed, aligned(2))) tm; static volatile int beats;
static void beat(void *t) { beats++; if (beats < 1000) PrimeTime(t, 5); }
static void *busy(void *p) { ulong a[2], b[2]; double x = 1; long k = 0; Microseconds(a); do { x = x * 1.0000001 + 1e-9; k++; Microseconds(b); } while (b[1] - a[1] < 500000); *(long *)p = x > 1 ? k : 0; return 0; }
static void *yields(void *p) { for (;;) YieldToAnyThread(); }
static void drain(void) { int k = 0; do YieldToAnyThread(); while (alive && ++k < 100000); YieldToAnyThread(); }

int main(void)
{
    static char globals[256]; ulong id, id2, id3, t0[2], t1[2]; long v, k, sum; short st; void *r, *res[100]; ulong ids[100];
    InitGraf(globals + 200);
    FSDelete("\pResult.txt", 0); Create("\pResult.txt", 0, 0x74747874, 0x54455854); FSOpen("\pResult.txt", 0, &ref);
    is("Gestalt thds", Gestalt(0x74686473, &v), 0); is("threads and their library", v & 5, 5);
    GetCurrentThread(&id); is("we are the first", id, 2);
    nt = 0; r = 0; is("NewThread", NewThread(1, letters, "A3", 0, 0, &r, &id), 0); is("not begun yet", nt, 0); NewThread(1, letters, "B1", 40000, 0, 0, &id2); NewThread(1, letters, "C2", 0, 0, 0, &id3); drain();
    trail[nt] = 0; out("       "); out(trail); out("\n"); is("in turn, each to its own end", same("ABCACA"), 1); is("its answer", r != 0 && *(char *)r == 'A', 1); is("it is gone", GetThreadState(id, &st), -618);
    for (k = 0; k < 40; k++) NewThread(1, waves, (void *)k, 0, 0, &res[k], &ids[k]);
    YieldToAnyThread(); is("40 at once", alive, 40); drain(); is("sums that came out wrong", differ, 0); for (k = 0, sum = 0; k < 40; k++) sum += (long)res[k]; is("their answers", sum, 2340);
    alive = 0; NewThread(1, letters, "x3", 0, 1, 0, &watched); nt = 0; YieldToAnyThread(); is("made asleep: does not run", nt, 0); GetThreadState(watched, &st); is("asleep", st, 1);
    SetThreadSwitcher(watched, in, &ins, 1); SetThreadSwitcher(watched, outw, &outs, 0); SetThreadTerminator(watched, term, &ends); SetThreadState(watched, 0, 0); drain();
    is("ran when woken", nt, 3); is("switched in", ins, 4); is("switched out", outs, 4); is("with the right names", wrongid, 0); is("its end was told", ends == 1 && endp == &ends, 1);
    nt = 0; NewThread(1, sleeper, 0, 0, 0, 0, &id); YieldToThread(id); is("stops itself", same("s"), 1); GetThreadState(id, &st); is("asleep", st, 1); YieldToAnyThread(); is("stays so", nt, 1); SetThreadState(id, 0, 0); YieldToThread(id); is("woken", same("sw"), 1);
    r = 0; NewThread(1, yields, 0, 0, 0, &r, &id); SetThreadTerminator(id, term, 0); YieldToThread(id); is("DisposeThread", DisposeThread(id, (void *)77, 0), 0); is("the answer it was given", (long)r, 77); is("its end was told", ends, 2); is("not twice", DisposeThread(id, 0, 0), -618);
    v = 0; NewThread(1, space, &v, 50000, 0, 0, &id); YieldToThread(id); is("its stack", v > 45000 && v <= 50016, 1); is("no preemptive ones", NewThread(2, space, 0, 0, 0, 0, &id), -50);
    upp = NewRoutineDescriptor(draw, 0x3E80, 1); rgn = NewRgn(); RectRgn(rgn, box); nt = 0; alive = 0;
    NewThread(1, looper, (void *)'a', 0, 0, 0, &id); NewThread(1, looper, (void *)'b', 0, 0, 0, &id2); NewThread(1, looper, (void *)'c', 0, 0, 0, &id3); drain(); trail[nt] = 0; out("       "); out(trail); out("\n");
    is("switches inside a callback", calls, 3); is("each came back to its own", same("abcABC1"), 1); is("and ended", alive, 0);
    tm.proc = NewRoutineDescriptor(beat, 0xB802, 1); InsTime(&tm); PrimeTime(&tm, 5); v = 0; NewThread(1, busy, &v, 0, 0, 0, &id); YieldToThread(id); RmvTime(&tm); is("half a second without a yield", v > 0, 1); is("a timer went on in it", beats > 30, 1); out("       "); num(beats); out(" beats\n");
    for (k = 0, sum = 0; k < 500; k++) { r = 0; if (NewThread(1, letters, "z0", 0, 0, &r, &id)) sum++; YieldToThread(id); if (!r) sum++; } is("500 made and ended: failures", sum, 0);
    NewThread(1, yields, 0, 0, 0, 0, &id); Microseconds(t0); for (k = 0; k < 10000; k++) YieldToAnyThread(); Microseconds(t1); DisposeThread(id, 0, 0); out("       20000 switches: "); num((t1[1] - t0[1]) / 1000); out(" ms\n");
    NewThread(1, yields, 0, 0, 0, 0, &id);                                                              /* one is still there when we end */
    out(bad ? "FAILED: " : "all right: "); num(good); out(" good, "); num(bad); out(" wrong\n"); FSClose(ref);
    return 0;
}
