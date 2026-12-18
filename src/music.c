/* music.c - Execintosh: QuickTime movies that hold music (DOOM plays its songs this way: each is a movie with one
 * 'musi' track, QuickTime's own note events). Movies with pictures or sampled sound are still "not found".
 *
 * A process of its own renders the notes (fmsyn.c) into a ring that AHI plays in a loop, a third of a second
 * ahead, so the music goes on while the game sits in a long drawing call. The instruments are those of a
 * GENMIDI table: a file of that name in the game's drawer, or the one inside a .WAD there (DOOM.WAD has it),
 * else fmsyn.c's own.
 *
 * MUSIC=OFF: no movies at all, as before. MUSIC=LOW: 11 kHz and 9 voices (the default on a 68020 and 68030),
 * MUSIC=HIGH: 22 kHz and 9 voices (68040, 68060), as many as DOOM's OPL2 had. */
#include <exec/exec.h>
#include <exec/execbase.h>
#include <exec/semaphores.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include "mac.h"
#include "fmsyn.h"

extern struct ExecBase *SysBase;
extern char AppDir[];
extern unsigned long long ProfNow(void);
extern ULONG EClockFreq(void);
int SoundMusicStart(WORD *ring, ULONG frames, ULONG hz);        /* sound.c: 0 = no AHI */
void SoundMusicVol(int v);                                      /* 0 to 256 */
void SoundMusicStop(void);
int SpecToPath(ULONG spec, char *path);                         /* fileman.c */
int RefToPath(WORD ref, char *path);

int WantMusic = -1;             /* MUSIC=: 0 off, 1 low, 2 high, -1 by the CPU */

typedef struct {
    ULONG mac;                  /* what the program knows it by */
    ULONG *head, *ev;
    LONG nhead, nev;
    ULONG scale, dur;           /* the movie's time units a second, and its length in them */
    ULONG units;                /* the notes' time units a second */
    int vol;                    /* 256 = full, up to 512 */
    int loop;                   /* SetTimeBaseFlags: over and over */
    int on;                     /* started */
    unsigned long long t0, had; /* E clock: started at, and time played before that */
} Movie;
#define MAXMOVIE 8
static Movie M[MAXMOVIE];
static struct { int ref; char path[300]; } F[8];
static WORD NextRef = 0x5F01;

/* ---- the player process ---- */
#define RING 16384                      /* samples: 0.74 s at 22 kHz */
static WORD *Ring;
static struct SignalSemaphore Sem;      /* held while the synthesizer works */
static volatile int Quit, Done, Running, Playing;
static Movie *Now;                      /* the movie in the synthesizer */
static int Rate, Voices, Ready, Silent;
static ULONG Wp;                        /* samples written since the start */
static unsigned long long T0;           /* E clock when AHI began the ring */
static ULONG Late;
static unsigned long long Spent, Made;
static ULONG At, Len;                   /* samples of the song made, and its length (0: it is not looped) */

/* 128 samples; a looped song begins again at its end */
static void Make(WORD *out)
{
    if (Len && At >= Len) { FmRewind(); At = 0; }
    FmRender(out, 128);
    At += 128;
}

static void Player(void)
{
    ULONG ef = EClockFreq();
    while (!Quit) {
        Delay(2);
        if (!Playing || Silent) continue;
        ObtainSemaphore(&Sem);
        while (Playing && !Quit) {
            unsigned long long t = ProfNow();
            ULONG pp = (ULONG)((t - T0) * Rate / ef), w;
            if ((LONG)(Wp - pp) < 0) {                  /* AHI overtook: go on from where it is, with fewer voices */
                Late++;
                Wp = (pp + Rate / 8) & ~63UL;
            }
            if (Wp - pp > (ULONG)Rate / 3) break;
            w = Wp % RING;
            Make(Ring + w);
            Wp += 128; Made += 128;
            Spent += ProfNow() - t;
        }
        ReleaseSemaphore(&Sem);
    }
    Forbid();
    Done = 1;
}

/* ---- instruments ---- */
static UBYTE *Bank;
static ULONG LE(const UBYTE *p) { return p[0] | p[1] << 8 | p[2] << 16 | (ULONG)p[3] << 24; }
static int ReadBank(const char *path, int wad)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    UBYTE h[16];
    int ok = 0;
    if (!fh) return 0;
    if (wad) {
        if (Read(fh, h, 12) == 12 && (!memcmp(h, "IWAD", 4) || !memcmp(h, "PWAD", 4))) {
            LONG n = LE(h + 4), o = LE(h + 8), i;
            UBYTE *d = n > 0 && n < 20000 ? AllocVec(n * 16, MEMF_ANY) : 0;
            if (d && Seek(fh, o, OFFSET_BEGINNING) >= 0 && Read(fh, d, n * 16) == n * 16)
                for (i = 0; i < n; i++) if (!memcmp(d + i * 16 + 8, "GENMIDI", 8)) {       /* (the name and its 0) */
                    if (LE(d + i * 16 + 4) >= 8 + 175 * 36) ok = Seek(fh, LE(d + i * 16), OFFSET_BEGINNING) >= 0;
                    break;
                }
            if (d) FreeVec(d);
        }
    } else ok = 1;
    if (ok) ok = Read(fh, Bank, 8 + 175 * 36) == 8 + 175 * 36 && !memcmp(Bank, "#OPL_II#", 8);
    Close(fh);
    return ok;
}
static void FindBank(void)
{
    char p[340];
    struct FileInfoBlock *fib;
    BPTR l;
    int ok = 0;
    if (!(Bank = AllocVec(8 + 175 * 36, MEMF_ANY))) return;
    strcpy(p, AppDir); AddPart((STRPTR)p, (STRPTR)"GENMIDI", sizeof p);
    ok = ReadBank(p, 0);
    if (!ok && (l = Lock((STRPTR)AppDir, ACCESS_READ))) {
        if ((fib = AllocDosObject(DOS_FIB, 0))) {
            if (Examine(l, fib))
                while (!ok && ExNext(l, fib)) {
                    const char *n = (const char *)fib->fib_FileName;
                    size_t k = strlen(n);
                    if (fib->fib_DirEntryType > 0 || k < 5 || stricmp(n + k - 4, ".WAD") || !strncmp(n, "._", 2)) continue;
                    strcpy(p, AppDir); AddPart((STRPTR)p, (STRPTR)n, sizeof p);
                    ok = ReadBank(p, 1);
                }
            FreeDosObject(DOS_FIB, fib);
        }
        UnLock(l);
    }
    if (ok) { FmBank(Bank); Log("music: instruments from %s\n", p); }
    else { FreeVec(Bank); Bank = 0; Log("music: no GENMIDI instruments in the game's drawer, the built-in ones\n"); }
}

static int MusicOpen(void)
{
    static int tried;
    int hi = WantMusic >= 0 ? WantMusic == 2 : (SysBase->AttnFlags & (AFF_68040 | AFF_68060)) != 0;
    if (tried) return Ready;
    tried = 1;
    Rate = hi ? 22050 : 11025; Voices = 9;
    InitSemaphore(&Sem);
    if (!(Ring = AllocVec(RING * 2, MEMF_PUBLIC | MEMF_CLEAR)) || !FmInit(Rate, Voices)) {
        Log("music: not enough memory\n");
        if (Ring) FreeVec(Ring);
        Ring = 0;
        return 0;
    }
    FindBank();
    if (!CreateNewProcTags(NP_Entry, (ULONG)Player, NP_Name, (ULONG)"Execintosh music", NP_Priority, 2, NP_StackSize, 8192, TAG_DONE)) {
        Log("music: no process\n");
        return 0;
    }
    Running = 1; Ready = 1;
    Log("music: FM synthesizer, %d voices at %d Hz\n", Voices, Rate);
    return 1;
}

/* ---- the file ---- */
static ULONG B32(const UBYTE *p) { return (ULONG)p[0] << 24 | (ULONG)p[1] << 16 | p[2] << 8 | p[3]; }
static UBYTE *Load(const char *path, ULONG *len)        /* a whole file */
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    UBYTE *b = 0;
    LONG n;
    *len = 0;
    if (!fh) return 0;
    Seek(fh, 0, OFFSET_END); n = Seek(fh, 0, OFFSET_BEGINNING);
    if (n > 0 && n < 4000000 && (b = AllocVec(n, MEMF_ANY))) {
        if (Read(fh, b, n) == n) *len = n;
        else { FreeVec(b); b = 0; }
    }
    Close(fh);
    return b;
}
/* the first resource 'moov' of a file that is a resource fork, or an AppleDouble file with one */
static const UBYTE *Moov(const UBYTE *b, ULONG n, ULONG *len)
{
    ULONG i, o, d, m, t;
    if (n >= 26 && B32(b) == 0x00051607) {
        UWORD k = b[24] << 8 | b[25];
        for (i = 0; i < k && 38 + 12 * i <= n; i++)
            if (B32(b + 26 + 12 * i) == 2) {
                o = B32(b + 30 + 12 * i); d = B32(b + 34 + 12 * i);
                if (o > n || d > n - o) return 0;
                b += o; n = d;
                break;
            }
        if (i == k) return 0;
    }
    if (n < 286) return 0;
    d = B32(b); m = B32(b + 4);
    if (m > n - 30 || d > n) return 0;
    t = m + (b[m + 24] << 8 | b[m + 25]);
    if (t + 2 > n) return 0;
    for (i = 0; i <= (ULONG)(b[t] << 8 | b[t + 1]) && t + 10 + 8 * i <= n; i++)
        if (B32(b + t + 2 + 8 * i) == 0x6D6F6F76) {
            o = t + (b[t + 8 + 8 * i] << 8 | b[t + 9 + 8 * i]);
            if (o + 12 > n) return 0;
            o = d + (B32(b + o + 4) & 0xFFFFFF);
            if (o + 4 > n) return 0;
            *len = B32(b + o);
            return *len <= n - o - 4 ? b + o + 4 : 0;
        }
    return 0;
}
/* the atom of a type inside b..b+n (its contents); skip: how many of that type to pass over */
static const UBYTE *Atom(const UBYTE *b, ULONG n, ULONG type, int skip, ULONG *len)
{
    while (n >= 8) {
        ULONG l = B32(b);
        if (l < 8 || l > n) return 0;
        if (B32(b + 4) == type && !skip--) { *len = l - 8; return b + 8; }
        b += l; n -= l;
    }
    return 0;
}
#define A4(a, b, c, d) ((ULONG)(a) << 24 | (ULONG)(b) << 16 | (c) << 8 | (d))

/* the music of the movie at path: 1 = there is some (m = 0: only looked for) */
static int ReadMovie(const char *path, Movie *m, LONG at)   /* at: where in the data fork the 'moov' is; -1: a resource, or the first one */
{
    char p[320], *leaf;
    UBYTE *rf = 0, *df = 0;
    const UBYTE *mv = 0, *tr, *md, *x, *st, *sd, *co, *sz, *sc;
    ULONG rn = 0, dn = 0, n, tn, mn, xn, sn, sdn, con, szn, scn;
    int t, ok = 0;
    if (at >= 0) {                                      /* Marathon keeps all its songs in one file */
        if (!(df = Load(path, &dn)) || (ULONG)at + 8 > dn || !(mv = Atom(df + at, dn - at, A4('m','o','o','v'), 0, &n))) goto out;
        goto tracks;
    }
    strcpy(p, path); strcat(p, ".rsrc");
    rf = Load(p, &rn);
    if (!rf) {
        strcpy(p, path); leaf = (char *)FilePart((STRPTR)p);
        memmove(leaf + 2, leaf, strlen(leaf) + 1); leaf[0] = '.'; leaf[1] = '_';
        rf = Load(p, &rn);
    }
    if (rf && (mv = Moov(rf, rn, &n))) {                /* the resource holds the atom itself, 'moov' and all */
        if (n >= 8 && B32(mv + 4) == A4('m','o','o','v')) { mv += 8; n -= 8; }
    } else {                                            /* a flattened movie: the atom is in the data fork */
        if (!(df = Load(path, &dn)) || !(mv = Atom(df, dn, A4('m','o','o','v'), 0, &n))) goto out;
    }
tracks:
    for (t = 0; (tr = Atom(mv, n, A4('t','r','a','k'), t, &tn)); t++) {
        if (!(md = Atom(tr, tn, A4('m','d','i','a'), 0, &mn))) continue;
        if (!(x = Atom(md, mn, A4('h','d','l','r'), 0, &xn)) || xn < 12 || B32(x + 8) != A4('m','u','s','i')) continue;
        if (!m) { ok = 1; break; }
        if (!(x = Atom(md, mn, A4('m','d','h','d'), 0, &xn)) || xn < 20) continue;
        m->units = B32(x + 12);
        if (!(x = Atom(mv, n, A4('m','v','h','d'), 0, &xn)) || xn < 20) continue;
        m->scale = B32(x + 12); m->dur = B32(x + 16);
        if (!(x = Atom(md, mn, A4('m','i','n','f'), 0, &xn)) || !(st = Atom(x, xn, A4('s','t','b','l'), 0, &sn))) continue;
        if (!(sd = Atom(st, sn, A4('s','t','s','d'), 0, &sdn)) || sdn < 28 || !(co = Atom(st, sn, A4('s','t','c','o'), 0, &con))
            || !(sz = Atom(st, sn, A4('s','t','s','z'), 0, &szn)) || !(sc = Atom(st, sn, A4('s','t','s','c'), 0, &scn))
            || con < 8 || szn < 12 || scn < 20 || !m->scale || !m->units) continue;
        if (!df && !(df = Load(path, &dn))) break;
        {   /* the samples, one behind the other */
            ULONG nc = B32(co + 4), ns = B32(sz + 8), one = B32(sz + 4), tot = 0, c, s = 0, k, e = 0, ne = B32(sc + 4), hl = B32(sd + 8);
            if (nc > (con - 8) / 4 || (!one && ns > (szn - 12) / 4) || ne > (scn - 8) / 12 || hl < 20 || hl > sdn - 8) break;
            for (k = 0; k < ns; k++) tot += one ? one : B32(sz + 12 + 4 * k);
            if (!tot || tot > dn) break;
            m->nhead = (hl - 20) / 4; m->nev = tot / 4;
            m->head = AllocVec(m->nhead * 4 + 4, MEMF_ANY); m->ev = AllocVec(tot + 4, MEMF_ANY);
            if (!m->head || !m->ev) break;
            memcpy(m->head, sd + 8 + 20, m->nhead * 4);
            tot = 0;
            for (c = 0; c < nc; c++) {
                ULONG o = B32(co + 8 + 4 * c), per;
                while (e + 1 < ne && B32(sc + 8 + 12 * (e + 1)) <= c + 1) e++;
                per = B32(sc + 8 + 12 * e + 4);
                for (k = 0; k < per && s < ns; k++, s++) {
                    ULONG l = one ? one : B32(sz + 12 + 4 * s);
                    if (o > dn || l > dn - o) { c = nc; break; }
                    memcpy((UBYTE *)m->ev + tot, df + o, l);
                    tot += l; o += l;
                }
            }
            m->nev = tot / 4;
            ok = m->nev > 0;
        }
        break;
    }
out:
    if (rf) FreeVec(rf);
    if (df) FreeVec(df);
    return ok;
}

/* ---- movies ---- */
static Movie *Find(ULONG mac)
{
    int i;
    for (i = 0; i < MAXMOVIE; i++) if (mac && M[i].mac == mac) return &M[i];
    return 0;
}
static unsigned long long Played(Movie *m) { return m->had + (m->on ? ProfNow() - m->t0 : 0); }
static ULONG Time(Movie *m)
{
    ULONG t = (ULONG)(Played(m) * m->scale / EClockFreq());
    if (m->loop && m->dur) return t % m->dur;
    return t > m->dur ? m->dur : t;
}
static void Halt(Movie *m)              /* stop the sound, keep the place */
{
    if (!m->on) return;
    m->had = Played(m); m->on = 0;
    if (Now == m) { ObtainSemaphore(&Sem); Playing = 0; SoundMusicStop(); ReleaseSemaphore(&Sem); }
}
static void Go(Movie *m)
{
    int i;
    if (m->on) return;
    for (i = 0; i < MAXMOVIE; i++) if (M[i].on) Halt(&M[i]);    /* one song at a time */
    if (!MusicOpen()) { m->on = 1; m->t0 = ProfNow(); return; }
    ObtainSemaphore(&Sem);
    if (Now != m || !m->had) {
        Now = m;
        FmSong(m->head, m->nhead, m->ev, m->nev, m->units);
        At = 0;
    }
    Len = m->loop ? (ULONG)((unsigned long long)m->dur * Rate / m->scale) : 0;
    FmVolume(m->vol > 256 ? 512 : 384);          /* (beside effects at full level; its loud peaks are pressed) */
    memset(Ring, 0, RING * 2);
    for (i = 0; i < Rate / 10; i += 128) Make(Ring + i);
    Wp = i;
    Silent = !SoundMusicStart(Ring, RING, Rate);
    SoundMusicVol(m->vol);
    T0 = m->t0 = ProfNow();
    m->on = 1; Playing = 1;
    ReleaseSemaphore(&Sem);
}
static void Drop(Movie *m)
{
    Halt(m);
    if (Now == m) Now = 0;
    if (m->head) FreeVec(m->head);
    if (m->ev) FreeVec(m->ev);
    if (m->mac) MMDisposePtr(m->mac);
    memset(m, 0, sizeof *m);
}

static WORD NewMovie(const char *path, LONG at, ULONG vm)
{
    Movie *m;
    for (m = M; m < M + MAXMOVIE && m->mac; m++) ;
    if (vm) WL(vm, 0);
    if (!vm || m == M + MAXMOVIE) return -2001;
    memset(m, 0, sizeof *m);
    if (!ReadMovie(path, m, at) || !(m->mac = MMNewPtr(16, 1))) { Drop(m); return -2001; }
    m->vol = 256;
    WL(vm, m->mac);
    Log("music: %s%s, %lu s, %ld events\n", (char *)FilePart((STRPTR)path), at >= 0 ? " (one of its songs)" : "", m->dur / m->scale, m->nev);
    return noErr;
}

/* OpenMovieFile: a reference number for a movie with music, 0 for any other file */
WORD MusicOpenFile(ULONG spec)
{
    char p[300];
    int i;
    if (!WantMusic || !SpecToPath(spec, p) || !ReadMovie(p, 0, -1)) return 0;
    for (i = 0; i < 8 && F[i].ref; i++) ;
    if (i == 8) return 0;
    strcpy(F[i].path, p);
    F[i].ref = NextRef;
    if (++NextRef > 0x5FF0) NextRef = 0x5F01;
    return F[i].ref;
}

/* the QuickTime calls (AAAA, the low word of d0) a music movie needs; 0: not one of them. Their arguments are
 * taken off the stack by what each call is known to have: DOOM sets only the low word of d0 */
int MusicTrap(UWORD sel, ULONG *spp)
{
    ULONG sp = *spp;
    Movie *m;
    int i;
    switch (sel) {
    case 0x03: WW(sp, noErr); return 1;                                         /* GetMoviesError */
    case 0x05: *spp = sp + 8; return 1;                                         /* MoviesTask(movie, ms) */
    case 0x07: WW(sp + 16, noErr); *spp = sp + 16; return 1;                    /* LoadMovieIntoRam(movie, time, duration, flags) */
    case 0x09: *spp = sp + 6; return 1;                                         /* SetMovieActive(movie, active) */
    case 0x0B: if ((m = Find(RL(sp)))) Go(m); *spp = sp + 4; return 1;          /* StartMovie */
    case 0x0C: if ((m = Find(RL(sp)))) Halt(m); *spp = sp + 4; return 1;        /* StopMovie */
    case 0x0D:                                                                  /* GoToBeginningOfMovie */
        if ((m = Find(RL(sp)))) { i = m->on; Halt(m); m->had = 0; if (i) Go(m); }
        *spp = sp + 4; return 1;
    case 0x23: if ((m = Find(RL(sp)))) Drop(m); *spp = sp + 4; return 1;        /* DisposeMovie */
    case 0x2B: m = Find(RL(sp)); WL(sp + 4, m ? m->dur : 0); *spp = sp + 4; return 1;       /* GetMovieDuration */
    case 0x12: WL(sp + 4, RL(sp)); *spp = sp + 4; return 1;                     /* GetMovieTimeBase: the movie stands for it */
    case 0xB2:                                                                  /* SetTimeBaseFlags(base, flags): 1 = loop */
        if ((m = Find(RL(sp + 4)))) m->loop = RL(sp) & 1;
        *spp = sp + 8; return 1;
    case 0x2E: m = Find(RL(sp)); WW(sp + 4, m ? m->vol : 0); *spp = sp + 4; return 1;       /* GetMovieVolume */
    case 0x2F:                                                                  /* SetMovieVolume(movie, 8.8) */
        if ((m = Find(RL(sp + 2)))) { i = SW(sp); m->vol = i < 0 ? 0 : i > 512 ? 512 : i; if (m->on && Now == m) SoundMusicVol(m->vol); }
        *spp = sp + 6; return 1;
    case 0x39:                                                                  /* GetMovieTime(movie, VAR TimeRecord) */
        m = Find(RL(sp + 4));
        WL(sp + 8, m ? Time(m) : 0);
        if (RL(sp) && m) { ULONG a = RL(sp); WL(a, 0); WL(a + 4, Time(m)); WL(a + 8, m->scale); WL(a + 12, 0); }
        *spp = sp + 8; return 1;
    case 0xD5:                                                                  /* CloseMovieFile(refnum) */
        for (i = 0; i < 8; i++) if (F[i].ref && F[i].ref == SW(sp)) F[i].ref = 0;
        WW(sp + 2, noErr); *spp = sp + 2; return 1;
    case 0xDD: {                                                                /* IsMovieDone(movie) */
        int d = 1;
        if ((m = Find(RL(sp)))) { d = !m->loop && Time(m) >= m->dur; if (d && m->on) { Halt(m); m->had = (unsigned long long)m->dur * EClockFreq() / m->scale + 1; } }
        WW(sp + 4, d ? 0x0100 : 0); *spp = sp + 4; return 1;
    }
    case 0x1B3: {                                                               /* NewMovieFromDataFork(VAR movie, refnum, offset, flags, VAR changed) */
        ULONG vm = RL(sp + 12);
        char p[300];
        WW(sp + 16, WantMusic && RefToPath(SW(sp + 10), p) ? NewMovie(p, (LONG)RL(sp + 6), vm) : -2001);
        if (RL(sp)) WB(RL(sp), 0);
        *spp = sp + 16; return 1;
    }
    case 0xF0: {                                                                /* NewMovieFromFile(VAR movie, refnum, VAR resId, name, flags, VAR changed) */
        ULONG res = RL(sp + 10), ch = RL(sp);
        WORD err = -2001;                                                       /* (any error) */
        for (i = 0; i < 8; i++) if (F[i].ref && F[i].ref == SW(sp + 14)) err = NewMovie(F[i].path, -1, RL(sp + 16));
        if (!err && res) WW(res, 128);
        if (!err && ch) WB(ch, 0);
        WW(sp + 20, err); *spp = sp + 20; return 1;
    }
    }
    return 0;
}

void MusicCleanup(void)                 /* before SoundCleanup */
{
    int i;
    for (i = 0; i < MAXMOVIE; i++) if (M[i].mac || M[i].head) Halt(&M[i]);
    if (Running) {
        Quit = 1;
        while (!Done) Delay(2);
        Running = 0;
        if (Made) Log("music: %lu s made in %lu s, %lu times late\n", (ULONG)(Made / Rate), (ULONG)(Spent / EClockFreq()), Late);
    }
    for (i = 0; i < MAXMOVIE; i++) { if (M[i].head) FreeVec(M[i].head); if (M[i].ev) FreeVec(M[i].ev); M[i].head = M[i].ev = 0; M[i].mac = 0; }
    FmFree();
    if (Ring) FreeVec(Ring);
    if (Bank) FreeVec(Bank);
    Ring = 0; Bank = 0;
}
