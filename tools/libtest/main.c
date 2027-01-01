/* The program: writes Result.txt */
#include "mac.h"
extern int shared, a_order, a_file, a_ended; extern int a_add(int), a_calls(void), a_viab(int), a_apply(int (*)(int), int), a_sum(int, int, int, int, int, int, int, int, int, int), a_far(int), c_neg(int);
extern int gone(void) __attribute__((weak)); extern int lost_x(void) __attribute__((weak));
int p_count; static short ref; static int good, bad, own = 3;
static void out(const char *s) { long n = 0; while (s[n]) n++; FSWrite(ref, &n, s); }
static void num(long v) { char t[12]; int i = 11; ulong u = v < 0 ? -v : v; t[11] = 0; do t[--i] = '0' + u % 10; while (u /= 10); if (v < 0) t[--i] = '-'; out(t + i); }
static void is(const char *what, long v, long want) { if (v == want) good++; else bad++; out(v == want ? "ok     " : "WRONG  "); out(what); out(": "); num(v); if (v != want) { out(", not "); num(want); } out("\n"); }
static int thrice(int x) { return 3 * x + own; }
#define ARCH 0x70777063
int main(void)
{
    long id = 0, id2 = 0, id3 = 0, n, k, t; int (*f)(int), (*g)(int), (*h)(void), (*h2)(void); long (*ticks)(void); unsigned char class, *p; Str msg, name; struct spec s; short r;
    FSDelete("\pResult.txt", 0); Create("\pResult.txt", 0, 0x74747874, 0x54455854); FSOpen("\pResult.txt", 0, &ref);
    out("linked at the start\n");
    is("a function in LibA", a_add(5), 105); is("its data", shared, 100); shared = 200; is("changed by us", a_add(5), 205); is("LibA counted", a_calls(), 2);
    is("LibA calls LibB", a_viab(4), 19); is("LibA calls us back", a_apply(thrice, 5), 2018); is("ten arguments", a_sum(1, 1, 1, 1, 1, 1, 1, 1, 1, 2), 65);
    is("LibB's function passed on by LibA", a_far(9), 8); is("LibC, in our own file", c_neg(6), -6);
    is("LibB began before LibA", a_order, 11); is("LibA was told its file", a_file, 1); is("a library we can do without", &gone == 0, 1); is("one that lacks something itself", &lost_x == 0, 1);
    out("while running\n");
    is("GetSharedLibrary LibA", GetSharedLibrary("\pLibA", ARCH, 1, &id, &k, msg), 0); is("FindSymbol", FindSymbol(id, "\pa_add", &f, &class), 0); is("a routine", class, 2);
    is("the same LibA", (long)f(1) == a_add(1), 1); is("CountSymbols", CountSymbols(id, &n), 0);
    for (k = 0, t = 0; k < n; k++) { void *a, *b; unsigned char c2; if (GetIndSymbol(id, k, name, &a, &class) || FindSymbol(id, name, &b, &c2) || a != b || class != c2) t++; } is("symbols that differ by number and by name", t, 0); is("how many", n, 10);
    is("no such symbol", FindSymbol(id, "\pnosuch", &f, &class), -2802); is("close", CloseConnection(&id), 0); is("LibA stays, we need it", a_add(0), 200);
    is("Mac OS's own library", GetSharedLibrary("\pInterfaceLib", ARCH, 1, &id, &k, msg), 0); is("TickCount by name", FindSymbol(id, "\pTickCount", &ticks, &class), 0); t = ticks() - TickCount(); is("it answers", t <= 0 && t > -5, 1);
    is("a library that is nowhere", GetSharedLibrary("\pNoSuchLib", ARCH, 1, &id, &k, msg), -2804); is("and which", msg[0], 9);
    is("a plugin's file", FSMakeFSSpec(0, 0, "\pPlugin", &s), 0); is("GetDiskFragment", GetDiskFragment(&s, 0, 0, "\p", 1, &id, &f, msg), 0); is("its main", f(10), 215); is("it changed LibA's data", shared, 205); is("and ours", p_count, 1);
    is("again: the same one", GetDiskFragment(&s, 0, 0, "\p", 1, &id2, &g, msg) == 0 && id == id2, 1); is("a copy of its own", GetDiskFragment(&s, 0, 0, "\p", 5, &id3, &g, msg) == 0 && id3 != id, 1);
    FindSymbol(id, "\pd_next", &h, &class); FindSymbol(id3, "\pd_next", &h2, &class); h(); h(); is("the first's data", h(), 3); is("the copy's data", h2(), 1);
    CloseConnection(&id2); is("closed once of twice", a_ended, 0); CloseConnection(&id); is("closed: it said goodbye", a_ended, 1); CloseConnection(&id3); is("the copy too", a_ended, 2); id = 4711; is("no such connection", CloseConnection(&id), -2801);
    r = 0; FSOpen("\pPlugin", 0, &r); GetEOF(r, &n); p = NewPtr(n); FSRead(r, &n, p); FSClose(r);
    is("GetMemFragment", GetMemFragment(p, n, "\pFrom memory", 1, &id, &f, msg), 0); DisposePtr(p); is("its main", f(1), 211); CloseConnection(&id);
    p = NewPtr(200); for (k = 0; k < 200; k++) p[k] = k; is("rubbish", GetMemFragment(p, 200, "\pRubbish", 1, &id, &f, msg), -2806); DisposePtr(p);
    t = shared; is("one that refuses", GetSharedLibrary("\pRefuses", ARCH, 1, &id, &k, msg), -2821); is("it was asked", shared, t + 1000);
    is("one that needs a missing function", GetSharedLibrary("\pLack", ARCH, 1, &id, &k, msg), -2807); is("one that needs a missing library", GetSharedLibrary("\pLost", ARCH, 1, &id, &k, msg), -2804); is("and which", msg[0] == 7 && msg[1] == 'N', 1);
    for (k = 0, t = 0; k < 40; k++) { if (GetDiskFragment(&s, 0, 0, "\p", 1, &id, &f, msg)) t++; else { f(0); CloseConnection(&id); } } is("forty times open and close: failures", t, 0); is("all said goodbye", a_ended, 43);
    is("LibA still works", a_add(1), shared + 1); is("so do we", thrice(2), 9);
    out(bad ? "FAILED: " : "all right: "); num(good); out(" good, "); num(bad); out(" wrong\n"); FSClose(ref);
    return 0;
}
