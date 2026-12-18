/* launcher.c - Execintosh's game list: a GadTools window on Workbench with the games installed in
 * one games drawer (every drawer there with an Execintosh icon), Play, and Add from an image or a
 * folder (which runs InstallGame). It opens when Execintosh starts with no game: no DIR, no APP and
 * no Warcraft beside it (or with LAUNCHER). The games drawer is the GAMES tool type of Execintosh's
 * own icon; the default is a drawer "Games" beside Execintosh. Nothing of the Mac side is set up. */
#include <exec/exec.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <dos/filehandler.h>
#include <graphics/text.h>
#include <proto/graphics.h>
#include <intuition/intuition.h>
#include <intuition/gadgetclass.h>
#include <libraries/gadtools.h>
#include <libraries/asl.h>
#include <workbench/workbench.h>
#include <workbench/startup.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <proto/asl.h>
#include <proto/icon.h>
#include <proto/wb.h>
#include <string.h>
#include <stdio.h>

extern struct IntuitionBase *IntuitionBase;
extern struct WBStartup *_WBenchMsg;
struct Library *GadToolsBase = NULL, *AslBase = NULL, *WorkbenchBase = NULL;
struct Library *IconBase = NULL;              /* (main.c opens its own, locally) */

#define MAXG 64
#define MAXIT 64
typedef struct { struct Node n; char name[108]; } Item;

static Item Games[MAXG];
static struct List GameList;
static int NGames;
static char GamesDir[256], MyIcon[300], ProgDir[256];
static struct Window *Win;
static struct Gadget *GList, *LvG, *PlayG, *DirG;
static APTR VI;
static struct Screen *Scr;

static int TwoRows;                     /* the four buttons in two rows (a narrow screen) */
enum { G_LIST = 1, G_PLAY, G_ADDIMG, G_ADDDIR, G_DIR, G_CHDIR, G_OK, G_CANCEL, G_ADDCD };

static void ListInit(struct List *l)                /* (NewList is in amiga.lib) */
{
    l->lh_Head = (struct Node *)&l->lh_Tail;
    l->lh_Tail = 0;
    l->lh_TailPred = (struct Node *)&l->lh_Head;
}

static void Join(char *out, const char *dir, const char *name, int size)
{
    strncpy(out, dir, size - 1); out[size - 1] = 0;
    AddPart((STRPTR)out, (STRPTR)name, size);
}

static int Ask(const char *gadgets, const char *fmt, const char *a)
{
    struct EasyStruct es = { sizeof(struct EasyStruct), 0, (UBYTE *)"Execintosh", (UBYTE *)fmt, (UBYTE *)gadgets };
    return EasyRequestArgs(Win, &es, 0, (APTR)&a);
}

/* ---- the games drawer: GAMES tool type of Execintosh's own icon */
static void LoadGamesDir(void)
{
    struct DiskObject *d;
    STRPTR v;
    Join(GamesDir, ProgDir, "Games", sizeof GamesDir);
    if (MyIcon[0] && (d = GetDiskObject((STRPTR)MyIcon))) {
        if ((v = (STRPTR)FindToolType(d->do_ToolTypes, (STRPTR)"GAMES")) && *v) strncpy(GamesDir, (char *)v, sizeof GamesDir - 1);
        FreeDiskObject(d);
    }
}

static void SaveGamesDir(void)
{
    struct DiskObject *d;
    STRPTR tt[40], *old;
    static char v[300];
    int n = 0, k;
    if (!MyIcon[0] || !(d = GetDiskObject((STRPTR)MyIcon))) return;
    sprintf(v, "GAMES=%.290s", GamesDir);
    tt[n++] = (STRPTR)v;
    old = d->do_ToolTypes;
    for (k = 0; old && old[k] && n < 39; k++)
        if (strnicmp((char *)old[k], "GAMES=", 6)) tt[n++] = old[k];
    tt[n] = 0;
    d->do_ToolTypes = tt;
    PutDiskObject((STRPTR)MyIcon, d);
    d->do_ToolTypes = old;
    FreeDiskObject(d);
}

/* ---- the list: drawers in the games drawer that hold an Execintosh icon */
static void ScanGames(void)
{
    BPTR l = Lock((STRPTR)GamesDir, ACCESS_READ);
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, 0);
    int i, j;
    if (Win && LvG) GT_SetGadgetAttrs(LvG, Win, 0, GTLV_Labels, ~0UL, TAG_DONE);
    ListInit(&GameList);
    NGames = 0;
    if (l && fib && Examine(l, fib)) {
        while (NGames < MAXG && ExNext(l, fib)) {
            char p[300];
            BPTR e;
            if (fib->fib_DirEntryType <= 0) continue;
            Join(p, GamesDir, (char *)fib->fib_FileName, sizeof p);
            AddPart((STRPTR)p, (STRPTR)"Execintosh.info", sizeof p);
            if (!(e = Lock((STRPTR)p, ACCESS_READ))) continue;
            UnLock(e);
            strncpy(Games[NGames].name, (char *)fib->fib_FileName, sizeof Games[0].name - 1);
            NGames++;
        }
    }
    if (fib) FreeDosObject(DOS_FIB, fib);
    if (l) UnLock(l);
    for (i = 1; i < NGames; i++)                    /* by name */
        for (j = i; j > 0 && stricmp(Games[j - 1].name, Games[j].name) > 0; j--) {
            Item t = Games[j]; Games[j] = Games[j - 1]; Games[j - 1] = t;
        }
    for (i = 0; i < NGames; i++) { Games[i].n.ln_Name = Games[i].name; AddTail(&GameList, &Games[i].n); }
    if (Win && LvG) {
        GT_SetGadgetAttrs(LvG, Win, 0, GTLV_Labels, (ULONG)&GameList, GTLV_Selected, ~0UL, TAG_DONE);
        GT_SetGadgetAttrs(PlayG, Win, 0, GA_Disabled, TRUE, TAG_DONE);
        GT_SetGadgetAttrs(DirG, Win, 0, GTTX_Text, (ULONG)GamesDir, TAG_DONE);
    }
}

/* ---- play: as a Workbench double-click on the game's Execintosh icon */
static void Play(int i)
{
    char p[300];
    if (i < 0 || i >= NGames) return;
    Join(p, GamesDir, Games[i].name, sizeof p);
    AddPart((STRPTR)p, (STRPTR)"Execintosh", sizeof p);
    if (WorkbenchBase && WorkbenchBase->lib_Version >= 44) {
        if (OpenWorkbenchObject((STRPTR)p, TAG_DONE)) return;
    }
    {   /* no workbench.library 44 (OS 3.1): run it from a Shell with its tool types */
        static const char *keys[] = { "DIR", "HEAP", "PEER", "NETPORT", "LOG", "APP", "CD", "CUE", "SIZE", "MODEID", "DEPTH", "MUSIC", 0 };
        static char cmd[900];
        struct DiskObject *d = GetDiskObject((STRPTR)p);
        BPTR in, out;
        int k;
        sprintf(cmd, "\"%s\"", p);
        if (d) {
            for (k = 0; keys[k]; k++) {
                STRPTR v = (STRPTR)FindToolType(d->do_ToolTypes, (STRPTR)keys[k]);
                if (v && *v && strlen(cmd) + strlen((char *)v) < 860) sprintf(cmd + strlen(cmd), " %s=\"%s\"", keys[k], (char *)v);
            }
            {   /* and the switches */
                static const char *sw[] = { "WINDOW", "VRAM", "VRAMLOCK", "MEM24", 0 };
                for (k = 0; sw[k]; k++)
                    if (FindToolType(d->do_ToolTypes, (STRPTR)sw[k]) && strlen(cmd) < 880) sprintf(cmd + strlen(cmd), " %s", sw[k]);
            }
            FreeDiskObject(d);
        }
        in = Open((STRPTR)"NIL:", MODE_OLDFILE);
        out = Open((STRPTR)"CON:20/30/600/120/Execintosh/AUTO/CLOSE/WAIT", MODE_NEWFILE);
        if (SystemTags((STRPTR)cmd, SYS_Input, (ULONG)in, SYS_Output, (ULONG)out, SYS_Asynch, TRUE,
                       NP_StackSize, 65536, TAG_DONE) == -1) {
            if (in) Close(in);
            if (out) Close(out);
            Ask("OK", "Could not start\n%s", p);
        }
    }
}

/* ---- a modal list to choose from */
static int ChooseFrom(const char *title, Item *it, int n)
{
    struct List l;
    struct Gadget *gl = 0, *g, *lv;
    struct NewGadget ng;
    struct Window *w;
    UWORD fh = Scr->Font->ta_YSize;
    int i, sel = -1, done = 0, bw = 90, ww = 380, lh = fh * 10 + 4;
    ULONG s0 = 0, m0 = 0;
    static char ttl[160];
    sprintf(ttl, "%.120s (double-click)", title);
    i = TextLength(&Scr->RastPort, (STRPTR)ttl, strlen(ttl)) + 90;   /* the whole title readable */
    if (i > ww) ww = i < Scr->Width - 40 ? i : Scr->Width - 40;
    ListInit(&l);
    for (i = 0; i < n; i++) { it[i].n.ln_Name = it[i].name; AddTail(&l, &it[i].n); }
    if (!(g = CreateContext(&gl))) return -1;
    memset(&ng, 0, sizeof ng);
    ng.ng_TextAttr = Scr->Font; ng.ng_VisualInfo = VI;
    ng.ng_LeftEdge = Scr->WBorLeft + 8; ng.ng_TopEdge = Scr->WBorTop + fh + 1 + 6;
    ng.ng_Width = ww - 16; ng.ng_Height = lh; ng.ng_GadgetID = G_LIST;
    g = lv = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_Labels, (ULONG)&l, GTLV_ShowSelected, 0, TAG_DONE);
    ng.ng_TopEdge += lh + 6; ng.ng_Width = bw; ng.ng_Height = fh + 6;
    ng.ng_GadgetText = (UBYTE *)"OK"; ng.ng_GadgetID = G_OK; ng.ng_Flags = PLACETEXT_IN;
    g = CreateGadget(BUTTON_KIND, g, &ng, TAG_DONE);
    ng.ng_LeftEdge = ww - 8 - bw; ng.ng_GadgetText = (UBYTE *)"Cancel"; ng.ng_GadgetID = G_CANCEL;
    g = CreateGadget(BUTTON_KIND, g, &ng, TAG_DONE);
    if (!g) { FreeGadgets(gl); return -1; }
    i = Win ? Win->LeftEdge + 20 : 60;                  /* on the screen, whole */
    if (i + ww + 24 > Scr->Width) i = Scr->Width - ww - 24;
    if (i < 0) i = 0;
    w = OpenWindowTags(0, WA_Left, i, WA_Top, Win ? Win->TopEdge + 20 : 40,
                       WA_InnerWidth, ww, WA_InnerHeight, 6 + lh + 6 + fh + 6 + 8,
                       WA_Title, (ULONG)ttl, WA_Gadgets, (ULONG)gl, WA_PubScreen, (ULONG)Scr,
                       WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE, WA_Activate, TRUE,
                       WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW | LISTVIEWIDCMP | BUTTONIDCMP, TAG_DONE);
    if (!w) { FreeGadgets(gl); return -1; }
    GT_RefreshWindow(w, 0);
    if (Win) { static struct Requester busy; InitRequester(&busy); Request(&busy, Win); }
    while (!done) {
        struct IntuiMessage *m;
        WaitPort(w->UserPort);
        while ((m = GT_GetIMsg(w->UserPort))) {
            ULONG cl = m->Class, s = m->Seconds, mi = m->Micros;
            UWORD code = m->Code;
            struct Gadget *gg = (struct Gadget *)m->IAddress;
            GT_ReplyIMsg(m);
            if (cl == IDCMP_CLOSEWINDOW) { sel = -1; done = 1; }
            else if (cl == IDCMP_REFRESHWINDOW) { GT_BeginRefresh(w); GT_EndRefresh(w, TRUE); }
            else if (cl == IDCMP_GADGETUP) {
                if (gg->GadgetID == G_LIST) {
                    if (sel == code && DoubleClick(s0, m0, s, mi)) done = 1;
                    sel = code; s0 = s; m0 = mi;
                } else if (gg->GadgetID == G_OK) { if (sel >= 0) done = 1; }
                else if (gg->GadgetID == G_CANCEL) { sel = -1; done = 1; }
            }
        }
    }
    if (Win) EndRequest(Win->FirstRequest, Win);
    CloseWindow(w);
    FreeGadgets(gl);
    return sel;
}

/* ---- run a command and wait; its output in a console window that stays until it is closed */
static int RunWait(const char *cmd, const char *con)
{
    BPTR in = Open((STRPTR)"NIL:", MODE_OLDFILE), out = Open((STRPTR)con, MODE_NEWFILE);
    BPTR pd = Lock((STRPTR)ProgDir, ACCESS_READ), old = pd ? CurrentDir(pd) : 0;
    LONG rc = SystemTags((STRPTR)cmd, SYS_Input, (ULONG)in, SYS_Output, (ULONG)out, NP_StackSize, 32768, TAG_DONE);
    if (pd) { CurrentDir(old); UnLock(pd); }
    if (in) Close(in);
    if (out) Close(out);
    return rc;
}

static int FileReq(const char *title, int drawers, char *out, int size)
{
    struct FileRequester *fr = AllocAslRequestTags(ASL_FileRequest, ASLFR_TitleText, (ULONG)title,
                                                   ASLFR_Window, (ULONG)Win, ASLFR_DrawersOnly, drawers,
                                                   ASLFR_RejectIcons, TRUE, TAG_DONE);
    int ok = 0;
    if (!fr) return 0;
    if (AslRequestTags(fr, TAG_DONE)) {
        strncpy(out, (char *)fr->fr_Drawer, size - 1); out[size - 1] = 0;
        if (!drawers) AddPart((STRPTR)out, fr->fr_File, size);
        else { int n = strlen(out); if (n > 1 && out[n - 1] == '/') out[n - 1] = 0; }
        ok = out[0] != 0 && (drawers || fr->fr_File[0]);
    }
    FreeAslRequest(fr);
    return ok;
}

static int NeedsCD(const char *game)
{
    return Ask("Yes|No|Cancel", "Does %s need its CD while it plays?\n"
               "(Most CD games do. The image must then stay where it is.)", game);   /* 1 yes, 2 no, 0 cancel */
}

/* MacBrowse LIST: 'name:   (folder) ...' for folders, 'name   TYPE CRTR data rsrc date time' for files */
static int ParseList(const char *file, Item *it, int folders, const char *type)
{
    BPTR fh = Open((STRPTR)file, MODE_OLDFILE);
    static char line[300];
    int n = 0;
    if (!fh) return 0;
    while (n < MAXIT && FGets(fh, (STRPTR)line, sizeof line)) {
        char *e = line + strlen(line), *f, *t[6];
        int k;
        while (e > line && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) *--e = 0;
        if ((f = strstr(line, "(folder)"))) {
            if (!folders) continue;
            while (f > line && f[-1] == ' ') f--;
            if (f > line && f[-1] == ':') f--;
            *f = 0;
            if (!stricmp(line, "Trash") || !stricmp(line, "Desktop Folder") || !line[0]) continue;
            strncpy(it[n].name, line, sizeof it[0].name - 1); it[n].name[sizeof it[0].name - 1] = 0; n++;
            continue;
        }
        if (folders) continue;
        for (k = 0; k < 6; k++) {                   /* six fields from the right: type crtr data rsrc date time */
            while (e > line && e[-1] == ' ') e--;
            while (e > line && e[-1] != ' ') e--;
            t[5 - k] = e;
            if (e == line) break;
        }
        if (k < 6 || e == line) continue;
        if (strncmp(t[0], type, 4)) continue;
        while (e > line && e[-1] == ' ') e--;
        *e = 0;
        strncpy(it[n].name, line, sizeof it[0].name - 1); it[n].name[sizeof it[0].name - 1] = 0; n++;
    }
    Close(fh);
    return n;
}

static Item Its[MAXIT];

/* add a game from img: an image file, or a drive with the Mac CD in it ("CD0:") */
static void AddFrom(const char *img, const char *what)
{
    static char cmd[1000], folder[108], app[108];
    int n, i, cd;
    sprintf(cmd, "MacBrowse \"%s\" LIST >T:ExecintoshAdd.txt", img);
    RunWait(cmd, "NIL:");
    n = ParseList("T:ExecintoshAdd.txt", Its, 1, 0);
    if (n < MAXIT) { strcpy(Its[n].name, "(the whole disk)"); n++; }
    if ((i = ChooseFrom(what, Its, n)) < 0) return;
    if (i == n - 1 && !strcmp(Its[i].name, "(the whole disk)")) strcpy(folder, ":");
    else strcpy(folder, Its[i].name);
    if (strcmp(folder, ":")) sprintf(cmd, "MacBrowse \"%s\" LIST \"%s\" >T:ExecintoshAdd.txt", img, folder);
    else sprintf(cmd, "MacBrowse \"%s\" LIST >T:ExecintoshAdd.txt", img);
    RunWait(cmd, "NIL:");
    n = ParseList("T:ExecintoshAdd.txt", Its, 0, "APPL");
    DeleteFile((STRPTR)"T:ExecintoshAdd.txt");
    if (!n) { Ask("OK", "There is no Mac program in\n%s", folder); return; }
    i = n == 1 ? 0 : ChooseFrom("Choose the program that starts the game", Its, n);
    if (i < 0) return;
    strcpy(app, Its[i].name);
    if (!(cd = NeedsCD(app))) return;
    sprintf(cmd, "Execute InstallGame \"%s\" \"%s\" FOLDER \"%s\" APP \"%s\"%s", img, GamesDir, folder, app, cd == 1 ? " CD" : "");
    RunWait(cmd, "CON:20/30/600/160/Adding a game/AUTO/CLOSE/WAIT");
    ScanGames();
}
static void AddFromImage(void)
{
    static char img[300];
    if (FileReq("Choose the game's Mac CD or disk image", 0, img, sizeof img))
        AddFrom(img, "Choose the game's folder on the image");
}

/* Is there a Mac CD in drive d? 0 yes; otherwise why holds the reason in plain words.
 * MacBrowse ERRTOOUT puts its "MacBrowse: ..." error line in the output file. */
static int MacCDIn(const char *d, char *why)
{
    static char cmd[200], line[160];
    BPTR fh;
    int rc;
    sprintf(cmd, "MacBrowse \"%s\" INFO ERRTOOUT", d);
    rc = RunWait(cmd, "T:ExecintoshCD.txt");
    why[0] = 0;
    if (rc && (fh = Open((STRPTR)"T:ExecintoshCD.txt", MODE_OLDFILE))) {
        while (FGets(fh, (STRPTR)line, sizeof line))
            if (!strncmp(line, "MacBrowse: ", 11)) {
                char *e;
                strncpy(why, line + 11, 100); why[100] = 0;
                if ((e = strchr(why, '\n'))) *e = 0;
            }
        Close(fh);
    }
    DeleteFile((STRPTR)"T:ExecintoshCD.txt");
    if (!rc) return 0;
    if (strstr(why, "no disk")) strcpy(why, "no CD in the drive");
    else if (strstr(why, "HFS")) strcpy(why, "this CD has no Mac part (the PC version?)");
    else if (!why[0]) strcpy(why, "MacBrowse could not read it");
    return 1;
}

/* Add from CD: the CD drives are the mounted devices with 2048-byte blocks (CD0: and the like).
 * MacBrowse reads the Mac CD in one straight from the drive, whatever its filesystem makes of it.
 * Every drive is tried: the one with the Mac CD in it is used, so nobody needs to know its name. */
static void AddFromCD(void)
{
    static Item drv[8], mac[8];
    static char why[128], msg[1200];
    struct DosList *dl;
    int n = 0, i, nm;
    dl = LockDosList(LDF_DEVICES | LDF_READ);
    while (n < 8 && (dl = NextDosEntry(dl, LDF_DEVICES))) {
        struct FileSysStartupMsg *fs = (struct FileSysStartupMsg *)BADDR(dl->dol_misc.dol_handler.dol_Startup);
        struct DosEnvec *de;
        UBYTE *nam = BADDR(dl->dol_Name);
        if ((ULONG)fs < 1024 || !TypeOfMem(fs) || !(de = BADDR(fs->fssm_Environ)) || !TypeOfMem(de)) continue;
        if (de->de_TableSize < DE_SIZEBLOCK || de->de_SizeBlock != 512 || !nam || nam[0] > 30) continue;   /* 512 longwords: 2048 bytes */
        memcpy(drv[n].name, nam + 1, nam[0]); strcpy(drv[n].name + nam[0], ":");
        n++;
    }
    UnLockDosList(LDF_DEVICES | LDF_READ);
    if (!n) { Ask("OK", "There is no CD drive (CD0: or the like) mounted.%s", ""); return; }
    for (;;) {
        msg[0] = 0;
        for (i = nm = 0; i < n; i++) {
            if (!MacCDIn(drv[i].name, why)) mac[nm++] = drv[i];
            else sprintf(msg + strlen(msg), "\n%s %s", drv[i].name, why);
        }
        if (nm) break;
        if (Ask("Retry|Cancel", "There is no Mac CD in the CD drive:%s\n\n"
                "Execintosh runs Mac programs only. Put the game's Mac CD in\n"
                "and click Retry.", msg) != 1) return;
    }
    i = nm == 1 ? 0 : ChooseFrom("There is a Mac CD in each: which one?", mac, nm);
    if (i < 0) return;
    AddFrom(mac[i].name, "Choose the game's folder on the CD");
}

static void AddFromFolder(void)
{
    static char dir[300], cmd[1000], cdimg[300], src[300];
    BPTR l, gl, up;
    struct FileInfoBlock *fib;
    int n = 0, i, cd, appl = 0, pc = 0;
    if (!FileReq("Choose the game's Mac folder", 1, dir, sizeof dir)) return;
    if (!(l = Lock((STRPTR)dir, ACCESS_READ))) return;
    if (!(fib = AllocDosObject(DOS_FIB, 0))) { UnLock(l); return; }
    if (Examine(l, fib)) {
        strcpy(src, dir);
        /* the folder in the games drawer itself: name it as InstallGame does, so that it is moved */
        if ((up = ParentDir(l))) {
            if ((gl = Lock((STRPTR)GamesDir, ACCESS_READ))) {
                if (SameLock(up, gl) == LOCK_SAME) Join(src, GamesDir, (char *)fib->fib_FileName, sizeof src);
                UnLock(gl);
            }
            UnLock(up);
        }
        while (n < MAXIT && ExNext(l, fib)) {        /* Mac programs: the comment MacBrowse gives them, "APPL/..." */
            char *s = (char *)fib->fib_FileName;
            int ln = strlen(s), a;
            if (fib->fib_DirEntryType > 0 || s[0] == '.' || (ln > 5 && (!stricmp(s + ln - 5, ".info") || !stricmp(s + ln - 5, ".rsrc")))) continue;
            if (ln > 4 && (!stricmp(s + ln - 4, ".exe") || !stricmp(s + ln - 4, ".com") || !stricmp(s + ln - 4, ".bat"))) pc++;
            a = !strncmp((char *)fib->fib_Comment, "APPL", 4);
            if (appl && !a) continue;
            if (a && !appl) { appl = 1; n = 0; }
            strncpy(Its[n].name, s, sizeof Its[0].name - 1); Its[n].name[sizeof Its[0].name - 1] = 0; n++;
        }
    }
    FreeDosObject(DOS_FIB, fib);
    UnLock(l);
    if (!appl && pc) {
        Ask("OK", "%s\nholds a PC (DOS or Windows) game: its programs end in .EXE.\n"
            "Execintosh runs Mac programs only: it needs the Mac version of the game.", dir);
        return;
    }
    if (!n) { Ask("OK", "There are no files in\n%s", dir); return; }
    i = (n == 1 && appl) ? 0 : ChooseFrom(appl ? "Choose the program that starts the game"
                                             : "Nothing is marked as a Mac program: choose one", Its, n);
    if (i < 0) return;
    if (!(cd = NeedsCD(Its[i].name))) return;
    if (cd == 1 && !FileReq("Choose the game's CD image (or its drawer)", 0, cdimg, sizeof cdimg)) return;
    sprintf(cmd, "Execute InstallGame \"%s\" \"%s\" APP \"%s\"", src, GamesDir, Its[i].name);
    if (cd == 1) sprintf(cmd + strlen(cmd), " CDIMAGE \"%s\"", cdimg);
    RunWait(cmd, "CON:20/30/600/160/Adding a game/AUTO/CLOSE/WAIT");
    ScanGames();
}

static int Have(const char *name)
{
    char p[300];
    BPTR l;
    Join(p, ProgDir, name, sizeof p);
    if ((l = Lock((STRPTR)p, ACCESS_READ))) { UnLock(l); return 1; }
    Ask("OK", "%s is missing beside Execintosh:\nit is needed to add games.", name);
    return 0;
}

static int LauncherRun(void);

/* The game list runs on a stack of its own when it was started with a small one: from the
 * Shell ("Execintosh LAUNCHER", Run) it gets the Shell's stack, 4 KB by default, and the
 * GadTools/ASL/graphics calls under it overflowed that into other programs' memory
 * (Workbench then freed a bad address). Only statics are used across the swap. */
#define LAUNCHER_STACK 32768
int Launcher(void)
{
    static struct StackSwapStruct sss;
    static APTR stk;
    static int rc;
    struct Task *t = FindTask(NULL);
    if ((ULONG)t->tc_SPUpper - (ULONG)t->tc_SPLower >= LAUNCHER_STACK) return LauncherRun();
    if (!(stk = AllocVec(LAUNCHER_STACK, MEMF_ANY))) return LauncherRun();
    sss.stk_Lower = stk;
    sss.stk_Upper = (ULONG)stk + LAUNCHER_STACK;
    sss.stk_Pointer = (APTR)sss.stk_Upper;
    StackSwap(&sss);
    rc = LauncherRun();
    StackSwap(&sss);
    FreeVec(stk);
    return rc;
}

static int LauncherRun(void)
{
    struct NewGadget ng;
    struct Gadget *g;
    UWORD fh;
    int ww = 480, lh, bw, y, sel = -1, done = 0, rc = 0;
    ULONG s0 = 0, m0 = 0;

    if (!IntuitionBase) IntuitionBase = (struct IntuitionBase *)OpenLibrary("intuition.library", 37);
    GadToolsBase = OpenLibrary("gadtools.library", 37);
    AslBase = OpenLibrary("asl.library", 37);
    IconBase = OpenLibrary("icon.library", 37);
    WorkbenchBase = OpenLibrary("workbench.library", 37);
    if (!IntuitionBase || !GadToolsBase || !AslBase || !IconBase) { PutStr((STRPTR)"Execintosh: needs gadtools, asl and icon.library\n"); rc = 20; goto out; }

    if (!NameFromLock(GetProgramDir(), (STRPTR)ProgDir, sizeof ProgDir)) strcpy(ProgDir, "PROGDIR:");
    MyIcon[0] = 0;
    if (_WBenchMsg && _WBenchMsg->sm_NumArgs > 0) {
        struct WBArg *wa = _WBenchMsg->sm_ArgList;
        if (NameFromLock(wa->wa_Lock, (STRPTR)MyIcon, sizeof MyIcon)) AddPart((STRPTR)MyIcon, wa->wa_Name, sizeof MyIcon);
    } else {
        char nm[108];
        if (GetProgramName((STRPTR)nm, sizeof nm)) Join(MyIcon, ProgDir, (char *)FilePart((STRPTR)nm), sizeof MyIcon);
    }
    if (MyIcon[0]) {                                 /* only when there is an icon */
        char p[310];
        BPTR l;
        sprintf(p, "%s.info", MyIcon);
        if ((l = Lock((STRPTR)p, ACCESS_READ))) UnLock(l); else MyIcon[0] = 0;
    }
    LoadGamesDir();

    if (!(Scr = LockPubScreen(0))) { rc = 20; goto out; }
    VI = GetVisualInfo(Scr, TAG_DONE);
    fh = Scr->Font->ta_YSize;
    lh = fh * 12 + 4;
    {   /* four buttons in a row, each as wide as the longest label needs; two rows of two when four
         * do not fit on the screen (a 640-pixel Workbench with an 8-pixel font) */
        static const char *lb[] = { "Play", "Add from CD...", "Add from image...", "Add from folder..." };
        int k, m = 0, maxw = Scr->Width - Scr->WBorLeft - Scr->WBorRight - 20;
        for (k = 0; k < 4; k++) { int t = TextLength(&Scr->RastPort, (STRPTR)lb[k], strlen(lb[k])); if (t > m) m = t; }
        bw = m + 16;
        if (4 * bw + 16 + 3 * 8 <= maxw) {
            if (4 * bw + 16 + 3 * 8 > ww) ww = 4 * bw + 16 + 3 * 8;
            bw = (ww - 16 - 3 * 8) / 4;
        } else {
            TwoRows = 1;
            if (2 * bw + 16 + 8 > ww) ww = 2 * bw + 16 + 8;
            bw = (ww - 16 - 8) / 2;
        }
    }
    ScanGames();
    g = CreateContext(&GList);
    memset(&ng, 0, sizeof ng);
    ng.ng_TextAttr = Scr->Font; ng.ng_VisualInfo = VI;
    y = Scr->WBorTop + fh + 1 + 6;
    ng.ng_LeftEdge = Scr->WBorLeft + 8; ng.ng_TopEdge = y; ng.ng_Width = ww - 16; ng.ng_Height = lh;
    ng.ng_GadgetID = G_LIST;
    g = LvG = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_Labels, (ULONG)&GameList, GTLV_ShowSelected, 0, TAG_DONE);
    y += lh + 6;
    ng.ng_TopEdge = y; ng.ng_Width = bw; ng.ng_Height = fh + 6; ng.ng_Flags = PLACETEXT_IN;
    ng.ng_GadgetText = (UBYTE *)"Play"; ng.ng_GadgetID = G_PLAY;
    g = PlayG = CreateGadget(BUTTON_KIND, g, &ng, GA_Disabled, TRUE, TAG_DONE);
    ng.ng_LeftEdge += bw + 8; ng.ng_GadgetText = (UBYTE *)"Add from CD..."; ng.ng_GadgetID = G_ADDCD;
    g = CreateGadget(BUTTON_KIND, g, &ng, TAG_DONE);
    if (TwoRows) { y += fh + 6 + 4; ng.ng_TopEdge = y; ng.ng_LeftEdge = Scr->WBorLeft + 8; }
    else ng.ng_LeftEdge += bw + 8;
    ng.ng_GadgetText = (UBYTE *)"Add from image..."; ng.ng_GadgetID = G_ADDIMG;
    g = CreateGadget(BUTTON_KIND, g, &ng, TAG_DONE);
    ng.ng_LeftEdge += bw + 8; ng.ng_GadgetText = (UBYTE *)"Add from folder..."; ng.ng_GadgetID = G_ADDDIR;
    g = CreateGadget(BUTTON_KIND, g, &ng, TAG_DONE);
    y += fh + 6 + 6;
    ng.ng_LeftEdge = Scr->WBorLeft + 8 + 8 * 6; ng.ng_TopEdge = y; ng.ng_Width = ww - 16 - 8 * 6 - 80 - 8;
    ng.ng_GadgetText = (UBYTE *)"Games"; ng.ng_GadgetID = G_DIR; ng.ng_Flags = PLACETEXT_LEFT;
    g = DirG = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG)GamesDir, GTTX_Border, TRUE, TAG_DONE);
    ng.ng_LeftEdge = Scr->WBorLeft + ww - 8 - 80; ng.ng_Width = 80; ng.ng_Flags = PLACETEXT_IN;
    ng.ng_GadgetText = (UBYTE *)"Change..."; ng.ng_GadgetID = G_CHDIR;
    g = CreateGadget(BUTTON_KIND, g, &ng, TAG_DONE);
    if (!g) { rc = 20; goto out; }
    Win = OpenWindowTags(0, WA_Left, 60, WA_Top, 30, WA_InnerWidth, ww, WA_InnerHeight, y + fh + 6 + 8 - Scr->WBorTop - fh - 1,
                         WA_Title, (ULONG)"Execintosh - Mac games", WA_Gadgets, (ULONG)GList, WA_PubScreen, (ULONG)Scr,
                         WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE, WA_Activate, TRUE,
                         WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW | LISTVIEWIDCMP | BUTTONIDCMP, TAG_DONE);
    if (!Win) { rc = 20; goto out; }
    GT_RefreshWindow(Win, 0);
    while (!done) {
        struct IntuiMessage *m;
        WaitPort(Win->UserPort);
        while ((m = GT_GetIMsg(Win->UserPort))) {
            ULONG cl = m->Class, s = m->Seconds, mi = m->Micros;
            UWORD code = m->Code;
            struct Gadget *gg = (struct Gadget *)m->IAddress;
            GT_ReplyIMsg(m);
            if (cl == IDCMP_CLOSEWINDOW) done = 1;
            else if (cl == IDCMP_REFRESHWINDOW) { GT_BeginRefresh(Win); GT_EndRefresh(Win, TRUE); }
            else if (cl == IDCMP_GADGETUP) switch (gg->GadgetID) {
                case G_LIST:
                    if (sel == code && DoubleClick(s0, m0, s, mi)) { Play(sel); s0 = m0 = 0; }
                    else { sel = code; s0 = s; m0 = mi; }
                    GT_SetGadgetAttrs(PlayG, Win, 0, GA_Disabled, FALSE, TAG_DONE);
                    break;
                case G_PLAY: Play(sel); break;
                case G_ADDIMG: if (Have("MacBrowse") && Have("InstallGame")) AddFromImage(); sel = -1; break;
                case G_ADDCD: if (Have("MacBrowse") && Have("InstallGame")) AddFromCD(); sel = -1; break;
                case G_ADDDIR: if (Have("InstallGame")) AddFromFolder(); sel = -1; break;
                case G_CHDIR: {
                    char d[256];
                    if (FileReq("Choose the drawer for your games", 1, d, sizeof d)) {
                        strcpy(GamesDir, d);
                        SaveGamesDir();
                        ScanGames();
                        sel = -1;
                    }
                    break;
                }
            }
        }
    }
out:
    if (Win) CloseWindow(Win);
    if (GList) FreeGadgets(GList);
    if (VI) FreeVisualInfo(VI);
    if (Scr) UnlockPubScreen(0, Scr);
    if (WorkbenchBase) CloseLibrary(WorkbenchBase);
    if (IconBase) CloseLibrary(IconBase);
    if (AslBase) CloseLibrary(AslBase);
    if (GadToolsBase) CloseLibrary(GadToolsBase);
    return rc;
}
