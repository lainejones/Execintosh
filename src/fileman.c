/* fileman.c - Execintosh: File Manager on dos.library. One Mac volume, "Execintosh" (vRefNum -1), whose root
 * directory (dirID 2) is the program directory; subdirectories get dirIDs as they are met. A Mac
 * file's data fork is the Amiga file of that name, its resource fork "<name>.rsrc". Finder info
 * (type/creator) is remembered in memory for files the program creates, and known for War Data. */
#include <exec/exec.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>
#include <devices/scsidisk.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "mac.h"
#include "ppc.h"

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
/* the last file or disk the program asked for and did not get (main.c names it if the program then quits at once) */
char LastMiss[72];
int LastMissVol;
static void NoteMiss(const char *name, int len, int vol)
{
    int i, c = 0;
    if (len > 70) len = 70;
    for (i = 0; i < len; i++) LastMiss[c++] = (UBYTE)name[i] >= 32 && name[i] != 127 ? name[i] : '?';
    LastMiss[c] = 0;
    LastMissVol = vol;
}
#define posErr (-40)

/* ---- a second volume (CD="Name=drawer"): Warcraft II wants its CD, "Warcraft II CD" ---- */
#define CDVREF (-2)
#define CDMARK '\001'                   /* a DirPath starting with this is relative to CDDir */
static char CDDir[256], CDName[64];
static LONG CDRoot = -1;
static int CDMounted;
#define CDDEV "XCD0:"
void FileSetCue(const char *path);
static void FileTocFromDrive(const char *drive);
static int TocFirst, TocLast;                  /* (the CD's track list: below) */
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
/* "CD0:": a mounted device and nothing after the colon - the CD drive with the game's Mac CD in it,
 * read by MacMount like an image (MacBrowse 1.4 reads the drive's sectors). Not locked: a Mac CD in
 * a drive whose filesystem cannot read it would bring up "Not a DOS disk". */
static int IsDrive(const char *s)
{
    size_t n = strlen(s);
    char dn[40];
    struct DosList *dl;
    int r;
    if (n < 2 || n > sizeof dn || s[n - 1] != ':' || strchr(s, ':') != s + n - 1 || strchr(s, '/')) return 0;
    memcpy(dn, s, n - 1); dn[n - 1] = 0;
    dl = LockDosList(LDF_DEVICES | LDF_READ);
    r = FindDosEntry(dl, (STRPTR)dn, LDF_DEVICES) != 0;
    UnLockDosList(LDF_DEVICES | LDF_READ);
    return r;
}
int FileIsDrive(const char *s) { return IsDrive(s); }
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
    if (IsDrive(where) || IsFile(where)) {              /* a CD image, or the CD drive */
        size_t n = strlen(where);
        if (!MountCD(where)) return;
        strcpy(CDDir, CDDEV);
        if (n > 4 && !stricmp(where + n - 4, ".cue")) FileSetCue(where);    /* its tracks too */
        else if (IsDrive(where) && !TocLast) FileTocFromDrive(where);       /* or the drive's own */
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
#define HDDRIVE 8                       /* the main volume's drive number, and its driver's refnum (a SCSI */
#define HDDRVREF (-33)                  /* disk at ID 0): a volume with drive 0 reads as "offline" */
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
/* the track list from the drive itself (CD=CD0: and no CUE=): SCSI READ TOC through the drive's
 * exec device (from its mount entry), in MSF form - absolute disc frames, as Toc[] keeps them.
 * Settlers II quits at start when its .AppleCD check finds no tracks. */
static void FileTocFromDrive(const char *drive)
{
    static char dev[64];
    static UBYTE buf[804], sense[20];
    static UBYTE cdb[10] = { 0x43, 0x02, 0, 0, 0, 0, 0, 804 >> 8, 804 & 255, 0 };
    struct SCSICmd sc;
    struct MsgPort *mp;
    struct IOStdReq *io;
    struct DosList *dl;
    ULONG unit = 0, flags = 0;
    size_t n = strlen(drive);
    int i, len;
    char dn[40];
    if (n < 2 || n > sizeof dn) return;
    memcpy(dn, drive, n - 1); dn[n - 1] = 0;
    dev[0] = 0;
    dl = LockDosList(LDF_DEVICES | LDF_READ);
    if ((dl = FindDosEntry(dl, (STRPTR)dn, LDF_DEVICES))) {
        struct FileSysStartupMsg *fs = (struct FileSysStartupMsg *)BADDR(dl->dol_misc.dol_handler.dol_Startup);
        if ((ULONG)fs > 1024 && TypeOfMem(fs)) {
            const UBYTE *b = BADDR(fs->fssm_Device);
            if (b && b[0] < sizeof dev) { memcpy(dev, b + 1, b[0]); dev[b[0]] = 0; }
            unit = fs->fssm_Unit; flags = fs->fssm_Flags;
        }
    }
    UnLockDosList(LDF_DEVICES | LDF_READ);
    if (!dev[0]) return;
    if (!(mp = CreateMsgPort())) return;
    if (!(io = (struct IOStdReq *)CreateIORequest(mp, sizeof *io))) { DeleteMsgPort(mp); return; }
    if (!OpenDevice((STRPTR)dev, unit, (struct IORequest *)io, flags)) {
        memset(&sc, 0, sizeof sc);
        sc.scsi_Data = (UWORD *)buf; sc.scsi_Length = sizeof buf;
        sc.scsi_Command = cdb; sc.scsi_CmdLength = 10;
        sc.scsi_Flags = SCSIF_READ | SCSIF_AUTOSENSE; sc.scsi_SenseData = sense; sc.scsi_SenseLength = sizeof sense;
        io->io_Command = HD_SCSICMD; io->io_Data = &sc; io->io_Length = sizeof sc;
        if (!DoIO((struct IORequest *)io) && !sc.scsi_Status && sc.scsi_Actual >= 12) {
            len = (buf[0] << 8 | buf[1]) + 2;
            if (len > (int)sc.scsi_Actual) len = sc.scsi_Actual;
            for (i = 4; i + 8 <= len; i += 8) {
                const UBYTE *d = buf + i;
                ULONG f = ((ULONG)d[5] * 60 + d[6]) * 75 + d[7];
                if (d[2] == 0xAA) TocLeadOut = f;
                else if (d[2] >= 1 && d[2] <= 99) {
                    Toc[d[2]] = (ULONG)(d[1] & 15) << 24 | f;
                    if (!TocFirst || d[2] < TocFirst) TocFirst = d[2];
                    if (d[2] > TocLast) TocLast = d[2];
                }
            }
            Log("CD %s: tracks %d-%d from the drive (%s unit %lu), lead-out at frame %lu\n", drive, TocFirst, TocLast, dev, unit, TocLeadOut);
        } else Log("CD %s: the drive gave no track list (%s unit %lu)\n", drive, dev, unit);
        CloseDevice((struct IORequest *)io);
    }
    DeleteIORequest((struct IORequest *)io);
    DeleteMsgPort(mp);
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
#define MAXDIRS 160                 /* (Photoshop 4.0's Plug-ins: 34 folders, all walked at start) */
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
/* FindFolder's Desktop Folder: a dirID of its own that leads to the program directory. With ROOTID
 * Photoshop 4.0 took the program directory for the Desktop ("Select "Desktop"") */
#define DESKID 0x7FFF0002L
/* and its Preferences folder the same way: "Preferences" in the root, which leads to the program
 * directory too. As the root itself, Microsoft Excel 4.0 built the path "Volume::Excel Settings (4)"
 * from it (it climbs from the folder to the root and never expects to start there) and said
 * "Filename is not valid" at every quit */
#define PREFID 0x7FFF0003L
#define PREFNAME "Preferences"
/* (Microsoft Excel 5.0 does the same with its temporary files: "Volume::B7B10000") */
#define TEMPID 0x7FFF0004L
#define TEMPNAME "Temporary Items"
#define IsSysDir(id) ((ULONG)(id) == (ULONG)DESKID || (ULONG)(id) == (ULONG)PREFID || (ULONG)(id) == (ULONG)TEMPID)
/* Working directories: a WD refnum stands for one directory (OpenWD, and the default directory as
 * GetVol reports it). WDBASE - dirID, so -0x4002 .. -0x40A1. The default directory is set by
 * (H)SetVol: Civilization II sets it to its Support folder and opens INTER.DAT with vRef 0, dirID 0. */
#define WDBASE (-0x4000)
#define IsWD(v) ((v) <= WDBASE - ROOTID && (v) > WDBASE - MAXDIRS)
#define WDOf(d) ((WORD)(WDBASE - (d)))
static LONG DefDir = ROOTID;
static LONG DirFor(WORD vref, LONG dirid)
{
    if (IsSysDir(dirid)) return ROOTID;
    if (vref == CDVREF && CDRoot > 0 && (dirid == 0 || dirid == ROOTID || dirid == 1)) return CDRoot;
    if (dirid) return dirid;
    if (IsWD(vref)) return WDBASE - vref;
    if (vref == 0) return DefDir;
    return ROOTID;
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
/* Mac Roman <-> Latin-1 in file names, the same table as MacBrowse (charset.c), so a program finds the
 * files MacBrowse/InstallGame copied: a Mac character with no Latin-1 one has an ASCII stand-in
 * ("Tim\xAA Audio" -> "TimT Audio", The Incredible Machine), which is not converted back */
static const UBYTE M2L[128] = {
    0xC4,0xC5,0xC7,0xC9,0xD1,0xD6,0xDC,0xE1,0xE0,0xE2,0xE4,0xE3,0xE5,0xE7,0xE9,0xE8,
    0xEA,0xEB,0xED,0xEC,0xEE,0xEF,0xF1,0xF3,0xF2,0xF4,0xF6,0xF5,0xFA,0xF9,0xFB,0xFC,
    '+', 0xB0,0xA2,0xA3,0xA7,0xB7,0xB6,0xDF,0xAE,0xA9,'T', 0xB4,0xA8,'#', 0xC6,0xD8,
    '8', 0xB1,'<', '>', 0xA5,0xB5,'d', 'S', 'P', 'p', 'S', 0xAA,0xBA,'O', 0xE6,0xF8,
    0xBF,0xA1,0xAC,'v', 'f', '~', 'D', 0xAB,0xBB,'.', 0xA0,0xC0,0xC3,0xD5,'O', 'o',
    '-', '-', '"', '"', '\'','\'',0xF7,'o', 0xFF,'Y', '/', 0xA4,'<', '>', 'f', 'f',
    '+', '.', ',', '"', '%', 0xC2,0xCA,0xC1,0xCB,0xC8,0xCD,0xCE,0xCF,0xCC,0xD3,0xD4,
    '@', 0xD2,0xDA,0xDB,0xD9,'i', '^', '~', 0xAF,'u', '.', 0xB0,0xB8,'"', ',', '^' };
static UBYTE MacLat(UBYTE c) { return c < 0x80 ? c : M2L[c - 0x80]; }
static UBYTE LatMac(UBYTE c)
{
    int i;
    if (c < 0x80) return c;
    for (i = 0; i < 128; i++) if (M2L[i] == c) return 0x80 + i;
    return c;
}
/* an Amiga name as the Mac sees it, in place */
static void NameToMac(char *s) { for (; *s; s++) *s = LatMac((UBYTE)*s); }

static WORD NoForkErr(const char *rpath);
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
    if (i && !rel[0]) {                                 /* "Volume:Preferences:..." (see PREFID), unless there is such a drawer */
        static const char *const sys[2] = { PREFNAME, TEMPNAME };
        int k;
        for (k = 0; k < 2; k++) {
            int sl = strlen(sys[k]);
            char t[300]; BPTR l;
            if (strnicmp(mac + i, sys[k], sl) || (mac[i + sl] != ':' && mac[i + sl])) continue;
            strncpy(t, AppDir, sizeof t - 20); t[sizeof t - 20] = 0; AddPart(t, (STRPTR)sys[k], sizeof t);
            if ((l = Lock((STRPTR)t, ACCESS_READ))) UnLock(l);
            else { i += sl; if (mac[i] == ':') i++; }
            break;
        }
    }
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
        /* '/' is fine in a Mac name but separates directories in AmigaDOS: Civilization's default
         * saved-game name "Chf. Caesar/4000 BC" was read as a drawer. As MacBrowse does, '/' -> '_' */
        { char *s; for (s = comp; *s; s++) { *s = MacLat((UBYTE)*s); if (*s == '/') *s = '_'; } }
        if (mac[i] == ':') i++;
        if (j) AddPart(out, comp, outsize);
        if (leaf) strcpy(leaf, comp);
    }
    if (leaf && !n) leaf[0] = 0;
    return 1;
}

/* ---- Finder info we know or were told ----
 * Kept per Amiga path (the data fork's): a leaf name alone mixed up files of the same name in
 * different folders, and files outside the program folder were never found. */
#define MAXFINFO 48
static struct { char path[300]; ULONG type, creator; } FInfo[MAXFINFO];
static int NumFInfo, NextFInfo;
static void SetFInfo(const char *path, ULONG type, ULONG creator)
{
    int i;
    for (i = 0; i < NumFInfo; i++) if (!stricmp(FInfo[i].path, path)) break;
    if (i == NumFInfo) {
        if (NumFInfo < MAXFINFO) NumFInfo++;
        else { i = NextFInfo; NextFInfo = (NextFInfo + 1) % MAXFINFO; }   /* full: replace the oldest */
    }
    strncpy(FInfo[i].path, path, 299); FInfo[i].path[299] = 0; FInfo[i].type = type; FInfo[i].creator = creator;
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
/* the Finder info entry (ID 9: type, creator ...) of an AppleDouble header file "._NAME", as
 * MacBrowse writes them with MODE DOUBLE (InstallGame): SimCity 2000's cities had no type without it,
 * and its Open box turned every one of them down */
static int LoadAppleDoubleFile(const char *ad, ULONG *type, ULONG *creator);
/* ... or of "NAME.rsrc", when the resource fork was unpacked as an AppleDouble file: Prince of Persia
 * takes only data files of type 'PPgf', and fell back from its colour pictures to the 1-bit ones */
static int LoadAppleDouble(const char *path, ULONG *type, ULONG *creator)
{
    char ad[310];
    strncpy(ad, path, 300); ad[300] = 0;
    { char *leaf = (char *)FilePart((STRPTR)ad); memmove(leaf + 2, leaf, strlen(leaf) + 1); leaf[0] = '.'; leaf[1] = '_'; }
    if (LoadAppleDoubleFile(ad, type, creator)) return 1;
    strncpy(ad, path, 300); ad[300] = 0; strcat(ad, ".rsrc");
    return LoadAppleDoubleFile(ad, type, creator);
}
static int LoadAppleDoubleFile(const char *ad, ULONG *type, ULONG *creator)
{
    UBYTE h[26 + 12 * 8], fi[8];
    BPTR f;
    int ok = 0, i, n;
    if (!(f = Open((STRPTR)ad, MODE_OLDFILE))) return 0;
    if (Read(f, h, sizeof h) >= 26 && (h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3]) == 0x00051607) {
        n = h[24] << 8 | h[25];
        if (n > 8) n = 8;
        for (i = 0; i < n && !ok; i++) {
            const UBYTE *e = h + 26 + 12 * i;
            ULONG id = (ULONG)e[0] << 24 | e[1] << 16 | e[2] << 8 | e[3], off = (ULONG)e[4] << 24 | e[5] << 16 | e[6] << 8 | e[7];
            if (id == 9 && Seek(f, off, OFFSET_BEGINNING) >= 0 && Read(f, fi, 8) == 8) {
                *type = (ULONG)fi[0] << 24 | (ULONG)fi[1] << 16 | fi[2] << 8 | fi[3];
                *creator = (ULONG)fi[4] << 24 | (ULONG)fi[5] << 16 | fi[6] << 8 | fi[7];
                ok = 1;
            }
        }
    }
    Close(f);
    return ok;
}
static int LoadFInfo(const char *dpath, ULONG *type, ULONG *creator)
{
    char path[310];
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
    int k, ok = 0;
    if (!fib) return 0;
    for (k = 0; k < 2 && !ok; k++) {
        BPTR l;
        strncpy(path, dpath, 300); path[300] = 0;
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
    return ok || LoadAppleDouble(dpath, type, creator);
}
/* path: the Amiga path of the data fork; leaf: its name */
static void GetFInfo(const char *path, const char *leaf, ULONG *type, ULONG *creator)
{
    int i;
    for (i = 0; i < NumFInfo; i++)
        if (!stricmp(FInfo[i].path, path)) { *type = FInfo[i].type; *creator = FInfo[i].creator; return; }
    if (LoadFInfo(path, type, creator)) { SetFInfo(path, *type, *creator); return; }
    if (!stricmp(leaf, "War Data")) { *type = 0x44617461; *creator = 0x57617244; return; }   /* Data/WarD */
    if (!stricmp(leaf, "Warcraft")) { *type = 0x4150504C; *creator = 0x57617231; return; }   /* APPL/War1 */
    *type = 0x54455854; *creator = 0x3F3F3F3F;                                               /* TEXT/???? */
}

/* the Amiga path of a directory (dirID) of the program volume */
static void DirAmiga(LONG dir, char *out, int size)
{
    strncpy(out, AppDir, size - 1); out[size - 1] = 0;
    if (dir > ROOTID && dir < NumDirs && DirPath[dir][0] && DirPath[dir][0] != CDMARK) AddPart(out, DirPath[dir], size);
}
/* the files (and, with dirs, the folders: type 'fold') of a directory of the program volume, both forks
 * once, for Standard File: names as Pascal strings in names[i], types; sorted by name; the count */
#define FOLDTYPE 0x666F6C64UL
int FileDirListIn(LONG dir, UBYTE (*names)[64], ULONG *types, int max, int dirs)
{
    char dp[300];
    BPTR l;
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
    int n = 0, i, j;
    DirAmiga(dir, dp, sizeof dp);
    l = Lock((STRPTR)dp, ACCESS_READ);
    if (l && fib && Examine(l, fib))
        while (n < max && ExNext(l, fib)) {
            char nm[108];
            int len, isdir = fib->fib_DirEntryType > 0;
            ULONG cr;
            if (isdir && !dirs) continue;
            strncpy(nm, fib->fib_FileName, 107); nm[107] = 0;
            len = strlen(nm);
            if (len > 5 && !stricmp(nm + len - 5, ".info")) continue;
            if (len > 5 && !stricmp(nm + len - 5, ".rsrc")) nm[len -= 5] = 0;
            if (len > 2 && nm[0] == '.' && nm[1] == '_') { memmove(nm, nm + 2, len - 1); len -= 2; }   /* AppleDouble ._NAME: NAME's resource fork */
            if (!len || len > 63) continue;
            {
                char mn[64];
                strcpy(mn, nm); NameToMac(mn);
                for (i = 0; i < n; i++) if (names[i][0] == len && !strnicmp((char *)names[i] + 1, mn, len)) break;
                if (i < n) continue;
                names[n][0] = len; memcpy(names[n] + 1, mn, len);
            }
            if (isdir) types[n] = FOLDTYPE;
            else {
                char fp[310];
                strncpy(fp, dp, 280); fp[280] = 0;
                AddPart(fp, nm, 300);
                GetFInfo(fp, nm, &types[n], &cr);
            }
            n++;
        }
    if (fib) FreeDosObject(DOS_FIB, fib);
    if (l) UnLock(l);
    for (i = 1; i < n; i++)                             /* by name, as the Mac lists them */
        for (j = i; j > 0; j--) {
            UBYTE t[64]; ULONG ty;
            int la = names[j - 1][0], lb = names[j][0], c = strnicmp((char *)names[j - 1] + 1, (char *)names[j] + 1, la < lb ? la : lb);
            if (c < 0 || (c == 0 && la <= lb)) break;
            memcpy(t, names[j], 64); memcpy(names[j], names[j - 1], 64); memcpy(names[j - 1], t, 64);
            ty = types[j]; types[j] = types[j - 1]; types[j - 1] = ty;
        }
    return n;
}
int FileDirList(UBYTE (*names)[64], ULONG *types, int max) { return FileDirListIn(ROOTID, names, types, max, 0); }
/* the creator of a file (Pascal name) in a directory: Standard File's filter gets it */
ULONG FileCreator(LONG dir, const UBYTE *pname)
{
    char fp[310], nm[64];
    ULONG ty, cr;
    int len = pname[0] > 63 ? 63 : pname[0];
    memcpy(nm, pname + 1, len); nm[len] = 0;
    DirAmiga(dir, fp, 280);
    AddPart(fp, nm, 300);
    GetFInfo(fp, nm, &ty, &cr);
    return cr;
}
/* a folder (Pascal name) in dir: its dirID, -1 if it is not one */
LONG FileSubDir(LONG dir, const UBYTE *pname)
{
    char rel[256], nm[64];
    int len = pname[0] > 63 ? 63 : pname[0];
    memcpy(nm, pname + 1, len); nm[len] = 0;
    rel[0] = 0;
    if (dir > ROOTID && dir < NumDirs) strcpy(rel, DirPath[dir]);
    if (rel[0]) strcat(rel, "/");
    if (strlen(rel) + len > 126) return -1;
    strcat(rel, nm);
    return DirID(rel);
}
/* the folder a directory is in (the root: itself), and a directory's name */
LONG FileParentDir(LONG dir)
{
    char rel[128], *s;
    if (dir <= ROOTID || dir >= NumDirs) return ROOTID;
    strcpy(rel, DirPath[dir]);
    s = strrchr(rel, '/');
    if (!s) return ROOTID;
    *s = 0;
    return DirID(rel);
}
void FileDirName(LONG dir, UBYTE *pname)
{
    const char *nm = dir > ROOTID && dir < NumDirs ? (const char *)FilePart((STRPTR)DirPath[dir]) : "";
    if (!nm[0]) { memcpy(pname, VOLNAME, VOLNAME[0] + 1); return; }
    pname[0] = strlen(nm) > 31 ? 31 : strlen(nm); memcpy(pname + 1, nm, pname[0]);
}

/* ---- open files ---- */
#define MAXFCB 24
static struct { BPTR fh; LONG pos, eof, base; char path[300]; char leaf[64]; LONG dirid; int rsrc; int ro; } FCB[MAXFCB];
/* base: where the fork starts in the Amiga file - not 0 for a resource fork read from the AppleDouble
 * file "._NAME" (its entry 2), which is then read-only */
/* File reference numbers start where an application's do on a Mac, well above 2: there 2 is the System
 * file's and no program ever gets it. Caesar II's C library takes file numbers 0 to 2 for the console;
 * with 2 handed out for its first file, the 4000 bytes of a new game's history went to a console window
 * whose set-up threw away the game's own windows, and the game hung. */
#define REFBASE 190
static int FcbIndex(WORD ref) { int i = (ref - REFBASE) / 2; return (ref >= REFBASE && !(ref & 1) && i < MAXFCB && FCB[i].fh) ? i : -1; }

/* the Amiga file behind an open data fork (music.c) */
int RefToPath(WORD ref, char *path)
{
    int i = FcbIndex(ref);
    if (i < 0 || FCB[i].rsrc) return 0;
    strcpy(path, FCB[i].path);
    return 1;
}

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
    FCB[i].base = 0;
    if (!fh && rsrc) {
        /* the resource fork in an AppleDouble "._NAME" (MacBrowse's copies): read from its entry 2.
         * ResEdit opens its own fork this way to check itself; an empty NAME.rsrc made for it said the
         * program was damaged, and hid the real fork from the next start */
        char ad[310];
        UBYTE hd[26 + 12 * 8];
        BPTR afh;
        const char *fp = (const char *)FilePart((STRPTR)path);
        int pl = fp - path, k, n;
        if (pl + 2 + strlen(fp) < sizeof ad) {
            memcpy(ad, path, pl); ad[pl] = '.'; ad[pl + 1] = '_'; strcpy(ad + pl + 2, fp);
            if ((afh = Open((STRPTR)ad, MODE_OLDFILE))) {
                if (Read(afh, hd, sizeof hd) >= 26 && hd[0] == 0 && hd[1] == 5 && hd[2] == 0x16 && hd[3] == 7) {
                    n = (hd[24] << 8) | hd[25];
                    for (k = 0; k < n && k < 8; k++) {
                        UBYTE *e = hd + 26 + 12 * k;
                        if (e[3] == 2 && !e[0] && !e[1] && !e[2]) {
                            FCB[i].base = (e[4] << 24) | (e[5] << 16) | (e[6] << 8) | e[7];
                            fh = afh; afh = 0;
                            strcpy(p, ad);
                            perm = 1;
                            {
                                LONG ln = (e[8] << 24) | (e[9] << 16) | (e[10] << 8) | e[11];
                                FCB[i].fh = fh; FCB[i].pos = 0; FCB[i].eof = ln;
                                strcpy(FCB[i].path, p); strncpy(FCB[i].leaf, leaf, 63);
                                FCB[i].dirid = dirid; FCB[i].rsrc = rsrc; FCB[i].ro = 1;
                                *err = noErr;
                                Log("open resource fork \"%s\": refnum %d, %ld bytes (from %s)\n", leaf, REFBASE + i * 2, ln, ad);
                                return REFBASE + i * 2;
                            }
                        }
                    }
                }
                if (afh) Close(afh);
            }
        }
    }
    if (!fh && rsrc) { *err = noErr; fh = Open((STRPTR)p, MODE_NEWFILE); }   /* empty resource fork */
    if (!fh) {
        static int n;
        if (n++ < 20) Log("open %s fork \"%s\": not found (%s)\n", rsrc ? "resource" : "data", leaf, p);
        NoteMiss(leaf, strlen(leaf), 0);
        *err = fnfErr; return 0;
    }
    FCB[i].fh = fh;
    FCB[i].pos = 0;
    Seek(fh, 0, OFFSET_END);
    FCB[i].eof = Seek(fh, 0, OFFSET_BEGINNING);
    strcpy(FCB[i].path, p);
    strncpy(FCB[i].leaf, leaf, 63);
    FCB[i].dirid = dirid;
    FCB[i].rsrc = rsrc;
    FCB[i].ro = perm == 1;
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

static void Done(Regs *r, WORD e)
{
    extern int TraceOn;
    if (TraceOn) {                                      /* TRACE: every parameter-block call's result */
        ULONG pb = r->a[0];
        UBYTE *n = (UBYTE *)RL(pb + PB_NAME);
        Log("  PB done: err %d vref %d idx %d dirID %ld name \"%.*s\"\n", e, SW(pb + PB_VREF), SW(pb + 28), RL(pb + PB_DIRID), n && (ULONG)n > 0x1000 ? n[0] : 0, n && (ULONG)n > 0x1000 ? (char *)n + 1 : "");
    }
    WW(r->a[0] + PB_RESULT, e); RES(r, e);
}
static LONG PBDir(ULONG pb, UWORD t) { return DirFor(SW(pb + PB_VREF), (t & 0x200) ? (LONG)RL(pb + PB_DIRID) : 0); }

static void T_Open(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char path[300], leaf[64];
    WORD e, ref;
    LONG d = PBDir(pb, t);
    MacToAmiga(RL(pb + PB_NAME), d, path, sizeof path, leaf);
    if (RB(RL(pb + PB_NAME) + 1) == '.') {                      /* a driver: ".Sound", ".AppleCD" ... */
        UBYTE *dn = (UBYTE *)RL(pb + PB_NAME);
        /* the CD's driver, when there is a CD: its control and status calls go to the .AppleCD
         * stand-in (T_Control/T_Status). X-Wing opens it by name and says "Couldn't find the
         * X-Wing CD" when that fails */
        if (CDDir[0] && dn[0] == 8 && !strnicmp((char *)dn + 1, ".AppleCD", 8)) {
            WW(pb + PB_REF, CDDRVREF);
            Log("PBOpen driver .AppleCD -> refnum %d\n", CDDRVREF);
            Done(r, noErr);
            return;
        }
        { extern int SpeechOpen(ULONG pb, WORD *err); if (SpeechOpen(pb, &e)) { Done(r, e); return; } }
        Log("PBOpen driver %.*s: not available\n", RB(RL(pb + PB_NAME)), (char *)RL(pb + PB_NAME) + 1);
        Done(r, (WORD)-28);                                     /* notOpenErr */
        return;
    }
    ref = OpenFork(path, leaf, d, RB(pb + PB_PERM) & 0x0F, (t & 0xFF) == 0x0A, &e);   /* (& $0F: OpenDeny's deny bits) */
    if (e == fnfErr) {
        static int n;
        ULONG np = RL(pb + PB_NAME);
        if (n++ < 8 && np) Log("  (name at $%08lX: %02X %02X %02X %02X %02X %02X %02X %02X, dirID %ld, vRef %d)\n", np, RB(np), RB(np + 1),
                               RB(np + 2), RB(np + 3), RB(np + 4), RB(np + 5), RB(np + 6), RB(np + 7), (t & 0x200) ? (LONG)RL(pb + PB_DIRID) : 0L, SW(pb + PB_VREF));
    }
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
    Seek(FCB[i].fh, FCB[i].base, OFFSET_BEGINNING);
    *len = Read(FCB[i].fh, b, FCB[i].eof);
    Seek(FCB[i].fh, FCB[i].base + FCB[i].pos, OFFSET_BEGINNING);
    if (*len <= 0) { FreeVec(b); return 0; }
    return b;
}
int SpeechCall(ULONG pb, int what, WORD *err);                  /* speech.c */
static void T_Close(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    WORD e;
    if (SpeechCall(r->a[0], 3, &e)) { Done(r, e); return; }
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
/* PBRead / PBSetFPos / PBGetEOF on a resource file's refnum: the raw resource fork (Microsoft Word 5.1
 * reads its 'PCOD' resources from the fork itself). 1 = it was one and is done */
UBYTE *ResForkBuf(WORD refnum, ULONG *size, LONG **mark);
static int ResForkIO(Regs *r, int what)        /* 0 read, 1 set position, 2 get EOF, 3 get position */
{
    ULONG pb = r->a[0], size;
    LONG *mark, pos, req, off = RL(pb + PB_POSOFF);
    UWORD m = RW(pb + PB_POSMODE) & 3;
    UBYTE *b = ResForkBuf(SW(pb + PB_REF), &size, &mark);
    if (!b) return 0;
    if (what == 2) { WL(pb + PB_MISC, size); Done(r, noErr); return 1; }
    if (what == 3) {        /* AutoDoubler keeps the place while it reads a resource's uncompressed size: with
                             * rfNumErr here ClarisDraw's sizes were too small, "modified by a virus" */
        WL(pb + PB_POSOFF, *mark); WL(pb + PB_REQ, 0); WL(pb + PB_ACT, 0); WW(pb + PB_POSMODE, 0);
        Done(r, noErr); return 1;
    }
    pos = m == 1 ? off : m == 2 ? (LONG)size + off : m == 3 ? *mark + off : *mark;
    if (pos < 0) { Done(r, posErr); return 1; }
    if (what == 1) {
        if (pos > (LONG)size) { *mark = size; WL(pb + PB_POSOFF, size); Done(r, eofErr); return 1; }
        *mark = pos; WL(pb + PB_POSOFF, pos); Done(r, noErr); return 1;
    }
    req = RL(pb + PB_REQ);
    if (pos > (LONG)size) pos = size;
    if (pos + req > (LONG)size) req = size - pos;
    if (req < 0) req = 0;
    if (req) memcpy((void *)RL(pb + PB_BUF), b + pos, req);
    *mark = pos + req;
    WL(pb + PB_ACT, req); WL(pb + PB_POSOFF, *mark);
    Done(r, req < (LONG)RL(pb + PB_REQ) ? eofErr : noErr);
    return 1;
}
static void T_Read(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    int i = FcbIndex(SW(pb + PB_REF));
    LONG pos, req, got;
    if (i < 0) { if (!ResForkIO(r, 0)) Done(r, rfNumErr); return; }
    pos = NewPos(i, pb);
    req = RL(pb + PB_REQ);
    if (pos < 0) { WL(pb + PB_ACT, 0); Done(r, posErr); return; }
    if (pos != FCB[i].pos || 1) Seek(FCB[i].fh, FCB[i].base + pos, OFFSET_BEGINNING);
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
    if (SW(pb + PB_REF) == -4) {                /* the Sound Driver (.Sound): sound.c plays it */
        extern int SoundDrvWrite(ULONG pb, int async);
        r->d[0] = (ULONG)(LONG)SoundDrvWrite(pb, t & 0x0400);
        return;
    }
    { WORD e; if (SpeechCall(pb, 0, &e)) { Done(r, e); return; } }
    if (i < 0) { Done(r, rfNumErr); return; }
    if (FCB[i].base) { Done(r, -61); return; }       /* wrPermErr: a fork inside an AppleDouble file: read-only */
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
    if (i < 0) { if (!ResForkIO(r, 2)) Done(r, rfNumErr); return; }
    WL(r->a[0] + PB_MISC, FCB[i].eof);
    Done(r, noErr);
}
static void T_SetEOF(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    if (i < 0) { Done(r, rfNumErr); return; }
    if (FCB[i].base) { Done(r, -61); return; }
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
    if (i < 0) { if (!ResForkIO(r, 3)) Done(r, rfNumErr); return; }
    WL(r->a[0] + PB_POSOFF, FCB[i].pos);
    WL(r->a[0] + PB_REQ, 0); WL(r->a[0] + PB_ACT, 0);
    Done(r, noErr);
}
static void T_SetFPos(Regs *r, UWORD t)
{
    int i = FcbIndex(SW(r->a[0] + PB_REF));
    LONG pos;
    if (i < 0) { if (!ResForkIO(r, 1)) Done(r, rfNumErr); return; }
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
    WW(pb + PB_VREF, DefDir == ROOTID ? VREF : WDOf(DefDir));   /* the default directory as a WD refnum */
    /* PBHGetVol: a WDParam block is 52 bytes - ioWDProcID 28, ioWDVRefNum 32, ioWDDirID 48. Writing
     * fields at 52/54 (as before) overwrote SimCity 2000's saved a6 and return address after its
     * 52-byte block on the stack */
    if (t & 0x200) { WL(pb + 28, 0); WW(pb + 32, VREF); WL(pb + PB_DIRID, DefDir); }
    Done(r, noErr);
}
/* PBSetVol(ioVRefNum: a volume or a WD) / PBHSetVol(ioVRefNum + ioWDDirID): the default directory */
static void T_SetVol(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    WORD v = SW(pb + PB_VREF);
    LONG d = DirFor(v ? v : VREF, (t & 0x200) ? (LONG)RL(pb + PB_DIRID) : 0);
    if (d >= ROOTID && d < NumDirs) DefDir = d;
    Done(r, noErr);
}
/* PBUnmountVol, PBEject: the volumes here stay; a floppy drive has no disk */
static void T_UnmountVol(Regs *r, UWORD t)
{
    WORD v = SW(r->a[0] + PB_VREF);
    Log("%s volume/drive %d\n", (t & 0xFF) == 0x17 ? "Eject" : "UnmountVol", v);
    Done(r, v == 1 || v == 2 ? nsvErr : -47);   /* -47: fBsyErr, files are open */
}
/* PBSetFLock, PBRstFLock: the Finder's "Locked" box; files are not locked here */
static void T_FLock(Regs *r, UWORD t) { Done(r, noErr); }
static ULONG MacDate(const struct DateStamp *ds);
static void T_GetVInfo(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    WORD idx = SW(pb + 28);
    int cd = 0;
    if (idx > (CDDir[0] ? 2 : 1)) { Done(r, nsvErr); return; }     /* one volume, two with CD= */
    if (idx == 2) cd = 1;
    else if (idx == 0 && (SW(pb + PB_VREF) == CDVREF || SW(pb + PB_VREF) == CDDRIVE) && CDDir[0])
        cd = 1;                                 /* a drive number works as a vRefNum (X-Wing asks by drive) */
    else if (idx < 0 && RL(pb + PB_NAME) && RB(RL(pb + PB_NAME))) {     /* by name */
        UBYTE *n = (UBYTE *)RL(pb + PB_NAME);
        int k = n[0], v = 0;
        while (v < k && n[1 + v] != ':') v++;                   /* the volume part of a path */
        if (IsCDName((char *)n + 1, v)) cd = 1;
        else if (PpcOn && v == k) cd = SW(pb + PB_VREF) == CDVREF;       /* no colon: no volume's name, the vRefNum says which (Metrowerks' fopen: Heretic) */
        else if (!(v == 10 && !strnicmp((char *)n + 1, "Execintosh", 10)) &&
                 !(v == 6 && !strnicmp((char *)n + 1, "WarMac", 6))) {   /* the old name still works */
            Log("GetVInfo: no volume \"%.*s\"\n", n[0], (char *)n + 1);
            NoteMiss((char *)n + 1, v, 1);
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
    {   /* dates: the volume's creation date (MacHFS-Handler gives a mounted Mac CD its HFS drCrDate)
         * and the root's modification date. X-Wing compares its CD's dates and said "the application
         * program has somehow become corrupt" with 0 */
        ULONG cr = 0, md = 0;
        BPTR l = Lock((STRPTR)(cd ? CDDir : AppDir), SHARED_LOCK);
        if (l) {
            struct InfoData *id = AllocVec(sizeof *id, MEMF_ANY);
            struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
            BPTR root = ParentDir(l), up;
            while (root && (up = ParentDir(root))) { UnLock(root); root = up; }
            if (!root) root = DupLock(l);
            if (id && Info(root, id) && id->id_VolumeNode) {
                struct DeviceList *dl = (struct DeviceList *)BADDR(id->id_VolumeNode);
                cr = MacDate(&dl->dl_VolumeDate);
            }
            if (fib && Examine(root, fib)) md = MacDate(&fib->fib_Date);
            if (!cr) cr = md;
            if (!md) md = cr;
            if (fib) FreeDosObject(DOS_FIB, fib);
            if (id) FreeVec(id);
            UnLock(root);
            UnLock(l);
        }
        WL(pb + 30, cr); WL(pb + 34, md);
    }
    WW(pb + 38, cd ? 0x0080 : 0);               /* attributes: a CD is locked by hardware (bit 7; Warcraft II 1.23 checks it) */
    WW(pb + 40, 8);                             /* files in root */
    WW(pb + 42, 0);
    WW(pb + 44, 0);
    WW(pb + 46, 65535);                         /* allocation blocks */
    WL(pb + 48, 4096);                          /* block size */
    WL(pb + 52, 4096);
    if (cd && PpcOn) { WL(pb + 48, 9728); WL(pb + 52, 9728); }  /* 637 MB in all: StarCraft wants a CD's size, 650 MB at most */
    WW(pb + 56, 0);
    WL(pb + 58, 100);
    WW(pb + 62, 32768);                         /* free blocks: 128 MB */
    if (t & 0x200) {                            /* HFS: signature, drive number, driver refnum */
        WW(pb + 64, 0x4244);
        if (cd) { WW(pb + 66, CDDRIVE); WW(pb + 68, CDDRVREF); } else { WW(pb + 66, HDDRIVE); WW(pb + 68, HDDRVREF); }
        /* ioVFSID 0: the Mac's own file system. Left as it was in the caller's block, Installer VISE took the
         * volume for a network server's. Then backup date, sequence number, write count, files, folders */
        WW(pb + 70, 0); WL(pb + 72, 0); WW(pb + 76, 0); WL(pb + 78, 0); WL(pb + 82, 100); WL(pb + 86, 10);
    }
    Done(r, noErr);
}
/* an AmigaDOS date as Mac seconds since 1904 (both local time; 27029 days between the epochs).
 * MacHFS-Handler maps HFS dates the same way, so a file on a mounted Mac CD gives back its exact
 * Mac date: Warcraft II 1.23 recognises its CD by the modification date of :Data:War Resources */
static ULONG MacDate(const struct DateStamp *ds)
{
    return (ULONG)(ds->ds_Days + 27029) * 86400UL + (ULONG)ds->ds_Minute * 60UL + (ULONG)ds->ds_Tick / TICKS_PER_SECOND;
}
/* the index-th (1-based) entry of an Amiga directory as the Mac sees it: NAME, NAME.rsrc and the
 * AppleDouble ._NAME are one file, .info files are left out. For indexed PBGetCatInfo/PBGetFInfo:
 * SimCity 2000 lists its scenarios that way and said there were none. 1 = found (name, *isdir) */
#define MAXDIRENT 256
static char DirEntDir[300];
static char DirEnt[MAXDIRENT][64];
static UBYTE DirEntIsDir[MAXDIRENT];
static int NumDirEnt;
static int DirEntry(const char *dir, int index, char *name, int *isdir)
{
    if (index == 1 || stricmp(dir, DirEntDir)) {        /* (re)read the directory at the start of a listing */
        BPTR l = Lock((STRPTR)dir, ACCESS_READ);
        struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
        NumDirEnt = 0;
        strncpy(DirEntDir, dir, 299); DirEntDir[299] = 0;
        if (l && fib && Examine(l, fib))
            while (NumDirEnt < MAXDIRENT && ExNext(l, fib)) {
                char nm[108];
                int len, i, d = fib->fib_DirEntryType > 0;
                strncpy(nm, fib->fib_FileName, 107); nm[107] = 0;
                len = strlen(nm);
                if (!d) {
                    if (len > 5 && !stricmp(nm + len - 5, ".info")) continue;
                    if (len > 5 && !stricmp(nm + len - 5, ".rsrc")) nm[len -= 5] = 0;
                    if (len > 2 && nm[0] == '.' && nm[1] == '_') { memmove(nm, nm + 2, len - 1); len -= 2; }
                }
                if (!len || len > 63) continue;
                for (i = 0; i < NumDirEnt; i++) if (!stricmp(DirEnt[i], nm)) break;
                if (i < NumDirEnt) continue;
                strcpy(DirEnt[NumDirEnt], nm); DirEntIsDir[NumDirEnt] = d; NumDirEnt++;
            }
        if (fib) FreeDosObject(DOS_FIB, fib);
        if (l) UnLock(l);
    }
    if (index < 1 || index > NumDirEnt) return 0;
    strcpy(name, DirEnt[index - 1]);
    *isdir = DirEntIsDir[index - 1];
    return 1;
}
/* how many entries a directory has (ioDrNmFls) */
static int DirCount(const char *dir)
{
    char nm[64];
    int isdir;
    DirEntry(dir, 1, nm, &isdir);
    return NumDirEnt;
}
/* indexed form of a pb call: the entry's Amiga path and leaf, its name into ioNamePtr. 0 = no such entry */
static int IndexedPath(ULONG pb, LONG d, int index, char *path, char *leaf)
{
    char dir[300];
    int isdir;
    MacToAmiga(0, d, dir, sizeof dir, 0);
    if (!DirEntry(dir, index, leaf, &isdir)) return 0;
    strcpy(path, dir);
    AddPart(path, leaf, 300);
    if (RL(pb + PB_NAME)) {
        UBYTE *n = (UBYTE *)RL(pb + PB_NAME); int k = strlen(leaf), i;
        if (k > 31) k = 31;
        n[0] = k;
        for (i = 0; i < k; i++) n[1 + i] = LatMac((UBYTE)leaf[i]);
    }
    return 1;
}

static void FillFInfo(ULONG fi, const char *path, const char *leaf)
{
    ULONG type, creator;
    GetFInfo(path, leaf, &type, &creator);
    WL(fi, type); WL(fi + 4, creator); WW(fi + 8, 0); WL(fi + 10, 0); WW(fi + 14, 0);
}
static void T_GetFInfo(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char path[300], leaf[64];
    BPTR lock;
    struct FileInfoBlock *fib;
    LONG d = PBDir(pb, t);
    if (SW(pb + 28) > 0) { if (!IndexedPath(pb, d, SW(pb + 28), path, leaf)) { Done(r, fnfErr); return; } }   /* indexed */
    else MacToAmiga(RL(pb + PB_NAME), d, path, sizeof path, leaf);
    lock = Lock((STRPTR)path, ACCESS_READ);
    if (!lock) { Done(r, fnfErr); return; }
    fib = AllocDosObject(DOS_FIB, 0);
    Examine(lock, fib);
    WB(pb + 30, fib->fib_DirEntryType > 0 ? 0x10 : 0);
    FillFInfo(pb + 32, path, leaf);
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
    Examine(lock, fib);
    WL(pb + 72, MacDate(&fib->fib_Date)); WL(pb + 76, MacDate(&fib->fib_Date));   /* ioFlCrDat, ioFlMdDat */
    FreeDosObject(DOS_FIB, fib);
    UnLock(lock);
    Done(r, noErr);
}
static int IsDrawer(const char *path)
{
    BPTR l = Lock((STRPTR)path, ACCESS_READ); struct FileInfoBlock *fib; int d = 0;
    if (l && (fib = AllocDosObject(DOS_FIB, 0))) { d = Examine(l, fib) && fib->fib_DirEntryType > 0; FreeDosObject(DOS_FIB, fib); }
    if (l) UnLock(l);
    return d;
}
static void T_SetFInfo(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char path[300], leaf[64];
    MacToAmiga(RL(pb + PB_NAME), PBDir(pb, t), path, sizeof path, leaf);
    SetFInfo(path, RL(pb + 32), RL(pb + 36));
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
/* PBRename/PBHRename: ioNamePtr -> ioMisc (a Pascal string), with its resource fork and AppleDouble
 * file. Photoshop saves under a temporary name and renames it to the real one. */
/* a file to another name and/or folder, with its resource fork and AppleDouble file */
static WORD MoveFile3(const char *from, const char *to)
{
    char a[320], b[320];
    BPTR l;
    if (!stricmp(from, to)) return noErr;
    if ((l = Lock((STRPTR)to, ACCESS_READ))) { UnLock(l); return dupFNErr; }
    if (!Rename((STRPTR)from, (STRPTR)to)) return fnfErr;
    sprintf(a, "%s.rsrc", from); sprintf(b, "%s.rsrc", to);
    Rename((STRPTR)a, (STRPTR)b);
    {   /* ._NAME */
        char *fa, *fb;
        strcpy(a, from); strcpy(b, to);
        fa = (char *)FilePart((STRPTR)a); fb = (char *)FilePart((STRPTR)b);
        memmove(fa + 2, FilePart((STRPTR)from), strlen(FilePart((STRPTR)from)) + 1); fa[0] = '.'; fa[1] = '_';
        memmove(fb + 2, FilePart((STRPTR)to), strlen(FilePart((STRPTR)to)) + 1); fb[0] = '.'; fb[1] = '_';
        Rename((STRPTR)a, (STRPTR)b);
    }
    Log("renamed \"%s\" to \"%s\"\n", from, to);
    return noErr;
}
static void T_Rename(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    char from[300], to[300];
    MacToAmiga(RL(pb + PB_NAME), PBDir(pb, t), from, sizeof from, 0);
    MacToAmiga(RL(pb + 28), PBDir(pb, t), to, sizeof to, 0);
    Done(r, MoveFile3(from, to));
}
/* PBCatMove: ioNamePtr (in ioDirID) into the folder ioNewDirID (+ ioNewName, a partial path to it).
 * Photoshop 4.0 saves into Temporary Items and moves the file into place. */
static void CatMove(Regs *r)
{
    ULONG pb = r->a[0], nn = RL(pb + 28);
    UBYTE *n = (UBYTE *)RL(pb + PB_NAME), leaf[80];
    char from[300], to[300];
    int k = n ? n[0] : 0, s = k;
    LONG d = DirFor(SW(pb + PB_VREF), (LONG)RL(pb + 36));
    if (!n || !k) { Done(r, (WORD)-37); return; }
    while (s > 0 && n[s] != ':') s--;               /* the last part of the name */
    if (s == k) { Done(r, (WORD)-37); return; }       /* (a folder given as "name:": not done) */
    leaf[0] = 0;
    if (nn && RB(nn)) { memcpy(leaf + 1, (void *)(nn + 1), RB(nn)); leaf[0] = RB(nn); if (leaf[leaf[0]] != ':') leaf[++leaf[0]] = ':'; }
    if (leaf[0] + k - s > 78) { Done(r, (WORD)-37); return; }
    memcpy(leaf + 1 + leaf[0], n + 1 + s, k - s); leaf[0] += k - s;
    if (!MacToAmiga((ULONG)n, PBDir(pb, 0xA260), from, sizeof from, 0) || !MacToAmiga((ULONG)leaf, d, to, sizeof to, 0)) { Done(r, dirNFErr); return; }
    Done(r, MoveFile3(from, to));
}
static void T_FlushVol(Regs *r, UWORD t) { Done(r, noErr); }
/* KillIO ($A006): only the Sound Driver has anything in progress to stop */
static void T_KillIO(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    extern void SoundDrvKill(void);
    if (SW(pb + PB_REF) == -4) SoundDrvKill();
    WW(pb + PB_RESULT, noErr);
    r->d[0] = noErr;
}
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
    if (SW(pb + PB_REF) == -1 && (SW(pb + 26) == 3 || SW(pb + 26) == 9) && RL(pb + 28)) {
        /* the screen's video driver (gdRefNum), cscSetEntries / cscDirectSetEntries: csParam points to a
         * VDSetEntryRecord (table, first entry or -1 for "by the value fields", count - 1). Caesar II
         * cycles its colours this way, past the Palette Manager: without it they stayed magenta */
        extern void QDSetClut(int i, int now, UWORD *rgb);
        ULONG rec = RL(pb + 28), tab = RL(rec);
        WORD start = SW(rec + 4), cnt = SW(rec + 6), i;
        for (i = 0; tab && i <= cnt && i < 256; i++) {
            ULONG e = tab + i * 8;
            UWORD c[3] = { RW(e + 2), RW(e + 4), RW(e + 6) };
            QDSetClut(start >= 0 ? start + i : RW(e), 1, c);
        }
        Done(r, noErr);
        return;
    }
    if (SW(pb + PB_REF) == -1 && SW(pb + 26) == 4) {     /* cscSetGamma: taken, the picture stays as it is */
        static int said;
        if (!said++) Log("video driver SetGamma: not applied\n");
        Done(r, noErr);
        return;
    }
    if (SW(pb + PB_REF) == HDDRVREF && (SW(pb + 26) == 21 || SW(pb + 26) == 22)) {
        /* the hard disk's driver, "the drive's icon": csParam gets the address of an ICN# and the place's
         * name (a Pascal string). A network volume has no such driver: Installer VISE tells them apart here */
        static ULONG ic;
        if (!ic && (ic = MMNewPtr(128 + 128 + 16, 1))) {
            int y;
            for (y = 8; y < 24; y++) { WL(ic + y * 4, y == 8 || y == 23 ? 0x7FFFFFFE : y == 18 ? 0xB0000001 : 0x80000001); WL(ic + 128 + y * 4, y == 8 || y == 23 ? 0x7FFFFFFE : 0xFFFFFFFF); }
            memcpy((void *)(ic + 256), "\012Execintosh", 11);
        }
        WL(pb + 28, ic);
        Done(r, ic ? noErr : controlErr);
        return;
    }
    if (SW(pb + PB_REF) == -4 && SW(pb + 26) == 2) {
        /* the Sound Driver's volume (MPW's SetSoundVol glue: csParam is the level 0-7): into SdVolume, which
         * the sound code reads. The Incredible Machine sets it in its main loop */
        WB(0x260, (RB(0x260) & ~7) | (RW(pb + 28) & 7));
        Done(r, noErr);
        return;
    }
    if (SpeechCall(pb, 1, &e)) { Done(r, e); return; }
    if (n++ < 8) Log("PBControl refnum %d csCode %d: no driver\n", SW(pb + PB_REF), SW(pb + 26));
    Done(r, controlErr);
}
static void T_Status(Regs *r, UWORD t)
{
    ULONG pb = r->a[0];
    static int n;
    if (SW(pb + PB_REF) == -1 && SW(pb + 26) == 8 && RL(pb + 28)) {
        /* the screen's video driver, cscGetGamma: csParam points to a VDGammaRecord that gets the
         * address of the gamma table in use - a straight one here (one channel, 256 bytes). Dark
         * Forces reads the table without looking at the error and went off through a wild pointer */
        static ULONG gam;
        if (!gam && (gam = MMNewPtr(12 + 256, 1))) {
            int i;
            WW(gam + 6, 1); WW(gam + 8, 256); WW(gam + 10, 8);   /* gChanCnt, gDataCnt, gDataWidth */
            for (i = 0; i < 256; i++) WB(gam + 12 + i, i);
        }
        WL(RL(pb + 28), gam);
        Done(r, gam ? noErr : statusErr);
        return;
    }
    if (SW(pb + PB_REF) == -5 && SW(pb + 26) == 8) {
        /* the floppy driver's DriveStatus (DrvSts, 22 bytes): a drive with no disk in it. Goblins 3 looks
         * for its disk there without checking the error */
        memset((void *)(pb + 28), 0, 22);
        WB(pb + 28 + 4, 1);                     /* installed */
        Done(r, noErr);
        return;
    }
    if (SW(pb + PB_REF) == CDDRVREF && CDDir[0] && SW(pb + 26) == 43) {         /* driver gestalt: StarCraft's installer wants a CD-ROM */
        ULONG sel = RL(pb + 28), v = sel == 0x64657674 ? 0x6364726D : sel == 0x76657273 ? 0x05108000 : 0;     /* 'devt': 'cdrm'; 'vers' */
        if (sel == 0x73796E63) { WL(pb + 32, 0); Done(r, noErr); return; }      /* 'sync' */
        if (v) WL(pb + 32, v);
        Done(r, v ? noErr : statusErr);
        return;
    }
    { WORD e; if (SpeechCall(pb, 2, &e)) { Done(r, e); return; } }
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
    case 0x01: {                                        /* OpenWD(ioVRefNum, ioWDDirID [, name]) -> WD refnum */
        LONG d = DirFor(SW(pb + PB_VREF), RL(pb + PB_DIRID));
        UBYTE *wn = (UBYTE *)RL(pb + PB_NAME);
        if ((ULONG)wn > 0x1000 && wn[0] && !(wn[0] == 1 && wn[1] == ':')) {
            /* a directory by name or path. A folder that is not there is an error: told it had opened
             * "Excel Startup Folder (5)", Microsoft Excel 5.0 opened every file of the program
             * directory as a document at start-up */
            char path[300], rel[256];
            BPTR l;
            struct FileInfoBlock *fib;
            int isdir = 0;
            MacToAmiga((ULONG)wn, d, path, sizeof path, 0);
            if ((l = Lock((STRPTR)path, ACCESS_READ))) {
                if ((fib = AllocDosObject(DOS_FIB, 0))) { isdir = Examine(l, fib) && fib->fib_DirEntryType > 0; FreeDosObject(DOS_FIB, fib); }
                UnLock(l);
            }
            if (!isdir) { Log("OpenWD \"%.*s\": no such folder\n", wn[0], (char *)wn + 1); Done(r, -120); break; }   /* dirNFErr */
            if (RelOf(path, rel, sizeof rel)) { LONG nd = rel[0] ? DirID(rel) : ROOTID; if (nd >= ROOTID) d = nd; }
        }
        WW(pb + PB_VREF, d > ROOTID && d < NumDirs ? WDOf(d) : VREF);
        Done(r, noErr);
        break;
    }
    case 0x02: Done(r, noErr); break;                   /* CloseWD */
    case 0x07: {                                        /* GetWDInfo(ioVRefNum = WD) -> volume + dirID */
        WORD v = SW(pb + PB_VREF);
        LONG d = IsWD(v) ? WDBASE - v : v == 0 ? DefDir : v == CDVREF && CDRoot > 0 ? CDRoot : ROOTID;
        WW(pb + 32, DirPath[d][0] == CDMARK ? CDVREF : VREF); WL(pb + 48, d);
        PutVolName(pb);
        Done(r, noErr);
        break;
    }
    case 0x08: {                                        /* GetFCBInfo */
        int i = FcbIndex(SW(pb + PB_REF));
        if (SW(pb + 28) == 0 && i < 0) {                /* a resource file: an installer (Installer VISE 3) asks for its own */
            extern const char *ResForkPath(WORD refnum);
            const char *p = ResForkPath(SW(pb + PB_REF));
            if (p) {
                char dir[300], leaf[80], *q;
                size_t n = strlen(AppDir);
                LONG d = ROOTID, size = 0;
                strncpy(leaf, (const char *)FilePart((STRPTR)p), sizeof leaf - 1); leaf[sizeof leaf - 1] = 0;
                if (!strncmp(leaf, "._", 2)) memmove(leaf, leaf + 2, strlen(leaf + 2) + 1);
                q = leaf + strlen(leaf) - 5; if (q > leaf && !stricmp(q, ".rsrc")) *q = 0;
                leaf[31] = 0;
                if (!strnicmp(p, AppDir, n)) {
                    strcpy(dir, p + n); *PathPart((STRPTR)dir) = 0;
                    q = dir; while (*q == '/') q++;
                    if (*q && (d = DirID(q)) < 0) d = ROOTID;
                }
                { LONG *mk; ULONG sz; if (ResForkBuf(SW(pb + PB_REF), &sz, &mk)) size = sz; }
                if (RL(pb + PB_NAME)) { UBYTE *o = (UBYTE *)RL(pb + PB_NAME); o[0] = strlen(leaf); memcpy(o + 1, leaf, o[0]); }
                WL(pb + 32, 15); WW(pb + 36, 0x0300); WW(pb + 38, 0);
                WL(pb + 40, size); WL(pb + 44, size); WL(pb + 48, 0);
                WW(pb + 52, VREF); WL(pb + 54, 0); WL(pb + 58, d);
                Done(r, noErr);
                break;
            }
        }
        if (SW(pb + 28) != 0 || i < 0) { Done(r, rfNumErr); break; }
        if (RL(pb + PB_NAME)) { UBYTE *n = (UBYTE *)RL(pb + PB_NAME); n[0] = strlen(FCB[i].leaf); memcpy(n + 1, FCB[i].leaf, n[0]); }
        /* ioFCBFlNm: a file number, never 0; ioFCBFlags bit 8: the file may be written. Microsoft Word 5.1
         * asks this of the settings file it has just created and, told it was read-only, closed it again
         * and said "Can't create settings file" at every quit */
        WL(pb + 32, 16 + i); WW(pb + 36, (FCB[i].rsrc ? 0x0200 : 0) | (FCB[i].ro ? 0 : 0x0100)); WW(pb + 38, 0);
        WL(pb + 40, FCB[i].eof); WL(pb + 44, FCB[i].eof); WL(pb + 48, FCB[i].pos);
        WW(pb + 52, VREF); WL(pb + 54, 0); WL(pb + 58, FCB[i].dirid);
        Done(r, noErr);
        break;
    }
    case 0x09: {                                        /* GetCatInfo */
        char path[300], leaf[64];
        BPTR l;
        int rsrconly = 0;
        if (SW(pb + 28) < 0) {                          /* the directory itself */
            LONG id = DirFor(SW(pb + PB_VREF), RL(pb + PB_DIRID)), par = 1;
            /* directory 1 is "above the root": nothing is there. Prince of Persia 2 builds its full path by
             * asking for each parent until the call fails; answered, it asked for directory 1 forever */
            if (id == 1 || id < ROOTID || id >= NumDirs) { Done(r, dirNFErr); break; }  /* (nor under a number never given out: Installer VISE's path builder went on for ever) */
            /* ioDrParID: the folder it is in (1 above the root). Always 1 left Civilization II's
             * full-path builder climbing from its Support folder forever (it stops at the root) */
            if (id > ROOTID && id < NumDirs && DirPath[id][0] && !(DirPath[id][0] == CDMARK && !DirPath[id][1])) {
                char pr[128], *sl;
                strcpy(pr, DirPath[id]);
                sl = strrchr(pr, '/');
                if (sl) *sl = 0; else pr[pr[0] == CDMARK ? 1 : 0] = 0;
                par = pr[0] ? DirID(pr) : ROOTID;
                if (pr[0] == CDMARK && !pr[1]) par = CDRoot > 0 ? CDRoot : ROOTID;
                if (par < 0) par = ROOTID;
            }
            WB(pb + 30, 0x10); if (!IsSysDir(RL(pb + PB_DIRID))) WL(pb + PB_DIRID, id); else par = ROOTID;
            WL(pb + 100, par);                           /* ioDrParID */
            if (RL(pb + PB_NAME)) {                      /* and its name, as the Mac gives it (Photoshop 4.0 titles
                                                          * its "Select ..." button from it; it said "Desktop") */
                const char *nm = id > ROOTID && id < NumDirs ? (const char *)FilePart((STRPTR)DirPath[id]) : "";
                UBYTE *o = (UBYTE *)RL(pb + PB_NAME);
                if (RL(pb + PB_DIRID) == (ULONG)DESKID) memcpy(o, "\016Desktop Folder", 15);
                else if (RL(pb + PB_DIRID) == (ULONG)PREFID) { o[0] = sizeof PREFNAME - 1; memcpy(o + 1, PREFNAME, o[0]); }
                else if (RL(pb + PB_DIRID) == (ULONG)TEMPID) { o[0] = sizeof TEMPNAME - 1; memcpy(o + 1, TEMPNAME, o[0]); }
                else if (nm[0] && nm[0] != CDMARK) { o[0] = strlen(nm) > 31 ? 31 : strlen(nm); memcpy(o + 1, nm, o[0]); }
                else memcpy(o, VOLNAME, VOLNAME[0] + 1);
            }
            {   /* ioDrCrDat, ioDrMdDat: the drawer's date, never 0. ClarisWorks 5.0 keeps the dates of its Assistants
                 * and Stationery folders to know when to rebuild its New Document lists; they start as 0, so a
                 * folder dated 0 looked unchanged and the list of document types stayed empty */
                char dp[300]; BPTR dl; ULONG md = 0;
                DirAmiga(id > ROOTID && id < NumDirs ? id : ROOTID, dp, sizeof dp);
                if ((dl = Lock((STRPTR)dp, ACCESS_READ))) {
                    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
                    if (fib) { if (Examine(dl, fib)) md = MacDate(&fib->fib_Date); FreeDosObject(DOS_FIB, fib); }
                    UnLock(dl);
                }
                if (!md) md = 0xB0000000;
                WL(pb + 72, md); WL(pb + 76, md);
                WW(pb + 52, DirCount(dp));              /* ioDrNmFls */
            }
            Done(r, noErr);
            break;
        }
        if (SW(pb + 28) > 0) {                          /* by index */
            if (!IndexedPath(pb, DirFor(SW(pb + PB_VREF), RL(pb + PB_DIRID)), SW(pb + 28), path, leaf)) { Done(r, fnfErr); break; }
        } else MacToAmiga(RL(pb + PB_NAME), DirFor(SW(pb + PB_VREF), RL(pb + PB_DIRID)), path, sizeof path, leaf);
        l = Lock((STRPTR)path, ACCESS_READ);
        if (!l) {                                       /* a file with only a resource fork */
            char rp[310];
            sprintf(rp, "%s.rsrc", path);
            if ((l = Lock((STRPTR)rp, ACCESS_READ))) rsrconly = 1;
        }
        if (!l) { Done(r, fnfErr); break; }
        {
            struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
            Examine(l, fib);
            if (fib->fib_DirEntryType > 0) {
                char rel[256];
                LONG par = DirFor(SW(pb + PB_VREF), RL(pb + PB_DIRID));   /* the folder it is in (was always the root:
                                                                           * Photoshop 4.0 climbed out of its first
                                                                           * plug-ins subfolder to the top and stopped) */
                RelOf(path, rel, sizeof rel);
                WB(pb + 30, 0x10);
                WL(pb + PB_DIRID, DirID(rel));
                WL(pb + 100, par);
                /* ioDrNmFls, when the folder was asked for by name: Dark Forces lists a folder from 1
                 * to that count (and went on to 2086, whatever was left in the block) */
                if (SW(pb + 28) == 0) WW(pb + 52, DirCount(path));
            } else {
                WB(pb + 30, 0);
                FillFInfo(pb + 32, path, leaf);
                WL(pb + 54, rsrconly ? 0 : fib->fib_Size);
                WL(pb + 100, RL(pb + PB_DIRID) ? RL(pb + PB_DIRID) : ROOTID);
            }
            WL(pb + 72, MacDate(&fib->fib_Date)); WL(pb + 76, MacDate(&fib->fib_Date));   /* creation, modification */
            FreeDosObject(DOS_FIB, fib);
        }
        UnLock(l);
        Done(r, noErr);
        break;
    }
    case 0x0A: {                                        /* SetCatInfo: a file's type and creator (StarCraft's installer sets them so) */
        char path[300], leaf[64];
        MacToAmiga(RL(pb + PB_NAME), PBDir(pb, 0x200), path, sizeof path, leaf);
        if (RL(pb + PB_NAME) && !(RB(pb + 30) & 0x10) && !IsDrawer(path)) {
            SetFInfo(path, RL(pb + 32), RL(pb + 36));
            SaveFInfo(path, RL(pb + 32), RL(pb + 36));
        }
        Done(r, noErr);
        break;
    }
    case 0x1A: T_Open(r, 0xA200); break;                /* OpenDF */
    case 0x10: case 0x11: Done(r, noErr); break;        /* LockRng, UnlockRng: one program, nobody to lock out (Excel 4.0 locks a range before it saves) */
    case 0x18: {                                        /* PBCatSearch: no matches (the search is done) */
        static int n;
        ULONG i1 = RL(pb + 40), i2 = RL(pb + 44);   /* ioSearchInfo1/2 (ioMatchPtr 24, counts 28/32, bits 36) */
        if (n++ < 4) {
            ULONG ft = i1 ? RL(i1 + 32) : 0, fc = i1 ? RL(i1 + 36) : 0, mt = i2 ? RL(i2 + 32) : 0;
            UBYTE *nm = i1 ? (UBYTE *)RL(i1 + 18) : 0;
            Log("PBCatSearch bits $%08lX type '%.4s' creator '%.4s' (mask $%08lX) name \"%.*s\": no matches\n",
                RL(pb + 36), (char *)&ft, (char *)&fc, mt, nm ? nm[0] : 0, nm ? (char *)nm + 1 : "");
        }
        WL(pb + 32, 0);                                 /* ioActMatchCount */
        Done(r, -39);                                   /* eofErr: the whole catalog was searched */
        break;
    }
    case 0x05: CatMove(r); break;                       /* PBCatMove */
    case 0x06: {                                        /* PBDirCreate(name, vRefNum, dirID) -> ioDirID: ClarisImpact's
                                                         * preferences folder */
        ULONG pb = r->a[0];
        char path[300], leaf[64];
        const char *rel;
        BPTR l;
        WORD e = noErr;
        MacToAmiga(RL(pb + PB_NAME), PBDir(pb, 0xA200), path, sizeof path, leaf);
        if ((l = Lock((STRPTR)path, ACCESS_READ))) e = dupFNErr;
        else if (!(l = CreateDir((STRPTR)path))) e = ioErr;
        if (l) UnLock(l);
        rel = path + strlen(AppDir);
        while (*rel == '/') rel++;
        if (e != ioErr) WL(pb + 48, DirID(rel));
        Log("PBDirCreate \"%s\" -> dir %ld (err %d)\n", rel, e == ioErr ? 0 : DirID(rel), e);
        Done(r, e);
        break;
    }
    case 0x38: T_Open(r, 0xA200); break;                /* PBHOpenDeny: deny modes are not enforced (Photoshop 4.0) */
    case 0x39: T_Open(r, 0xA20A); break;                /* PBHOpenRFDeny */
    case 0x1B: {                                        /* MakeFSSpec (PB form) */
        Done(r, paramErr);
        break;
    }
    default:
        /* $20-$2F, the Desktop Manager (DTGetPath, DTGetAPPL ...): no desktop database on this volume.
         * Microsoft Word 5.1 asks for one at Print Preview and goes on without */
        if ((r->d[0] & 0xFF) >= 0x20 && (r->d[0] & 0xFF) <= 0x2F) {
            static int said;
            if (said++ < 4) Log("HFSDispatch $%02lX (Desktop Manager): no desktop database, error -50\n", r->d[0] & 0xFF);
            Done(r, paramErr);
            break;
        }
        Fatal("HFSDispatch selector $%02lX not implemented", r->d[0] & 0xFF);
    }
}

/* ---- FSSpec calls (HighLevelFSDispatch AA52, Pascal stack, selector in d0) ---- */

static void SpecPath(ULONG spec, char *path, char *leaf)
{
    MacToAmiga(spec + 6, DirFor(SW(spec), RL(spec + 2)), path, 300, leaf);
}
/* the Amiga file of an FSSpec (music.c): 1 if there is such a file, in either fork */
int SpecToPath(ULONG spec, char *path)
{
    char leaf[64];
    if (!spec) return 0;
    SpecPath(spec, path, leaf);
    return path[0] != 0;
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
    /* "Disk:Folder:" names the folder: the spec is its parent and "Folder" (Dark Forces gives its data
     * folders that way and then lists them; with an empty name it listed the folder above) */
    if (k > 2 && n[k] == ':' && memchr(n + 1, ':', k - 1)) k--;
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
        SetFInfo(path, RL(sp + 2), RL(sp + 6));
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
        FillFInfo(RL(sp), path, leaf);
        WW(sp + 8, l ? noErr : fnfErr);
        return sp + 8;
    }
    case 0x8: {                                         /* FSpSetFInfo */
        ULONG fi = RL(sp);
        SpecPath(RL(sp + 4), path, leaf);
        SetFInfo(path, RL(fi), RL(fi + 4));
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
        WW(LM_ResErr, ref ? noErr : NoForkErr(path));
        return sp + 6;
    }
    case 0x9: case 0xB: {                               /* FSpRename(spec, newName) ($B; Excel 5.0 was seen with 9) */
        char to[300];
        UBYTE *nn = (UBYTE *)RL(sp);
        SpecPath(RL(sp + 4), path, leaf);
        strcpy(to, path);
        *(char *)FilePart((STRPTR)to) = 0;
        { int k = strlen(to); memcpy(to + k, nn + 1, nn[0]); to[k + nn[0]] = 0; }
        WW(sp + 8, MoveFile3(path, to));
        return sp + 8;
    }
    case 0xF: {                                         /* FSpExchangeFiles(source, dest): the contents
                                                         * swap, by three renames (Microsoft Excel 5.0's
                                                         * Registration Database) */
        char other[300], tmp[310], l2[64];
        WORD e;
        SpecPath(RL(sp + 4), path, leaf);
        SpecPath(RL(sp), other, l2);
        sprintf(tmp, "%s.xchg", path);
        e = MoveFile3(path, tmp);
        if (!e) e = MoveFile3(other, path);
        if (!e) e = MoveFile3(tmp, other);
        Log("FSpExchangeFiles \"%s\" <-> \"%s\" (err %d)\n", leaf, l2, e);
        WW(sp + 8, e);
        return sp + 8;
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
/* a Mac pathname with colons (":X-Wing Data:X-Wing Patches") as an Amiga path, for OpenResFile */
void FileMacPath(ULONG pname, char *out, int outsize, char *leaf)
{
    MacToAmiga(pname, 0, out, outsize, leaf);
}

/* the error for a resource fork that could not be opened (path ends in ".rsrc"): the file is there but has
 * no resource fork - eofErr, as a Mac gives for an empty fork (HyperCard 1.01 opens every stack's fork and
 * takes fnfErr as "can't open stack") - or there is no such file */
static WORD NoForkErr(const char *rpath)
{
    char p[310];
    int l = strlen(rpath);
    BPTR lk;
    if (l < 6 || l > 300) return fnfErr;
    memcpy(p, rpath, l - 5); p[l - 5] = 0;
    if ((lk = Lock((STRPTR)p, ACCESS_READ))) { UnLock(lk); return -39; }
    return fnfErr;
}
static ULONG T_HOpenResFile(Regs *r, ULONG sp)
{
    char path[300], leaf[64];
    int ref;
    MacToAmiga(RL(sp + 2), DirFor(SW(sp + 10), RL(sp + 6)), path, sizeof path, leaf);
    strcat(path, ".rsrc");
    ref = ResOpenFork(path, leaf);
    if (!ref) Log("HOpenResFile vRef %d dirID %ld \"%s\" -> %s: not found\n", SW(sp + 10), (long)RL(sp + 6), leaf, path);
    WW(sp + 12, ref ? ref : -1);
    WW(LM_ResErr, ref ? noErr : NoForkErr(path));
    return sp + 12;
}

/* OpenRFPerm(name, vRef, perm): refnum - HOpenResFile without a dirID (Railroad Tycoon opens its
 * data files with it) */
static ULONG T_OpenRFPerm(Regs *r, ULONG sp)
{
    char path[300], leaf[64];
    int ref;
    /* OpenRFPerm(name, vRefNum, permission): vRefNum may be a folder's working directory (SuperPaint's plug-ins) */
    MacToAmiga(RL(sp + 4), DirFor(SW(sp + 2), 0), path, sizeof path, leaf);
    strcat(path, ".rsrc");
    ref = ResOpenFork(path, leaf);
    WW(sp + 8, ref ? ref : -1);
    WW(LM_ResErr, ref ? noErr : NoForkErr(path));
    return sp + 8;
}

/* AliasDispatch: FindFolder, FSMakeFSSpec (System 7.0), aliases, ResolveAliasFile */
static ULONG T_AliasDispatch(Regs *r, ULONG sp)
{
    switch (r->d[0] & 0xFFFF) {
    case 0x0000: {                                      /* FindFolder(vRef, type, create, VAR vRef, VAR dirID) */
        ULONG ty = RL(sp + 10);
        Log("FindFolder '%c%c%c%c' -> the program directory\n", (int)(ty >> 24), (int)(ty >> 16 & 255), (int)(ty >> 8 & 255), (int)(ty & 255));
        WW(RL(sp + 4), VREF);
        WL(RL(sp), ty == 0x6465736BUL ? DESKID : ty == 0x70726566UL ? PREFID : ty == 0x74656D70UL ? TEMPID : ROOTID);   /* 'desk', 'pref': their own dirIDs (DirFor) */
        WW(sp + 16, noErr);
        return sp + 16;
    }
    case 0x0001:
        /* FSMakeFSSpec(vRef, dirID, name, VAR spec) as the System 7.0 Alias Manager has it: a program that
         * finds no 'fs  ' Gestalt calls it here (Word 5.1 after saving a new document; it quit there) */
        WW(sp + 14, MakeSpec(SW(sp + 12), RL(sp + 8), RL(sp + 4), RL(sp)));
        return sp + 14;
    case 0x000C: {                                      /* ResolveAliasFile(spec, chains, VAR isFolder, VAR wasAliased) */
        /* no aliases on the volume; isFolder as the item is (Photoshop 4.0 walks its Plug-ins folders by it;
         * an always-FALSE left every subfolder out) */
        char path[300], leaf[64];
        BPTR l;
        int isdir = 0;
        SpecPath(RL(sp + 10), path, leaf);
        if ((l = Lock((STRPTR)path, ACCESS_READ))) {
            struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
            if (fib && Examine(l, fib)) isdir = fib->fib_DirEntryType > 0;
            if (fib) FreeDosObject(DOS_FIB, fib);
            UnLock(l);
        }
        WB(RL(sp + 4), isdir);
        WB(RL(sp), 0);
        WW(sp + 14, noErr);
        return sp + 14;
    }
    case 0x0003: {
        /* ResolveAlias(fromFile, alias, VAR target, VAR wasChanged): our aliases hold a full path */
        ULONG h = RL(sp + 8), target = RL(sp + 4), p;
        WORD e;
        if (RL(sp)) WB(RL(sp), 0);
        if (h && (p = RL(h)) && RL(p + 6) == 0x45584153) {     /* 'EXAS': the FSSpec itself */
            memcpy((void *)target, (void *)(p + 10), 70);
            Log("ResolveAlias \"%.*s\"\n", RB(p + 16), (char *)p + 17);
            WW(sp + 16, noErr);
            return sp + 16;
        }
        if (!h || !(p = RL(h)) || RL(p + 6) != 0x4558414C) {
            Log("ResolveAlias: not one of our aliases\n");
            WW(sp + 16, paramErr);
            return sp + 16;
        }
        e = MakeSpec(0, 0, p + 10, target);
        Log("ResolveAlias \"%.*s\" -> %s\n", RB(p + 10), (char *)p + 11, e ? "not found" : "found");
        if (e) { int v = 0, k = RB(p + 10); while (v < k && RB(p + 11 + v) != ':') v++; NoteMiss((char *)p + 11, v < k ? v : k, v < k); }
        WW(sp + 16, e);
        return sp + 16;
    }
    case 0x0002: case 0x0008: {
        /* NewAlias(fromFile, target, VAR alias) / NewAliasMinimal(target, VAR alias): our alias record
         * is userType, aliasSize, 'EXAS', then the target FSSpec (Photoshop 4.0 after a save) */
        int full = (r->d[0] & 0xFFFF) == 2;
        ULONG spec = RL(sp + 4), h, pop = full ? 12 : 8;
        h = spec ? MMNewHandle(10 + 70, 1) : 0;
        if (!h) { WL(RL(sp), 0); WW(sp + pop, spec ? memFullErr : paramErr); return sp + pop; }
        WL(RL(h), 0); WW(RL(h) + 4, 10 + 70); WL(RL(h) + 6, 0x45584153);   /* 'EXAS' */
        memcpy((void *)(RL(h) + 10), (void *)spec, 70);
        Log("NewAlias%s \"%.*s\"\n", full ? "" : "Minimal", RB(spec + 6), (char *)spec + 7);
        WL(RL(sp), h);
        WW(sp + pop, noErr);
        return sp + pop;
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
    if (!CDDir[0]) {
        /* an empty unit table when there is no CD: Microsoft Excel 5.0 goes through it at start-up
         * looking for a mail driver; with UTableBase 0 and no entries its loop ran down from
         * address -4 through all of memory */
        ULONG ut = MMNewPtr(64 * 4, 1);
        if (ut) { WL(0x11C, ut); WW(0x1D2, 64); }
    }
    {   /* the drive queue (DrvQHdr $308: qFlags, qHead, qTail) always holds the main volume's drive: a
         * DrvQEl with 4 flag bytes before it (a fixed disk in place). Prince of Persia 2 takes the drive
         * number of the volume its data files are on (PBHGetVInfo) and looks it up here to see whether
         * it is a CD; not finding it was "Error = 10351 in OpenMohawkRsrcVerify()" */
        ULONG dq = MMNewPtr(4 + 16, 1);
        if (dq) {
            ULONG el = dq + 4;
            WL(dq, 0x00080000);
            WL(el, 0); WW(el + 4, 1); WW(el + 6, HDDRIVE); WW(el + 8, HDDRVREF); WW(el + 10, 0);
            WW(el + 12, 0xFFFF); WW(el + 14, 0x000F);
            WW(0x308, 0); WL(0x30A, el); WL(0x30E, el);
        }
    }
    if (CDDir[0]) {
        /* a unit table (UTableBase $11C, UnitNtryCnt $1D2) whose entry for the CD volume's driver
         * refnum holds a DCE pointing at a driver header named ".AppleCD". Warcraft II 1.23 finds
         * its CD by taking each volume's ioVDRefNum through GetDCtlEntry and comparing the driver
         * name (drvr+18) with ".AppleCD"; with no unit table it asked for the CD forever. Only the
         * header is there: control and status calls still come to T_Control/T_Status. */
        enum { NUNITS = 64 };
        ULONG ut = MMNewPtr(NUNITS * 4, 1), dceh = MMNewHandle(52, 1), drvr = MMNewPtr(32, 1);
        if (ut && dceh && drvr) {
            WB(drvr + 18, 8); memcpy((void *)(drvr + 19), ".AppleCD", 8);
            WL(RL(dceh), drvr);                         /* dCtlDriver (dCtlFlags 0: a pointer, not a handle) */
            WW(RL(dceh) + 24, CDDRVREF);                /* dCtlRefNum */
            WL(ut + 4 * (UWORD)~CDDRVREF, dceh);
            WL(0x11C, ut); WW(0x1D2, NUNITS);
        }
        {   /* the drive queue (DrvQHdr $308: qFlags, qHead, qTail) with the CD's drive: a DrvQEl
             * (4 flag bytes before it; qLink, qType 1, dQDrive, dQRefNum, dQFSID, dQDrvSz, dQDrvSz2).
             * X-Wing opens .AppleCD and then looks in the drive queue for a drive of that driver;
             * with an empty queue it said "Couldn't find the X-Wing CD". */
            ULONG dq = MMNewPtr(4 + 16, 1);
            if (dq) {
                ULONG el = dq + 4;
                WL(dq, 0x00080000);                     /* flags: a non-ejectable disk in place */
                WL(el, 0); WW(el + 4, 1); WW(el + 6, CDDRIVE); WW(el + 8, CDDRVREF); WW(el + 10, 0);
                WW(el + 12, 0xFFFF); WW(el + 14, 0x000F);   /* size in blocks (low, high word): ~1 GB */
                if (RL(0x30E)) WL(RL(0x30E), el); else WL(0x30A, el);   /* after the main volume's drive */
                WL(0x30E, el);
            }
        }
        {   /* the volume queue (VCBQHdr $356: qFlags, qHead, qTail) with a VCB for the CD: qLink,
             * qType, vcbFlags, vcbSigWord 'BD', ..., vcbAtrb (locked), vcbVN at 44, vcbDrvNum 72,
             * vcbDRefNum 74, vcbFSID 76, vcbVRefNum 78. Programs that found the CD's drive in the
             * drive queue look here for the volume on it. */
            ULONG v = MMNewPtr(178, 1);
            if (v) {
                memset((void *)v, 0, 178);
                WW(v + 8, 0x4244); WW(v + 18, 0x0080);
                WW(v + 26, 65535); WL(v + 28, 4096);
                {   int n = strlen(CDName); if (n > 27) n = 27;
                    WB(v + 44, n); memcpy((void *)(v + 45), CDName, n); }
                WW(v + 72, CDDRIVE); WW(v + 74, CDDRVREF); WW(v + 78, CDVREF);
                WW(0x356, 0); WL(0x358, v); WL(0x35C, v);
            }
        }
    }
    SetOS(0xA000, T_Open);
    SetOS(0xA00A, T_Open);              /* OpenRF */
    SetOS(0xA001, T_Close);
    SetOS(0xA002, T_Read);
    SetOS(0xA003, T_Write);
    SetOS(0xA004, T_Control);
    SetOS(0xA006, T_KillIO);
    SetOS(0xA005, T_Status);
    SetOS(0xA007, T_GetVInfo);
    SetOS(0xA008, T_Create);
    SetOS(0xA009, T_Delete);
    SetOS(0xA00B, T_Rename);
    SetOS(0xA00C, T_GetFInfo);
    SetOS(0xA00D, T_SetFInfo);
    SetOS(0xA010, T_Allocate);          /* PBAllocate (and PBAllocContig, $A210) */
    SetOS(0xA011, T_GetEOF);
    SetOS(0xA012, T_SetEOF);
    SetOS(0xA013, T_FlushVol);
    SetOS(0xA045, T_FlushVol);          /* PBFlushFile: AmigaDOS writes through (Microsoft Word 5.1, its settings file) */
    SetOS(0xA00E, T_UnmountVol);
    SetOS(0xA017, T_UnmountVol);
    SetOS(0xA041, T_FLock);
    SetOS(0xA042, T_FLock);
    SetOS(0xA014, T_GetVol);
    SetOS(0xA015, T_SetVol);
    SetOS(0xA018, T_GetFPos);
    SetOS(0xA044, T_SetFPos);
    SetOS(0xA060, T_HFSDispatch);
    SetTB(0xAA52, T_HighLevelFS);
    SetTB(0xA81A, T_HOpenResFile);
    SetTB(0xA9C4, T_OpenRFPerm);
    SetTB(0xA81B, T_HCreateResFile);
    SetTB(0xA9B1, T_CreateResFile);
    SetTB(0xA823, T_AliasDispatch);
}
