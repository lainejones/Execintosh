/* ae.c - Execintosh: the bit of the AppleEvent Manager a game needs at launch. The program installs its
 * handlers (AEInstallEventHandler); the first WaitNextEvent/GetNextEvent then returns the
 * kHighLevelEvent "open application" ('aevt'/'oapp'), and AEProcessAppleEvent calls the program's
 * handler for it, as the Finder-launched System 7 sequence does. Pack8 selectors in d0 are
 * (argument words << 8) | selector. */
#include <exec/exec.h>
#include <proto/exec.h>
#include <string.h>
#include "mac.h"

extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);

#define kAEvt 0x61657674        /* 'aevt' */
#define kOApp 0x6F617070        /* 'oapp' */
#define errAEDescNotFound (-1701)
#define errAEEventNotHandled (-1708)

static struct { ULONG cls, id, handler, refcon; } H[256];   /* (Microsoft Excel 5.0 installs about 230) */
static int NH;
int AEPending = 1;              /* the 'oapp' event is still to be delivered */

/* fill an EventRecord with the pending high-level event; returns 1 if there was one */
static int AEFill(ULONG e, int peek)
{
    int i, have = 0;
    if (!AEPending) return 0;
    for (i = 0; i < NH; i++) if (H[i].cls == kAEvt && H[i].id == kOApp) have = 1;
    if (!have) return 0;                    /* no handler (yet): nothing to deliver */
    if (peek) {
        WW(e, 23); WL(e + 2, kAEvt); WL(e + 6, RL(LM_Ticks)); WL(e + 10, kOApp); WW(e + 14, 0);
        return 1;
    }
    AEPending = 0;
    WW(e, 23);                              /* kHighLevelEvent */
    WL(e + 2, kAEvt);                       /* message = event class */
    WL(e + 6, RL(LM_Ticks));
    WL(e + 10, kOApp);                      /* where = event ID */
    WW(e + 14, 0);
    Log("AppleEvent: delivering 'aevt'/'oapp'\n");
    return 1;
}
int AENextEvent(ULONG e) { return AEFill(e, 0); }
/* EventAvail: the pending 'oapp' is seen but stays (Microsoft Excel 5.0 waits for it with
 * EventAvail(highLevelEventMask) before taking it) */
int AEPeekEvent(ULONG e) { return AEFill(e, 1); }

static ULONG Desc(ULONG type)
{
    ULONG p = MMNewPtr(8, 1);
    if (p) { WL(p, type); WL(p + 4, MMNewHandle(4, 1)); }
    return p;
}

static ULONG T_Pack8(Regs *r, ULONG sp)
{
    UWORD d0 = r->d[0];
    ULONG pop = (d0 >> 8) * 2;
    switch (d0 & 0xFF) {
    case 0x1F: {                            /* AEInstallEventHandler(class, id, handler, refcon, isSys) */
        ULONG cls = RL(sp + 14), id = RL(sp + 10);
        int i;
        for (i = 0; i < NH; i++) if (H[i].cls == cls && H[i].id == id) break;
        if (i == NH && NH < 256) NH++;
        if (i < 256) { H[i].cls = cls; H[i].id = id; H[i].handler = RL(sp + 6); H[i].refcon = RL(sp + 2); }
        Log("AEInstallEventHandler '%c%c%c%c'/'%c%c%c%c'\n", (int)(cls >> 24), (int)(cls >> 16 & 255), (int)(cls >> 8 & 255),
            (int)(cls & 255), (int)(id >> 24), (int)(id >> 16 & 255), (int)(id >> 8 & 255), (int)(id & 255));
        WW(sp + pop, noErr);
        break;
    }
    case 0x1B: {                            /* AEProcessAppleEvent(evt) */
        ULONG e = RL(sp), cls = RL(e + 2), id = RL(e + 10);
        int i;
        WORD res = errAEEventNotHandled;
        for (i = 0; i < NH; i++)
            if (H[i].cls == cls && H[i].id == id) {
                ULONG args[4];
                args[0] = H[i].refcon;      /* lowest address = last argument */
                args[1] = Desc(0x6E756C6C); /* reply: 'null' */
                args[2] = Desc(kAEvt);      /* the event */
                args[3] = 0;                /* (result space) */
                Call68kStack(H[i].handler, (ULONG)args, 14);
                res = noErr;
                Log("AppleEvent handler for '%c%c%c%c' done\n", (int)(id >> 24), (int)(id >> 16 & 255), (int)(id >> 8 & 255), (int)(id & 255));
                break;
            }
        WW(sp + pop, res);
        break;
    }
    case 0x15:                              /* AEGetAttributePtr: e.g. keyMissedKeywordAttr: none */
    case 0x0E: case 0x12: case 0x10: case 0x16: /* AEGetParamPtr / AEGetParamDesc / AEGetAttributeDesc ... */
        WW(sp + pop, errAEDescNotFound);
        break;
    case 0x04:                              /* AEDisposeDesc */
        WW(sp + pop, noErr);
        break;
    default:
        Log("Pack8 (AppleEvents) $%04X: not implemented, noErr\n", d0);
        WW(sp + pop, noErr);
    }
    return sp + pop;
}

void AEInstallTraps(void)
{
    SetTB(0xA816, T_Pack8);
}
