/* sense.h: the world-reading layer in C (sense.so), shared by sense.c and the host test.
   Every buffer that crosses to JS is laid out here; the offsets are pinned by _Static_assert below. */
#ifndef SENSE_H
#define SENSE_H
#include <stdint.h>
#include <stddef.h>

#define SN_VER 1   /* SnInit.ver must match */

/* table and buffer limits (powers of two where marked); the host test may shrink them with -D */
#ifndef OBJN
#define OBJN 16384        /* object table cells (power of two) */
#endif
#ifndef COINN
#define COINN 16384       /* coin table cells (power of two) */
#endif
#ifndef NAMEN
#define NAMEN 2048        /* names */
#endif
#ifndef NAMEPOOL
#define NAMEPOOL 65536    /* UTF-16 units of name text (128 KB) */
#endif
#ifndef MTN
#define MTN 256           /* moving trains */
#endif
#ifndef EVN
#define EVN 1024          /* events per call */
#endif
#ifndef EVRES
#define EVRES 64          /* of EVN, kept for mtnew, mtfree, ovf, lerr, alias */
#endif
#ifndef SCRN
#define SCRN 256          /* temporary records when a table has no free cell */
#endif
#define LISTN (OBJN + SCRN)
#define EXTN 1024         /* extOf slots (extId 1..EXTN-1; 0 = none) */
#define SN_NAMEPART 255   /* longer parent or name parts bypass the name table */
#define SN_MAXB 1024      /* caps for SnInit.maxB / maxR / maxC */
#define SN_MAXR 64
#define SN_MAXC 1024
#define SN_CNS 7          /* floats per cn item */

/* ---- game calls (AAPCS64; mi = MethodInfo*, always 0) */
typedef struct { float x, y, z; } SnV3;
typedef struct { float x, y, z, w; } SnQ4;
typedef int      (*SnOverlap6Fn)(SnV3 center, SnV3 half, void *arr, SnQ4 rot, int mask, int qti, void *mi);
typedef int      (*SnOverlap5Fn)(SnV3 center, SnV3 half, void *arr, SnQ4 rot, int mask, void *mi);
typedef void     (*SnBoundsFn)(void *collider, float *b6, void *mi);    /* Collider.get_bounds_Injected: center xyz, extents xyz */
typedef void    *(*SnObjFn)(void *self, void *mi);                      /* get_gameObject, get_transform, get_parent, Object.get_name */
typedef void     (*SnPosFn)(void *transform, float *v3, void *mi);      /* Transform.get_position_Injected */
typedef int      (*SnLayerFn)(void *go, void *mi);                      /* GameObject.get_layer */
typedef void    *(*SnGcipFn)(void *go, void *type, void *mi);           /* GameObject.GetComponentInParent(Type) */
typedef uint32_t (*SnGchNewFn)(void *obj, int pinned);                  /* il2cpp_gchandle_new */
typedef void     (*SnGchFreeFn)(uint32_t handle);                       /* il2cpp_gchandle_free */
typedef int      (*SnClockFn)(int clk, void *ts);                       /* clock_gettime(CLOCK_MONOTONIC = 1, {int64 s, ns}) */
/* JS callbacks (NativeCallback). name_cb: once per new name (nameId >= 0) or per object when the name table is full or a part
   is longer than SN_NAMEPART (nameId -1); par/name point at the live strings' UTF-16 (never 0; length 0 = ""). Returns the flags below.
   obj_cb: per new object whose name has SN_NF_NOTIFY. */
typedef int      (*SnNameCb)(const uint16_t *par, int parLen, const uint16_t *name, int nameLen, int L, void *collider, void *go, int nameId);
typedef void     (*SnObjCb)(void *collider, void *go, int jid);

/* name_cb flags: ramp 1, skip 2, notify 4, w (0 coin, 1 item, 2 token) << 3, extId (< EXTN) << 8, jid (< 8192) << 18. Negative: none, jid 8191 */
#define SN_NF_RAMP 1
#define SN_NF_SKIP 2
#define SN_NF_NOTIFY 4
#define SN_NF_W(f) (((f) >> 3) & 3)
#define SN_NF_EXT(f) (((f) >> 8) & 1023)
#define SN_NF_JID(f) (((f) >> 18) & 8191)

/* ---- sn_init input, filled by JS; copied, not kept */
typedef struct SnInit {
    SnOverlap6Fn overlap6;    /* +0   Physics.OverlapBoxNonAlloc, 6 args (0 allowed when has6 = 0) */
    SnOverlap5Fn overlap5;    /* +8   5 args */
    SnBoundsFn   getBounds;   /* +16  Collider.get_bounds_Injected */
    SnObjFn      getGameObject; /* +24 Component.get_gameObject */
    SnObjFn      getTransform;  /* +32 Component.get_transform */
    SnPosFn      getPosition;   /* +40 Transform.get_position_Injected */
    SnObjFn      getParent;   /* +48  Transform.get_parent */
    SnObjFn      getName;     /* +56  Object.get_name */
    SnLayerFn    getLayer;    /* +64  GameObject.get_layer */
    SnGcipFn     gcip;        /* +72  GameObject.GetComponentInParent(Type) */
    SnGchNewFn   gchNew;      /* +80 */
    SnGchFreeFn  gchFree;     /* +88 */
    SnClockFn    clock;       /* +96  0 = no timing */
    SnNameCb     nameCb;      /* +104 */
    SnObjCb      objCb;       /* +112 */
    void  *arr;               /* +120 pinned Collider[] (Il2CppArray: +0x18 length, +0x20 items) */
    void  *mtType;            /* +128 System.Type of MovingTrain (pinned by JS) */
    float *bxMem;             /* +136 maxB * 8 floats */
    float *rpMem;             /* +144 maxR * 4 floats */
    float *cnMem;             /* +152 maxC * 7 floats */
    int32_t arrN;             /* +160 ARRN */
    int32_t has6;             /* +164 */
    int32_t qti;              /* +168 QueryTriggerInteraction for overlap6 */
    int32_t obstMask;         /* +172 OBST_MASK */
    int32_t maxB, maxR, maxC, cns;  /* +176 +180 +184 +188 */
    int32_t stateSize;        /* +192 bytes allocated for SnState */
    int32_t ver;              /* +196 SN_VER */
} SnInit;                     /* 200 bytes */

/* sn_init results */
#define SN_EOK 0
#define SN_ESIZE -1     /* stateSize < sn_state_size() */
#define SN_EVER -2      /* ver != SN_VER */
#define SN_EFN -3       /* a required pointer is 0 */
#define SN_ELIM -4      /* maxB/maxR/maxC/cns/arrN out of the caps */
#define SN_EARR -5      /* arr length (+0x18) != arrN */

/* ---- sn_sense out */
typedef struct SnSenseOut { int32_t nb, nr, far, dropB; float maxAhead; } SnSenseOut;   /* 20 bytes */

/* ---- coin list (sn_coinlist), sn_coins' return = count */
typedef struct SnCoinOut {
    double z, x, y, dr;       /* +0 +8 +16 +24 */
    void *key;                /* +32 collider */
    int32_t l;                /* +40 lane 0..2 + 8 * w */
    int32_t mt;               /* +44 train id (sn_mt), -1 none */
    int32_t ds;               /* +48 1 true, 0 false, -1 undefined */
    int32_t jid;              /* +52 JS name index (JS takes nm = n.split("/")[1]) */
    float hy, hx;             /* +56 +60 */
} SnCoinOut;

/* ---- sn_mt out */
typedef struct SnMtOut { double d; int32_t sh; float s; } SnMtOut;   /* +0 d, +8 sh, +12 s */

/* ---- sn_state: values JS uses directly */
typedef struct SnPub { int32_t cextN; float coinHalfW; int32_t clistN, nb; } SnPub;

/* ---- sn_stats: per-frame counters (reset when sn_sense / sn_coins see a new frame) and table fill */
typedef struct SnStats {
    int32_t frame;            /* +0  frame the counters belong to */
    int32_t sq, sr, sb, so, sn, sp, sg, sd;   /* +4..+32 queries, colliders returned, bounds reads, new objects, new names, position reads, GetComponentInParent, dead */
    int32_t sus, cus, qus;    /* +36 +40 +44 microseconds: sn_sense, sn_coins, queries (0 without clock) */
    int32_t evLost;           /* +48 events lost in the last call that filled the event buffer */
    int32_t objUsed, coinUsed, names, poolUsed, trains, scrO;   /* +52..+72 */
    int32_t aliasN, rebuildO, rebuildC;   /* +76 +80 +84 session totals */
} SnStats;                    /* 88 bytes */

/* ---- events (sn_events): kind, JS name index (-1 none), frame, ints, doubles */
typedef struct SnEvent { int32_t kind, jid, f, i[6], pad; double d[10]; } SnEvent;   /* 120 bytes: d at +40 */
enum {
    SN_EV_BBAD = 1,   /* jid n; i0 tries, i1 ok; d0 x0, d1 x1, d2 y0, d3 y1, d4 z0-pz, d5 z1-pz */
    SN_EV_BMOVE,      /* 2 jid n; i0 L; d0 dzc, d1 dy, d2 y0, d3 y1, d4 z0-pz, d5 z1-pz */
    SN_EV_RAMPB,      /* 3 jid n; d0 x0, d1 x1, d2 y0, d3 y1, d4 len (JS dedups by rampSeen[n]) */
    SN_EV_CSTALE,     /* 4 jid (JS sends nm); d0 x, d1 y, d2 dz, d3 train s or 0 */
    SN_EV_CPOS,       /* 5 jid n; i0 bad; d0..2 bounds x, y, z-pz; d3..5 transform x, y, z-pz */
    SN_EV_COFF,       /* 6 jid n; d0 x, d1 y, d2 dz */
    SN_EV_CEXT,       /* 7 d0 hx, d1 hy, d2 hz, d3 max (coinHalfW) */
    SN_EV_MTNEW,      /* 8 jid n (JS sends mtrain); i0 train id, i1 show; d0 speed, d1 wagons, d2 dist */
    SN_EV_MTCOIN,     /* 9 d0 s, d1 pred, d2 read, d3 d */
    SN_EV_NM,         /* 10 jid n; i0 22; d0 x, d1 y, d2 dz, d3 hy (JS dedups by seenNm) */
    SN_EV_OVF,        /* 11 i0 what (SN_OVF_*), i1 k (times in this call), i2 depth, i3 lost (query: 0/1; SN*: count), i4 q (0 near, 1 far, 2 coins); d0 zA, d1 zB, d2 range */
    SN_EV_LERR,       /* 12 i0 key (SN_LERR_*), i1 detail; d0 value */
    SN_EV_ALIAS,      /* 13 jid old; i0 0 object / 1 coin; d0 key, d1 old native, d2 new native */
    SN_EV_MTFREE      /* 14 i0 train id; d0 train pointer, d1 last use tick */
};
enum { SN_OVF_QUERY = 1, SN_OVF_MAXC, SN_OVF_SNOBJ, SN_OVF_SNCOIN, SN_OVF_SNLIST };
enum { SN_LERR_NAME = 1 /* "senseName", i1 length */, SN_LERR_NAMES /* "senseNames" */, SN_LERR_TRAINS /* "senseTrains" */, SN_LERR_MTSPEED /* "MovingTrain._speed", "read " + d0 */ };

/* ---- sn_probe: out = SnProbeHdr, then records (step 1: SN_PROBE_K SnProbeObj, 2: SN_PROBE_K pointers, 3: SN_PROBE_CK SnProbeCoin) */
#define SN_PROBE_OBJ 1    /* overlap(pz, -40, 360, obstMask) */
#define SN_PROBE_L13 2    /* overlap(pz, 0, range, 1 << 13) */
#define SN_PROBE_COIN 3   /* overlap(pz, 0, range, 1 << 22) */
#define SN_PROBE_K 8
#define SN_PROBE_CK 4
#define SN_PROBE_NAME 512
typedef struct SnProbeHdr { int32_t n, cnt, err, step; } SnProbeHdr;   /* records at +16 */
typedef struct SnProbeObj {
    void *ptr;                /* +0 */
    double b[6];              /* +8 x0, x1, y0, y1, z0, z1 (as readBounds) */
    int32_t L, parLen, nameLen, alive;   /* +56 +60 +64 +68; alive 1, 0 collider dead, -1 GameObject/Transform/parent dead */
    uint16_t par[SN_PROBE_NAME], name[SN_PROBE_NAME];   /* +72 +1096 */
} SnProbeObj;                 /* 2120 bytes */
typedef struct SnProbeCoin { void *ptr, *train; double pos[3]; int32_t alive, pad; } SnProbeCoin;   /* 48 bytes: +8 train, +16 pos */
#define SN_PROBE_OUT (16 + SN_PROBE_K * 2120)
/* sn_probe results (also in hdr.err) */
#define SN_PERR_STEP -1   /* unknown step */
#define SN_PERR_NAME -2   /* a string length outside 0..SN_PROBE_NAME */

typedef struct SnState SnState;

int   sn_state_size(void);
int   sn_init(SnState *S, const SnInit *in);
void  sn_set_has6(SnState *S, int has6);
int   sn_probe(SnState *S, double pz, double range, int step, void *out);
int   sn_sense(SnState *S, double pz, double range, int frame, int forceFar, void *out);
int   sn_coins(SnState *S, double pz, double range, int frame);
int   sn_cn(SnState *S, double pz, int frame);
int   sn_mt(SnState *S, int mt, int frame, void *out);
int   sn_box_of_go(SnState *S, void *go);
void  sn_shift(SnState *S, double sh);
void  sn_reset(SnState *S);
void *sn_events(SnState *S, int *n);
void *sn_coinlist(SnState *S);
void *sn_stats(SnState *S);
void *sn_state(SnState *S);

_Static_assert(sizeof(void *) == 8, "64-bit only");
_Static_assert(sizeof(SnInit) == 200 && offsetof(SnInit, arr) == 120 && offsetof(SnInit, arrN) == 160 && offsetof(SnInit, ver) == 196, "SnInit layout");
_Static_assert(sizeof(SnSenseOut) == 20, "SnSenseOut");
_Static_assert(sizeof(SnCoinOut) == 64 && offsetof(SnCoinOut, key) == 32 && offsetof(SnCoinOut, l) == 40 && offsetof(SnCoinOut, hy) == 56, "SnCoinOut");
_Static_assert(sizeof(SnMtOut) == 16, "SnMtOut");
_Static_assert(sizeof(SnPub) == 16, "SnPub");
_Static_assert(sizeof(SnStats) == 88, "SnStats");
_Static_assert(sizeof(SnEvent) == 120 && offsetof(SnEvent, d) == 40, "SnEvent");
_Static_assert(sizeof(SnProbeObj) == 2120 && offsetof(SnProbeObj, par) == 72 && offsetof(SnProbeObj, name) == 1096, "SnProbeObj");
_Static_assert(sizeof(SnProbeCoin) == 48, "SnProbeCoin");
_Static_assert((OBJN & (OBJN - 1)) == 0 && (COINN & (COINN - 1)) == 0, "tables: powers of two");
#endif
