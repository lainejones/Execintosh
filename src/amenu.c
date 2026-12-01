/* amenu.c - Execintosh, WINDOW mode: the Mac program's menu bar as an Intuition menu strip.
 *
 * The strip is made with GadTools from the Mac menus (window.c) and made again when their structure
 * changes (titles, item texts, keys, submenus). Enabled and checked states are copied into the strip
 * at the moment the user opens the menus:
 *
 *   right button -> Intuition sends IDCMP_MENUVERIFY and waits. input.c keeps the message and gives the
 *   Mac program a mouse-down in its menu bar. The program brings its menus up to date and calls
 *   MenuSelect. There (AMenuSync) the states go into the strip, the verify message is answered,
 *   Intuition shows the menus, and MenuSelect returns what IDCMP_MENUPICK brings.
 *
 * A program that does not call MenuSelect in time (a modal dialog is up) gets the menus cancelled.
 * Right-Amiga shortcuts are Intuition's: their pick comes without a MenuSelect and input.c turns it
 * into the Mac's Command-key event. */
#include <exec/exec.h>
#include <intuition/intuition.h>
#include <libraries/gadtools.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <string.h>
#include "mac.h"

int WinBarMenus(ULONG *out, int max);           /* window.c: the bar's menus, left to right */
ULONG WinMenuOfID(int id);                      /* window.c: an inserted menu by its ID (submenus too) */
ULONG MMGetHandleSize(ULONG h);

struct Library *GadToolsBase;
static struct Window *AWin;
static APTR VI;
static struct Menu *Strip;
static ULONG Sig;                               /* hash of the structure the strip was made from */

#define MAXNM 1200
#define POOL 24000
static struct NewMenu NM[MAXNM];
static char Pool[POOL];
static int NNM, NPool;

/* item n (1-based) of a Mac menu: its record (length byte first), or 0 */
static ULONG Item(ULONG mh, int n)
{
    ULONG m = mh ? RL(mh) : 0, sz = m ? MMGetHandleSize(mh) : 0, p;
    int i = 1;
    if (sz < 16 || 14 + RB(m + 14) + 1 >= sz) return 0;
    p = m + 14 + RB(m + 14) + 1;
    while (p < m + sz && RB(p)) {
        if (i == n) return p + RB(p) + 5 <= m + sz ? p : 0;
        p += RB(p) + 5;
        i++;
    }
    return 0;
}
static int ItemEnabled(ULONG mh, int n)
{
    ULONG f = RL(RL(mh) + 10);
    return (f & 1) && (n > 31 || (f >> n) & 1);
}

/* a Mac Roman Pascal string as a C string in the pool (the ellipsis as three dots) */
static char *Str(const UBYTE *ps, int n)
{
    char *s = Pool + NPool;
    int i;
    if (NPool + n * 3 + 2 > POOL) return (char *)"?";
    for (i = 0; i < n; i++) {
        UBYTE c = ps[i];
        if (c == 0xC9) { Pool[NPool++] = '.'; Pool[NPool++] = '.'; Pool[NPool++] = '.'; }
        else if (c == 0xD5 || c == 0xD4) Pool[NPool++] = '\'';
        else if (c == 0xD2 || c == 0xD3) Pool[NPool++] = '"';
        else Pool[NPool++] = c < 0x80 ? c : '?';
    }
    Pool[NPool++] = 0;
    return s;
}
static void Add(int type, char *label, char *key, UWORD flags, ULONG ud)
{
    if (NNM >= MAXNM - 1) return;
    NM[NNM].nm_Type = type; NM[NNM].nm_Label = (STRPTR)label; NM[NNM].nm_CommKey = (STRPTR)key;
    NM[NNM].nm_Flags = flags; NM[NNM].nm_MutualExclude = 0; NM[NNM].nm_UserData = (APTR)ud;
    NNM++;
}
static ULONG Mix(ULONG h, const UBYTE *p, int n) { while (n-- > 0) h = h * 31 + *p++; return h; }

/* the items of one Mac menu as items (type NM_ITEM) or sub-items (NM_SUB); returns the hash */
static ULONG AddItems(ULONG mh, int type, ULONG h, int max)
{
    int n, id = SW(RL(mh));
    ULONG p;
    for (n = 1; n <= max && (p = Item(mh, n)); n++) {
        int len = RB(p), cmd = RB(p + len + 2), mark = RB(p + len + 3);
        h = Mix(h, (UBYTE *)p, len + 3);
        if (len && RB(p + 1) == '-') { Add(type, (char *)NM_BARLABEL, 0, 0, 0); continue; }
        if (cmd == 0x1B && type == NM_ITEM) {           /* a submenu: its items follow as sub-items */
            ULONG sub = WinMenuOfID(mark);
            Add(type, Str((UBYTE *)(p + 1), len), 0, ItemEnabled(mh, n) ? 0 : NM_ITEMDISABLED, ((ULONG)(UWORD)id << 16) | n);
            h = h * 31 + mark;
            if (sub) h = AddItems(sub, NM_SUB, h, 31);
            continue;
        }
        {
            char *key = 0;
            if (cmd > 0x20 && cmd < 0x7F && cmd != 0x1B) { key = Pool + NPool; if (NPool + 2 <= POOL) { Pool[NPool++] = cmd; Pool[NPool++] = 0; } else key = 0; }
            Add(type, Str((UBYTE *)(p + 1), len), key,
                CHECKIT | ((mark && cmd != 0x1B) ? CHECKED : 0) | (ItemEnabled(mh, n) ? 0 : NM_ITEMDISABLED),
                ((ULONG)(UWORD)id << 16) | n);
        }
    }
    return h;
}
/* the NewMenu array of the whole bar; returns the structure hash */
static ULONG Collect(void)
{
    ULONG bar[31], h = 5381;
    int nb = WinBarMenus(bar, 31), i;
    NNM = 0; NPool = 0;
    for (i = 0; i < nb; i++) {
        ULONG m = RL(bar[i]);
        int tl = RB(m + 14);
        h = Mix(h, (UBYTE *)(m + 14), tl + 1);
        if (tl == 1 && RB(m + 15) == 0x14) Add(NM_TITLE, (char *)"Mac", 0, (RL(m + 10) & 1) ? 0 : NM_MENUDISABLED, (ULONG)(UWORD)SW(m) << 16);
        else Add(NM_TITLE, Str((UBYTE *)(m + 15), tl), 0, (RL(m + 10) & 1) ? 0 : NM_MENUDISABLED, (ULONG)(UWORD)SW(m) << 16);
        h = AddItems(bar[i], NM_ITEM, h, 63);
    }
    NM[NNM].nm_Type = NM_END; NM[NNM].nm_Label = 0;
    return h * 31 + nb;
}

static void Drop(void)
{
    if (Strip) { ClearMenuStrip(AWin); FreeMenus(Strip); Strip = 0; }
}
/* make the strip again when the Mac menus' structure changed (called now and then while idle) */
void AMenuPoll(void)
{
    ULONG h;
    if (!AWin || !VI) return;
    h = Collect();
    if (Strip && h == Sig) return;
    Drop();
    Sig = h;
    if (!NNM) return;
    Strip = CreateMenus(NM, GTMN_FullMenu, TRUE, TAG_DONE);
    if (!Strip) { Log("menus: CreateMenus failed (%ld entries)\n", (long)NNM); return; }
    if (!LayoutMenus(Strip, VI, GTMN_NewLookMenus, TRUE, TAG_DONE) || !SetMenuStrip(AWin, Strip)) {
        FreeMenus(Strip); Strip = 0;
        Log("menus: LayoutMenus failed\n");
        return;
    }
    Log("menus: Intuition menu strip made (%ld entries)\n", (long)NNM);
}
int AMenuReady(void) { return Strip != 0; }

static void SyncItem(struct MenuItem *it)
{
    ULONG ud = (ULONG)GTMENUITEM_USERDATA(it), mh = WinMenuOfID((WORD)(ud >> 16)), p;
    int n = ud & 0xFFFF, len;
    if (!ud || !mh || !(p = Item(mh, n))) return;
    len = RB(p);
    if (ItemEnabled(mh, n)) it->Flags |= ITEMENABLED; else it->Flags &= ~ITEMENABLED;
    if (it->Flags & CHECKIT) {
        if (RB(p + len + 3) && RB(p + len + 2) != 0x1B) it->Flags |= CHECKED; else it->Flags &= ~CHECKED;
    }
}
/* enabled and checked states from the Mac menus into the strip (the menus are about to open) */
void AMenuSync(void)
{
    struct Menu *m;
    struct MenuItem *it, *su;
    for (m = Strip; m; m = m->NextMenu) {
        ULONG mh = WinMenuOfID((WORD)((ULONG)GTMENU_USERDATA(m) >> 16));
        if (mh) { if (RL(RL(mh) + 10) & 1) m->Flags |= MENUENABLED; else m->Flags &= ~MENUENABLED; }
        for (it = m->FirstItem; it; it = it->NextItem) {
            SyncItem(it);
            for (su = it->SubItem; su; su = su->NextItem) SyncItem(su);
        }
    }
}
/* an IDCMP_MENUPICK code: Mac menu ID << 16 | item of the (first) item picked, or 0 */
ULONG AMenuPick(UWORD code)
{
    struct MenuItem *it;
    if (!Strip || code == MENUNULL || !(it = ItemAddress(Strip, code))) return 0;
    return (ULONG)GTMENUITEM_USERDATA(it);
}
/* the Command-key character of a Mac menu item (for a shortcut Intuition picked), or 0 */
int AMenuKeyOf(ULONG pick)
{
    ULONG mh = WinMenuOfID((WORD)(pick >> 16)), p = mh ? Item(mh, pick & 0xFFFF) : 0;
    int c = p ? RB(p + RB(p) + 2) : 0;
    return (c > 0x20 && c != 0x1B) ? c : 0;
}

int AMenuOpen(struct Window *w)
{
    GadToolsBase = OpenLibrary("gadtools.library", 39);
    if (!GadToolsBase) return 0;
    VI = GetVisualInfo(w->WScreen, TAG_DONE);
    if (!VI) { CloseLibrary(GadToolsBase); GadToolsBase = 0; return 0; }
    AWin = w;
    return 1;
}
void AMenuClose(void)
{
    if (AWin) Drop();
    if (VI) FreeVisualInfo(VI);
    if (GadToolsBase) CloseLibrary(GadToolsBase);
    VI = 0; GadToolsBase = 0; AWin = 0;
}
