/* fileman.c - Execintosh: File Manager on dos.library. One Mac volume, "Execintosh" (vRefNum -1), whose root
 * directory (dirID 2) is the program directory; subdirectories get dirIDs as they are met. A Mac
 * file's data fork is the Amiga file of that name, its resource fork "<name>.rsrc". Finder info
 * (type/creator) is remembered in memory for files the program creates, and known for War Data. */
#include <exec/exec.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "mac.h"

#define RES(r, e) ((r)->d[0] = (ULONG)(LONG)(e))
extern char AppDir[256];
#define VREF (-1)
#define ROOTID 2
#define VOLNAME "\012Execintosh"
#define dirNFErr (-120)
#define permErr (-54)
#define tmfoErr (-42)
#define rfNumErr (-51)
#define dupFNErr (-48)
#define controlErr (-17)
#define statusErr (-18)
#define nsvErr (-35)
#define posErr (-40)

/* ---- a second volume (CD="Name=drawer"): Warcraft II wants its CD, "Warcraft II CD" ---- */
#define CDVREF (-2)
#define CDMARK '\001'                   /* a DirPath starting with this is relative to CDDir */
static char CDDir[256], CDName[64];
static LONG CDRoot = -1;
static int CDMounted;
#define CDDEV "XCD0:"
void FileSetCue(const char *path);
/* CD= can name a CD image file (.cdr, .iso, .toast, .img, .bin/.cue - Mac HFS): it is mounted read-only
 * with MacBrowse's MacMount (PROGDIR:MacMount and PROGDIR:MacHFS-Handler when they are there, else
 * from the path and L:) as XCD0:, and unmounted when Execintosh ends */
static int IsFile(const char *path)
{
    BPTR l = Lock((STRPTR)path, ACCESS_READ);
    struct FileInfoBlock *fib;
    int f = 0;
    if (!l) return 0;
    if ((fib = AllocDosObject(DOS_FIB, 0))) { f = Examine(l, fib) && fib->fib_DirEntryType < 0; FreeDosObject(DOS_FIB, fib); }
    UnLock(l);
    return f;
}
static char MountCmd[300];                         /* MacMount with its full path (PROGDIR: is ours alone, not the Shell's) */
static int MountCD(const char *img)
{
    static char cmd[700], pd[256];                 /* (static: this runs on the Shell's small stack) */
    BPTR l = Lock((STRPTR)"PROGDIR:MacMount", ACCESS_READ);
    strcpy(MountCmd, "MacMount");
    if (l && NameFromLock(GetProgramDir(), (STRPTR)pd, sizeof pd)) {
        static char h[300];
        BPTR hl;
        UnLock(l);
        snprintf(MountCmd, sizeof MountCmd, "\"%s%sMacMount\"", pd, pd[strlen(pd) - 1] == ':' ? "" : "/");
        snprintf(h, sizeof h, "%s%sMacHFS-Handler", pd, pd[strlen(pd) - 1] == ':' ? "" : "/");
        hl = Lock((STRPTR)h, ACCESS_READ);
        if (hl) UnLock(hl);
        snprintf(cmd, sizeof cmd, "%s " CDDEV " \"%s\" RO QUIET%s%s%s", MountCmd, img, hl ? " HANDLER=\"" : "", hl ? h : "", hl ? "\"" : "");
    } else {
        if (l) UnLock(l);
        snprintf(cmd, sizeof cmd, "MacMount " CDDEV " \"%s\" RO QUIET", img);
    }
    if (SystemTagList((STRPTR)cmd, 0) != 0) { Log("CD image %s: MacMount failed (%s)\n", img, cmd); return 0; }
    CDMounted = 1;
    return 1;
}
void FileSetCD(const char *spec)
{
    const char *eq = strchr(spec, '=');
    const char *where = eq ? eq + 1 : spec;
    if (eq && (eq == spec || eq - spec > 63)) eq = 0, where = spec;
    if (!*where) { Log("CD=%s: give it as \"Volume name=drawer\" or as a CD image file\n", spec); return; }
    if (IsFile(where)) {                                /* a CD image */
        size_t n = strlen(where);
        if (!MountCD(where)) return;
        strcpy(CDDir, CDDEV);
        if (n > 4 && !stricmp(where + n - 4, ".cue")) FileSetCue(where);    /* its tracks too */
    } else strncpy(CDDir, where, sizeof CDDir - 1);
    if (eq) { memcpy(CDName, spec, eq - spec); CDName[eq - spec] = 0; }
    else {                                              /* the volume's own name */
        BPTR l = Lock((STRPTR)CDDir, ACCESS_READ);
        static char n[256];
        if (l && NameFromLock(l, (STRPTR)n, sizeof n)) {
            char *c = strchr(n, ':');
            if (c) *c = 0;
            strncpy(CDName, n, sizeof CDName - 1);
        }
        if (l) UnLock(l);
        if (!CDName[0]) { Log("CD=%s: no volume name\n", spec); CDDir[0] = 0; return; }
    }
    Log("CD volume \"%s\" is %s%s\n", CDName, CDDir, CDMounted ? " (the image, mounted)" : "");
}
static int IsCDName(const char *n, int len)
{
    return CDDir[0] && len == (int)strlen(CDName) && !strnicmp(n, CDName, len);
}

/* ---- the CD's track list (CUE=file.cue) for a small .AppleCD stand-in ----
 * Games check their CD with the AppleCD driver's Control calls (Settlers II: verify disk in place,
 * audio stop, ReadTOC). The tracks come from a .cue (TRACK nn MODE1|AUDIO, INDEX 01 mm:ss:ff); the
 * end of the disc from "REM LEADOUT mm:ss:ff" in the .cue, or from the size of its FILE if that is
 * there. Addresses on the disc start 2 seconds (150 frames) after the .cue's. No audio is played. */
#define CDDRIVE 4                       /* the CD volume's drive number */
#define CDDRVREF (-62)                  /* and its driver's refnum (as .AppleCD's would be) */
static int TocFirst, TocLast;
static ULONG Toc[100];                  /* per track: control << 24 | start frame (from 00:00:00) */
static ULONG TocLeadOut;
static LONG CueMSF(const char *s)       /* "mm:ss:ff" -> frames, or -1 */
{
    int m, sec, f;
    if (sscanf(s, "%d:%d:%d", &m, &sec, &f) != 3) return -1;
    return (m * 60 + sec) * 75 + f;
}
void FileSetCue(const char *path)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    static char line[256], file[256];
    int track = 0, ctl = 4;
    LONG binsize = -1;
    file[0] = 0;
    if (!fh) { Log("CUE=%s: cannot open it\n", path); return; }
    while (FGets(fh, (STRPTR)line, sizeof line)) {
        char *s = line, *q;
        while (*s == ' ' || *s == '\t') s++;
        if (!strnicmp(s, "FILE", 4) && (q = strchr(s, '"'))) {
            char *e = strchr(q + 1, '"');
            if (e) { *e = 0; strncpy(file, q + 1, sizeof file - 1); }
        } else if (!strnicmp(s, "TRACK", 5)) {
            track = atoi(s + 5);
            ctl = strstr(s, "AUDIO") ? 0 : 4;
        } else if (!strnicmp(s, "INDEX", 5) && atoi(s + 5) == 1 && track >= 1 && track <= 99) {
            LONG f = CueMSF(s + 8);
            if (f >= 0) {
                Toc[track] = (ULONG)ctl << 24 | (f + 150);
                if (!TocFirst || track < TocFirst) TocFirst = track;
                if (track > TocLast) TocLast = track;
            }
        } else if (!strnicmp(s, "REM LEADOUT", 11)) {
            LONG f = CueMSF(s + 12);
            if (f >= 0) TocLeadOut = f + 150;
        }
    }
    Close(fh);
    if (!TocLeadOut && file[0]) {           /* from the size of the image, next to the .cue */
        static char bin[300];
        BPTR l;
        strncpy(bin, path, sizeof bin - 1); bin[sizeof bin - 1] = 0;
        *PathPart(bin) = 0;
        AddPart(bin, file, sizeof bin);
        if ((l = Lock((STRPTR)bin, ACCESS_READ))) {
            struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
            if (fib && Examine(l, fib)) binsize = fib->fib_Size;
            if (fib) FreeDosObject(DOS_FIB, fib);
            UnLock(l);
        }
        if (binsize > 0) TocLeadOut = binsize / 2352 + 150;
    }
    if (!TocLeadOut && TocLast) TocLeadOut = (Toc[TocLast] & 0xFFFFFF) + 60 * 75;    /* a guess: one minute */
    Log("CUE %s: tracks %d-%d, lead-out at frame %lu\n", path, TocFirst, TocLast, TocLeadOut);
}
static UBYTE ToBCD(int v) { return (UBYTE)((v / 10) << 4 | v % 10); }
static int FromBCD(UBYTE b) { return (b >> 4) * 10 + (b & 15); }
static ULONG FramesBCD(ULONG f)          /* frames -> mm ss ff in BCD, in the low three bytes */
{
    return (ULONG)ToBCD(f / (75 * 60)) << 16 | (ULONG)ToBCD(f / 75 % 60) << 8 | ToBCD(f % 75);
}
/* PBControl to the CD's driver; returns 1 if it was one of ours */
static int CDControl(ULONG pb, WORD *err)
{
    WORD code = SW(pb + 26);
    ULONG cs = pb + 28;                     /* csParam */
    *err = noErr;
    switch (code) {
    case 5: case 103: case 104: case 105: case 106: return 1;   /* verify disk; audio search/play/pause/stop */
    case 7: return 1;                                           /* eject: the disc stays */
    case 23: WL(cs, 0x0001); return 1;                          /* drive info: removable */
    case 101: WL(cs, 0x04010100); WL(cs + 4, 0); WW(cs + 8, 0); return 1;   /* Q subcode: data track 1 */
    case 107: WL(cs, 0x05090000); WW(cs + 4, 0); return 1;      /* audio status: not playing, stereo */
    case 100: {                                                 /* ReadTOC */
        int type = SW(cs), t;
        if (!TocLast) { *err = controlErr; return 1; }
        if (type == 1) { WB(cs, ToBCD(TocFirst)); WB(cs + 1, ToBCD(TocLast)); WW(cs + 2, 0); return 1; }
        if (type == 2) { WL(cs, FramesBCD(TocLeadOut) << 8); return 1; }
        if (type == 3) {                    /* buffer: per track control, mm, ss, ff; then the lead-out */
            ULONG buf = RL(cs + 2);
            LONG len = RW(cs + 6);
            t = FromBCD(RB(cs + 8));
            if (t < TocFirst) t = TocFirst;
            for (; (len -= 4) >= 0; t++) {
                if (t > TocLast) { WL(buf, (Toc[TocLast] & 0xFF000000) | FramesBCD(TocLeadOut)); break; }
                WL(buf, (Toc[t] & 0xFF000000) | FramesBCD(Toc[t] & 0xFFFFFF));
                buf += 4;
            }
            return 1;
        }
        *err = paramErr;
        return 1;
    }
    }
    return 0;
}

/* ---- directories ---- */
#define MAXDIRS 48
static char DirPath[MAXDIRS][128];  /* relative to AppDir (or to CDDir after CDMARK); [ROOTID] = "" */
static int NumDirs = ROOTID + 1;

static LONG DirID(const char *rel)
{
    int i;
    for (i = ROOTID; i < NumDirs; i++)
        if (!stricmp(DirPath[i], rel)) return i;
    if (NumDirs == MAXDIRS) return -1;
    strncpy(DirPath[NumDirs], rel, 127);
    return NumDirs++;
}

/* the directory a (vRefNum, dirID) pair means: dirID 0 or 2 on the CD volume is the CD's root */
static LONG DirFor(WORD vref, LONG dirid)
{
    if (vref == CDVREF && CDRoot > 0 && (dirid == 0 || dirid == ROOTID || dirid == 1)) return CDRoot;
    return dirid ? dirid : ROOTID;
}
/* an Amiga path as a DirPath entry (CDMARK + path under CDDir, or the path under AppDir) */
static int RelOf(const char *path, char *rel, int size)   /* 0: path is outside both volumes */
{
    int cl = strlen(CDDir), al = strlen(AppDir), ok = 1;
    if (CDDir[0] && !strnicmp(path, CDDir, cl)) { rel[0] = CDMARK; strncpy(rel + 1, path + cl, size - 2); }
    else { ok = !strnicmp(path, AppDir, al); strncpy(rel, path + (ok ? al : 0), size - 1); }
    rel[size - 1] = 0;
    { char *s = rel + (rel[0] == CDMARK); while (*s == '/' || *s == ':') memmove(s, s + 1, strlen(s)); }
    return ok;
}

/* Mac path (Pascal string) relative to dirID -> Amiga path; returns 0 on bad directory */
static int MacToAmiga(ULONG pname, LONG dirid, char *out, int outsize, char *leaf)
{
    char rel[256], mac[256];
    const char *base = AppDir, *rr;
    UBYTE *p = (UBYTE *)pname;
    int n = p ? p[0] : 0, i, j = 0;
    if (dirid < ROOTID || dirid >= NumDirs) dirid = ROOTID;
    memcpy(mac, p ? (char *)p + 1 : "", n);
    mac[n] = 0;
    strcpy(rel, DirPath[dirid]);
    i = 0;
    if (strchr(mac, ':') && mac[0] != ':') {            /* full path: the volume name picks the base */
        while (mac[i] && mac[i] != ':') i++;
        rel[0] = 0;
        if (IsCDName(mac, i)) { rel[0] = CDMARK; rel[1] = 0; }
    }
    if (mac[i] == ':') i++;
    rr = rel;
    if (rel[0] == CDMARK) { base = CDDir; rr = rel + 1; }
    out[0] = 0;
    strncpy(out, base, outsize - 1);
    if (rr[0]) AddPart(out, (STRPTR)rr, outsize);
    /* the rest: components separated by ':' ('::' = parent, not supported beyond the root) */
    while (mac[i]) {
        char comp[64];
        j = 0;
        while (mac[i] && mac[i] != ':' && j < 63) comp[j++] = mac[i++];
        comp[j] = 0;
        if (mac[i] == ':') i++;
        if (j) AddPart(out, comp, outsize);
        if (leaf) strcpy(leaf, comp);
    }
    if (leaf && !n) leaf[0] = 0;
    return 1;
}

/* ---- Finder info we know or were told ---- */
static struct { char name[64]; ULONG type, creator; } FInfo[32];
static int NumFInfo;
static void SetFInfo(const char *leaf, ULONG type, ULONG creator)
{
    int i;
    for (i = 0; i < NumFInfo; i++) if (!stricmp(FInfo[i].name, leaf)) break;
    if (i == NumFInfo) { if (NumFInfo == 32) return; NumFInfo++; }
    strncpy(FInfo[i].name, leaf, 63); FInfo[i].type = type; FInfo[i].creator = creator;
}
/* type and creator are kept in the Amiga file comment ("MacType TYPE CREA") of the data fork, or
 * of the resource fork when there is no data fork, so they survive a restart */
static void SaveFInfo(const char *path, ULONG type, ULONG creator)
{
    char c[40], rp[310];
    int i;
    strcpy(c, "MacType ");
    for (i = 0; i < 4; i++) { c[8 + i] = type >> (24 - 8 * i); c[13 + i] = creator >> (24 - 8 * i); }
    c[12] = ' '; c[17] = 0;
    for (i = 8; i < 17; i++) if (i != 12 && (UBYTE)c[i] < 32) c[i] = '_';
    sprintf(rp, "%s.rsrc", path);
    SetComment((STRPTR)path, (STRPTR)c);
    SetComment((STRPTR)rp, (STRPTR)c);
}
static int LoadFInfo(const char *leaf, ULONG *type, ULONG *creator)
{
    char path[300];
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
    int k, ok = 0;
    if (!fib) return 0;
    for (k = 0; k < 2 && !ok; k++) {
        BPTR l;
        strncpy(path, AppDir, 280); path[280] = 0;
        AddPart(path, (STRPTR)leaf, 290);
        if (k) strcat(path, ".rsrc");
        if ((l = Lock((STRPTR)path, ACCESS_READ))) {
            if (Examine(l, fib) && !strncmp(fib->fib_Comment, "MacType ", 8) && strlen(fib->fib_Comment) >= 17) {
                const UBYTE *c = (const UBYTE *)fib->fib_Comment;
                *type = (ULONG)c[8] << 24 | (ULONG)c[9] << 16 | c[10] << 8 | c[11];
                *creator = (ULONG)c[13] << 24 | (ULONG)c[14] << 16 | c[15] << 8 | c[16];
                ok = 1;
            } else if (strlen(fib->fib_Comment) >= 9 && fib->fib_Comment[4] == '/') {   /* MacBrowse/MacHFS-Handler: "TYPE/CRTR" */
                const UBYTE *c = (const UBYTE *)fib->fib_Comment;
                *type = (ULONG)c[0] << 24 | (ULONG)c[1] << 16 | c[2] << 8 | c[3];
                *creator = (ULONG)c[5] << 24 | (ULONG)c[6] << 16 | c[7] << 8 | c[8];
                ok = 1;
            }
            UnLock(l);
        }
    }
    FreeDosObject(DOS_FIB, fib);
    return ok;
}
static void GetFInfo(const char *leaf, ULONG *type, ULONG *creator)
{
    int i;
    for (i = 0; i < NumFInfo; i++)
        if (!stricmp(FInfo[i].name, leaf)) { *type = FInfo[i].type; *creator = FInfo[i].creator; return; }
    if (LoadFInfo(leaf, type, creator)) { SetFInfo(leaf, *type, *creator); return; }
    if (!stricmp(leaf, "War Data")) { *type = 0x44617461; *creator = 0x57617244; return; }   /* Data/WarD */
    if (!stricmp(leaf, "Warcraft")) { *type = 0x4150504C; *creator = 0x57617231; return; }   /* APPL/War1 */
    *type = 0x54455854; *creator = 0x3F3F3F3F;                                               /* TEXT/???? */
}

/* the files of the program directory (both forks count once), for Standard File: names as Pascal
 * strings in names[i], types; returns the count */
int FileDirList(UBYTE (*names)[64], ULONG *types, int max)
{
    BPTR l = Lock((STRPTR)AppDir, ACCESS_READ);
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
    int n = 0, i;
    if (l && fib && Examine(l, fib))
        while (n < max && ExNext(l, fib)) {
            char nm[108];
            int len;
            ULONG cr;
            if (fib->fib_DirEntryType > 0) continue;
            strncpy(nm, fib->fib_FileName, 107); nm[107] = 0;
            len = strlen(nm);
            if (len > 5 && !stricmp(nm + len - 5, ".info")) continue;
            if (len > 5 && !stricmp(nm + len - 5, ".rsrc")) nm[len -= 5] = 0;
            if (!len || len > 63) continue;
            for (i = 0; i < n; i++) if (names[i][0] == len && !strnicmp((char *)names[i] + 1, nm, len)) break;
            if (i < n) continue;
            names[n][0] = len; memcpy(names[n] + 1, nm, len);
            GetFInfo(nm, &types[n], &cr);
            n++;
        }
    if (fib) FreeDosObject(DOS_FIB, fib);
    if (l) UnLock(l);
    return n;
}

/* ---- open files ---- */
#define MAXFCB 24
static struct { BPTR fh; LONG pos, eof; char path[300]; char leaf[64]; LONG dirid; int rsrc; } FCB[MAXFCB];
#define REFBASE 2
static int FcbIndex(WORD ref) { int i = (ref - REFBASE) / 2; return (ref >= REFBASE && !(ref & 1) && i < MAXFCB && FCB[i].fh) ? i : -1; }

static WORD OpenFork(const char *path, const char *leaf, LONG dirid, int perm, int rsrc, WORD *err)
{
    int i;
    char p[310];
    BPTR fh;
    strcpy(p, path);
    if (rsrc) strcat(p, ".rsrc");
    for (i = 0; i < MAXFCB && FCB[i].fh; i++) ;
    if (i == MAXFCB) { *err = tmfoErr; return 0; }
    fh = Open((STRPTR)p, (perm == 1) ? MODE_OLDFILE : MODE_OLDFILE);
    if (!fh && rsrc) { *err = noErr; fh = Open((STRPTR)p, MODE_NEWFILE); }   /* empty resource fork */
    if (!fh) { *err = fnfErr; return 0; }
    FCB[i].fh = fh;
    FCB[i].pos = 0;
    Seek(fh, 0, OFFSET_END);
    FCB[i].eof = Seek(fh, 0, OFFSET_BEGINNING);
    strcpy(FCB[i].path, p);
    strncpy(FCB[i].leaf, leaf, 63);
    FCB[i].dirid = dirid;
    FCB[i].rsrc = rsrc;
    *err = noErr;
    Log("open %s fork \"%s\": refnum %d, %ld bytes\n", rsrc ? "resource" : "data", leaf, REFBASE + i * 2, FCB[i].eof);
    return REFBASE + i * 2;
}

/* ---- parameter-block traps (a0 = pb, result in ioResult and d0) ---- */
#define PB_RESULT 16
#define PB_NAME 18
#define PB_VREF 22
#define PB_REF 24
#define PB_PERM 27
#define PB_MISC 28
#define PB_BUF 32
#define PB_REQ 36
#define PB_ACT 40
#define PB_POSMODE 44
#define PB_POSOFF 46
#define PB_DIRID 48

static void Done(Regs *r, WORD e) { WW(r->a[0] + PB_RESULT, e); RES(r, e); }
static LONG PBDir(ULONG pb, UWORD t) { return DirFor(SW(pb + PB_VREF), (t & 0x200) ? (LONG)RL(pb + PB_DIRID) : ROOTID); }

static void T_Open(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char path[300], leaf[64];
    WORD e, ref;
    LONG d = PBDir(pb, t);
    MacToAmiga(RL(pb + PB_NAME), d, path, sizeof path, leaf);
    if (RB(RL(pb + PB_NAME) + 1) == '.') {                      /* a driver: ".Sound", ".AppleCD" ... */
        Log("PBOpen driver %.*s: not available\n", RB(RL(pb + PB_NAME)), (char *)RL(pb + PB_NAME) + 1);
        Done(r, (WORD)-28);                                     /* notOpenErr */
        return;
    }
    ref = OpenFork(path, leaf, d, RB(pb + PB_PERM), (t & 0xFF) == 0x0A, &e);
    WW(pb + PB_REF, ref);
    Done(r, e);
}
/* the whole fork of an open file (SndStartFilePlay); the file's mark is left alone. AllocVec'd, 0 on error */
UBYTE *FileLoadRef(WORD ref, LONG *len)
{
    int i = FcbIndex(ref);
    UBYTE *b;
    if (i < 0 || FCB[i].eof <= 0) return 0;
    b = AllocVec(FCB[i].eof, MEMF_PUBLIC);
    if (!b) return 0;
    Seek(FCB[i].fh, 0, OFFSET_BEGINNING);
    *len = Read(FCB[i].fh, b, FCB[i].eof);
    Seek(FCB[i].fh, FCB[i].pos, OFFSET_BEGINNING);
    if (*len <= 0) { FreeVec(b); return 0; }
    return b;
}
static void T_Close(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    if (i < 0) { Done(r, rfNumErr); return; }
    Close(FCB[i].fh);
    FCB[i].fh = 0;
    Done(r, noErr);
}
static LONG NewPos(int i, ULONG pb)
{
    UWORD m = RW(pb + PB_POSMODE) & 3;
    LONG off = RL(pb + PB_POSOFF);
    if (m == 1) return off;                 /* fsFromStart */
    if (m == 2) return FCB[i].eof + off;    /* fsFromLEOF */
    if (m == 3) return FCB[i].pos + off;    /* fsFromMark */
    return FCB[i].pos;                      /* fsAtMark */
}
static void T_Read(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    int i = FcbIndex(SW(pb + PB_REF));
    LONG pos, req, got;
    if (i < 0) { Done(r, rfNumErr); return; }
    pos = NewPos(i, pb);
    req = RL(pb + PB_REQ);
    if (pos < 0) { WL(pb + PB_ACT, 0); Done(r, posErr); return; }
    if (pos != FCB[i].pos || 1) Seek(FCB[i].fh, pos, OFFSET_BEGINNING);
    if (pos + req > FCB[i].eof) req = FCB[i].eof - pos;
    if (req < 0) req = 0;
    got = req ? Read(FCB[i].fh, (APTR)RL(pb + PB_BUF), req) : 0;
    if (got < 0) got = 0;
    FCB[i].pos = pos + got;
    WL(pb + PB_ACT, got);
    WL(pb + PB_POSOFF, FCB[i].pos);
    Done(r, got < (LONG)RL(pb + PB_REQ) ? eofErr : noErr);
}
static void T_Write(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    int i = FcbIndex(SW(pb + PB_REF));
    LONG pos, got;
    if (i < 0) { Done(r, rfNumErr); return; }
    pos = NewPos(i, pb);
    Seek(FCB[i].fh, pos, OFFSET_BEGINNING);
    got = Write(FCB[i].fh, (APTR)RL(pb + PB_BUF), RL(pb + PB_REQ));
    if (got < 0) got = 0;
    FCB[i].pos = pos + got;
    if (FCB[i].pos > FCB[i].eof) FCB[i].eof = FCB[i].pos;
    WL(pb + PB_ACT, got);
    WL(pb + PB_POSOFF, FCB[i].pos);
    Done(r, got == (LONG)RL(pb + PB_REQ) ? noErr : ioErr);
}
static void T_GetEOF(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    if (i < 0) { Done(r, rfNumErr); return; }
    WL(r->a[0] + PB_MISC, FCB[i].eof);
    Done(r, noErr);
}
static void T_SetEOF(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    if (i < 0) { Done(r, rfNumErr); return; }
    SetFileSize(FCB[i].fh, RL(r->a[0] + PB_MISC), OFFSET_BEGINNING);
    FCB[i].eof = RL(r->a[0] + PB_MISC);
    Done(r, noErr);
}
/* PBAllocate / PBAllocContig: reserve space for a file. AmigaOS file systems allocate as they write,
 * so every request is granted (ioActCount = ioReqCount); Settlers II calls it on its saved games */
static void T_Allocate(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    if (i < 0) { Done(r, rfNumErr); return; }
    WL(r->a[0] + PB_ACT, RL(r->a[0] + PB_REQ));
    Done(r, noErr);
}
static void T_GetFPos(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    if (i < 0) { Done(r, rfNumErr); return; }
    WL(r->a[0] + PB_POSOFF, FCB[i].pos);
    WL(r->a[0] + PB_REQ, 0); WL(r->a[0] + PB_ACT, 0);
    Done(r, noErr);
}
static void T_SetFPos(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    LONG pos;
    if (i < 0) { Done(r, rfNumErr); return; }
    pos = NewPos(i, r->a[0]);
    if (pos < 0) { Done(r, posErr); return; }
    if (pos > FCB[i].eof) { FCB[i].pos = FCB[i].eof; WL(r->a[0] + PB_POSOFF, FCB[i].pos); Done(r, eofErr); return; }
    FCB[i].pos = pos;
    WL(r->a[0] + PB_POSOFF, pos);
    Done(r, noErr);
}
static void PutVolName(ULONG pb)
{
    if (RL(pb + PB_NAME)) memcpy((void *)RL(pb + PB_NAME), VOLNAME, sizeof VOLNAME - 1);   /* Pascal string, length byte included */
}
static void T_GetVol(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    PutVolName(pb);
    WW(pb + PB_VREF, VREF);
    /* PBHGetVol: a WDParam block is 52 bytes - ioWDProcID 28, ioWDVRefNum 32, ioWDDirID 48. Writing
     * fields at 52/54 (as before) overwrote SimCity 2000's saved a6 and return address after its
     * 52-byte block on the stack */
    if (t & 0x200) { WL(pb + 28, 0); WW(pb + 32, VREF); WL(pb + PB_DIRID, ROOTID); }
    Done(r, noErr);
}
static void T_SetVol(Regs *r, UWORD t) { Done(r, noErr); }
static void T_GetVInfo(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    WORD idx = SW(pb + 28);
    int cd = 0;
    if (idx > (CDDir[0] ? 2 : 1)) { Done(r, nsvErr); return; }     /* one volume, two with CD= */
    if (idx == 2) cd = 1;
    else if (idx == 0 && SW(pb + PB_VREF) == CDVREF && CDDir[0]) cd = 1;
    else if (idx < 0 && RL(pb + PB_NAME) && RB(RL(pb + PB_NAME))) {     /* by name */
        UBYTE *n = (UBYTE *)RL(pb + PB_NAME);
        int k = n[0], v = 0;
        while (v < k && n[1 + v] != ':') v++;                   /* the volume part of a path */
        if (IsCDName((char *)n + 1, v)) cd = 1;
        else if (!(v == 10 && !strnicmp((char *)n + 1, "Execintosh", 10)) &&
                 !(v == 6 && !strnicmp((char *)n + 1, "WarMac", 6))) {   /* the old name still works */
            Log("GetVInfo: no volume \"%.*s\"\n", n[0], (char *)n + 1);
            Done(r, nsvErr);
            return;
        }
    }
    if (cd) {
        if (RL(pb + PB_NAME) && idx >= 0) {
            UBYTE *n = (UBYTE *)RL(pb + PB_NAME);
            n[0] = strlen(CDName); memcpy(n + 1, CDName, n[0]);
        }
        WW(pb + PB_VREF, CDVREF);
    } else {
        PutVolName(pb);
        WW(pb + PB_VREF, VREF);
    }
    WL(pb + 30, 0); WL(pb + 34, 0);             /* dates */
    WW(pb + 38, cd ? 0x8000 : 0);               /* attributes: a CD is locked by hardware */
    WW(pb + 40, 8);                             /* files in root */
    WW(pb + 42, 0);
    WW(pb + 44, 0);
    WW(pb + 46, 65535);                         /* allocation blocks */
    WL(pb + 48, 4096);                          /* block size */
    WL(pb + 52, 4096);
    WW(pb + 56, 0);
    WL(pb + 58, 100);
    WW(pb + 62, 32768);                         /* free blocks: 128 MB */
    if (t & 0x200) {                            /* HFS: signature, drive number, driver refnum */
        WW(pb + 64, 0x4244);
        if (cd) { WW(pb + 66, CDDRIVE); WW(pb + 68, CDDRVREF); } else WL(pb + 66, 0);
    }
    Done(r, noErr);
}
static void FillFInfo(ULONG fi, const char *leaf)
{
    ULONG type, creator;
    GetFInfo(leaf, &type, &creator);
    WL(fi, type); WL(fi + 4, creator); WW(fi + 8, 0); WL(fi + 10, 0); WW(fi + 14, 0);
}
static void T_GetFInfo(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char path[300], leaf[64];
    BPTR lock;
    struct FileInfoBlock *fib;
    LONG d = PBDir(pb, t);
    if (SW(pb + 28) > 0) { Done(r, fnfErr); return; }        /* indexed: not supported */
    MacToAmiga(RL(pb + PB_NAME), d, path, sizeof path, leaf);
    lock = Lock((STRPTR)path, ACCESS_READ);
    if (!lock) { Done(r, fnfErr); return; }
    fib = AllocDosObject(DOS_FIB, 0);
    Examine(lock, fib);
    WB(pb + 30, fib->fib_DirEntryType > 0 ? 0x10 : 0);
    FillFInfo(pb + 32, leaf);
    WL(pb + PB_DIRID, 100);
    WL(pb + 54, fib->fib_Size); WL(pb + 58, (fib->fib_Size + 4095) & ~4095);
    {
        char rp[310];
        BPTR rl;
        sprintf(rp, "%s.rsrc", path);
        rl = Lock((STRPTR)rp, ACCESS_READ);
        WL(pb + 64, 0); WL(pb + 68, 0);
        if (rl) { Examine(rl, fib); WL(pb + 64, fib->fib_Size); WL(pb + 68, (fib->fib_Size + 4095) & ~4095); UnLock(rl); }
    }
    WL(pb + 72, 0); WL(pb + 76, 0);
    FreeDosObject(DOS_FIB, fib);
    UnLock(lock);
    Done(r, noErr);
}
static void T_SetFInfo(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char path[300], leaf[64];
    MacToAmiga(RL(pb + PB_NAME), PBDir(pb, t), path, sizeof path, leaf);
    SetFInfo(leaf, RL(pb + 32), RL(pb + 36));
    SaveFInfo(path, RL(pb + 32), RL(pb + 36));
    Done(r, noErr);
}
static void T_Create(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char path[300], leaf[64];
    BPTR l, f;
    MacToAmiga(RL(pb + PB_NAME), PBDir(pb, t), path, sizeof path, leaf);
    if ((l = Lock((STRPTR)path, ACCESS_READ))) { UnLock(l); Done(r, dupFNErr); return; }
    f = Open((STRPTR)path, MODE_NEWFILE);
    if (!f) { Done(r, ioErr); return; }
    Close(f);
    Log("created \"%s\"\n", leaf);
    Done(r, noErr);
}
static void T_Delete(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char path[300], rp[310];
    MacToAmiga(RL(pb + PB_NAME), PBDir(pb, t), path, sizeof path, 0);
    sprintf(rp, "%s.rsrc", path);
    DeleteFile((STRPTR)rp);
    Done(r, DeleteFile((STRPTR)path) ? noErr : fnfErr);
}
static void T_FlushVol(Regs *r, UWORD t) { Done(r, noErr); }
static void T_Control(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    static int n, nc;
    WORD e;
    if (SW(pb + PB_REF) == CDDRVREF && CDDir[0] && CDControl(pb, &e)) {
        if (nc++ < 16) Log("CD Control csCode %d -> %d\n", SW(pb + 26), e);
        Done(r, e);
        return;
    }
    if (n++ < 8) Log("PBControl refnum %d csCode %d: no driver\n", SW(pb + PB_REF), SW(pb + 26));
    Done(r, controlErr);
}
static void T_Status(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    static int n;
    if (n++ < 8) Log("PBStatus refnum %d csCode %d: no driver\n", SW(pb + PB_REF), SW(pb + 26));
    Done(r, statusErr);
}

/* HFSDispatch (A060), selector in d0 */
static void T_HFSDispatch(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    switch (r->d[0] & 0xFF) {
    case 0x30: {                                        /* PBHGetVolParms: version 1, no special features */
        ULONG buf = RL(pb + PB_BUF);
        LONG req = RL(pb + PB_REQ), n = req < 14 ? req : 14;
        UBYTE info[14] = { 0, 1 };                      /* vMVersion 1, vMAttrib 0, vMLocalHand 0, vMServerAdr 0 */
        if (buf && n > 0) memcpy((void *)buf, info, n);
        WL(pb + PB_ACT, n > 0 ? n : 0);
        Done(r, noErr);
        return;
    }
    case 0x01:                                          /* OpenWD: the directory id is the WD refnum */
        WW(pb + PB_VREF, VREF);
        Done(r, noErr);
        break;
    case 0x02: Done(r, noErr); break;                   /* CloseWD */
    case 0x07:                                          /* GetWDInfo */
        WW(pb + 32, VREF); WL(pb + 48, ROOTID);
        PutVolName(pb);
        Done(r, noErr);
        break;
    case 0x08: {                                        /* GetFCBInfo */
        int i = FcbIndex(SW(pb + PB_REF));
        if (SW(pb + 28) != 0 || i < 0) { Done(r, rfNumErr); break; }
        if (RL(pb + PB_NAME)) { UBYTE *n = (UBYTE *)RL(pb + PB_NAME); n[0] = strlen(FCB[i].leaf); memcpy(n + 1, FCB[i].leaf, n[0]); }
        WL(pb + 32, 0); WW(pb + 36, FCB[i].rsrc ? 0x0200 : 0); WW(pb + 38, 0);
        WL(pb + 40, FCB[i].eof); WL(pb + 44, FCB[i].eof); WL(pb + 48, FCB[i].pos);
        WW(pb + 52, VREF); WL(pb + 54, 0); WL(pb + 58, FCB[i].dirid);
        Done(r, noErr);
        break;
    }
    case 0x09: {                                        /* GetCatInfo */
        char path[300], leaf[64];
        BPTR l;
        if (SW(pb + 28) != 0) {                         /* by index or the directory itself */
            if (SW(pb + 28) < 0) {
                WB(pb + 30, 0x10); WL(pb + PB_DIRID, RL(pb + PB_DIRID) ? RL(pb + PB_DIRID) : ROOTID);
                WL(pb + 100, 1);                         /* ioDrParID */
                Done(r, noErr);
            } else Done(r, fnfErr);
            break;
        }
        MacToAmiga(RL(pb + PB_NAME), DirFor(SW(pb + PB_VREF), RL(pb + PB_DIRID)), path, sizeof path, leaf);
        l = Lock((STRPTR)path, ACCESS_READ);
        if (!l) { Done(r, fnfErr); break; }
        {
            struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
            Examine(l, fib);
            if (fib->fib_DirEntryType > 0) {
                char rel[256];
                RelOf(path, rel, sizeof rel);
                WB(pb + 30, 0x10);
                WL(pb + PB_DIRID, DirID(rel));
                WL(pb + 100, ROOTID);
            } else {
                WB(pb + 30, 0);
                FillFInfo(pb + 32, leaf);
                WL(pb + 54, fib->fib_Size);
                WL(pb + 100, RL(pb + PB_DIRID) ? RL(pb + PB_DIRID) : ROOTID);
            }
            FreeDosObject(DOS_FIB, fib);
        }
        UnLock(l);
        Done(r, noErr);
        break;
    }
    case 0x0A: Done(r, noErr); break;                   /* SetCatInfo */
    case 0x1A: T_Open(r, 0xA200); break;                /* OpenDF */
    case 0x1B: {                                        /* MakeFSSpec (PB form) */
        Done(r, paramErr);
        break;
    }
    default:
        Fatal("HFSDispatch selector $%02lX not implemented", r->d[0] & 0xFF);
    }
}

/* ---- FSSpec calls (HighLevelFSDispatch AA52, Pascal stack, selector in d0) ---- */

static void SpecPath(ULONG spec, char *path, char *leaf)
{
    MacToAmiga(spec + 6, DirFor(SW(spec), RL(spec + 2)), path, 300, leaf);
}
/* FSMakeFSSpec's work: name (Pascal string in Mac memory: a leaf, a partial or a full path) relative
 * to vRef/dirID -> FSSpec at spec. Returns noErr, or fnfErr if the file is not there (the spec is
 * filled in either way, as on the Mac). Also used by ResolveAlias. */
static WORD MakeSpec(WORD vref, LONG dirID, ULONG name, ULONG spec)
{
    char path[300], leaf[64];
    LONG d = DirFor(vref, dirID);
    BPTR l;
    UBYTE *n = (UBYTE *)name;
    int k = n ? n[0] : 0, s = 0;
    if (n && k && n[1] != ':' && memchr(n + 1, ':', k)) {  /* a full path: its volume */
        int v = 0;
        while (v < k && n[1 + v] != ':') v++;
        vref = IsCDName((char *)n + 1, v) ? CDVREF : VREF;
    }
    MacToAmiga(name, d, path, sizeof path, leaf);
    if (k) {   /* the spec's directory: the one the file is in (a full path's folder, or d) */
        char dir[300], rel[256];
        strcpy(dir, path);
        *PathPart(dir) = 0;
        d = RelOf(dir, rel, sizeof rel) ? DirID(rel) : ROOTID;
        if (d < 0) d = ROOTID;
    }
    WW(spec, vref == CDVREF ? CDVREF : VREF);
    WL(spec + 2, d);
    for (s = k; s > 0 && n[s] != ':'; s--) ;
    WB(spec + 6, k - s);
    memcpy((void *)(spec + 7), n + s + 1, k - s);
    l = Lock((STRPTR)path, ACCESS_READ);
    if (l) UnLock(l);
    return l ? noErr : fnfErr;
}
/* an empty resource fork (header + 30-byte map) as PATH.rsrc. Like the Mac: fine when the fork is
 * missing or empty (SimCity 2000 opens it with PBOpenRF first, which leaves an empty one), dupFNErr
 * when it already has a map */
static WORD MakeResFork(const char *path)
{
    char rp[310];
    BPTR f;
    UBYTE b[256 + 30];
    LONG n;
    sprintf(rp, "%s.rsrc", path);
    if ((f = Open((STRPTR)rp, MODE_OLDFILE))) {
        Seek(f, 0, OFFSET_END);
        n = Seek(f, 0, OFFSET_BEGINNING);
        Close(f);
        if (n > 0) return dupFNErr;
    }
    if (!(f = Open((STRPTR)rp, MODE_NEWFILE))) return ioErr;
    memset(b, 0, sizeof b);
    WL(b, 256); WL(b + 4, 256); WL(b + 8, 0); WL(b + 12, 30);
    memcpy(b + 256, b, 16);
    WW(b + 256 + 24, 28); WW(b + 256 + 26, 30); WW(b + 256 + 28, 0xFFFF);
    n = Write(f, b, sizeof b);
    Close(f);
    return n == sizeof b ? noErr : ioErr;
}

static ULONG T_HighLevelFS(Regs *r, ULONG sp)
{
    char path[300], leaf[64];
    switch (r->d[0] & 0xF) {
    case 0x1:                                           /* FSMakeFSSpec(vRef, dirID, name, VAR spec) */
        WW(sp + 14, MakeSpec(SW(sp + 12), RL(sp + 8), RL(sp + 4), RL(sp)));
        return sp + 14;
    case 0x2: case 0x3: {                               /* FSpOpenDF / FSpOpenRF(spec, perm, VAR ref) */
        WORD e, ref;
        SpecPath(RL(sp + 6), path, leaf);
        ref = OpenFork(path, leaf, RL(RL(sp + 6) + 2), RB(sp + 4 + 1), (r->d[0] & 0xF) == 3, &e);
        WW(RL(sp), ref);
        WW(sp + 10, e);
        return sp + 10;
    }
    case 0x4: case 0xE: {                               /* FSpCreate / FSpCreateResFile(spec, creator, type, script) */
        BPTR f, l;
        int sel = r->d[0] & 0xF;
        SpecPath(RL(sp + 10), path, leaf);
        SetFInfo(leaf, RL(sp + 2), RL(sp + 6));
        if (sel == 0xE) {
            WORD e = MakeResFork(path);
            if (e == noErr) SaveFInfo(path, RL(sp + 2), RL(sp + 6));
            Log("FSpCreateResFile \"%s\" (err %d)\n", leaf, e);
            WW(LM_ResErr, e);
            return sp + 14;
        }
        if ((l = Lock((STRPTR)path, ACCESS_READ))) {   /* (an existing file stays as it is) */
            UnLock(l);
            WW(sp + 14, dupFNErr); return sp + 14;
        }
        f = Open((STRPTR)path, MODE_NEWFILE);
        if (f) Close(f);
        if (f) { if (sel == 0xE) path[strlen(path) - 5] = 0; SaveFInfo(path, RL(sp + 2), RL(sp + 6)); }
        Log("FSpCreate%s \"%s\"\n", sel == 0xE ? "ResFile" : "", leaf);
        if (sel == 4) { WW(sp + 14, f ? noErr : ioErr); return sp + 14; }
        WW(LM_ResErr, f ? noErr : ioErr);
        return sp + 14;
    }
    case 0x5: {                                         /* FSpDirCreate(spec, script, VAR createdDirID) */
        BPTR l;
        WORD e = noErr;
        const char *rel;
        SpecPath(RL(sp + 6), path, leaf);
        if ((l = Lock((STRPTR)path, ACCESS_READ))) e = dupFNErr;
        else if (!(l = CreateDir((STRPTR)path))) e = ioErr;
        if (l) UnLock(l);
        rel = path + strlen(AppDir);
        while (*rel == '/') rel++;
        if (RL(sp)) WL(RL(sp), e == ioErr ? 0 : DirID(rel));
        Log("FSpDirCreate \"%s\" -> dir %ld (err %d)\n", rel, e == ioErr ? 0 : DirID(rel), e);
        WW(sp + 10, e);
        return sp + 10;
    }
    case 0x6: {                                         /* FSpDelete(spec) */
        char rp[310];
        SpecPath(RL(sp), path, leaf);
        sprintf(rp, "%s.rsrc", path);
        DeleteFile((STRPTR)rp);
        WW(sp + 4, DeleteFile((STRPTR)path) ? noErr : fnfErr);
        return sp + 4;
    }
    case 0x7: {                                         /* FSpGetFInfo(spec, VAR info) */
        BPTR l;
        SpecPath(RL(sp + 4), path, leaf);
        l = Lock((STRPTR)path, ACCESS_READ);
        if (!l) { char rp[310]; sprintf(rp, "%s.rsrc", path); l = Lock((STRPTR)rp, ACCESS_READ); }
        if (l) UnLock(l);
        FillFInfo(RL(sp), leaf);
        WW(sp + 8, l ? noErr : fnfErr);
        return sp + 8;
    }
    case 0x8: {                                         /* FSpSetFInfo */
        ULONG fi = RL(sp);
        SpecPath(RL(sp + 4), path, leaf);
        SetFInfo(leaf, RL(fi), RL(fi + 4));
        SaveFInfo(path, RL(fi), RL(fi + 4));
        WW(sp + 8, noErr);
        return sp + 8;
    }
    case 0xD: {                                         /* FSpOpenResFile(spec, perm): refnum */
        int ref;
        SpecPath(RL(sp + 2), path, leaf);
        strcat(path, ".rsrc");
        ref = ResOpenFork(path, leaf);
        WW(sp + 6, ref ? ref : -1);
        WW(LM_ResErr, ref ? noErr : fnfErr);
        return sp + 6;
    }
    }
    Fatal("HighLevelFSDispatch selector %ld not implemented", r->d[0] & 0xF);
    return sp;
}

/* CreateResFile(name) / HCreateResFile(vRef, dirID, name): an empty resource map (fileman MakeResFork) */
static ULONG T_CreateResFile(Regs *r, ULONG sp)
{
    char path[300], leaf[64];
    WORD e;
    MacToAmiga(RL(sp), 0, path, sizeof path, leaf);
    e = MakeResFork(path);
    Log("CreateResFile \"%s\" (err %d)\n", leaf, e);
    WW(LM_ResErr, e);
    return sp + 4;
}
static ULONG T_HCreateResFile(Regs *r, ULONG sp)
{
    char path[300], leaf[64];
    WORD e;
    MacToAmiga(RL(sp), RL(sp + 4), path, sizeof path, leaf);
    e = MakeResFork(path);
    Log("HCreateResFile \"%s\" (err %d)\n", leaf, e);
    WW(LM_ResErr, e);
    return sp + 10;
}

/* HOpenResFile(vRef, dirID, name, perm): refnum */
static ULONG T_HOpenResFile(Regs *r, ULONG sp)
{
    char path[300], leaf[64];
    int ref;
    MacToAmiga(RL(sp + 2), RL(sp + 6), path, sizeof path, leaf);
    strcat(path, ".rsrc");
    ref = ResOpenFork(path, leaf);
    WW(sp + 12, ref ? ref : -1);
    WW(LM_ResErr, ref ? noErr : fnfErr);
    return sp + 12;
}

/* AliasDispatch: FindFolder, ResolveAliasFile */
static ULONG T_AliasDispatch(Regs *r, ULONG sp)
{
    switch (r->d[0] & 0xFFFF) {
    case 0x0000: {                                      /* FindFolder(vRef, type, create, VAR vRef, VAR dirID) */
        ULONG ty = RL(sp + 10);
        Log("FindFolder '%c%c%c%c' -> the program directory\n", (int)(ty >> 24), (int)(ty >> 16 & 255), (int)(ty >> 8 & 255), (int)(ty & 255));
        WW(RL(sp + 4), VREF);
        WL(RL(sp), ROOTID);
        WW(sp + 16, noErr);
        return sp + 16;
    }
    case 0x000C:                                        /* ResolveAliasFile(spec, chains, VAR isFolder, VAR wasAliased) */
        WB(RL(sp + 4), 0);
        WB(RL(sp), 0);
        WW(sp + 14, noErr);
        return sp + 14;
    case 0x0003: {
        /* ResolveAlias(fromFile, alias, VAR target, VAR wasChanged): our aliases hold a full path */
        ULONG h = RL(sp + 8), target = RL(sp + 4), p;
        WORD e;
        if (RL(sp)) WB(RL(sp), 0);
        if (!h || !(p = RL(h)) || RL(p + 6) != 0x4558414C) {
            Log("ResolveAlias: not one of our aliases\n");
            WW(sp + 16, paramErr);
            return sp + 16;
        }
        e = MakeSpec(0, 0, p + 10, target);
        Log("ResolveAlias \"%.*s\" -> %s\n", RB(p + 10), (char *)p + 11, e ? "not found" : "found");
        WW(sp + 16, e);
        return sp + 16;
    }
    case 0x0009: {
        /* NewAliasMinimalFromFullPath(fullPathLength, fullPath, zoneName, serverName, VAR alias):
         * our alias record is userType (0), aliasSize, 'EXAL', then the full path as a Pascal
         * string - enough for ResolveAlias to find the file again (Settlers II keeps one) */
        int n = SW(sp + 16);
        ULONG path = RL(sp + 12), h;
        if (n < 0) n = 0;
        if (n > 255) n = 255;
        h = MMNewHandle(10 + 1 + n, 1);
        if (!h) { WL(RL(sp), 0); WW(sp + 18, memFullErr); return sp + 18; }
        WL(RL(h), 0); WW(RL(h) + 4, 10 + 1 + n); WL(RL(h) + 6, 0x4558414C);   /* 'EXAL' */
        WB(RL(h) + 10, n);
        if (n) memcpy((void *)(RL(h) + 11), (void *)path, n);
        Log("NewAliasMinimalFromFullPath \"%.*s\"\n", n, (char *)path);
        WL(RL(sp), h);
        WW(sp + 18, noErr);
        return sp + 18;
    }
    }
    Fatal("AliasDispatch selector $%lX not implemented", r->d[0] & 0xFFFF);
    return sp;
}

void FileCleanup(void)
{
    int i;
    for (i = 0; i < MAXFCB; i++)
        if (FCB[i].fh) { Close(FCB[i].fh); FCB[i].fh = 0; }
    if (CDMounted) {                                    /* the CD image mounted for CD= */
        static char cmd[340];
        snprintf(cmd, sizeof cmd, "%s " CDDEV " UNMOUNT QUIET", MountCmd);
        SystemTagList((STRPTR)cmd, 0);
        CDMounted = 0;
    }
}

void FileInstallTraps(void)
{
    DirPath[ROOTID][0] = 0;
    if (CDDir[0]) { char m[2] = { CDMARK, 0 }; CDRoot = DirID(m); }
    SetOS(0xA000, T_Open);
    SetOS(0xA00A, T_Open);              /* OpenRF */
    SetOS(0xA001, T_Close);
    SetOS(0xA002, T_Read);
    SetOS(0xA003, T_Write);
    SetOS(0xA004, T_Control);
    SetOS(0xA005, T_Status);
    SetOS(0xA007, T_GetVInfo);
    SetOS(0xA008, T_Create);
    SetOS(0xA009, T_Delete);
    SetOS(0xA00C, T_GetFInfo);
    SetOS(0xA00D, T_SetFInfo);
    SetOS(0xA010, T_Allocate);          /* PBAllocate (and PBAllocContig, $A210) */
    SetOS(0xA011, T_GetEOF);
    SetOS(0xA012, T_SetEOF);
    SetOS(0xA013, T_FlushVol);
    SetOS(0xA014, T_GetVol);
    SetOS(0xA015, T_SetVol);
    SetOS(0xA018, T_GetFPos);
    SetOS(0xA044, T_SetFPos);
    SetOS(0xA060, T_HFSDispatch);
    SetTB(0xAA52, T_HighLevelFS);
    SetTB(0xA81A, T_HOpenResFile);
    SetTB(0xA81B, T_HCreateResFile);
    SetTB(0xA9B1, T_CreateResFile);
    SetTB(0xA823, T_AliasDispatch);
}
