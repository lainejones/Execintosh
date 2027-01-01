/* te.c - Execintosh: TextEdit (the unstyled kind, $A9CB-$A9DF and friends) on QuickDraw.
 *
 * A TERec lives in a Mac handle with the real layout, so programs that read its fields (selStart,
 * teLength, hText, nLines, lineStarts ...) see what they expect. Text is drawn with QuickDraw in the
 * record's inPort, in the record's font, so it works in a window and in an offscreen port alike.
 * Lines are broken at CR and, unless crOnly < 0, word-wrapped to the destRect width. The caret is an
 * inverted 1-pixel line blinking from TEIdle; a selection is inverted. Cut/Copy/Paste use TextEdit's
 * own scrap (TEScrpHandle/TEScrpLength in low memory). Not done: styled TextEdit, clikLoop, hooks. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include "mac.h"

ULONG QDThePort(void);
void QDSetThePort(ULONG p);
void QDEraseRect(WORD t, WORD l, WORD b, WORD r);
void QDInvertRect(WORD t, WORD l, WORD b, WORD r);
void QDTextAt(WORD v, WORD h, const UBYTE *s, int n);
void QDGlobalToLocal(ULONG a);
int TextWidthOf(const UBYTE *s, int n);
void TextFontInfo(ULONG fi);
int InputButton(void);
void DisplayRefresh(int force);

/* TERec */
#define TE_DEST      0
#define TE_VIEW      8
#define TE_SELRECT   16
#define TE_LINEH     24
#define TE_ASCENT    26
#define TE_SELPOINT  28
#define TE_SELSTART  32
#define TE_SELEND    34
#define TE_ACTIVE    36
#define TE_CLICKTIME 46
#define TE_CLICKLOC  50
#define TE_CARETTIME 52
#define TE_CARETST   56
#define TE_JUST      58
#define TE_LENGTH    60
#define TE_HTEXT     62
#define TE_CROMLY    72
#define TE_FONT      74
#define TE_FACE      76
#define TE_MODE      78
#define TE_SIZE      80
#define TE_INPORT    82
#define TE_NLINES    94
#define TE_STARTS    96
#define MAXLINES     500
#define TERECSIZE    (TE_STARTS + 2 * (MAXLINES + 1))

#define LM_TEScrpLength 0xAB0
#define LM_TEScrpHandle 0xAB4

static ULONG Rec(ULONG h) { return h ? RL(h) : 0; }
static UBYTE *Text(ULONG te) { ULONG th = RL(te + TE_HTEXT); return th && RL(th) ? (UBYTE *)RL(th) : (UBYTE *)""; }
static int Len(ULONG te) { return SW(te + TE_LENGTH); }

/* the record's port and font made current while it is measured or drawn */
typedef struct { ULONG port; WORD font, size, mode; UBYTE face; } Saved;
static void Enter(ULONG te, Saved *s)
{
    ULONG p = RL(te + TE_INPORT);
    s->port = QDThePort();
    if (p) QDSetThePort(p);
    p = QDThePort();
    if (!p) return;
    s->font = SW(p + 68); s->face = RB(p + 70); s->mode = SW(p + 72); s->size = SW(p + 74);
    WW(p + 68, SW(te + TE_FONT)); WB(p + 70, RB(te + TE_FACE)); WW(p + 72, 1 /* srcOr */); WW(p + 74, SW(te + TE_SIZE));
}
static void Leave(Saved *s)
{
    ULONG p = QDThePort();
    if (p) { WW(p + 68, s->font); WB(p + 70, s->face); WW(p + 72, s->mode); WW(p + 74, s->size); }
    QDSetThePort(s->port);
}

/* line breaks (call inside Enter) */
static void CalLines(ULONG te)
{
    UBYTE *s = Text(te);
    int n = Len(te), i = 0, lines = 0;
    int width = SW(te + TE_DEST + 6) - SW(te + TE_DEST + 2);
    int wrap = SW(te + TE_CROMLY) >= 0 && width > 0;
    WW(te + TE_STARTS, 0);
    while (i < n && lines < MAXLINES) {
        int st = i, brk = -1;
        while (i < n && s[i] != 13) {
            if (wrap && i > st && TextWidthOf(s + st, i - st + 1) > width) break;
            if (s[i] == ' ') brk = i;
            i++;
        }
        if (i < n && s[i] != 13 && brk >= st) i = brk + 1;     /* wrapped at a space (the space stays on this line) */
        else if (i < n && s[i] == 13) i++;
        lines++;
        WW(te + TE_STARTS + 2 * lines, i);
    }
    if (n && s[n - 1] == 13 && lines < MAXLINES) { lines++; WW(te + TE_STARTS + 2 * lines, n); }   /* the empty last line */
    if (!lines) WW(te + TE_STARTS + 2, n);
    WW(te + TE_NLINES, lines);
}
static int NLines(ULONG te) { int n = SW(te + TE_NLINES); return n > 0 ? n : 1; }
static int LStart(ULONG te, int l) { return SW(te + TE_STARTS + 2 * l); }
static int LineOf(ULONG te, int off)
{
    int l, n = NLines(te);
    for (l = 0; l < n - 1; l++) if (off < LStart(te, l + 1)) return l;
    return n - 1;
}
/* the visible end of line l (without its CR) */
static int LEnd(ULONG te, int l)
{
    int e = l + 1 <= SW(te + TE_NLINES) ? LStart(te, l + 1) : Len(te);
    UBYTE *s = Text(te);
    if (e > LStart(te, l) && s[e - 1] == 13) e--;
    return e;
}
static int LineLeft(ULONG te, int l)
{
    int left = SW(te + TE_DEST + 2), w, just = SW(te + TE_JUST);
    int width = SW(te + TE_DEST + 6) - left;
    if (just != 1 && just != -1) return left;     /* teFlushDefault 0 and teFlushLeft -2: left */
    w = TextWidthOf(Text(te) + LStart(te, l), LEnd(te, l) - LStart(te, l));
    return just == 1 ? left + (width - w) / 2 : left + width - w;     /* teCenter 1, teFlushRight -1 */
}
static int LineTop(ULONG te, int l) { return SW(te + TE_DEST) + l * SW(te + TE_LINEH); }
/* point of an offset: h, v (top of its line) */
static void OffPt(ULONG te, int off, int *h, int *v)
{
    int l = LineOf(te, off);
    *v = LineTop(te, l);
    *h = LineLeft(te, l) + TextWidthOf(Text(te) + LStart(te, l), off - LStart(te, l));
}
static int PtOff(ULONG te, int h, int v)
{
    int l = (v - SW(te + TE_DEST)) / (SW(te + TE_LINEH) ? SW(te + TE_LINEH) : 12), st, e, i, x;
    if (v < SW(te + TE_DEST)) l = 0;
    if (l >= NLines(te)) l = NLines(te) - 1;
    if (l < 0) l = 0;
    st = LStart(te, l); e = LEnd(te, l);
    x = LineLeft(te, l);
    for (i = st; i < e; i++) {
        int cw = TextWidthOf(Text(te) + i, 1);
        if (h < x + cw / 2) return i;
        x += cw;
    }
    return e;
}

/* clip a rectangle to the viewRect */
static void ViewClip(ULONG te, int *t, int *l, int *b, int *r)
{
    if (*t < SW(te + TE_VIEW)) *t = SW(te + TE_VIEW);
    if (*l < SW(te + TE_VIEW + 2)) *l = SW(te + TE_VIEW + 2);
    if (*b > SW(te + TE_VIEW + 4)) *b = SW(te + TE_VIEW + 4);
    if (*r > SW(te + TE_VIEW + 6)) *r = SW(te + TE_VIEW + 6);
}
static void InvertClipped(ULONG te, int t, int l, int b, int r)
{
    ViewClip(te, &t, &l, &b, &r);
    if (b > t && r > l) QDInvertRect(t, l, b, r);
}

/* the caret (selStart == selEnd) or the selection, inverted (inside Enter) */
static void Hilite(ULONG te)
{
    int s0 = SW(te + TE_SELSTART), s1 = SW(te + TE_SELEND), lh = SW(te + TE_LINEH);
    int h0, v0, h1, v1;
    if (s0 == s1) {
        OffPt(te, s0, &h0, &v0);
        InvertClipped(te, v0, h0 - 1, v0 + lh, h0);
        return;
    }
    OffPt(te, s0, &h0, &v0);
    OffPt(te, s1, &h1, &v1);
    if (s1 >= Len(te)) h1 = SW(te + TE_DEST + 6);  /* to the end of the text: on to the right edge, as on the Mac */
    if (v0 == v1) { InvertClipped(te, v0, h0, v0 + lh, h1); return; }
    InvertClipped(te, v0, h0, v0 + lh, SW(te + TE_DEST + 6));                   /* first line to the right edge */
    if (v1 > v0 + lh) InvertClipped(te, v0 + lh, SW(te + TE_DEST + 2), v1, SW(te + TE_DEST + 6));
    InvertClipped(te, v1, SW(te + TE_DEST + 2), v1 + lh, h1);                   /* last line from the left edge */
}
/* hide / show what Hilite draws: the caret only while it is "on", a selection while active */
static int Shown(ULONG te) { return SW(te + TE_CARETST) != 0; }
static void HideSel(ULONG te) { if (Shown(te)) { Hilite(te); WW(te + TE_CARETST, 0); } }
static void ShowSel(ULONG te)
{
    if (!SW(te + TE_ACTIVE) || Shown(te)) return;
    Hilite(te); WW(te + TE_CARETST, 0xFF);
    WL(te + TE_CARETTIME, RL(LM_Ticks));
}

/* draw the lines that cross t..b (inside Enter); erase: the area first (not for TEUpdate, which on the
 * Mac draws over what is there: Photoshop 4 draws a selected layer's name in white on a black bar) */
static void DrawText2(ULONG te, int t, int l, int b, int r, int erase)
{
    int i, lh = SW(te + TE_LINEH), asc = SW(te + TE_ASCENT);
    UBYTE *s = Text(te);
    ViewClip(te, &t, &l, &b, &r);
    if (b <= t || r <= l) return;
    if (erase) QDEraseRect(t, l, b, r);
    for (i = 0; i < NLines(te); i++) {
        int top = LineTop(te, i);
        if (top + lh <= t || top >= b) continue;
        if (LEnd(te, i) > LStart(te, i))
            QDTextAt(top + asc, LineLeft(te, i), s + LStart(te, i), LEnd(te, i) - LStart(te, i));
    }
}
static void DrawText(ULONG te, int t, int l, int b, int r) { DrawText2(te, t, l, b, r, 1); }
static void Redraw(ULONG te)
{
    WW(te + TE_CARETST, 0);
    DrawText(te, SW(te + TE_VIEW), SW(te + TE_VIEW + 2), SW(te + TE_VIEW + 4), SW(te + TE_VIEW + 6));
    ShowSel(te);
}
static void SetSel(ULONG te, int a, int b)
{
    int n = Len(te);
    if (a < 0) a = 0;
    if (b < 0) b = 0;
    if (a > n) a = n;
    if (b > n) b = n;
    if (a > b) { int x = a; a = b; b = x; }
    WW(te + TE_SELSTART, a); WW(te + TE_SELEND, b);
    { int h, v; OffPt(te, a, &h, &v); WW(te + TE_SELPOINT, v); WW(te + TE_SELPOINT + 2, h); }
}

/* replace the selection by n bytes (n may be 0: delete), then lines and screen again (inside Enter) */
static void Replace(ULONG te, const UBYTE *ins, int n)
{
    ULONG th = RL(te + TE_HTEXT);
    int s0 = SW(te + TE_SELSTART), s1 = SW(te + TE_SELEND), len = Len(te), nl;
    UBYTE *p;
    if (!th) return;
    if (len - (s1 - s0) + n > 32767) n = 32767 - len + (s1 - s0);
    nl = len - (s1 - s0) + n;
    /* the text handle is exactly teLength long, as on the Mac: Photoshop 4's Type Tool takes the text's
     * length from GetHandleSize(hText) */
    if ((ULONG)nl > MMGetHandleSize(th) && MMSetHandleSize(th, nl)) return;     /* (an OSErr) */
    p = (UBYTE *)RL(th);
    memmove(p + s0 + n, p + s1, len - s1);
    if (n) memcpy(p + s0, ins, n);
    if ((ULONG)nl < MMGetHandleSize(th)) MMSetHandleSize(th, nl);
    WW(te + TE_LENGTH, nl);
    HideSel(te);
    CalLines(te);
    SetSel(te, s0 + n, s0 + n);
    Redraw(te);
}

/* ---- the traps ---- */

static ULONG T_TEInit(Regs *r, ULONG sp)
{
    if (!RL(LM_TEScrpHandle)) WL(LM_TEScrpHandle, MMNewHandle(0, 0));
    WW(LM_TEScrpLength, 0);
    return sp;
}
/* TENew(destRect, viewRect): TEHandle */
static ULONG T_TENew(Regs *r, ULONG sp)
{
    ULONG h = MMNewHandle(TERECSIZE, 1), te, port = QDThePort();
    WORD fi[4];
    if (!h || !(te = RL(h))) { WL(sp + 8, 0); return sp + 8; }
    memcpy((void *)te + TE_DEST, (void *)RL(sp + 4), 8);
    memcpy((void *)te + TE_VIEW, (void *)RL(sp), 8);
    WL(te + TE_HTEXT, MMNewHandle(64, 0));
    MMSetHandleSize(RL(te + TE_HTEXT), 0);
    WL(te + TE_INPORT, port);
    if (port) { WW(te + TE_FONT, SW(port + 68)); WB(te + TE_FACE, RB(port + 70)); WW(te + TE_SIZE, SW(port + 74)); }
    WW(te + TE_MODE, 1);
    TextFontInfo((ULONG)fi);
    WW(te + TE_LINEH, fi[0] + fi[1] + fi[3]);
    WW(te + TE_ASCENT, fi[0]);
    WW(te + TE_NLINES, 1);
    { static int n; if (n++ < 8) Log("TENew (%d,%d)-(%d,%d) font %d size %d -> $%08lX\n", SW(te + 2), SW(te), SW(te + 6), SW(te + 4), SW(te + TE_FONT), SW(te + TE_SIZE), h); }
    WL(sp + 8, h);
    return sp + 8;
}
static ULONG T_TEDispose(Regs *r, ULONG sp)
{
    ULONG h = RL(sp), te = Rec(h);
    if (te) { if (RL(te + TE_HTEXT)) MMDisposeHandle(RL(te + TE_HTEXT)); MMDisposeHandle(h); }
    return sp + 4;
}
/* TESetText(text, length, h): copies the text; nothing is drawn */
static ULONG T_TESetText(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp)), th;
    LONG n = RL(sp + 4);
    Saved s;
    if (!te) return sp + 12;
    if (n < 0) n = 0;
    if (n > 32767) n = 32767;
    th = RL(te + TE_HTEXT);
    if (!th) { th = MMNewHandle(n, 0); WL(te + TE_HTEXT, th); }
    else MMSetHandleSize(th, n);
    if (th && RL(th) && n) memcpy((void *)RL(th), (void *)RL(sp + 8), n);
    WW(te + TE_LENGTH, n);
    Enter(te, &s);
    WW(te + TE_CARETST, 0);
    CalLines(te);
    SetSel(te, n, n);
    Leave(&s);
    return sp + 12;
}
static ULONG T_TEGetText(Regs *r, ULONG sp) { ULONG te = Rec(RL(sp)); WL(sp + 4, te ? RL(te + TE_HTEXT) : 0); return sp + 4; }
static ULONG T_TECalText(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    Saved s;
    if (te) { Enter(te, &s); CalLines(te); Leave(&s); }
    return sp + 4;
}
/* TESetSelect(selStart, selEnd, h) */
static ULONG T_TESetSelect(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    Saved s;
    if (!te) return sp + 12;
    Enter(te, &s);
    HideSel(te);
    SetSel(te, RL(sp + 8), RL(sp + 4));
    ShowSel(te);
    Leave(&s);
    return sp + 12;
}
/* TEUpdate(rUpdate, h) */
static ULONG T_TEUpdate(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp)), u = RL(sp + 4);
    Saved s;
    if (!te) return sp + 8;
    Enter(te, &s);
    WW(te + TE_CARETST, 0);
    if (u) DrawText2(te, SW(u), SW(u + 2), SW(u + 4), SW(u + 6), 0);
    else DrawText2(te, SW(te + TE_VIEW), SW(te + TE_VIEW + 2), SW(te + TE_VIEW + 4), SW(te + TE_VIEW + 6), 0);
    ShowSel(te);
    Leave(&s);
    return sp + 8;
}
static ULONG T_TEActivate(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    Saved s;
    if (!te || SW(te + TE_ACTIVE)) return sp + 4;
    Enter(te, &s);
    WW(te + TE_ACTIVE, 1);
    ShowSel(te);
    Leave(&s);
    return sp + 4;
}
static ULONG T_TEDeactivate(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    Saved s;
    if (!te) return sp + 4;
    Enter(te, &s);
    HideSel(te);
    WW(te + TE_ACTIVE, 0);
    Leave(&s);
    return sp + 4;
}
/* TEIdle(h): blink the caret (every GetCaretTime, 32 ticks) */
static ULONG T_TEIdle(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    Saved s;
    if (!te || !SW(te + TE_ACTIVE) || SW(te + TE_SELSTART) != SW(te + TE_SELEND)) return sp + 4;
    if ((LONG)(RL(LM_Ticks) - RL(te + TE_CARETTIME)) < 32) return sp + 4;
    Enter(te, &s);
    Hilite(te);
    WW(te + TE_CARETST, Shown(te) ? 0 : 0xFF);
    WL(te + TE_CARETTIME, RL(LM_Ticks));
    Leave(&s);
    return sp + 4;
}
/* TEClick(pt, extend, h): place the caret, Shift extends; dragging selects; a double click a word */
static ULONG T_TEClick(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    int extend = RB(sp + 4), v = SW(sp + 6), h = SW(sp + 8), off, anchor;
    Saved s;
    if (!te) return sp + 10;
    Enter(te, &s);
    off = PtOff(te, h, v);
    HideSel(te);
    if (!extend && (LONG)(RL(LM_Ticks) - RL(te + TE_CLICKTIME)) < 30 && SW(te + TE_CLICKLOC) == off) {   /* double click: the word */
        UBYTE *t = Text(te);
        int a = off, b = off;
        while (a > 0 && t[a - 1] > ' ') a--;
        while (b < Len(te) && t[b] > ' ') b++;
        SetSel(te, a, b);
        ShowSel(te);
        Leave(&s);
        return sp + 10;
    }
    WL(te + TE_CLICKTIME, RL(LM_Ticks));
    WW(te + TE_CLICKLOC, off);
    anchor = extend ? (off < SW(te + TE_SELSTART) ? SW(te + TE_SELEND) : SW(te + TE_SELSTART)) : off;
    SetSel(te, anchor, off);
    ShowSel(te);
    {   /* drag while the button is down */
        int last = off, guard = 0;
        while (InputButton() && guard++ < 60 * 60) {
            ULONG pt[1];
            int o;
            WL((ULONG)pt, RL(LM_Mouse));
            QDGlobalToLocal((ULONG)pt);
            o = PtOff(te, SW((ULONG)pt + 2), SW((ULONG)pt));
            if (o != last) { HideSel(te); SetSel(te, anchor, o); ShowSel(te); last = o; }
            DisplayRefresh(0);
            Delay(1);
        }
    }
    Leave(&s);
    return sp + 10;
}
/* TEKey(key, h) */
static ULONG T_TEKey(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    UBYTE c = RB(sp + 5);
    int s0, s1;
    Saved s;
    if (!te) return sp + 6;
    Enter(te, &s);
    s0 = SW(te + TE_SELSTART); s1 = SW(te + TE_SELEND);
    switch (c) {
    case 8:                                             /* backspace */
        if (s0 == s1 && s0 > 0) { HideSel(te); SetSel(te, s0 - 1, s0); }
        if (SW(te + TE_SELSTART) != SW(te + TE_SELEND)) Replace(te, 0, 0);
        break;
    case 28: case 29: {                                 /* left, right */
        int o = s0 == s1 ? (c == 28 ? s0 - 1 : s0 + 1) : (c == 28 ? s0 : s1);
        HideSel(te); SetSel(te, o, o); ShowSel(te);
        break;
    }
    case 30: case 31: {                                 /* up, down */
        int h, v, o;
        OffPt(te, s0, &h, &v);
        v += c == 30 ? -SW(te + TE_LINEH) : SW(te + TE_LINEH);
        o = v < SW(te + TE_DEST) ? 0 : PtOff(te, h, v);
        if (c == 31 && LineOf(te, s0) >= NLines(te) - 1) o = Len(te);
        HideSel(te); SetSel(te, o, o); ShowSel(te);
        break;
    }
    default:
        if (c >= 32 || c == 13 || c == 9) Replace(te, &c, 1);
    }
    Leave(&s);
    return sp + 6;
}
/* TEInsert(text, length, h): before the selection, which stays */
static ULONG T_TEInsert(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    LONG n = RL(sp + 4);
    int a, b;
    Saved s;
    if (!te || n <= 0) return sp + 12;
    Enter(te, &s);
    a = SW(te + TE_SELSTART); b = SW(te + TE_SELEND);
    HideSel(te);
    SetSel(te, a, a);
    Replace(te, (UBYTE *)RL(sp + 8), n);
    HideSel(te);
    SetSel(te, a + n, b + n);
    ShowSel(te);
    Leave(&s);
    return sp + 12;
}
static ULONG T_TEDelete(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    Saved s;
    if (!te || SW(te + TE_SELSTART) == SW(te + TE_SELEND)) return sp + 4;
    Enter(te, &s); Replace(te, 0, 0); Leave(&s);
    return sp + 4;
}
static void ToScrap(ULONG te)
{
    int a = SW(te + TE_SELSTART), n = SW(te + TE_SELEND) - a;
    ULONG h = RL(LM_TEScrpHandle);
    if (!h) { h = MMNewHandle(0, 0); WL(LM_TEScrpHandle, h); }
    if (!h || MMSetHandleSize(h, n)) return;
    if (n) memcpy((void *)RL(h), Text(te) + a, n);
    WW(LM_TEScrpLength, n);
}
static ULONG T_TECopy(Regs *r, ULONG sp) { ULONG te = Rec(RL(sp)); if (te) ToScrap(te); return sp + 4; }
static ULONG T_TECut(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    Saved s;
    if (!te) return sp + 4;
    ToScrap(te);
    if (SW(te + TE_SELSTART) != SW(te + TE_SELEND)) { Enter(te, &s); Replace(te, 0, 0); Leave(&s); }
    return sp + 4;
}
static ULONG T_TEPaste(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp)), h = RL(LM_TEScrpHandle);
    int n = SW(LM_TEScrpLength);
    Saved s;
    if (!te || !h || !RL(h) || n <= 0) return sp + 4;
    Enter(te, &s); Replace(te, (UBYTE *)RL(h), n); Leave(&s);
    return sp + 4;
}
/* TEScroll(dh, dv, h): move the text by dh, dv */
static ULONG T_TEScroll(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    int dv = SW(sp + 4), dh = SW(sp + 6);
    Saved s;
    if (!te || (!dh && !dv)) return sp + 8;
    Enter(te, &s);
    HideSel(te);
    WW(te + TE_DEST, SW(te + TE_DEST) + dv); WW(te + TE_DEST + 4, SW(te + TE_DEST + 4) + dv);
    WW(te + TE_DEST + 2, SW(te + TE_DEST + 2) + dh); WW(te + TE_DEST + 6, SW(te + TE_DEST + 6) + dh);
    Redraw(te);
    Leave(&s);
    return sp + 8;
}
/* TESetAlignment(just, h) */
static ULONG T_TESetJust(Regs *r, ULONG sp) { ULONG te = Rec(RL(sp)); if (te) WW(te + TE_JUST, SW(sp + 4)); return sp + 6; }
/* TEGetOffset(pt, h): INTEGER */
static ULONG T_TEGetOffset(Regs *r, ULONG sp)
{
    ULONG te = Rec(RL(sp));
    Saved s;
    int o = 0;
    if (te) { Enter(te, &s); o = PtOff(te, SW(sp + 6), SW(sp + 4)); Leave(&s); }
    WW(sp + 8, o);
    return sp + 8;
}
static ULONG T_TENoOp4(Regs *r, ULONG sp) { return sp + 4; }    /* TESelView */
static ULONG T_TENoOp6(Regs *r, ULONG sp) { return sp + 6; }    /* TEAutoView(fAuto, h) */
static ULONG T_TENoOp8(Regs *r, ULONG sp) { return sp + 8; }    /* TEPinScroll(dh, dv, h) */

/* TEDispatch (A83D): the styled-text calls, selector on top. Our records are plain (one font), so the
 * style calls answer for that one style. SimCity 2000 asks TEGetHeight for its help/query text box. */
static ULONG T_TEDispatch(Regs *r, ULONG sp)
{
    static const UBYTE args[15] = { 4, 12, 16, 18, 4, 8, 4, 16, 6, 12, 12, 18, 10, 12, 8 };
    static const UBYTE res[15] = { 0, 0, 0, 0, 4, 0, 4, 0, 4, 4, 2, 0, 0, 4, 2 };
    UWORD sel = RW(sp);
    ULONG a = sp + 2, te;
    Saved s;
    if (sel > 14) { Log("TEDispatch selector %u: not known\n", sel); return sp + 2; }
    switch (sel) {
    case 9: {                                           /* TEGetHeight(endLine, startLine, hTE): LONG */
        LONG st = RL(a + 4), en = RL(a + 8), h = 0;
        if ((te = Rec(RL(a)))) {
            int n = NLines(te), lh = SW(te + TE_LINEH);
            if (en < st) { LONG t = st; st = en; en = t; }
            if (st < 1) st = 1;
            if (en > n) en = n;
            if (en >= st) h = (en - st + 1) * (lh > 0 ? lh : 12);
        }
        WL(a + 12, h);
        break;
    }
    case 8: {                                           /* TEGetPoint(offset, hTE): Point (bottom-left of the character) */
        int h = 0, v = 0;
        if ((te = Rec(RL(a)))) { Enter(te, &s); OffPt(te, SW(a + 4), &h, &v); Leave(&s); v += SW(te + TE_LINEH); }
        WL(a + 6, ((ULONG)(UWORD)v << 16) | (UWORD)h);
        break;
    }
    case 7: {                                           /* TEStyleInsert(text, length, hST, hTE): the text, without its styles (StarCraft's installer) */
        ULONG b[3];
        b[0] = RL(a); b[1] = RL(a + 8); b[2] = RL(a + 12);
        T_TEInsert(r, (ULONG)b);
        break;
    }
    case 13: WL(a + 12, 1); break;                      /* TENumStyles: one */
    case 3:                                             /* TEGetStyle(offset, VAR style, VAR lineHeight, VAR fontAscent, hTE) */
        if ((te = Rec(RL(a)))) {
            ULONG st = RL(a + 12);
            if (st) { WW(st, SW(te + TE_FONT)); WB(st + 2, RB(te + TE_FACE)); WB(st + 3, 0); WW(st + 4, SW(te + TE_SIZE)); WW(st + 6, 0); WW(st + 8, 0); WW(st + 10, 0); }
            if (RL(a + 8)) WW(RL(a + 8), SW(te + TE_LINEH));
            if (RL(a + 4)) WW(RL(a + 4), SW(te + TE_ASCENT));
        }
        break;
    default:
        { static UWORD said; if (!(said & (1 << sel))) { said |= 1 << sel; Log("TEDispatch selector %u: no-op\n", sel); } }
        if (res[sel] == 4) WL(a + args[sel], 0); else if (res[sel] == 2) WW(a + args[sel], 0);
        break;
    }
    return sp + 2 + args[sel];
}

void TEInstallTraps(void)
{
    SetTB(0xA9CC, T_TEInit);
    SetTB(0xA9D2, T_TENew);
    SetTB(0xA83E, T_TENew);     /* TEStyleNew: the same arguments (SimAnt) */
    SetTB(0xA9CD, T_TEDispose);
    SetTB(0xA9CF, T_TESetText);
    SetTB(0xA9CB, T_TEGetText);
    SetTB(0xA9D0, T_TECalText);
    SetTB(0xA9D1, T_TESetSelect);
    SetTB(0xA9D3, T_TEUpdate);
    SetTB(0xA9D4, T_TEClick);
    SetTB(0xA9D5, T_TECopy);
    SetTB(0xA9D6, T_TECut);
    SetTB(0xA9D7, T_TEDelete);
    SetTB(0xA9D8, T_TEActivate);
    SetTB(0xA9D9, T_TEDeactivate);
    SetTB(0xA9DA, T_TEIdle);
    SetTB(0xA9DB, T_TEPaste);
    SetTB(0xA9DC, T_TEKey);
    SetTB(0xA9DD, T_TEScroll);
    SetTB(0xA9DE, T_TEInsert);
    SetTB(0xA9DF, T_TESetJust);
    SetTB(0xA83C, T_TEGetOffset);
    SetTB(0xA83D, T_TEDispatch);
    SetTB(0xA811, T_TENoOp4);
    SetTB(0xA813, T_TENoOp6);
    SetTB(0xA812, T_TENoOp8);
}
