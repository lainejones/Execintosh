/* ctb.c - Execintosh: the Communications Toolbox Connection Manager, enough for two-player games.
 * There is one connection tool, "TCP/IP Tool", and every tool name maps to it (Warcraft asks for
 * "AppleTalk ADSP Tool" or lets the user pick one): a byte stream over a TCP socket from
 * bsdsocket.library. CMOpen (the game's "Connect") connects to PEER=host[:port], CMListen ("Wait")
 * listens on NETPORT (default 6112). Sockets are non-blocking; incoming data is read into a ring buffer
 * by NetPoll (Time Manager poll, CMIdle, CMStatus, CMRead); completion routines (Mac code) run from
 * the poll, never inside the call that started the operation.
 * Parameters: the dispatcher gets A0 = selector word followed by the Pascal arguments (last argument
 * at the lowest address); a Boolean is a word with the value in its high byte. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/filio.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <proto/bsdsocket.h>
#include "mac.h"

extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);

struct Library *SocketBase;
static char PeerHost[128];
static int PeerPort = 6112, ListenPort = 6112;
static int NetTried, NetLog;
static struct in_addr PeerAddr;

/* ConnRecord offsets */
#define CR_PROCID 0
#define CR_FLAGS 2
#define CR_ERR 6
#define CR_CONFIG 20
#define CR_EOM 28
#define CR_PRIV 40
#define CR_BUFSIZES 76
#define CR_ASYNCCOUNT 112
#define CR_SIZE 144

/* CMErr */
#define cmNoErr 0
#define cmRejected 1
#define cmFailed 2
#define cmTimeOut 3
#define cmNotOpen 4
#define cmNotClosed 5
#define cmNoRequestPending 6
#define cmNotSupported 7
#define cmNoTools 8
#define cmUserCancel 9
/* status flags */
#define stOpening 1
#define stOpen 2
#define stClosing 4
#define stDataAvail 8
#define stDRPend 0x40
#define stDWPend 0x80
#define stListenPend 0x2000
#define stIncoming 0x4000

#define MAXCONN 4
#define RING 65536
enum { S_IDLE, S_LISTEN, S_INCOMING, S_CONNECTING, S_OPEN, S_CLOSED };
typedef struct {
    ULONG h;                        /* the ConnHandle, 0 = free */
    int state;
    LONG ls, s;                     /* listen socket, data socket (-1 = none) */
    UBYTE *in; ULONG ih, it;        /* incoming ring */
    UBYTE *out; ULONG on;           /* bytes not yet sent */
    ULONG openCompl;                /* completion of a pending async CMOpen/CMListen */
    ULONG openDeadline;
    int cpend;                      /* non-blocking connect under way */
    struct { ULONG buf, cnt, flags, compl, deadline, want, got; int on; } rd;
    ULONG pendCompl[8]; int npend;  /* completions to call from the poll */
} Conn;
static Conn C[MAXCONN];

static Conn *ConnOf(ULONG h)
{
    int i;
    if (!h) return 0;
    for (i = 0; i < MAXCONN; i++) if (C[i].h == h) return &C[i];
    return 0;
}
static ULONG Avail(Conn *c) { return (c->it - c->ih) & (RING - 1); }

static int NetOpen(void)
{
    if (SocketBase) return 1;
    if (NetTried) return 0;
    NetTried = 1;
    SocketBase = OpenLibrary("bsdsocket.library", 3);
    if (!SocketBase) { Log("net: no bsdsocket.library (no TCP/IP stack running): two-player is off\n"); return 0; }
    Log("net: bsdsocket.library %ld.%ld\n", (LONG)SocketBase->lib_Version, (LONG)SocketBase->lib_Revision);
    return 1;
}
static void NonBlock(LONG s)
{
    LONG one = 1;
    IoctlSocket(s, FIONBIO, (char *)&one);
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
}
/* readable (or writable) right now? Asked before every accept/recv/send, so nothing blocks even on a
 * stack that ignores FIONBIO (WinUAE's emulated bsdsocket does, for accepted sockets) */
static int Ready(LONG s, int write)
{
    fd_set fs;
    struct timeval tv;
    FD_ZERO(&fs); FD_SET(s, &fs);
    tv.tv_sec = 0; tv.tv_usec = 0;
    return WaitSelect(s + 1, write ? 0 : &fs, write ? &fs : 0, 0, &tv, 0) > 0;
}
static void CloseConnSockets(Conn *c)
{
    if (c->s >= 0) CloseSocket(c->s);
    if (c->ls >= 0) CloseSocket(c->ls);
    c->s = c->ls = -1;
}
static void SetErr(Conn *c, int e) { WW(RL(c->h) + CR_ERR, e); }
static void Defer(Conn *c, ULONG compl)
{
    if (compl && c->npend < 8) c->pendCompl[c->npend++] = compl;
}

/* fill a pending read from the ring; returns 1 when it is complete */
static int ServeRead(Conn *c)
{
    ULONG n = Avail(c), k;
    if (!c->rd.on) return 0;
    k = c->rd.want - c->rd.got;
    if (n < k) k = n;
    while (k--) {
        WB(c->rd.buf + c->rd.got++, c->in[c->ih]);
        c->ih = (c->ih + 1) & (RING - 1);
    }
    if (c->rd.got >= c->rd.want || c->state != S_OPEN) {
        if (c->rd.cnt) WL(c->rd.cnt, c->rd.got);
        if (c->rd.flags) WW(c->rd.flags, 0);
        WL(RL(c->h) + CR_ASYNCCOUNT, c->rd.got);
        SetErr(c, c->rd.got >= c->rd.want ? cmNoErr : cmNotOpen);
        c->rd.on = 0;
        Defer(c, c->rd.compl);
        return 1;
    }
    return 0;
}

static void PollConn(Conn *c)
{
    LONG r;
    if (c->state == S_LISTEN && c->ls >= 0) {
        struct sockaddr_in a; LONG al = sizeof a;
        LONG s = Ready(c->ls, 0) ? accept(c->ls, (struct sockaddr *)&a, &al) : -1;
        if (s >= 0) {
            NonBlock(s);
            c->s = s;
            c->state = S_INCOMING;
            Log("net: incoming connection from %ld.%ld.%ld.%ld\n", (a.sin_addr.s_addr >> 24) & 255, (a.sin_addr.s_addr >> 16) & 255, (a.sin_addr.s_addr >> 8) & 255, a.sin_addr.s_addr & 255);
            SetErr(c, cmNoErr);
            Defer(c, c->openCompl); c->openCompl = 0;
        } else if (c->openDeadline && RL(LM_Ticks) > c->openDeadline) {
            c->state = S_IDLE; SetErr(c, cmTimeOut); Defer(c, c->openCompl); c->openCompl = 0;
        }
    }
    if (c->state == S_CONNECTING) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_port = PeerPort;
        a.sin_addr = PeerAddr;
        if (c->cpend) {                             /* connect under way: done when writable */
            LONG err = 0, el = sizeof err;
            if (!Ready(c->s, 1)) r = -2;
            else { getsockopt(c->s, SOL_SOCKET, SO_ERROR, &err, &el); r = err ? -1 : 0; }
        } else r = connect(c->s, (struct sockaddr *)&a, sizeof a);
        if (r == -2) ;
        else if (r == 0 || (!c->cpend && Errno() == 56) /* EISCONN */) {
            c->state = S_OPEN;
            Log("net: connected to %s:%ld\n", PeerHost, (LONG)PeerPort);
            { extern void ScriptRebase(void); ScriptRebase(); }
            SetErr(c, cmNoErr); Defer(c, c->openCompl); c->openCompl = 0;
        } else if (!c->cpend && (Errno() == 36 || Errno() == 37 || Errno() == 35)) {   /* EINPROGRESS EALREADY EWOULDBLOCK */
            c->cpend = 1;
        } else {
            /* refused (the other side is not waiting yet): try again until the deadline */
            CloseSocket(c->s);
            c->s = socket(AF_INET, SOCK_STREAM, 0);
            if (c->s >= 0) NonBlock(c->s);
            c->cpend = 0;
        }
        if (c->state == S_CONNECTING && c->openDeadline && RL(LM_Ticks) > c->openDeadline) {
            Log("net: no answer from %s:%ld\n", PeerHost, (LONG)PeerPort);
            c->state = S_IDLE; SetErr(c, cmTimeOut); Defer(c, c->openCompl); c->openCompl = 0;
        }
    }
    if (c->state == S_OPEN) {
        while (Ready(c->s, 0)) {
            ULONG room = RING - 1 - Avail(c), chunk;
            LONG n = 0;
            if (!room) break;
            IoctlSocket(c->s, FIONREAD, (char *)&n);
            if (n <= 0) { Log("net: connection closed by the other side\n"); c->state = S_CLOSED; break; }
            chunk = RING - c->it; if (chunk > room) chunk = room;
            if (chunk > n) chunk = n;
            r = recv(c->s, c->in + c->it, chunk, 0);
            if (r > 0) { c->it = (c->it + r) & (RING - 1); continue; }
            Log("net: connection lost (error %ld)\n", Errno()); c->state = S_CLOSED;
            break;
        }
        if (c->on && c->state == S_OPEN && Ready(c->s, 1)) {
            r = send(c->s, c->out, c->on, 0);
            if (r > 0) { memmove(c->out, c->out + r, c->on - r); c->on -= r; }
        }
    }
    if (c->rd.on) {
        if (!ServeRead(c) && c->rd.deadline && RL(LM_Ticks) > c->rd.deadline) {
            if (c->rd.cnt) WL(c->rd.cnt, c->rd.got);
            WL(RL(c->h) + CR_ASYNCCOUNT, c->rd.got);
            SetErr(c, cmTimeOut); c->rd.on = 0; Defer(c, c->rd.compl);
        }
    }
}

static int InPoll;
/* calls: 1 from the Time Manager poll (completion routines may run), 0 from inside a CTB trap */
static void NetPollX(int calls)
{
    int i, k;
    if (InPoll) return;
    InPoll = 1;
    for (i = 0; i < MAXCONN; i++) {
        Conn *c = &C[i];
        if (!c->h) continue;
        PollConn(c);
        while (calls && c->npend) {                      /* completion routines: pascal void (ConnHandle) */
            ULONG fn = c->pendCompl[0], arg = c->h;
            for (k = 1; k < c->npend; k++) c->pendCompl[k - 1] = c->pendCompl[k];
            c->npend--;
            { static int nl; if (nl++ < 40) Log("net: completion $%08lX (err %d, state %d)\n", fn, SW(RL(c->h) + CR_ERR), c->state); }
            Call68kStack(fn, (ULONG)&arg, 4);
            if (!c->h) break;
        }
    }
    InPoll = 0;
}
void NetPoll(void) { NetPollX(1); }

static ULONG Deadline(LONG timeout) { return timeout > 0 ? RL(LM_Ticks) + timeout : 0; }
#define BOOLARG(a) (RB(a) != 0)
#define SL(a) ((LONG)RL(a))

static int DoOpen(Conn *c, int listen, int async, ULONG compl, LONG timeout)
{
    if (!NetOpen()) return cmNoTools;
    CloseConnSockets(c);
    c->ih = c->it = c->on = 0;
    c->openCompl = async ? compl : 0;
    c->openDeadline = Deadline(timeout);
    if (listen) {
        struct sockaddr_in a; LONG one = 1;
        c->ls = socket(AF_INET, SOCK_STREAM, 0);
        if (c->ls < 0) return cmFailed;
        setsockopt(c->ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_port = ListenPort; a.sin_addr.s_addr = INADDR_ANY;
        if (bind(c->ls, (struct sockaddr *)&a, sizeof a) < 0 || listen(c->ls, 1) < 0) {
            Log("net: cannot listen on port %ld (error %ld)\n", (LONG)ListenPort, Errno());
            CloseConnSockets(c); return cmFailed;
        }
        NonBlock(c->ls);
        c->state = S_LISTEN;
        Log("net: waiting for the other player on port %ld\n", (LONG)ListenPort);
    } else {
        struct hostent *he;
        {   /* the tool's settings: ask for the other player's address (remembered in Execintosh/Peer) */
            extern int AskAddress(char *host, int hostsz, LONG *port);
            char host[128], v[160];
            LONG port = PeerPort;
            strcpy(host, PeerHost);
            if (!AskAddress(host, sizeof host, &port)) { Log("net: connect cancelled\n"); return cmUserCancel; }
            strcpy(PeerHost, host); PeerPort = port;
            sprintf(v, "%s:%ld", PeerHost, (LONG)PeerPort);
            SetVar("Execintosh/Peer", v, -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
        }
        if (!PeerHost[0]) { Log("net: no address to connect to\n"); return cmFailed; }
        if (!(he = gethostbyname((STRPTR)PeerHost))) { Log("net: unknown host %s\n", PeerHost); return cmFailed; }
        memcpy(&PeerAddr, he->h_addr, 4);
        c->s = socket(AF_INET, SOCK_STREAM, 0);
        if (c->s < 0) return cmFailed;
        NonBlock(c->s);
        c->cpend = 0;
        c->state = S_CONNECTING;
        Log("net: connecting to %s:%ld\n", PeerHost, (LONG)PeerPort);
    }
    if (async) { SetErr(c, cmNoErr); return cmNoErr; }
    {   /* synchronous: wait here, with a note on the screen; Esc or a click cancels */
        extern ULONG NoteShow(const char *); extern void NoteGone(ULONG);
        extern void InputPoll(void); extern int InputButton(void); extern void DisplayRefresh(int);
        char msg[200];
        ULONG note;
        int armed = 0, cancel = 0;
        if (listen) sprintf(msg, "Waiting for the other player on port %ld ...   (Esc or click: cancel)", (LONG)ListenPort);
        else sprintf(msg, "Connecting to %s, port %ld ...   (Esc or click: cancel)", PeerHost, (LONG)PeerPort);
        note = NoteShow(msg);
        while (c->state == S_LISTEN || c->state == S_CONNECTING) {
            PollConn(c);
            if (c->state != S_LISTEN && c->state != S_CONNECTING) break;
            Delay(1);
            DisplayRefresh(0);
            InputPoll();
            if (!InputButton()) armed = 1;              /* the click on Connect itself does not cancel */
            else if (armed) cancel = 1;
            if (RB(LM_KeyMap + 6) & (1 << 5)) cancel = 1;   /* Esc (Mac key code $35) */
            if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) cancel = 1;
            if (cancel) { Log("net: cancelled\n"); CloseConnSockets(c); c->state = S_IDLE; break; }
        }
        NoteGone(note);
        c->npend = 0;
        if (cancel) return cmUserCancel;
    }
    return c->state == S_IDLE ? cmTimeOut : cmNoErr;
}

static ULONG ToolNamePtr(void)
{
    static ULONG p;
    if (!p && (p = MMNewPtr(16, 1))) { static const char n[] = "\013TCP/IP Tool"; memcpy((void *)p, n, 12); }
    return p;
}

static void T_CTB(Regs *r, UWORD t)
{
    ULONG pb = r->a[0], a = pb + 2;
    UWORD sel = RW(pb);
    LONG res = 0;
    Conn *c = 0;
    if (NetLog++ < 300 && (sel & 0xFF) != 0x0A && (sel & 0xFF) != 0x10)
        Log("CTB $%04X args %08lX %08lX %08lX %08lX\n", sel, RL(a), RL(a + 4), RL(a + 8), RL(a + 12));
    if ((sel >> 8) == 4 || (sel >> 8) == 5) {          /* CTB utilities, Comm Resource Manager */
        switch (sel) {
        case 0x0401: case 0x0501: res = 0; break;     /* InitCTBUtilities, InitCRM */
        case 0x0402: { extern void DlgAppendDITL(ULONG d, ULONG ditl, int method); DlgAppendDITL(RL(a + 6), RL(a + 2), SW(a)); break; }   /* AppendDITL(dialog, ditl, method) */
        case 0x0403: { extern int DlgCountDITL(ULONG d); res = DlgCountDITL(RL(a)); break; }                                              /* CountDITL(dialog) */
        case 0x0404: { extern void DlgShortenDITL(ULONG d, int n); DlgShortenDITL(RL(a + 2), SW(a)); break; }                            /* ShortenDITL(dialog, n) */
        case 0x0511: {                                  /* CRMGetIndToolName(bundleType, index, VAR name) */
            ULONG name = RL(a); WORD idx = SW(a + 4);
            if (idx == 1) { memcpy((void *)name, (void *)ToolNamePtr(), 12); res = 0; }
            else { WB(name, 0); res = -192; }
            break; }
        default: Log("CTB $%04X: not implemented\n", sel); res = -1;
        }
        r->d[0] = res;
        return;
    }
    if ((sel >> 8) == 2 || (sel >> 8) == 3) {
        /* Terminal Manager (2) and File Transfer Manager (3): no tools of those kinds here. Before this
         * they went through the Connection Manager's switch by the low byte; ClarisWorks 2.1's
         * communications window got -1 as its file transfer record and divided by zero */
        switch (sel) {
        case 0x031F: res = -1; break;                   /* (its tool by name): none */
        case 0x0302: res = 0; break;                    /* (its New): no record */
        default: res = 0;
        }
        r->d[0] = res;
        return;
    }
    switch (sel & 0xFF) {
    case 0x01: res = 0; break;                          /* InitCM */
    case 0x06:                                          /* CMGetToolName(procID, VAR name) */
        memcpy((void *)RL(a), (void *)ToolNamePtr(), 12); break;
    case 0x07: res = 1; Log("CMGetProcID \"%.*s\" -> 1 (TCP/IP Tool)\n", RB(RL(a)), (char *)RL(a) + 1); break;
    case 0x08: {                                        /* CMNew(procID, flags, sizes, refCon, userData) */
        int i;
        ULONG h, sizes = RL(a + 8);
        for (i = 0; i < MAXCONN && C[i].h; i++) ;
        if (i == MAXCONN || !(h = MMNewHandle(CR_SIZE, 1))) { res = 0; break; }
        c = &C[i];
        memset(c, 0, sizeof *c);
        c->s = c->ls = -1;
        c->in = AllocVec(RING, MEMF_PUBLIC); c->out = AllocVec(RING, MEMF_PUBLIC);
        if (!c->in || !c->out) { if (c->in) FreeVec(c->in); if (c->out) FreeVec(c->out); MMDisposeHandle(h); res = 0; break; }
        c->h = h;
        WW(RL(h) + CR_PROCID, SW(a + 16));
        WL(RL(h) + CR_FLAGS, RL(a + 12));
        WL(RL(h) + 8, RL(a + 4)); WL(RL(h) + 12, RL(a));
        WL(RL(h) + CR_CONFIG, MMNewPtr(64, 1));
        for (i = 0; i < 8; i++) WL(RL(h) + CR_BUFSIZES + i * 4, sizes && RL(sizes + i * 4) ? RL(sizes + i * 4) : 4096);
        res = h;
        Log("CMNew -> $%08lX (flags $%08lX)\n", h, RL(a + 12));
        break; }
    case 0x09:                                          /* CMDispose */
        if ((c = ConnOf(RL(a)))) {
            CloseConnSockets(c);
            FreeVec(c->in); FreeVec(c->out);
            if (RL(RL(c->h) + CR_CONFIG)) MMDisposePtr(RL(RL(c->h) + CR_CONFIG));
            MMDisposeHandle(c->h);
            c->h = 0;
        }
        break;
    case 0x0A: NetPollX(0); break;                        /* CMIdle */
    case 0x0B: case 0x0C:                               /* CMOpen / CMListen(h, async, completor, timeout) */
        if (!(c = ConnOf(RL(a + 10)))) { res = cmNotOpen; break; }
        res = DoOpen(c, (sel & 0xFF) == 0x0C, BOOLARG(a + 8), RL(a + 4), SL(a));
        break;
    case 0x0D:                                          /* CMAccept(h, accept) */
        if (!(c = ConnOf(RL(a + 2)))) { res = cmNotOpen; break; }
        if (c->state != S_INCOMING) { res = cmNoRequestPending; break; }
        if (BOOLARG(a)) {
            c->state = S_OPEN;
            if (c->ls >= 0) { CloseSocket(c->ls); c->ls = -1; }
            { extern void ScriptRebase(void); ScriptRebase(); }
        }
        else { CloseConnSockets(c); c->state = S_IDLE; res = cmRejected; }
        break;
    case 0x0E: case 0x0F:                               /* CMClose(h, async, compl, timeout, now) / CMAbort(h) */
        if (!(c = ConnOf(RL((sel & 0xFF) == 0x0E ? a + 12 : a)))) { res = cmNotOpen; break; }
        if (c->on && c->s >= 0) send(c->s, c->out, c->on, 0);
        CloseConnSockets(c);
        c->state = S_IDLE; c->rd.on = 0;
        if ((sel & 0xFF) == 0x0E && BOOLARG(a + 10)) Defer(c, RL(a + 6));
        break;
    case 0x10: {                                        /* CMStatus(h, sizes, VAR flags) */
        ULONG f = 0, sz = RL(a + 4), i;
        if (!(c = ConnOf(RL(a + 8)))) { res = cmNotOpen; break; }
        NetPollX(0);
        switch (c->state) {
        case S_LISTEN: f = stListenPend; break;
        case S_INCOMING: f = stIncoming; break;
        case S_CONNECTING: f = stOpening; break;
        case S_OPEN: f = stOpen; break;
        }
        if (Avail(c)) f |= stDataAvail;
        if (c->rd.on) f |= stDRPend;
        if (c->on) f |= stDWPend;
        if (sz) { for (i = 0; i < 8; i++) WL(sz + i * 4, 0); WL(sz, Avail(c)); WL(sz + 4, c->on); }
        if (RL(a)) WL(RL(a), f);
        { static ULONG lastf = 0xFFFFFFFF; static int nl; if (f != lastf && nl++ < 60) { Log("CMStatus -> $%04lX\n", f); lastf = f; } }
        break; }
    case 0x11: {                                        /* CMRead(h, buf, VAR toRead, chan, async, compl, timeout, VAR flags) */
        if (!(c = ConnOf(RL(a + 24)))) { res = cmNotOpen; break; }
        if (c->state != S_OPEN && !Avail(c)) { if (RL(a + 16)) WL(RL(a + 16), 0); res = cmNotOpen; break; }
        c->rd.buf = RL(a + 20); c->rd.cnt = RL(a + 16); c->rd.flags = RL(a);
        c->rd.want = c->rd.cnt ? RL(c->rd.cnt) : 0; c->rd.got = 0;
        c->rd.compl = BOOLARG(a + 12) ? RL(a + 8) : 0;
        c->rd.deadline = SL(a + 4) == 0 ? RL(LM_Ticks) : Deadline(SL(a + 4));
        c->rd.on = 1;
        PollConn(c);
        if (BOOLARG(a + 12)) { if (c->rd.on) SetErr(c, cmNoErr); break; }
        while (c->rd.on) {                              /* synchronous */
            Delay(1);
            PollConn(c);
            if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) { c->rd.on = 0; break; }
        }
        c->npend = 0;
        res = SW(RL(c->h) + CR_ERR);
        break; }
    case 0x12: {                                        /* CMWrite(h, buf, VAR toWrite, chan, async, compl, timeout, flags) */
        ULONG n, buf = RL(a + 18), cnt = RL(a + 14);
        if (!(c = ConnOf(RL(a + 22)))) { res = cmNotOpen; break; }
        n = cnt ? RL(cnt) : 0;
        if (c->state != S_OPEN) { if (cnt) WL(cnt, 0); res = cmNotOpen; break; }
        if (c->on + n > RING) { NetPollX(0); }
        if (c->on + n > RING) { if (cnt) WL(cnt, 0); res = cmFailed; break; }
        memcpy(c->out + c->on, (void *)buf, n); c->on += n;
        PollConn(c);
        WL(RL(c->h) + CR_ASYNCCOUNT + 4, n);
        SetErr(c, cmNoErr);
        if (BOOLARG(a + 10)) Defer(c, RL(a + 6));
        break; }
    case 0x13: case 0x14: case 0x2A: break;             /* CMActivate, CMResume, CMEvent */
    case 0x15: res = 0; break;                          /* CMMenu: not ours */
    case 0x1C: if ((c = ConnOf(RL(a)))) res = RL(RL(c->h) + CR_CONFIG); break;   /* CMGetConfig */
    case 0x1D: res = 0; break;                          /* CMSetConfig */
    case 0x24: res = 1; Log("CMChoose: OK (TCP/IP Tool; PEER=%s port %ld)\n", PeerHost[0] ? PeerHost : "(none)", (LONG)PeerPort); break;  /* chooseOKMinor */
    case 0x29:                                          /* CMIOKill(h, which) */
        if ((c = ConnOf(RL(a + 2))) && (RW(a) & 1)) c->rd.on = 0;   /* cmDataIn */
        break;
    case 0x2C: {                                        /* CMGetConnEnvirons(h, VAR env) */
        ULONG e = RL(a);
        WW(e, 0); WL(e + 2, 57600); WW(e + 6, 8); WW(e + 8, 1); WB(e + 10, 0); WB(e + 11, 0); WW(e + 12, 0);
        break; }
    default:
        Log("CTB $%04X: not implemented\n", sel);
        res = cmNotSupported;
    }
    r->d[0] = res;
}

/* PEER=host[:port] and NETPORT=n from the command line */
void NetSetup(const char *peer, LONG port)
{
    static char last[160];
    if (port > 0) ListenPort = PeerPort = port;
    if (!peer && (GetVar("Execintosh/Peer", last, sizeof last, GVF_GLOBAL_ONLY) > 0 ||
                  GetVar("WarMac/Peer", last, sizeof last, GVF_GLOBAL_ONLY) > 0)) {   /* the address used last time (or under the old name) */
        LONG keep = ListenPort;
        peer = last;
        NetSetup(peer, 0);
        ListenPort = keep;
        if (port > 0) PeerPort = port;
        return;
    }
    if (peer) {
        const char *colon = strchr(peer, ':');
        int n = colon ? colon - peer : strlen(peer);
        if (n > 127) n = 127;
        memcpy(PeerHost, peer, n); PeerHost[n] = 0;
        if (colon) { PeerPort = 0; while (*++colon >= '0' && *colon <= '9') PeerPort = PeerPort * 10 + *colon - '0'; }
    }
}

void NetInstallTraps(void) { SetOS(0xA08B, T_CTB); }

void NetCleanup(void)
{
    int i;
    for (i = 0; i < MAXCONN; i++) if (C[i].h) { CloseConnSockets(&C[i]); FreeVec(C[i].in); FreeVec(C[i].out); C[i].h = 0; }
    if (SocketBase) CloseLibrary(SocketBase);
    SocketBase = 0;
}
