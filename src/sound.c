/* sound.c - Execintosh: Sound Manager on the AHI library (low-level API). Each Mac sound channel (a real
 * SndChannel record) gets a command queue and an AHI channel; bufferCmd/soundCmd play a sampled sound
 * (8-bit Mac samples, converted to signed) on it. AHI is asked for a 14-bit mode (quiet sounds keep
 * their resolution) and volume/pan follow ampCmd/volumeCmd while a sound plays. A sound's end is
 * known from its length and rate. The queue goes on when the sound has ended: callBackCmd calls the
 * channel's userRoutine, waitCmd waits. SoundPoll
 * runs from the Time Manager poll (every VBlank, at a trap boundary), so callbacks run safely.
 * Without AHI sounds play in silence: they take their time and callBackCmd calls back.
 * The SoundDispatch selector in d0 is (argument words << 24) | (selector << 16) | group. */
#include <exec/exec.h>
#include <devices/ahi.h>
#include <proto/exec.h>
#include <proto/ahi.h>
#include <proto/dos.h>
#include <string.h>
#include "mac.h"
#include "ppc.h"

extern ULONG Call68kStack(ULONG addr, ULONG args, ULONG nbytes);

static int MAXCH = 8;                  /* the Mac channels that can sound at once; PowerPC programs get 16 (Heretic makes 16) */
#define MOSTCH 16
#define QLEN 128
typedef struct { UWORD cmd, p1; ULONG p2; } Cmd;
typedef struct {
    ULONG chan;                     /* Mac SndChannel, 0 = free slot */
    Cmd q[QLEN];
    int qh, qt;
    UBYTE *buf;                     /* converted samples while playing (AHI sound slot = channel index) */
    int playing;
    ULONG endTick;                  /* Ticks when the sound has played out (for SndChannelStatus) */
    unsigned long long endE;        /* and exactly, in E clock ticks: the queue goes on from then */
    ULONG endLo;                    /* the tick before the earliest possible end: no E clock read until then */
    ULONG waitUntil;                /* Ticks; waitCmd */
    ULONG amp;                      /* 0..255 */
    ULONG volL, volR;               /* 0..0x100 each */
    ULONG startTick;
    ULONG lingerTick;               /* a sound that has ended by the clock stays loaded in AHI until this tick */
    /* SndPlayDoubleBuffer: the program's buffers are copied into a ring that AHI loops (sound slot
     * Idx + MAXCH), a little ahead of where it plays */
    ULONG dbh;                      /* SndDoubleBufferHeader, 0 = not double buffering */
    int dbCur, dbQ, dbNext;         /* buffer playing, buffer queued behind it (-1 = none), next to start */
    ULONG dbFrames[2];
    unsigned long long dbEnd;       /* E clock: the playing buffer's end */
    UBYTE *dbRing;                  /* the looping AHI sound the buffers are copied into */
    ULONG dbWp, dbFsz, dbHz;        /* write position (frames), bytes a frame, rate */
    unsigned long long dbT0;        /* E clock when the ring started playing */
    unsigned long long dbPre;       /* buffers are taken this much early (E clock): the reserve in the ring */
    unsigned long long dbLastW;     /* E clock of the last write to the ring */
    /* SndStartFilePlay */
    ULONG fileDone;                 /* completion routine, called when the file has played out */
    int paused;                     /* SndPauseFilePlay: AHI frequency 0, remainE left to play */
    unsigned long long remainE;
    ULONG hz;
    /* pieces chained by AHI (PowerPC programs): the queue's next sound is given to AHI while this one still plays */
    int nch, bits, slot;            /* the playing sound's form, and in which of the channel's two sound slots it is */
    UBYTE *nbuf;                    /* the next one, already in the other slot (0 = none) */
    ULONG nlen;
    int skip;                       /* the queue's next buffer is that one: it plays already */
} Chan;
static Chan Ch[MOSTCH];

static struct MsgPort *AhiPort;
static struct AHIRequest *AhiIO;
static int AhiOK;
struct Library *AHIBase;
static struct AHIAudioCtrl *Actrl;

/* AHI scales each channel by 1/channels so a full mix never clips: with MAXCH + 1 channels that is
 * very quiet. The master volume makes up for it by the most channels this program has had sounding
 * at once: all of it for one channel (Day of the Tentacle and Dark Forces mix their own single
 * stream, and Dark Forces' only reaches a tenth of full scale), half for two, and 3.0 from three on
 * (Warcraft rarely plays more than 3-4 sounds at once). It only ever goes down, so nothing pumps. */
#define MUSCH 3                         /* music plays on 3 channels at once: 3 times as loud (music.c) */
#define NCH (MAXCH + MUSCH)             /* AHI channels: the Mac's, then music (the first also the sound buffer) */
static int LoudMost, LoudHw, LoudMus;
static void Loudness(void)
{
    int i, n = LoudHw;
    struct AHIEffMasterVolume mv;
    for (i = 0; i < MAXCH; i++) if (Ch[i].chan && Ch[i].playing) n++;
    if (n < 3 && LoudMus) n = 3;                /* beside music the effects come and go: one level from the start */
    if (n < 1) n = 1;
    if (n <= LoudMost || !Actrl) return;
    LoudMost = n;
    mv.ahie_Effect = AHIET_MASTERVOLUME;
    mv.ahiemv_Volume = n >= 3 ? (ULONG)3 * NCH * 0x10000 / 9 : (ULONG)NCH * 0x10000 / n;    /* (as with 9 channels) */
    AHI_SetEffect(&mv, Actrl);
}
static int NLog;

#define quietCmd 3
#define flushCmd 4
#define waitCmd 10
#define callBackCmd 13
#define ampCmd 43
#define volumeCmd 46
#define soundCmd 80
#define bufferCmd 81

/* AHI calls this when a channel begins its next sound. After a chained one comes silence, unless SoundPoll gives it another in time */
static volatile UBYTE Begun[32], Chained[32], ChainOn[32];     /* Begun: 1 the sound, 2 the silence behind it, 3 and that is counted */
static ULONG BegunFunc(register struct Hook *h __asm("a0"), register struct AHIAudioCtrl *ctrl __asm("a2"), register struct AHISoundMessage *m __asm("a1"))
{
    UWORD ch = m->ahism_Channel;
    if (ch >= 32) return 0;
    if (Begun[ch] < 2) Begun[ch]++;
    if (Chained[ch]) { Begun[ch] = 1; Chained[ch] = 0; ChainOn[ch] = 1; AHI_SetSound(ch, AHI_NOSOUND, 0, 0, ctrl, AHISF_NONE); }
    return 0;
}
static struct Hook BegunHook = { { 0, 0 }, (ULONG (*)())BegunFunc, 0, 0 };

static void SoundOpen(void)
{
    static int tried;
    if (tried) return;
    tried = 1;
    AhiPort = CreateMsgPort();
    if (!AhiPort) return;
    AhiIO = (struct AHIRequest *)CreateIORequest(AhiPort, sizeof(struct AHIRequest));
    if (!AhiIO) return;
    AhiIO->ahir_Version = 4;
    if (OpenDevice((STRPTR)AHINAME, AHI_NO_UNIT, (struct IORequest *)AhiIO, 0)) {
        Log("sound: no ahi.device, sound is off\n");
        DeleteIORequest((struct IORequest *)AhiIO);
        AhiIO = 0;
        return;
    }
    AHIBase = (struct Library *)AhiIO->ahir_Std.io_Device;
    {
        ULONG id = AHI_DEFAULT_ID, m;
        char name[64], def[64];
        int dl;
        /* a 14-bit mode with panning (not HiFi: it costs much more CPU) from the same driver as the
         * user's default mode; otherwise the default */
        def[0] = 0;
        AHI_GetAudioAttrs(AHI_DEFAULT_ID, 0, AHIDB_Name, (ULONG)def, AHIDB_BufferLen, sizeof def, TAG_DONE);
        for (dl = 0; def[dl] && def[dl] != ':'; dl++) ;
        for (m = AHI_NextAudioID(AHI_INVALID_ID); m != AHI_INVALID_ID; m = AHI_NextAudioID(m)) {
            ULONG bits = 0, pan = 0, hifi = 0;
            name[0] = 0;
            AHI_GetAudioAttrs(m, 0, AHIDB_Bits, (ULONG)&bits, AHIDB_Panning, (ULONG)&pan, AHIDB_HiFi, (ULONG)&hifi,
                              AHIDB_Name, (ULONG)name, AHIDB_BufferLen, sizeof name, TAG_DONE);
            if (bits >= 14 && pan && !hifi && dl && !strncmp(name, def, dl) && !strstr(name, "alibrat")) { id = m; break; }
        }
        if (PpcOn) MAXCH = MOSTCH;
        Actrl = AHI_AllocAudio(AHIA_AudioID, id, AHIA_MixFreq, 22050, AHIA_Channels, NCH, AHIA_Sounds, 3 * MAXCH + 1, PpcOn ? AHIA_SoundFunc : TAG_IGNORE, (ULONG)&BegunHook, TAG_DONE);
        if (!Actrl && id != AHI_DEFAULT_ID)
            Actrl = AHI_AllocAudio(AHIA_AudioID, AHI_DEFAULT_ID, AHIA_MixFreq, AHI_DEFAULT_FREQ, AHIA_Channels, NCH, AHIA_Sounds, 3 * MAXCH + 1, PpcOn ? AHIA_SoundFunc : TAG_IGNORE, (ULONG)&BegunHook, TAG_DONE);
        if (!Actrl) { Log("sound: AHI_AllocAudio failed, sound is off\n"); return; }
        name[0] = 0;
        AHI_GetAudioAttrs(AHI_INVALID_ID, Actrl, AHIDB_Name, (ULONG)name, AHIDB_BufferLen, sizeof name, TAG_DONE);
        if (AHI_ControlAudio(Actrl, AHIC_Play, TRUE, TAG_DONE)) { AHI_FreeAudio(Actrl); Actrl = 0; Log("sound: AHI cannot play\n"); return; }
        Loudness();
        Log("sound: AHI \"%s\", %d channels\n", name, MAXCH);
    }
    AhiOK = 1;
}

static Chan *Find(ULONG chan, int make)
{
    int i, fr = -1;
    for (i = 0; i < MAXCH; i++) {
        if (Ch[i].chan == chan && chan) return &Ch[i];
        if (!Ch[i].chan && fr < 0) fr = i;
    }
    if (!make) return 0;
    if (fr < 0) {
        static int nl;
        if (nl++ < 10) Log("sound: no free channel for $%08lX (all %d in use)\n", chan, MAXCH);
        return 0;
    }
    memset(&Ch[fr], 0, sizeof Ch[fr]);
    Ch[fr].chan = chan;
    Ch[fr].amp = 255;
    Ch[fr].volL = Ch[fr].volR = 0x100;
    return &Ch[fr];
}

static int CbDepth;                             /* callbacks running inside each other */
static void Callback(ULONG chan, UWORD cmd, UWORD p1, ULONG p2)
{
    ULONG fn = RL(chan + 8);                    /* userRoutine */
    static ULONG cb;                            /* a SndCommand in Mac memory for the callback */
    if (!chan || !fn) return;
    if (!cb) cb = MMNewPtr(8, 1);
    if (!cb) return;
    WW(cb, cmd); WW(cb + 2, p1); WL(cb + 4, p2);
    {
        ULONG args[2];
        args[0] = cb;                           /* lowest address = last argument */
        args[1] = chan;
        CbDepth++;
        Call68kStack(fn, (ULONG)args, 8);
        CbDepth--;
    }
}

static int Idx(Chan *c) { return c - Ch; }
static int Snd(Chan *c, int slot) { return slot ? 2 * MAXCH + 1 + Idx(c) : Idx(c); }       /* AHI's number of the channel's sound */
static void DbStop(Chan *c);
static void Unchain(Chan *c)                    /* the next sound shall not follow after all */
{
    if (!c->nbuf) return;
    Chained[Idx(c)] = ChainOn[Idx(c)] = 0;
    AHI_SetSound(Idx(c), AHI_NOSOUND, 0, 0, Actrl, AHISF_NONE);
    AHI_UnloadSound(Snd(c, !c->slot), Actrl);
    FreeVec(c->nbuf); c->nbuf = 0;
}
static void StopSound(Chan *c)
{
    if (c->dbh) DbStop(c);
    if (c->nbuf) { AHI_SetSound(Idx(c), AHI_NOSOUND, 0, 0, Actrl, AHISF_IMM); Unchain(c); }
    if (AhiOK && c->buf) {
        AHI_SetSound(Idx(c), AHI_NOSOUND, 0, 0, Actrl, AHISF_IMM);
        AHI_UnloadSound(Snd(c, c->slot), Actrl);
    }
    c->playing = 0;
    c->paused = 0;
    c->fileDone = 0;
    if (c->buf) FreeVec(c->buf);
    c->buf = 0;
    c->lingerTick = 0;
}

/* AHI sample type for Mac samples; 8-bit Mac samples are offset binary (converted to signed),
 * 16-bit ones are signed big-endian like AHI's */
static ULONG SampleType(int nch, int bits)
{
    return nch == 2 ? (bits == 16 ? AHIST_S16S : AHIST_S8S) : (bits == 16 ? AHIST_M16S : AHIST_M8S);
}
static void ConvertSamples(UBYTE *dst, ULONG src, ULONG bytes, int bits)
{
    ULONG i;
    if (bits == 16) memcpy(dst, (void *)src, bytes);
    else for (i = 0; i < bytes; i++) dst[i] = RB(src + i) ^ 0x80;
}
/* volume and pan of the channel from ampCmd and volumeCmd */
static void SetVol(Chan *c)
{
    ULONG m = c->volL > c->volR ? c->volL : c->volR, vol, pos = 0x8000;
    if (m > 0x100) m = 0x100;
    vol = (c->amp * m * 0x10000) / (255 * 0x100);
    if (c->volL + c->volR) pos = (c->volR * 0x10000) / (c->volL + c->volR);
    if (AhiOK && c->playing) AHI_SetVol(Idx(c), vol, pos, Actrl, AHISF_IMM);
}

static void PlayBuf(Chan *c, ULONG len, int nch, int bits, ULONG hz);
static void SetEnd(Chan *c, ULONG len, ULONG hz);
static void FileDone(ULONG chan, ULONG fn);
static void QueueSnd(Chan *c, ULONG p);
/* for the log's end: how many sounds were played, in which form, and how loud they were */
static ULONG StatN[4], StatSilent, StatFrames; static int StatPeak;
static ULONG GapN[4], GapMax, CutN, CutMax, GapSum;      /* a sound straight after another on its channel: how long after its end (in 0.1 ms), or how much too early */
static void StatGap(unsigned long long end)
{
    extern unsigned long long ProfNow(void); extern ULONG EClockFreq(void);
    unsigned long long now = ProfNow(); ULONG d, ef = EClockFreq() / 10000 + 1;
    if (!end) return;
    if (now >= end) { d = (now - end) / ef; if (d > 2500) return; GapN[d < 10 ? 0 : d < 50 ? 1 : d < 200 ? 2 : 3]++; GapSum += d; if (d > GapMax) GapMax = d; }
    else { d = (end - now) / ef; CutN++; if (d > CutMax) CutMax = d; }
}
static void Stat(ULONG data, ULONG len, int nch, int bits)
{
    ULONG i, n = len * nch, step = n / 64 + 1; int p = 0, v;
    for (i = 0; i < n; i += step) { v = bits == 16 ? (WORD)RW(data + 2 * i) >> 8 : (int)RB(data + i) - 128; if (v < 0) v = -v; if (v > p) p = v; }
    StatN[(nch - 1) * 2 + (bits == 16)]++; StatFrames += len; if (p < 2) StatSilent++;
    if (p > StatPeak) StatPeak = p;
}
/* a sound header (standard or extended, 8-bit mono): start playing it */
static void PlayHeader(Chan *c, ULONG h)
{
    ULONG data = RL(h), len = RL(h + 4), rate = RL(h + 8);
    UBYTE enc = RB(h + 20);
    ULONG i, hz, vol = 0, pos = 0, bytes;
    int nch = 1, bits = 8;
    {
        extern int TraceOn;
        static int nh;
        if (TraceOn && nh++ < 12) {
            ULONG d = data ? data : h + 22;
            Log("sound header $%08lX: data $%08lX len %ld rate $%08lX loop %ld-%ld enc %d base %d | bytes", h, data, len, rate, RL(h + 12), RL(h + 16), enc, RB(h + 21));
            for (i = 0; i < 24; i++) Log(" %02X", RB(d + 400 + i));
            Log("\n");
            if (enc == 0xFF || enc == 0xFE) { Log("  ext: frames %ld size %d", RL(h + 22), RW(h + 48)); for (i = 22; i < 64; i++) Log(" %02X", RB(h + i)); Log("\n"); }
        }
    }
    if (enc == 0xFF) {                          /* extended: numChannels at 4, numFrames at 22, sampleSize at 48 */
        nch = RL(h + 4); bits = RW(h + 48);
        if ((nch != 1 && nch != 2) || (bits != 8 && bits != 16)) { if (NLog++ < 20) Log("sound: extended header %d channels %d bits: not played\n", nch, bits); return; }
        len = RL(h + 22);
        if (!data) data = h + 64;
    } else if (enc == 0) {
        if (!data) data = h + 22;
    } else { if (NLog++ < 20) Log("sound: compressed header (encode %d): not played\n", enc); return; }
    if (!len) return;
    { extern BPTR LogFH; if (LogFH) { Stat(data, len, nch, bits); if (nch == 2) StatGap(c->endE); } }
    StopSound(c);
    bytes = len * nch * (bits / 8);                 /* len counts frames */
    if (AhiOK) {
        c->buf = AllocVec(bytes, MEMF_PUBLIC);
        if (!c->buf) return;
        ConvertSamples(c->buf, data, bytes, bits);
    }
    hz = rate >> 16;
    if (hz < 1000) hz = 11025;
    (void)vol; (void)pos;
    PlayBuf(c, len, nch, bits, hz);
}

/* play c->buf (len frames, already in AHI's format) once */
static void PlayBuf(Chan *c, ULONG len, int nch, int bits, ULONG hz)
{
    /* no ahi.device (sound off): Colonization's SndStartFilePlay jumped through the null AHIBase. The
     * sound still takes its time, in silence: Goblins 3 queues its next note from the callback of the one
     * before, and with notes that were over at once it called itself until the stack ran out */
    if (!AhiOK) { if (c->buf) FreeVec(c->buf); c->buf = 0; }
    else {
        struct AHISampleInfo si;
        si.ahisi_Type = SampleType(nch, bits);
        si.ahisi_Address = c->buf;
        si.ahisi_Length = len;
        if (AHI_LoadSound(Snd(c, c->slot), AHIST_SAMPLE, &si, Actrl)) { Log("sound: AHI_LoadSound failed\n"); FreeVec(c->buf); c->buf = 0; return; }
    }
    c->playing = 1;
    c->hz = hz;
    if (AhiOK) {
        Loudness();
        AHI_SetFreq(Idx(c), hz, Actrl, AHISF_IMM);
        SetVol(c);
        Begun[Idx(c)] = 0; c->nch = nch; c->bits = bits;
        AHI_SetSound(Idx(c), Snd(c, c->slot), 0, len, Actrl, AHISF_IMM);
        AHI_SetSound(Idx(c), AHI_NOSOUND, 0, 0, Actrl, AHISF_NONE);    /* then silence: played once */
    }
    SetEnd(c, len, hz);
}
static void SetEnd(Chan *c, ULONG len, ULONG hz)
{
    c->startTick = RL(LM_Ticks);
    c->endTick = c->startTick + (len * 60 + hz - 1) / hz + 1;
    {   /* the exact end: a sound counted as playing for up to two ticks too long delayed every sound
         * queued behind it (Settlers II chains its sounds by polling SndChannelStatus) */
        extern unsigned long long ProfNow(void); extern ULONG EClockFreq(void);
        static ULONG ef;
        if (!ef) ef = EClockFreq();
        c->endE = ProfNow() + (unsigned long long)len * ef / hz;
        c->endLo = c->startTick + len * 60 / hz - 1;
    }
}

/* ---- SndPlayDoubleBuffer (SimCity 2000's music synth) ----
 * SndDoubleBufferHeader: numChannels 0, sampleSize 2, compressionID 4, packetSize 6, sampleRate 8,
 * bufferPtr[2] 12/16, doubleBack 20. SndDoubleBuffer: numFrames 0, flags 4 (1 = ready, 4 = last),
 * userInfo 8, data 16. When a buffer has played, its ready flag is cleared and doubleBack(chan, buf)
 * is called to fill it again. */
#define dbBufferReady 1
#define dbLastBuffer 4
extern unsigned long long ProfNow(void);
extern ULONG EClockFreq(void);

/* The buffers go to AHI through a ring: one looping dynamic sample per channel (sound slot Idx + MAXCH),
 * written a little ahead of where AHI plays, as SoundHWTick does. Until 0.10.3 each buffer was an AHI
 * sound of its own, started with AHI_SetSound and the next one queued behind it without AHISF_IMM: no
 * sound at all came out of a real AHI that way (Dark Forces and Day of the Tentacle on a 68060 with the
 * Paula driver, 2026-12-12). */
#define DBRING 32768                    /* frames in the ring: 1.5 s at 22 kHz */
#define DBGUARD 8192                    /* frames of silence kept after the write position */

static void DbStop(Chan *c)
{
    if (c->dbRing) {
        if (AhiOK) {
            AHI_SetSound(Idx(c), AHI_NOSOUND, 0, 0, Actrl, AHISF_IMM);
            AHI_UnloadSound(Idx(c) + MAXCH, Actrl);
        }
        FreeVec(c->dbRing);
        c->dbRing = 0;
    }
    c->dbh = 0;
    c->dbCur = c->dbQ = -1;
}

/* the ring for this header's format, playing; 0 if AHI will not have it */
static int DbRingOpen(Chan *c, int nch, int bits, ULONG hz)
{
    struct AHISampleInfo si;
    c->dbFsz = nch * (bits / 8);
    c->dbHz = hz;
    if (!(c->dbRing = AllocVec(DBRING * c->dbFsz, MEMF_PUBLIC | MEMF_CLEAR))) return 0;
    si.ahisi_Type = SampleType(nch, bits);
    si.ahisi_Address = c->dbRing;
    si.ahisi_Length = DBRING;
    if (AHI_LoadSound(Idx(c) + MAXCH, AHIST_DYNAMICSAMPLE, &si, Actrl)) {
        Log("sound: AHI_LoadSound (double buffer ring) failed\n");
        FreeVec(c->dbRing); c->dbRing = 0;
        return 0;
    }
    c->playing = 1;
    Loudness();
    AHI_SetFreq(Idx(c), hz, Actrl, AHISF_IMM);
    SetVol(c);
    AHI_SetSound(Idx(c), Idx(c) + MAXCH, 0, 0, Actrl, AHISF_IMM);      /* loops */
    c->dbT0 = ProfNow();
    c->dbWp = hz / 12;
    c->dbPre = 0; c->dbLastW = 0;
    return 1;
}

/* buffer k is taken: its samples go into the ring behind the last ones; 0 if it is empty */
static int DbLoad(Chan *c, int k)
{
    ULONG h = c->dbh, b = RL(h + 12 + 4 * k);
    int bits = SW(h + 2);
    ULONG frames = RL(b), src = b + 16, left, pp, ahead, w, n;
    unsigned long long now;
    static ULONG ef;
    if (!frames) return 0;
    c->dbFrames[k] = frames;
    if (!AhiOK || !c->dbRing) return 1;                     /* silent: only its length counts */
    if (!ef) ef = EClockFreq();
    if (frames > DBRING / 2) frames = DBRING / 2;
    now = ProfNow();
    pp = (ULONG)(((now - c->dbT0) * c->dbHz / ef) % DBRING);
    ahead = (c->dbWp + DBRING - pp) % DBRING;
    if (ahead < c->dbHz / 50 || ahead > DBRING / 2) {       /* fell behind, or a pause */
        c->dbWp = (pp + c->dbHz / 12) % DBRING;
        /* behind in a running stream (the program was busy, nobody polled): keep a bigger reserve from
         * now on, up to 0.3 s. SimCity 2000's music stuttered while its city view was drawing */
        if (c->dbLastW && now - c->dbLastW < ef / 2 && c->dbPre < (unsigned long long)ef * 3 / 10) {
            c->dbPre += ef / 20;
            Log("sound: the stream ran dry, reserve now %lu ms\n", (ULONG)(c->dbPre * 1000 / ef));
        }
    }
    c->dbLastW = now;
    w = c->dbWp;
    for (left = frames; left; left -= n, w = (w + n) % DBRING, src += n * c->dbFsz) {
        n = DBRING - w < left ? DBRING - w : left;
        ConvertSamples(c->dbRing + w * c->dbFsz, src, n * c->dbFsz, bits);
    }
    c->dbWp = w;
    for (left = DBGUARD; left; left -= n, w = (w + n) % DBRING) {      /* silence behind it, in case nothing follows */
        n = DBRING - w < left ? DBRING - w : left;
        memset(c->dbRing + w * c->dbFsz, 0, n * c->dbFsz);
    }
    return 1;
}

static void DbPoll(Chan *c)
{
    ULONG h = c->dbh, hz = RL(h + 8) >> 16;
    static ULONG ef;
    int guard;
    if (!ef) ef = EClockFreq();
    if (hz < 1000) hz = 22254;
    for (guard = 0; guard < 4 && c->dbh; guard++) {
        if (c->dbCur < 0) {                             /* nothing playing: start the next buffer when it is ready */
            int k = c->dbNext;
            ULONG b = RL(h + 12 + 4 * k);
            if (!(RL(b + 4) & dbBufferReady) || !DbLoad(c, k)) return;
            c->playing = 1;
            Loudness();
            c->dbCur = k; c->dbQ = -1;
            c->dbEnd = ProfNow() + (unsigned long long)c->dbFrames[k] * ef / hz;
            c->startTick = RL(LM_Ticks);
        }
        if (c->dbQ < 0 && !(RL(RL(h + 12 + 4 * c->dbCur) + 4) & dbLastBuffer)) {   /* the other one goes in behind it */
            int k = 1 - c->dbCur;
            ULONG b = RL(h + 12 + 4 * k);
            if ((RL(b + 4) & dbBufferReady) && DbLoad(c, k)) c->dbQ = k;
        }
        if (ProfNow() + c->dbPre < c->dbEnd) return;
        {   /* the playing buffer has ended (taken early by the reserve) */
            int f = c->dbCur;
            ULONG b = RL(h + 12 + 4 * f), fl = RL(b + 4);
            if (fl & dbLastBuffer) { DbStop(c); c->playing = 0; return; }
            WL(b + 4, fl & ~dbBufferReady);
            if (c->dbQ >= 0) {                          /* the other one follows without a gap */
                c->dbCur = c->dbQ; c->dbQ = -1;
                c->dbEnd += (unsigned long long)c->dbFrames[c->dbCur] * ef / hz;
            } else {                                    /* ran dry */
                c->dbCur = -1; c->dbNext = 1 - f;
            }
            if (RL(h + 20)) {                           /* doubleBack(chan, buffer): fills it again */
                ULONG args[2];
                args[0] = b;
                args[1] = c->chan;
                Call68kStack(RL(h + 20), (ULONG)args, 8);
            }
            if (!c->dbh) return;                        /* stopped from inside doubleBack */
        }
    }
}

/* SndPlayDoubleBuffer(chan, paramPtr): OSErr */
static void DbStart(Chan *c, ULONG h)
{
    int nch = SW(h), bits = SW(h + 2);
    static int said;
    if (!said++) Log("SndPlayDoubleBuffer: %d channel(s), %d bits, rate $%08lX, compression %d, doubleBack $%08lX\n",
                     nch, bits, RL(h + 8), SW(h + 4), RL(h + 20));
    StopSound(c);
    /* without AHI the buffers still "play" in silence, in real time, and doubleBack is called: Prince of
     * Persia 2's music synth drives the timing of its title sequence, which waited forever for it */
    if ((nch != 1 && nch != 2) || (bits != 8 && bits != 16) || SW(h + 4)) return;
    {   /* ENV:ExecintoshNoDB set: double buffers are not played (test switch) */
        static int off = -1;
        if (off < 0) { char v[4]; off = GetVar((STRPTR)"ExecintoshNoDB", (STRPTR)v, sizeof v, 0) >= 0; if (off) Log("sound: double buffers off (ENV:ExecintoshNoDB)\n"); }
        if (off) return;
    }
    c->dbh = h;
    c->dbCur = c->dbQ = -1;
    c->dbNext = 0;
    if (AhiOK) { ULONG hz = RL(h + 8) >> 16; DbRingOpen(c, nch, bits, hz < 1000 ? 22254 : hz); }
    DbPoll(c);
}

/* ---- sounds that follow each other without a gap ----
 * StarCraft's music comes in pieces of 136 ms, the next always queued in time. Started only when the one before was over, each came 5 to 20 ms late. */
static ULONG ChainN, ChainMiss, ChainLead = 30;  /* ms */
static void Exec(Chan *c, UWORD cmd, UWORD p1, ULONG p2, ULONG base);
static void Chain(Chan *c)                      /* the playing sound has begun: is another of its kind next in the queue? */
{
    int i, bits = 8, nch = 1; ULONG h, len, data, bytes; struct AHISampleInfo si;
    for (i = c->qh; i != c->qt; i = (i + 1) % QLEN) {
        UWORD k = c->q[i].cmd;
        if (k == bufferCmd) break;
        if (k != callBackCmd && k != volumeCmd && k != ampCmd) return;
    }
    if (i == c->qt || !(h = c->q[i].p2)) return;
    len = RL(h + 4); data = RL(h);
    if (RB(h + 20) == 0xFF) { nch = RL(h + 4); bits = RW(h + 48); len = RL(h + 22); if (!data) data = h + 64; }
    else if (RB(h + 20)) return;
    else if (!data) data = h + 22;
    if (!len || nch != c->nch || bits != c->bits || RL(h + 8) >> 16 != c->hz) return;
    bytes = len * nch * (bits / 8);
    if (!(c->nbuf = AllocVec(bytes, MEMF_PUBLIC))) return;
    ConvertSamples(c->nbuf, data, bytes, bits);
    si.ahisi_Type = SampleType(nch, bits); si.ahisi_Address = c->nbuf; si.ahisi_Length = len;
    if (AHI_LoadSound(Snd(c, !c->slot), AHIST_SAMPLE, &si, Actrl)) { FreeVec(c->nbuf); c->nbuf = 0; return; }
    c->nlen = len;
    { extern BPTR LogFH; if (LogFH) Stat(data, len, nch, bits); }
    ChainOn[Idx(c)] = 0;
    Disable();                                  /* AHI's hook looks at these */
    Chained[Idx(c)] = 1;
    /* is it silent already, then at once: AHI never goes on to a sound queued behind silence (MiniKick's driver does) */
    AHI_SetSound(Idx(c), Snd(c, !c->slot), 0, len, Actrl, Begun[Idx(c)] >= 2 ? AHISF_IMM : AHISF_NONE);
    Enable();
}
static void Follow(Chan *c)                     /* AHI has gone on to it: so does the queue, up to its command */
{
    AHI_UnloadSound(Snd(c, c->slot), Actrl);
    if (c->buf) FreeVec(c->buf);
    c->buf = c->nbuf; c->nbuf = 0; c->slot = !c->slot; c->skip = 1; ChainN++;
    ChainOn[Idx(c)] = 0;
    SetEnd(c, c->nlen, c->hz);
    while (c->chan && c->skip && c->qh != c->qt) {
        Cmd m = c->q[c->qh];
        c->qh = (c->qh + 1) % QLEN;
        if (m.cmd == bufferCmd) c->skip = 0;
        else Exec(c, m.cmd, m.p1, m.p2, 0);
    }
    c->skip = 0;
}

/* one command now (SndDoImmediate, or the head of the queue) */
static void Exec(Chan *c, UWORD cmd, UWORD p1, ULONG p2, ULONG base)
{
    UWORD k = cmd & 0x7FFF;
    if ((cmd & 0x8000) && base) p2 += base;     /* dataPointerFlag: offset in the 'snd ' resource */
    { extern int TraceOn; if (TraceOn && NLog < 400) { NLog++; Log("sound: chan $%08lX cmd %d p1 %d p2 $%08lX\n", c->chan, k, p1, p2); } }
    switch (k) {
    case quietCmd: StopSound(c); break;
    case flushCmd: if (c->nbuf && ChainOn[Idx(c)]) Follow(c); Unchain(c); c->skip = 0; c->qh = c->qt = 0; break;
    case waitCmd: c->waitUntil = RL(LM_Ticks) + (p1 * 60 + 1999) / 2000; break;    /* p1 in half-milliseconds */
    case callBackCmd: Callback(c->chan, cmd, p1, p2); break;
    case ampCmd: c->amp = p1 > 255 ? 255 : p1; SetVol(c); break;
    case volumeCmd: c->volR = p2 >> 16; c->volL = p2 & 0xFFFF; SetVol(c); break;
    case soundCmd: case bufferCmd: if (p2) PlayHeader(c, p2); break;
    }
}

static void QPush(Chan *c, UWORD cmd, UWORD p1, ULONG p2)
{
    int n = (c->qt + 1) % QLEN;
    if (n == c->qh) return;                     /* full: dropped */
    c->q[c->qt].cmd = cmd; c->q[c->qt].p1 = p1; c->q[c->qt].p2 = p2;
    c->qt = n;
}

/* qHead in the program's SndChannel says whether anything waits or plays. HyperCard 1.2's "play stop" looks there
 * until the channel is idle (qHead -1, flags 0): MacGhost's stack never got past it */
static void QShow(Chan *c) { WW(c->chan + 32, c->playing || c->dbh || c->qh != c->qt ? 0 : 0xFFFF); }

/* run the queues: called at trap boundaries from the Time Manager poll */
void SoundPoll(void)
{
    int i;
    if (CbDepth >= 4) return;                   /* a callback that queues the next callback: later */
    for (i = 0; i < MAXCH; i++) {
        Chan *c = &Ch[i];
        int guard = 0;
        if (!c->chan) continue;
        QShow(c);
        if (c->dbh) { DbPoll(c); continue; }
        if (c->lingerTick && !c->playing && (LONG)(RL(LM_Ticks) - c->lingerTick) >= 0) StopSound(c);
        if (c->skip) continue;                  /* (inside Follow: a callback of this channel) */
        if (c->nbuf) {
            if (ChainOn[i]) { Follow(c); if (!c->chan) continue; }
            else if ((LONG)(RL(LM_Ticks) - c->endTick) > 6) { Unchain(c); Begun[i] = 0; }       /* AHI did not go on to it: the usual way */
        }
        if (Begun[i] == 2 && c->playing && c->qh != c->qt && c->q[c->qh].cmd == callBackCmd) {
            /* before the end? Then AHI mixes far ahead (Paula's driver works in whole buffers): the callbacks come earlier from now on */
            Begun[i] = 3; ChainMiss++;
            if (ProfNow() < c->endE && ChainLead < 100 && c->endTick - c->startTick > ChainLead * 60 / 500 + 1) ChainLead += 10;
        }
        if (PpcOn && AhiOK && c->playing && !c->nbuf && !c->paused && !c->fileDone && Begun[i] && c->qh != c->qt) {
            Chain(c);
            /* the callback behind a sound comes 30 ms before its end, about as early as on a Mac, whose Sound Manager is that far ahead of
             * the loudspeaker: StarCraft queues the next piece of its two endless streams from there, and it still has to follow without a gap */
            if (!c->nbuf && c->q[c->qh].cmd == callBackCmd && (Begun[i] >= 2 || ((LONG)(RL(LM_Ticks) - c->endLo) >= -(LONG)(ChainLead * 60 / 1000 + 1) && c->endTick - c->startTick > 4))) {
                extern unsigned long long ProfNow(void); extern ULONG EClockFreq(void);
                ULONG lead = (c->endTick - c->startTick) * 1000 / 120;  /* no more than half of it */
                if (lead > ChainLead) lead = ChainLead;
                if (Begun[i] >= 2 || ProfNow() + EClockFreq() / 1000 * lead >= c->endE) {
                    Cmd m = c->q[c->qh];
                    c->qh = (c->qh + 1) % QLEN;
                    Exec(c, m.cmd, m.p1, m.p2, 0);
                    if (!c->chan) continue;
                    if (c->playing && !c->nbuf && !c->dbh && c->qh != c->qt) Chain(c);
                }
            }
        }
        if (c->nbuf) continue;
        if (c->playing && !c->paused && (LONG)(RL(LM_Ticks) - c->endLo) >= 0) {   /* near its end: now look exactly
                                                                     * (SoundPoll runs some 4000 times a second under Settlers II) */
            extern unsigned long long ProfNow(void);
            if (ProfNow() >= c->endE) {
                ULONG fn = c->fileDone;
                /* over by the clock, but AHI starts a sound a mixing buffer late and is still playing
                 * its end: stopping it here cut that much off, which was all of Caesar II's 43 ms
                 * click on a real Amiga. It runs into the silence queued behind it; unloaded later. */
                c->playing = 0; c->paused = 0; c->fileDone = 0;
                c->lingerTick = RL(LM_Ticks) + 20;
                if (fn) FileDone(c->chan, fn);
                if (!c->chan) continue;
            }
        }
        while (!c->playing && c->qh != c->qt && RL(LM_Ticks) >= c->waitUntil && guard++ < 32) {
            Cmd m = c->q[c->qh];
            c->qh = (c->qh + 1) % QLEN;
            Exec(c, m.cmd, m.p1, m.p2, 0);
            if (!c->chan) break;                /* disposed by its own callback */
        }
        if (c->chan) QShow(c);
    }
}

static int Busy(Chan *c) { return c && (c->playing || c->qh != c->qt); }
/* wait until the channel has played out (SndDisposeChannel without quietNow, synchronous SndPlay); at
 * most 30 s: a double buffer plays until its last buffer, which may never come */
static void WaitIdle(Chan *c, const char *who)
{
    extern void TimeCheck(void);
    ULONG t0 = RL(LM_Ticks);
    while (Busy(c)) {
        SoundPoll(); Delay(1); TimeCheck();
        if (!c->chan) return;
        if (RL(LM_Ticks) - t0 > 30 * 60) {
            static int said;
            if (said++ < 4) Log("sound: %s waited 30 s for channel $%08lX (%s), stopped it\n", who, c->chan, c->dbh ? "double buffer" : "queue");
            StopSound(c); c->qh = c->qt = 0;
            return;
        }
    }
}

/* SndNewChannel(VAR chan, synth, init, userRoutine): OSErr */
static ULONG T_SndNewChannel(Regs *r, ULONG sp)
{
    ULONG pc = RL(sp + 10), chan = RL(pc);
    SoundOpen();
    if (!chan) { chan = MMNewPtr(1060, 1); WL(pc, chan); WB(chan + 1, 0); }
    if (!chan) { WW(sp + 14, memFullErr); return sp + 14; }
    WL(chan + 8, RL(sp));                       /* userRoutine */
    WL(chan + 20, 0); WL(chan + 24, 0); WW(chan + 28, 0); WW(chan + 30, QLEN); WL(chan + 32, 0xFFFFFFFF);
                                                /* cmdInProgress, flags, qLength; qHead, qTail: -1 = the queue is empty */
    Find(chan, 1);
    WW(sp + 14, noErr);
    return sp + 14;
}
/* SndDisposeChannel(chan, quietNow): OSErr */
static ULONG T_SndDisposeChannel(Regs *r, ULONG sp)
{
    Chan *c = Find(RL(sp + 2), 0);
    if (c) {
        { static int n; if (n++ < 8) Log("SndDisposeChannel $%08lX quietNow %d%s\n", RL(sp + 2), RB(sp), c->dbh ? " (double buffer)" : ""); }
        if (!RB(sp)) WaitIdle(c, "SndDisposeChannel");             /* not quietNow: let it finish */
        StopSound(c);
        c->chan = 0;
        c->qh = c->qt = 0;
    }
    WW(sp + 6, noErr);
    return sp + 6;
}

/* SndPlay(chan, sndHdl, async): play the commands of a 'snd ' resource */
static ULONG T_SndPlay(Regs *r, ULONG sp)
{
    ULONG chan = RL(sp + 6), h = RL(sp + 2), p;
    int async = RB(sp), temp = 0;
    Chan *c;
    SoundOpen();
    if (!h || !(p = RL(h))) { WW(sp + 10, -201); return sp + 10; }     /* badFormat */
    if (!chan) {                                /* a temporary channel, played to the end */
        static ULONG tmp;
        if (!tmp) tmp = MMNewPtr(1060, 1);
        chan = tmp; temp = 1; async = 0;
    }
    c = Find(chan, 1);
    if (!c) { WW(sp + 10, noErr); return sp + 10; }
    QueueSnd(c, p);
    SoundPoll();
    if (!async) WaitIdle(c, "SndPlay");
    if (temp) c->chan = 0;
    WW(sp + 10, noErr);
    return sp + 10;
}
/* a phrase from the speech driver (speech.c), offset binary at the Mac Plus's 22254.5 Hz: back when it has played */
void SoundSpeech(UBYTE *data, ULONG len)
{
    static ULONG m;
    Chan *c;
    SoundOpen();
    if (!m && !(m = MMNewPtr(1060 + 22, 1))) return;
    if (!(c = Find(m, 1))) return;
    WL(m + 1060, (ULONG)data); WL(m + 1064, len); WL(m + 1068, 0x56EE8BA3); WB(m + 1081, 60);
    Exec(c, bufferCmd, 0, m + 1060, 0);
    WaitIdle(c, "speech");
    StopSound(c);                               /* (gives the sample back: a free channel is not looked at again) */
    c->chan = 0;
}
/* SndDoCommand(chan, cmd, noWait): OSErr - queued */
static ULONG T_SndDoCommand(Regs *r, ULONG sp)
{
    ULONG cmd = RL(sp + 2);
    Chan *c = Find(RL(sp + 6), 1);
    if (c && cmd) { QPush(c, RW(cmd), RW(cmd + 2), RL(cmd + 4)); SoundPoll(); }
    WW(sp + 10, noErr);
    return sp + 10;
}
/* SndDoImmediate(chan, cmd): OSErr - now, bypassing the queue */
static ULONG T_SndDoImmediate(Regs *r, ULONG sp)
{
    ULONG cmd = RL(sp);
    Chan *c = Find(RL(sp + 4), 1);
    if (c && cmd) { Exec(c, RW(cmd), RW(cmd + 2), RL(cmd + 4), 0); if (c->chan) QShow(c); }
    WW(sp + 8, noErr);
    return sp + 8;
}
/* SndControl(id, VAR cmd): OSErr */
static ULONG T_SndControl(Regs *r, ULONG sp) { WW(sp + 6, noErr); return sp + 6; }
static ULONG T_SysBeep(Regs *r, ULONG sp) { return sp + 2; }

/* ---- SndStartFilePlay: an AIFF / AIFF-C file (Colonization's music and sound effects) ---- */
extern UBYTE *FileLoadRef(WORD ref, LONG *len);
#define BE16(p) ((ULONG)(p)[0] << 8 | (p)[1])
#define BE32(p) ((ULONG)(p)[0] << 24 | (ULONG)(p)[1] << 16 | (ULONG)(p)[2] << 8 | (p)[3])

/* the completion routine: pascal (chan) */
static void FileDone(ULONG chan, ULONG fn)
{
    ULONG args[1];
    { static int n; if (n++ < 40) Log("SndStartFilePlay: chan $%08lX done, completion $%08lX\n", chan, fn); }
    args[0] = chan;
    Call68kStack(fn, (ULONG)args, 4);
}

/* load and start the file; an OSErr */
static WORD FilePlay(Chan *c, WORD ref, ULONG sel)
{
    LONG flen, pos;
    UBYTE *f = FileLoadRef(ref, &flen), *ssnd = 0;
    ULONG frames = 0, hz = 0, ctype = 0, slen = 0, bytes, fsz;
    int nch = 0, bits = 0, aifc;
    if (!f) return -43;                                         /* fnfErr */
    if (flen < 12 || BE32(f) != 0x464F524D || (BE32(f + 8) != 0x41494646 && BE32(f + 8) != 0x41494643)) {
        FreeVec(f); return -206;                                /* badFileFormat */
    }
    aifc = BE32(f + 8) == 0x41494643;
    for (pos = 12; pos + 8 <= flen; ) {
        ULONG id = BE32(f + pos), sz = BE32(f + pos + 4);
        UBYTE *d = f + pos + 8;
        if (sz > (ULONG)(flen - pos - 8)) sz = flen - pos - 8;
        if (id == 0x434F4D4D && sz >= 18) {                     /* COMM */
            int e = BE16(d + 8) & 0x7FFF, sh = 16383 + 31 - e;
            nch = BE16(d); frames = BE32(d + 2); bits = BE16(d + 6);
            hz = (sh >= 0 && sh < 32) ? BE32(d + 10) >> sh : 0;
            if (aifc && sz >= 22) ctype = BE32(d + 18);
        } else if (id == 0x53534E44 && sz >= 8) {              /* SSND: offset, blockSize, samples */
            ssnd = d + 8 + BE32(d);
            slen = sz - 8 - BE32(d);
        }
        pos += 8 + ((sz + 1) & ~1UL);
    }
    if (!ssnd || (nch != 1 && nch != 2) || (bits != 8 && bits != 16) || hz < 1000 ||
        (ctype && ctype != 0x4E4F4E45 /* NONE */ && ctype != 0x74776F73 /* twos */ && ctype != 0x736F7774 /* sowt */)) {
        if (NLog++ < 20) Log("SndStartFilePlay: %d channel(s) %d bits %ld Hz type $%08lX: not played\n", nch, bits, hz, ctype);
        FreeVec(f); return -206;
    }
    fsz = nch * (bits / 8);
    if ((ULONG)frames * fsz > slen) frames = slen / fsz;
    if (sel && RL(sel) == 0) {                                  /* AudioSelection in seconds (Fixed) */
        ULONG s0 = (ULONG)(((unsigned long long)RL(sel + 4) * hz) >> 16), s1 = (ULONG)(((unsigned long long)RL(sel + 8) * hz) >> 16);
        if (s1 > frames || s1 <= s0) s1 = frames;
        if (s0 >= s1) s0 = 0;
        ssnd += s0 * fsz; frames = s1 - s0;
    }
    bytes = frames * fsz;
    memmove(f, ssnd, bytes);                                    /* AIFF samples are signed already */
    if (ctype == 0x736F7774 && bits == 16) { ULONG i; for (i = 0; i + 1 < bytes; i += 2) { UBYTE t = f[i]; f[i] = f[i + 1]; f[i + 1] = t; } }
    StopSound(c);
    if (!frames) { FreeVec(f); return noErr; }
    c->buf = f;
    PlayBuf(c, frames, nch, bits, hz);
    { static int n; if (n++ < 8) Log("SndStartFilePlay: refnum %d, %d channel(s) %d bits %ld Hz, %ld frames\n", ref, nch, bits, hz, frames); }
    return noErr;
}

/* the commands of a 'snd ' resource onto the channel's queue */
static void QueueSnd(Chan *c, ULONG p)
{
    ULONG q;
    int n, i;
    if (RW(p) == 1) q = p + 4 + RW(p + 2) * 6;  /* format 1: modifiers, then commands */
    else if (RW(p) == 2) q = p + 4;
    else return;
    n = RW(q); q += 2;
    for (i = 0; i < n; i++, q += 8) {
        UWORD cmd = RW(q);
        ULONG p2 = RL(q + 4);
        if (cmd & 0x8000) p2 += p;
        QPush(c, cmd & 0x7FFF, RW(q + 2), p2);
    }
}

/* SndStartFilePlay(chan, fRefNum, resNum, bufferSize, theBuffer, theSelection, theCompletion, async): OSErr */
static WORD StartFilePlay(ULONG sp)
{
    ULONG chan = RL(sp + 22), done = RL(sp + 2), sel = RL(sp + 6);
    WORD ref = SW(sp + 20), resNum = SW(sp + 18), e = noErr;
    int async = RB(sp);
    Chan *c;
    { static int n; if (n++ < 40) Log("SndStartFilePlay chan $%08lX ref %d res %d buf %ld/$%08lX sel $%08lX done $%08lX async %d\n",
                                       chan, ref, resNum, RL(sp + 14), RL(sp + 10), sel, done, async); }
    SoundOpen();
    if (!chan) return -205;                                     /* badChannel: a channel is needed here */
    c = Find(chan, 1);
    if (!c) return -204;                                        /* resProblem */
    if (ref) e = FilePlay(c, ref, sel);
    else {
        MacHandle h = ResGet(0x736E6420 /* 'snd ' */, resNum, 0);
        if (!h || !RL(h)) return -192;                          /* resNotFound */
        StopSound(c);
        c->qh = c->qt = 0;
        QueueSnd(c, RL(h));
        SoundPoll();
    }
    if (e) return e;
    if (async && done) { if (c->playing) c->fileDone = done; else FileDone(chan, done); }
    else WaitIdle(c, "SndStartFilePlay");
    return noErr;
}

static ULONG T_SoundDispatch(Regs *r, ULONG sp)
{
    ULONG d0 = r->d[0], pop = ((d0 >> 24) & 0xFF) * 2;
    switch (d0 & 0x00FFFFFF) {
    case 0x000C0008: WL(sp, PpcOn ? 0x03108000 : 0x03018000); return sp;  /* SndSoundManagerVersion: 3.1; the 68k games were all tried with this 3.0.1 */
    case 0x00100008: {                                                  /* SndChannelStatus(chan, len, status) */
        ULONG st = RL(sp);
        int n = SW(sp + 4);
        Chan *c = Find(RL(sp + 6), 0);
        if (st && n > 0) memset((void *)st, 0, n);
        if (c) SoundPoll();
        if (st && n >= 13 && Busy(c)) {
            if ((LONG)(RL(LM_Ticks) - c->startTick) > 600) {
                static int said;
                if (said++ < 3) Log("SndChannelStatus: chan $%08lX busy for %ld ticks (playing %d, queue %d, end tick %ld, now %ld, file %d)\n",
                                    c->chan, (LONG)(RL(LM_Ticks) - c->startTick), c->playing, (c->qt - c->qh + QLEN) % QLEN, c->endTick, RL(LM_Ticks), c->fileDone != 0);
            }
            WL(st, c->startTick); WL(st + 8, RL(LM_Ticks));
            WB(st + 12, 1);                                             /* scChannelBusy */
            if (n >= 15 && c->paused) WB(st + 14, 1);                   /* scChannelPaused */
        }
        WW(sp + pop, noErr);
        return sp + pop;
    }
    case 0x00140008: {                                                  /* SndManagerStatus(len, status) */
        ULONG st = RL(sp);
        int n = SW(sp + 4), i, k = 0;
        for (i = 0; i < MAXCH; i++) if (Ch[i].chan) k++;
        if (st && n > 0) memset((void *)st, 0, n);
        if (st && n >= 2) WW(st, 4);                                    /* smMaxCPULoad */
        if (st && n >= 4) WW(st + 2, k);                                /* smNumChannels */
        WW(sp + pop, noErr);
        return sp + pop;
    }
    case 0x00000008: WW(sp + pop, StartFilePlay(sp)); return sp + pop;     /* SndStartFilePlay (13 words) */
    case 0x00040008: {                                                      /* SndPauseFilePlay(chan): toggles */
        Chan *c = Find(RL(sp), 0);
        WORD e = noErr;
        if (!c || !c->buf || !c->playing) ;                                 /* nothing playing */
        else if (!c->paused) {
            unsigned long long now = ProfNow();
            c->remainE = c->endE > now ? c->endE - now : 0;
            AHI_SetFreq(Idx(c), 0, Actrl, AHISF_IMM);
            c->paused = 1;
        } else {
            ULONG ef = EClockFreq();
            c->endE = ProfNow() + c->remainE;
            c->endLo = RL(LM_Ticks) + (ULONG)(c->remainE * 60 / ef);
            c->endLo = c->endLo ? c->endLo - 1 : 0;
            AHI_SetFreq(Idx(c), c->hz, Actrl, AHISF_IMM);
            c->paused = 0;
        }
        WW(sp + pop, e);
        return sp + pop;
    }
    case 0x00080008: {                                                      /* SndStopFilePlay(chan, quietNow) */
        Chan *c = Find(RL(sp + 2), 0);
        { static int n; if (n++ < 40) Log("SndStopFilePlay chan $%08lX quietNow %d: %s\n", RL(sp + 2), RB(sp), c && c->playing ? "playing" : "not playing"); }
        if (c) {
            if (!RB(sp) && !c->paused) WaitIdle(c, "SndStopFilePlay");
            StopSound(c);
        }
        WW(sp + pop, noErr);
        return sp + pop;
    }
    case 0x00180008: WW(RL(sp), 1); WW(sp + 4, noErr); return sp + 4;       /* SndGetSysBeepState(VAR state) */
    case 0x001C0008: WW(sp + 2, noErr); return sp + 2;                      /* SndSetSysBeepState(state) */
    case 0x00200008: {                                                      /* SndPlayDoubleBuffer(chan, paramPtr) */
        Chan *c;
        SoundOpen();
        c = Find(RL(sp + 4), 1);
        if (c && RL(sp)) DbStart(c, RL(sp));
        WW(sp + 8, noErr);
        return sp + 8;
    }
    case 0x00240018: case 0x002C0018: WL(RL(sp), 0x01000100); WW(sp + pop, noErr); return sp + pop;  /* Get volumes */
    case 0x00280018: case 0x00300018: WW(sp + pop, noErr); return sp + pop;                         /* Set volumes */
    case 0x00040018: WL(RL(sp), 20); WW(sp + pop, noErr); return sp + pop; /* GetSoundHeaderOffset */
    case 0x00000010: case 0x00000014: WL(sp, 0x03008000); return sp;    /* MACEVersion, SPBVersion */
    case 0x00480014: {
        /* SetupSndHeader(sndHandle, numChannels, sampleRate, sampleSize, compressionType, baseNote,
         * numBytes, VAR headerLen): a format 1 'snd ' with one bufferCmd, then a standard or extended
         * sound header for numBytes of samples that follow it. Warcraft II's movie player builds one
         * per audio chunk; answering it as "no sound input" left headerLen unset - the intro crash. */
        ULONG lenp = RL(sp), nbytes = RL(sp + 4), rate = RL(sp + 16), h = RL(sp + 22), p, hd;
        UWORD note = RW(sp + 8), ssize = RW(sp + 14), nch = RW(sp + 20);
        ULONG ctype = RL(sp + 10);
        int ext = nch != 1 || ssize != 8 || (ctype && ctype != 0x4E4F4E45 /* 'NONE' */ && ctype != 0x72617720 /* 'raw ' */);
        int hlen = 20 + (ext ? 64 : 22);
        static int said;
        if (!said++) Log("SetupSndHeader: %d channel(s), %d bits, rate $%08lX, type $%08lX, %ld bytes -> %s header\n",
                         nch, ssize, rate, ctype, nbytes, ext ? "extended" : "standard");
        if (h && (p = RL(h)) && MMGetHandleSize(h) >= hlen) {
            WW(p, 1); WW(p + 2, 1);                     /* format 1, one modifier */
            WW(p + 4, 5); WL(p + 6, nch == 2 ? 0xC0 : 0x80);   /* sampledSynth, initStereo/initMono */
            WW(p + 10, 1);                              /* one command */
            WW(p + 12, 0x8051); WW(p + 14, 0); WL(p + 16, 20);   /* bufferCmd, header at offset 20 */
            hd = p + 20;
            memset((void *)hd, 0, hlen - 20);
            WL(hd + 8, rate);
            WB(hd + 21, note ? note : 60);
            if (!ext) { WL(hd + 4, nbytes); WB(hd + 20, 0); }       /* stdSH: length */
            else {
                ULONG frame = nch * ((ssize + 7) / 8);
                WL(hd + 4, nch); WB(hd + 20, 0xFF);                 /* extSH: numChannels */
                WL(hd + 22, frame ? nbytes / frame : nbytes);       /* numFrames */
                WW(hd + 48, ssize);
            }
        }
        if (lenp) WW(lenp, hlen);
        WW(sp + pop, noErr);
        return sp + pop;
    }
    }
    if (d0 == 0x060C0018) {
        /* UnsignedFixedMulDiv(value, multiplier, divisor): UnsignedFixed (Sound Manager 3.1; X-Wing
         * scales sample rates with it) */
        ULONG dv = RL(sp), mu = RL(sp + 4), va = RL(sp + 8), res = 0xFFFFFFFF;
        if (dv) {
            unsigned long long q = (unsigned long long)va * mu / dv;
            if (q <= 0xFFFFFFFFULL) res = (ULONG)q;
        }
        WL(sp + 12, res);
        return sp + 12;
    }
    if ((d0 & 0xFFFF) == 0x0014) {
        /* the Sound Input Manager (SPBGetIndexedDevice, SPBOpenDevice, SndRecord, ...): no input
         * device. Answering noErr made Warcraft II list devices 1, 2, 3 ... for ever. */
        static int said;
        if (!said++) Log("SoundDispatch $%08lX: sound input, none here (siBadSoundInDevice)\n", d0);
        if (pop < 64) WW(sp + pop, -221);
        return sp + pop;
    }
    {
        static int n;
        if (n++ < 16) Log("SoundDispatch $%08lX: not implemented, noErr\n", d0);
    }
    if (pop < 64) WW(sp + pop, noErr);
    return sp + pop;
}

/* ---- the Mac Plus sound hardware: a program that fills the sound buffer at SoundBase itself (Lemmings'
 * music driver, a VBL task) ----
 * On the Mac the hardware plays one sample per scan line from the high byte of each of 370 words, 60
 * times a second (22.2 kHz, offset binary); the program refills it every VBL. Here SoundBase is dummy
 * memory (main.c). After each Mac tick's VBL tasks, SoundHWTick takes the samples the program wrote and
 * appends them to a looping AHI sound on a channel of its own (channel MAXCH, sound slot 2*MAXCH), a few
 * ticks ahead of where AHI plays. Which bytes the program fills is found out first: the buffer is
 * filled with a marker and the changed even offsets of HWLEARN ticks give the range. */
#define HWRING 32768                    /* samples in the looping AHI sound (1.5 s) */
#define HWLEARN 20
#define HWMARK 0x5A
static UBYTE *HwRing;
static int HwState;                     /* 0 = marker not yet set, 1 = learning, 2 = playing, 3 = off */
static int HwLo = 0x7FFF, HwHi = -1, HwTicks, HwN;
static ULONG HwWp, HwRate;
static int HwPre = 4;                   /* ticks the write position is put ahead of AHI: grows when it ran dry */
static ULONG HwDry;
int SoundHWActive(void) { return HwState == 2; }
static unsigned long long HwT0;
void SoundHWTick(void)
{
    ULONG sb = RL(0x266);
    int i;
    { extern int SpeechOn; if (SpeechOn) return; }          /* (the driver's own buffer is at SoundBase) */
    if (!sb || HwState == 3) return;
    if (HwState == 0) { memset((void *)sb, HWMARK, 0x400); HwState = 1; return; }
    if (HwState == 1) {
        int any = 0;
        for (i = 0; i < 0x400; i += 2) if (RB(sb + i) != HWMARK) { any = 1; if (i < HwLo) HwLo = i; if (i > HwHi) HwHi = i; }
        memset((void *)sb, HWMARK, 0x400);
        if (!any) return;                                   /* the program does not use it (yet) */
        if (++HwTicks < HWLEARN) return;
        HwN = (HwHi - HwLo) / 2 + 1;
        HwRate = HwN * 60;                                  /* Ticks here are 60 a second */
        SoundOpen();
        if (!AhiOK || HwN < 16 || !(HwRing = AllocVec(HWRING, MEMF_PUBLIC | MEMF_CLEAR))) { HwState = 3; return; }
        {
            struct AHISampleInfo si;
            si.ahisi_Type = AHIST_M8S;
            si.ahisi_Address = HwRing;
            si.ahisi_Length = HWRING;
            if (AHI_LoadSound(2 * MAXCH, AHIST_DYNAMICSAMPLE, &si, Actrl)) {
                Log("sound: AHI_LoadSound (sound buffer) failed\n");
                FreeVec(HwRing); HwRing = 0; HwState = 3; return;
            }
        }
        AHI_SetFreq(MAXCH, HwRate, Actrl, AHISF_IMM);
        LoudHw = 1; Loudness();
        AHI_SetVol(MAXCH, 0x10000, 0x8000, Actrl, AHISF_IMM);
        AHI_SetSound(MAXCH, 2 * MAXCH, 0, 0, Actrl, AHISF_IMM);   /* loops */
        HwT0 = ProfNow();
        HwWp = HwPre * HwN;
        HwState = 2;
        Log("sound: the program fills the Mac sound buffer itself (SoundBase+$%X..$%X, %d samples a tick): played at %lu Hz\n",
            HwLo, HwHi, HwN, HwRate);
        return;
    }
    {   /* playing: this tick's samples go in at the write position, which stays HwPre ticks or more
         * ahead of where AHI plays. The ticks do not come evenly: while the program sits in one long
         * Toolbox call (Gauntlet's "Level 1" copies the whole screen to and fro) none come, and then
         * up to 16 at once (VBLRun). When AHI got past the write position the reserve was too small:
         * it grows, to at most 16 ticks (0.27 s). Everything behind the samples is silence, so a
         * longer stop gives a pause and not the same half second of sound over and over. */
        static ULONG ef;
        ULONG pp, ahead, w;
        int off, quiet = 1;
        if (!ef) ef = EClockFreq();
        pp = (ULONG)(((ProfNow() - HwT0) * HwRate / ef) % HWRING);
        ahead = (HwWp + HWRING - pp) % HWRING;
        if (ahead < (ULONG)HwN || ahead > (ULONG)(40 * HwN)) {
            if (HwPre < 16) HwPre += 4;
            HwDry++;
            memset(HwRing, 0, HWRING);
            HwWp = (pp + HwPre * HwN) % HWRING;
            ahead = HwPre * HwN;
        }
        off = (RB(RL(0x1D4)) & 0x80) != 0;                  /* VIA vBufB bit 7 set: sound off */
        if (!off) {
            UBYTE s0 = RB(sb + HwLo);
            for (i = 1; i < HwN && quiet; i++) if (RB(sb + HwLo + 2 * i) != s0) quiet = 0;
        }
        /* a tick of silence is left out while the reserve is larger than wanted (after a burst of
         * late ticks): the sound comes back in step with the picture */
        if (quiet && ahead > (ULONG)((HwPre + 2) * HwN)) return;
        w = HwWp;
        if (off) {
            for (i = 0; i < HwN; i++) { HwRing[w] = 0; w = (w + 1) % HWRING; }
        } else
            for (i = 0; i < HwN; i++) { HwRing[w] = RB(sb + HwLo + 2 * i) ^ 0x80; w = (w + 1) % HWRING; }
        HwWp = w;
        w = (w + 43 * HwN) % HWRING;                        /* the 44 ticks after the samples stay silent */
        for (i = 0; i < HwN; i++) { HwRing[w] = 0; w = (w + 1) % HWRING; }
    }
}

/* ---- the Sound Driver (.Sound, refnum -4): how programs made sound before the Sound Manager ----
 * PBWrite hands it a synthesizer record: mode word, then for the free-form synthesizer (mode 0) a
 * Fixed count (wave bytes per output sample) and the wave bytes, for the square-wave synthesizer
 * (mode -1) triplets of count, amplitude and duration in ticks. The real driver puts 370 samples into
 * the Mac sound buffer at every vertical retrace and counts ioActCount up as it goes; a program's own
 * VBL task may watch that and swap ioBuffer and ioReqCount under it to chain sounds (Gauntlet does,
 * with a VBL routine it assembles at run time). So the same is done here, once a tick before the VBL
 * tasks, and SoundHWTick plays what lands in the buffer. */
static ULONG DrvPb, DrvFrac, DrvSqAcc;
static int DrvUsed, DrvSqHi, DrvSqTicks, DrvFtOn;
static ULONG DrvFt[4];
static void DrvDone(ULONG pb, WORD err)
{
    ULONG comp = RL(pb + 12);
    WW(pb + 16, err);
    if (DrvPb == pb) DrvPb = 0;
    if (comp && err == noErr) { extern ULONG Call68k(ULONG addr, ULONG a0, ULONG a1, ULONG d0); Call68k(comp, pb, 0, 0); }
}
int SoundDrvWrite(ULONG pb, int async)
{
    if (!RL(0x266)) { WW(pb + 16, noErr); return noErr; }
    if (!DrvUsed) { DrvUsed = 1; Log("sound: the program uses the Sound Driver (.Sound)\n"); }
    if (DrvPb && DrvPb != pb) WW(DrvPb + 16, noErr);        /* one at a time: the new one takes over */
    WL(pb + 40, 0);
    WW(pb + 16, 1);                                         /* in progress */
    DrvPb = pb; DrvFrac = 0; DrvSqAcc = 0; DrvSqHi = 0; DrvSqTicks = 0; DrvFtOn = 0;
    if (!async) {                                           /* synchronous: back when it has played */
        extern void TimeRun(void); extern void TimeCheck(void);
        int guard = 0;
        /* (until ioResult says done: a free-form request that ran out stays the current one, see SoundDrvTick) */
        while (DrvPb == pb && SW(pb + 16) > 0 && guard++ < 3000) { Delay(1); TimeRun(); TimeCheck(); }
        if (DrvPb == pb) { DrvPb = 0; WW(pb + 16, noErr); }
    }
    return noErr;
}
void SoundDrvKill(void)
{
    if (DrvPb) { WW(DrvPb + 16, -27); DrvPb = 0; }           /* abortErr */
}
void SoundDrvTick(void)
{
    UBYTE *sb = (UBYTE *)RL(0x266);
    ULONG pb = DrvPb, buf, req, i;
    { extern int SpeechOn; if (SpeechOn) return; }
    if (!sb || !DrvUsed) return;
    if (!pb) { for (i = 0; i < 370; i++) sb[2 * i] = 0x80; return; }     /* silence */
    buf = RL(pb + 32); req = RL(pb + 36);
    if (!buf || req < 6) { for (i = 0; i < 370; i++) sb[2 * i] = 0x80; DrvDone(pb, noErr); return; }
    if (SW(buf) == 0) {                                     /* free-form: ioActCount counts wave bytes */
        ULONG cnt = RL(buf + 2), n = req - 6, pos = RL(pb + 40);
        /* out of samples: silence, and the request is reported done once - but it is still looked at
         * every tick. Gauntlet writes one request and then keeps it going for good from its VBL task,
         * which puts the next buffer and length into the parameter block and clears ioActCount, at
         * times a tick after the samples ran out. */
        if (pos >= n) {
            for (i = 0; i < 370; i++) sb[2 * i] = 0x80;
            if (SW(pb + 16) > 0) { ULONG comp = RL(pb + 12); WW(pb + 16, noErr); if (comp) { extern ULONG Call68k(ULONG addr, ULONG a0, ULONG a1, ULONG d0); Call68k(comp, pb, 0, 0); } }
            return;
        }
        for (i = 0; i < 370; i++) {
            sb[2 * i] = pos < n ? RB(buf + 6 + pos) : 0x80;
            DrvFrac += cnt; pos += DrvFrac >> 16; DrvFrac &= 0xFFFF;
        }
        if (pos > n) pos = n;
        WL(pb + 40, pos);
    } else if (SW(buf) == -1) {                             /* square wave: 783360 / count Hz */
        ULONG pos = RL(pb + 40), t = buf + 2 + pos, cnt, amp;
        if (pos + 6 > req - 2 || !RW(t)) { for (i = 0; i < 370; i++) sb[2 * i] = 0x80; DrvDone(pb, noErr); return; }
        cnt = RW(t); amp = RW(t + 2) & 0xFF;
        if (!DrvSqTicks) DrvSqTicks = RW(t + 4) ? RW(t + 4) : 1;
        for (i = 0; i < 370; i++) {                         /* a half wave lasts count / 70.4 samples */
            DrvSqAcc += 18022;
            if (DrvSqAcc >= cnt * 256) { DrvSqAcc -= cnt * 256; DrvSqHi ^= 1; }
            sb[2 * i] = DrvSqHi ? 0x80 + amp / 2 : 0x80 - amp / 2;
        }
        if (!--DrvSqTicks) WL(pb + 40, pos + 6);
    } else if (SW(buf) == 1 && RL(buf + 2)) {
        /* four-tone (Defender of the Crown's music): the record holds a duration in ticks, then for
         * each of four voices a Fixed step through its 256-byte wave and a start phase, then the four
         * wave pointers. The program changes rates and duration while it plays, so all of it is
         * read anew every tick; the voices are averaged. */
        ULONG rec = RL(buf + 2), rate[4], wave[4];
        UWORD dur = RW(rec);                                /* unsigned: Defender of the Crown gives $FFFF and
                                                             * changes the rates as its tune goes */
        int v;
        if (!dur) { for (i = 0; i < 370; i++) sb[2 * i] = 0x80; DrvDone(pb, noErr); return; }
        if (!DrvFtOn) { for (v = 0; v < 4; v++) DrvFt[v] = (RL(rec + 6 + 8 * v) & 0xFF) << 16; DrvFtOn = 1; }
        for (v = 0; v < 4; v++) { rate[v] = RL(rec + 2 + 8 * v); wave[v] = RL(rec + 34 + 4 * v); }
        for (i = 0; i < 370; i++) {
            ULONG sum = 0;
            for (v = 0; v < 4; v++) {
                sum += wave[v] ? RB(wave[v] + ((DrvFt[v] >> 16) & 0xFF)) : 0x80;
                DrvFt[v] += rate[v];
            }
            sb[2 * i] = (UBYTE)(sum >> 2);
        }
        WW(rec, dur - 1);
    } else {
        static int said;
        if (!said++) Log("sound: Sound Driver synthesizer mode %d: not played\n", SW(buf));
        for (i = 0; i < 370; i++) sb[2 * i] = 0x80;
        DrvDone(pb, noErr);
    }
}

/* ---- music (music.c) ---- its ring loops on the channel of the Mac sound buffer, which a program that
 * plays QuickTime movies does not fill itself */
static int MusOn, MusLoaded;
int SoundMusicStart(WORD *ring, ULONG frames, ULONG hz)
{
    SoundOpen();
    if (!AhiOK || HwState == 2) return 0;
    HwState = 3;
    if (!MusLoaded) {
        struct AHISampleInfo si;
        si.ahisi_Type = AHIST_M16S;
        si.ahisi_Address = ring;
        si.ahisi_Length = frames;
        if (AHI_LoadSound(2 * MAXCH, AHIST_DYNAMICSAMPLE, &si, Actrl)) { Log("music: AHI_LoadSound failed\n"); return 0; }
        MusLoaded = 1;
    }
    LoudMus = 1; Loudness();
    {   /* the same sound at the same place on all of them: they must start in the same mixing pass */
        int i;
        Disable();
        for (i = 0; i < MUSCH; i++) {
            AHI_SetFreq(MAXCH + i, hz, Actrl, AHISF_IMM);
            AHI_SetSound(MAXCH + i, 2 * MAXCH, 0, 0, Actrl, AHISF_IMM);     /* loops */
        }
        Enable();
    }
    MusOn = 1;
    return 1;
}
void SoundMusicVol(int v)               /* 0 to 256 */
{
    int i;
    if (MusOn) for (i = 0; i < MUSCH; i++) AHI_SetVol(MAXCH + i, v > 256 ? 0x10000 : (ULONG)v << 8, 0x8000, Actrl, AHISF_IMM);
}
void SoundMusicStop(void)
{
    int i;
    if (MusOn) for (i = 0; i < MUSCH; i++) AHI_SetSound(MAXCH + i, AHI_NOSOUND, 0, 0, Actrl, AHISF_IMM);
    MusOn = 0;
}

void SoundCleanup(void)
{
    { extern void SpeechCleanup(void); SpeechCleanup(); }
    int i;
    if (StatN[0] + StatN[1] + StatN[2] + StatN[3]) Log("sound: played %lu mono 8 bit, %lu mono 16, %lu stereo 8, %lu stereo 16; %lu frames, loudest %d of 128, %lu silent\n",
        StatN[0], StatN[1], StatN[2], StatN[3], StatFrames, StatPeak, StatSilent);
    if (ChainN) Log("sound: %lu pieces followed without a gap, %lu came too late for that (asked for %lu ms ahead)\n", ChainN, ChainMiss, ChainLead);
    if (GapN[0] + GapN[1] + GapN[2] + GapN[3] + CutN) Log("sound: stereo pieces in a row: %lu less than 1 ms apart, %lu 1-5 ms, %lu 5-20 ms, %lu longer, longest %lu.%lu ms; %lu cut short, by %lu.%lu ms at most\n",
        GapN[0], GapN[1], GapN[2], GapN[3], GapMax / 10, GapMax % 10, CutN, CutMax / 10, CutMax % 10);
    StatN[0] = StatN[1] = StatN[2] = StatN[3] = 0;
    if (HwDry) Log("sound: the Mac sound buffer ran dry %lu times (reserve now %d ticks)\n", HwDry, HwPre);
    if (HwRing) {
        if (AhiOK) { AHI_SetSound(MAXCH, AHI_NOSOUND, 0, 0, Actrl, AHISF_IMM); AHI_UnloadSound(2 * MAXCH, Actrl); }
        FreeVec(HwRing); HwRing = 0;
    }
    if (MusLoaded) { SoundMusicStop(); AHI_UnloadSound(2 * MAXCH, Actrl); MusLoaded = 0; }
    for (i = 0; i < MAXCH; i++) if (Ch[i].chan) { StopSound(&Ch[i]); Ch[i].chan = 0; }
    if (Actrl) { AHI_ControlAudio(Actrl, AHIC_Play, FALSE, TAG_DONE); AHI_FreeAudio(Actrl); }
    Actrl = 0;
    if (AHIBase) CloseDevice((struct IORequest *)AhiIO);
    AHIBase = 0;
    AhiOK = 0;
    if (AhiIO) DeleteIORequest((struct IORequest *)AhiIO);
    AhiIO = 0;
    if (AhiPort) DeleteMsgPort(AhiPort);
    AhiPort = 0;
}

void SoundInstallTraps(void)
{
    SetTB(0xA807, T_SndNewChannel);
    SetTB(0xA801, T_SndDisposeChannel);
    SetTB(0xA805, T_SndPlay);
    SetTB(0xA803, T_SndDoCommand);
    SetTB(0xA804, T_SndDoImmediate);
    SetTB(0xA806, T_SndControl);
    SetTB(0xA9C8, T_SysBeep);
    SetTB(0xA800, T_SoundDispatch);
}
