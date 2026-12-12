/* sense.c: the world-reading layer of bot.ts (sense, take, entOf, readBounds, overlapEach, senseCoins, mtFor/mtDist/zNow,
   farList/farAt, cache/coinCache/extOf, bxGo) in C. Freestanding: no libc, no static data; all state in SnState, memory from
   the caller. The game is called through the addresses in SnInit; the host test passes its own functions. */
#include "sense.h"

#define FLOOR(x) __builtin_floor(x)
#define FABS(x) __builtin_fabs(x)
#define JSROUND(x) FLOOR((x) + 0.5)        /* Math.round */
#define CPTR(o) (*(void *const *)((const char *)(o) + 0x10))   /* UnityEngine.Object.m_CachedPtr */
#define NAMEH (2 * NAMEN)

typedef struct SnObj {
    void *key, *native, *go;
    double x0, x1, y0, y1, z0, z1;
    int32_t f, seen, inFar, hit;
    int32_t nameId, jid, L, tfar;      /* tfar: farGen of the farList a temporary record is in (-1 none) */
    uint8_t ramp, skip, notify, zero, named, used, rampLogged, pad;
} SnObj;
typedef struct SnCoin {
    void *key, *native;
    double x, y, z, dr, hy, hx;
    int32_t f, hit, mt, nameId, jid, w, extId, seenK;
    uint8_t used, valid, named, ds, nmLogged, notify, pad[2];
} SnCoin;
typedef struct SnName {
    uint32_t h; int32_t off, parLen, nameLen, L, jid, extId;
    uint8_t ramp, skip, notify, w, coinLogged, rampLogged, pad[2];
} SnName;
typedef struct SnTrain { void *p; double d; uint32_t gch; int32_t id, f, lastUse, sh, used; float s; int32_t pad; } SnTrain;
typedef struct SnExt { double hy, hx; int32_t set, pad; } SnExt;
typedef struct SnPlat { double x0, x1, y0, y1, z0, z1; void *go; } SnPlat;
typedef struct SnSpan { double l, z0, z1; } SnSpan;
typedef struct NInfo { void *go; int32_t L, nameId, jid, flags, nameSlot; } NInfo;

struct SnState {
    SnInit in;
    int32_t frame, tick, farAt, farGen, callGen, nbLast, clistN, ciN, ccN;   /* ciN, ccN: items and coins during sn_coins */
    int32_t objUsed, coinUsed, nameN, poolUsed, otmpN, ctmpN;
    int32_t bbadN, bmoveN, staleN, cposN, cposBad, offLaneN, mtChkN, aliasN;
    int32_t evN, evLost, lerrMask, ovfAt[8];
    int64_t tq;                        /* query ns in the stats frame */
    double curPz, curRange;
    SnPub pub;
    SnStats st;
    uint16_t empty[4];
    SnEvent ev[EVN];
    SnObj obj[OBJN];
    SnObj otmp[SCRN];
    SnCoin coin[COINN];
    SnCoin ctmp[SCRN];
    union { SnObj o[OBJN]; SnCoin c[COINN]; } scr;   /* table rebuild */
    SnName names[NAMEN];
    int32_t nameH[NAMEH];
    uint16_t pool[NAMEPOOL];
    SnExt ext[EXTN];
    SnTrain mt[MTN];
    uint8_t mtRef[MTN];
    SnObj *list[LISTN]; int32_t listN;
    SnObj *far[LISTN]; int32_t farN;
    SnSpan rparts[LISTN]; int32_t nrp;
    SnPlat plat[LISTN]; int32_t npl;
    int32_t idx[LISTN], idx2[LISTN];
    SnSpan span[SN_MAXR];
    void *boxGo[LISTN]; int32_t boxGo0[SN_MAXB], boxGoN[SN_MAXB];
    SnCoinOut clist[SN_MAXC], citem[SN_MAXC], ccoin[SN_MAXC];
};

/* ---- small helpers */
static inline int alive(const void *o) { return o && CPTR(o); }
static inline void *arrAt(const void *a, int i) { return ((void *const *)((const char *)a + 0x20))[i]; }
static inline double fmax3js(double a, double b, double c) {   /* Math.max with NaN */
    if (a != a || b != b || c != c) return a + b + c;
    double m = a > b ? a : b; return m > c ? m : c;
}
static void zero8(void *p, long bytes) { uint64_t *q = (uint64_t *)p; long n = bytes / 8; for (long i = 0; i < n; i++) q[i] = 0; }
static void copy8(void *d, const void *s, long bytes) { uint64_t *a = (uint64_t *)d; const uint64_t *b = (const uint64_t *)s; long n = bytes / 8; for (long i = 0; i < n; i++) a[i] = b[i]; }
static inline uint32_t hptr(const void *p, int bits) { return (uint32_t)((((uint64_t)(uintptr_t)p >> 4) * 0x9E3779B97F4A7C15ull) >> (64 - bits)); }
static int log2i(int n) { int b = 0; while ((1 << b) < n) b++; return b; }
static int64_t now_ns(SnState *S) {
    if (!S->in.clock) return 0;
    int64_t ts[2] = {0, 0}; S->in.clock(1, ts); return ts[0] * 1000000000ll + ts[1];
}

/* ---- events */
static SnEvent *ev_new(SnState *S, int kind, int jid) {
    int res = kind == SN_EV_MTNEW || kind == SN_EV_MTFREE || kind == SN_EV_OVF || kind == SN_EV_LERR || kind == SN_EV_ALIAS;
    if (S->evN >= (res ? EVN : EVN - EVRES)) { S->evLost++; return 0; }
    SnEvent *e = &S->ev[S->evN++];
    zero8(e, sizeof(SnEvent)); e->kind = kind; e->jid = jid; e->f = S->frame;
    return e;
}
static void lerr(SnState *S, int key, int detail, double v) {   /* once per key per call */
    if (S->lerrMask & (1 << key)) return;
    SnEvent *e = ev_new(S, SN_EV_LERR, -1);
    if (!e) return;
    S->lerrMask |= 1 << key; e->i[0] = key; e->i[1] = detail; e->d[0] = v;
}
/* repeats of one kind in a call add to k of the first record (its fields are those of the first, as JS sends only the first) */
static void ovf(SnState *S, int what, int q, double zA, double zB, int depth, int lost, double range) {
    if (S->ovfAt[what] >= 0) { SnEvent *e = &S->ev[S->ovfAt[what]]; e->i[1]++; if (what >= SN_OVF_SNOBJ) e->i[3] += lost; return; }
    SnEvent *e = ev_new(S, SN_EV_OVF, -1);
    if (!e) return;
    S->ovfAt[what] = (int)(e - S->ev);
    e->i[0] = what; e->i[1] = 1; e->i[2] = depth; e->i[3] = lost; e->i[4] = q; e->d[0] = zA; e->d[1] = zB; e->d[2] = range;
}
static void alias_ev(SnState *S, int coin, int jid, void *key, void *oldN, void *newN) {
    if (S->aliasN >= 20) return;
    SnEvent *e = ev_new(S, SN_EV_ALIAS, jid);
    if (!e) return;
    S->aliasN++; S->st.aliasN = S->aliasN;
    e->i[0] = coin; e->d[0] = (double)(uintptr_t)key; e->d[1] = (double)(uintptr_t)oldN; e->d[2] = (double)(uintptr_t)newN;
}

/* start of a call that fills the event buffer */
static void begin(SnState *S, int frame) {
    S->frame = frame; S->tick++;
    if (frame != S->st.frame) {
        S->st.frame = frame; S->st.sq = S->st.sr = S->st.sb = S->st.so = S->st.sn = S->st.sp = S->st.sg = S->st.sd = 0;
        S->st.sus = S->st.cus = S->st.qus = 0; S->tq = 0;
    }
    S->evN = 0; S->evLost = 0; S->lerrMask = 0;
    for (int k = 0; k < 8; k++) S->ovfAt[k] = -1;
}
static void fill_stats(SnState *S) {
    S->st.evLost = S->evLost; S->st.objUsed = S->objUsed; S->st.coinUsed = S->coinUsed; S->st.names = S->nameN;
    S->st.poolUsed = S->poolUsed; S->st.scrO = S->otmpN; S->st.qus = (int32_t)(S->tq / 1000);
    int t = 0; for (int k = 0; k < MTN; k++) t += S->mt[k].used; S->st.trains = t;
}

/* ---- the physics query (overlap in bot.ts) */
static int overlap(SnState *S, double pz, double zA, double zB, int mask) {
    SnV3 c = {0.0f, 95.0f, (float)(pz + (zA + zB) / 2)}, h = {32.0f, 105.0f, (float)((zB - zA) / 2)};
    SnQ4 q = {0.0f, 0.0f, 0.0f, 1.0f};
    int64_t t0 = now_ns(S);
    int n = S->in.has6 ? S->in.overlap6(c, h, S->in.arr, q, mask, S->in.qti, 0) : S->in.overlap5(c, h, S->in.arr, q, mask, 0);
    S->tq += now_ns(S) - t0;
    S->st.sq++;
    if (n < 0) n = 0;
    if (n > S->in.arrN) n = S->in.arrN;
    S->st.sr += n;
    return n;
}

/* ---- strings and names */
/* an Il2CppString: length at +0x10, UTF-16 at +0x14; null = "". Returns -1 for a length outside 0..lim */
static int str_of(SnState *S, void *s, const uint16_t **p, int *len, int lim) {
    if (!s) { *p = S->empty; *len = 0; return 0; }
    int n = *(const int32_t *)((const char *)s + 0x10);
    if (n < 0 || n > lim) { *len = n; return -1; }
    *p = (const uint16_t *)((const char *)s + 0x14); *len = n; return 0;
}
static uint32_t name_hash(int L, const uint16_t *pc, int pl, const uint16_t *nc, int nl) {
    uint32_t h = 2166136261u;
    h = (h ^ (uint32_t)L) * 16777619u; h = (h ^ (uint32_t)pl) * 16777619u;
    for (int k = 0; k < pl; k++) h = (h ^ pc[k]) * 16777619u;
    for (int k = 0; k < nl; k++) h = (h ^ nc[k]) * 16777619u;
    return h;
}
static int name_eq(SnState *S, const SnName *e, int L, const uint16_t *pc, int pl, const uint16_t *nc, int nl) {
    if (e->L != L || e->parLen != pl || e->nameLen != nl) return 0;
    const uint16_t *q = S->pool + e->off;
    for (int k = 0; k < pl; k++) if (q[k] != pc[k]) return 0;
    for (int k = 0; k < nl; k++) if (q[pl + k] != nc[k]) return 0;
    return 1;
}
static void flags_into(NInfo *o, int fl) {
    if (fl < 0) { o->flags = 0; o->jid = 8191; } else { o->flags = fl; o->jid = SN_NF_JID(fl); }
}
/* entOf's reads of a new object: GameObject, its name, transform, parent, parent's name, layer; then the name table or name_cb.
   Every object is checked alive before a call on it. -1: something on the way is dead (skipped) */
static int resolve(SnState *S, void *c, NInfo *o) {
    if (!alive(c)) { S->st.sd++; return -1; }
    void *go = S->in.getGameObject(c, 0);
    if (!alive(go)) { S->st.sd++; return -1; }
    const uint16_t *nc, *pc; int nl, pl;
    if (str_of(S, S->in.getName(go, 0), &nc, &nl, 4096)) { lerr(S, SN_LERR_NAME, nl, 0); S->st.sd++; return -1; }
    void *tr = S->in.getTransform(c, 0);   /* Component.get_transform: the collider's, which is its GameObject's */
    if (!alive(tr)) { S->st.sd++; return -1; }
    void *par = S->in.getParent(tr, 0);
    pc = S->empty; pl = 0;
    if (par) {
        if (!alive(par)) { S->st.sd++; return -1; }
        if (str_of(S, S->in.getName(par, 0), &pc, &pl, 4096)) { lerr(S, SN_LERR_NAME, pl, 0); S->st.sd++; return -1; }
    }
    if (!alive(go)) { S->st.sd++; return -1; }
    int L = S->in.getLayer(go, 0);
    o->go = go; o->L = L; o->nameId = -1; o->nameSlot = -1;
    if (pl <= SN_NAMEPART && nl <= SN_NAMEPART) {
        uint32_t h = name_hash(L, pc, pl, nc, nl);
        int slot = -1;
        for (int k = 0; k < NAMEH; k++) {
            int s = (int)((h + (uint32_t)k) & (NAMEH - 1)), id = S->nameH[s] - 1;
            if (id < 0) { slot = s; break; }
            SnName *e = &S->names[id];
            if (e->h == h && name_eq(S, e, L, pc, pl, nc, nl)) {
                o->nameId = id; o->jid = e->jid;
                o->flags = e->ramp * SN_NF_RAMP | e->skip * SN_NF_SKIP | e->notify * SN_NF_NOTIFY | e->w << 3 | e->extId << 8;
                return 0;
            }
        }
        if (slot >= 0 && S->nameN < NAMEN && S->poolUsed + pl + nl <= NAMEPOOL) {
            int id = S->nameN++;
            SnName *e = &S->names[id];
            e->h = h; e->off = S->poolUsed; e->parLen = pl; e->nameLen = nl; e->L = L;
            for (int k = 0; k < pl; k++) S->pool[S->poolUsed++] = pc[k];
            for (int k = 0; k < nl; k++) S->pool[S->poolUsed++] = nc[k];
            S->nameH[slot] = id + 1; o->nameId = id;
        } else lerr(S, SN_LERR_NAMES, S->nameN, 0);
    }
    int fl = S->in.nameCb(pc, pl, nc, nl, L, c, go, o->nameId);
    S->st.sn++;
    flags_into(o, fl);
    if (o->nameId >= 0) {
        SnName *e = &S->names[o->nameId];
        e->jid = o->jid; e->ramp = (o->flags & SN_NF_RAMP) != 0; e->skip = (o->flags & SN_NF_SKIP) != 0;
        e->notify = (o->flags & SN_NF_NOTIFY) != 0; e->w = (uint8_t)SN_NF_W(o->flags); e->extId = SN_NF_EXT(o->flags);
    }
    return 0;
}

/* ---- object table (cache in bot.ts): open addressing by collider pointer, linear probe bounded by OBJN */
static SnObj *obj_find(SnState *S, void *key, int *freeSlot) {
    int bits = log2i(OBJN); uint32_t h = hptr(key, bits);
    *freeSlot = -1;
    for (int k = 0; k < OBJN; k++) {
        SnObj *r = &S->obj[(h + (uint32_t)k) & (OBJN - 1)];
        if (!r->used) { *freeSlot = (int)(r - S->obj); return 0; }
        if (r->key == key) return r;
    }
    return 0;
}
static SnObj *otmp_find(SnState *S, void *key) {
    if (!S->otmpN) return 0;
    for (int k = 0; k < SCRN; k++) if (S->otmp[k].used && S->otmp[k].key == key) return &S->otmp[k];
    return 0;
}
static SnObj *otmp_new(SnState *S, void *key) {
    for (int k = 0; k < SCRN; k++) if (!S->otmp[k].used) {
        SnObj *r = &S->otmp[k]; zero8(r, sizeof(SnObj)); r->used = 1; r->key = key; r->tfar = -1; S->otmpN++; return r;
    }
    return 0;
}
/* temporary records live for one sn_sense call, or while they stand in the current farList */
static void otmp_sweep(SnState *S, int keepFar) {
    for (int k = 0; k < SCRN; k++) { SnObj *r = &S->otmp[k];
        if (r->used && !(keepFar && r->tfar == S->farGen)) { r->used = 0; S->otmpN--; } }
}
/* rebuild when more than half the cells are used: drop by age (tick - hit > thr; thr 3000, halved down to 1) */
static void obj_rebuild(SnState *S) {
    int half = OBJN / 2, thr = 3000, bits = log2i(OBJN);
    for (; thr > 1; thr /= 2) {
        int n = 0; for (int k = 0; k < OBJN; k++) if (S->obj[k].used && S->tick - S->obj[k].hit <= thr) n++;
        if (n <= half) break;
    }
    int n = 0;
    for (int k = 0; k < OBJN; k++) { SnObj *r = &S->obj[k];
        if (r->used && S->tick - r->hit <= thr) copy8(&S->scr.o[n++], r, sizeof(SnObj));
        r->used = 0; r->key = 0; }
    for (int i = 0; i < n; i++) {
        uint32_t h = hptr(S->scr.o[i].key, bits);
        for (int k = 0; k < OBJN; k++) { SnObj *r = &S->obj[(h + (uint32_t)k) & (OBJN - 1)];
            if (!r->used) { copy8(r, &S->scr.o[i], sizeof(SnObj)); break; } }
    }
    S->objUsed = n; S->st.rebuildO++;
}
/* entOf: the record of a live collider, created (names read) when new; a cell whose object changed (m_CachedPtr) is made anew */
static SnObj *ent(SnState *S, void *c) {
    void *nat = CPTR(c);
    int slot; SnObj *r = obj_find(S, c, &slot);
    if (!r) r = otmp_find(S, c);
    if (r && r->named && r->native == nat) return r;
    int wasAlias = r && r->named; void *oldN = r ? r->native : 0; int oldJ = r ? r->jid : -1;
    NInfo ni;
    if (resolve(S, c, &ni)) { if (r) r->named = 0; return 0; }
    if (!r) {
        if (slot >= 0) { r = &S->obj[slot]; zero8(r, sizeof(SnObj)); r->used = 1; r->key = c; r->tfar = -1; S->objUsed++; }
        else { r = otmp_new(S, c); ovf(S, SN_OVF_SNOBJ, 0, 0, 0, 0, r ? 0 : 1, 0); if (!r) return 0; }
    }
    if (wasAlias) alias_ev(S, 0, oldJ, c, oldN, nat);
    r->native = nat; r->go = ni.go; r->L = ni.L; r->nameId = ni.nameId; r->jid = ni.jid;
    r->ramp = (ni.flags & SN_NF_RAMP) != 0; r->skip = (ni.flags & SN_NF_SKIP) != 0; r->notify = (ni.flags & SN_NF_NOTIFY) != 0;
    r->named = 1; r->f = -1; r->seen = -1; r->inFar = 0; r->zero = 0; r->rampLogged = 0;
    r->x0 = r->x1 = r->y0 = r->y1 = r->z0 = r->z1 = 0;
    S->st.so++;
    if (r->notify) S->in.objCb(c, ni.go, r->jid);
    return r;
}
/* readBounds */
static int rb(SnState *S, void *c, SnObj *e) {
    if (!alive(c)) { S->st.sd++; return 0; }
    float b[6]; S->in.getBounds(c, b, 0); S->st.sb++;
    double x = b[0], y = b[1], z = b[2], hx = b[3], hy = b[4], hz = b[5];
    e->x0 = x - hx; e->x1 = x + hx; e->y0 = y - hy; e->y1 = y + hy; e->z0 = z - hz; e->z1 = z + hz;
    e->zero = b[3] == 0 && b[5] == 0; e->f = S->frame;
    return 1;
}
static inline int inQ(const SnObj *e, double pz) { return e->x1 >= -34 && e->x0 <= 34 && e->y1 >= -12 && e->y0 <= 202 && e->z1 >= pz - 60 && e->z0 <= pz + 2700; }
/* take (bot.ts:161) */
static SnObj *take(SnState *S, void *c, double pz) {
    if (!alive(c)) { S->st.sd++; return 0; }
    SnObj *e = ent(S, c);
    if (!e) return 0;
    e->hit = S->tick;
    if (e->skip) return 0;
    int fr = S->frame;
    if (e->f < 0 || e->z1 < pz - 45 || fr - e->f > (e->z0 - pz < 400 ? 45 : 150)) {
        double zc = (e->z0 + e->z1) / 2, yt = e->y1; int had = e->f > 0;
        if (!rb(S, c, e)) return 0;
        int tries = 0;
        while (!inQ(e, pz) && tries < 2) { tries++; if (!rb(S, c, e)) return 0; }
        if (tries) {
            int ok = inQ(e, pz);
            if (S->bbadN < 60) { SnEvent *v = ev_new(S, SN_EV_BBAD, e->jid);
                if (v) { S->bbadN++; v->i[0] = tries; v->i[1] = ok; v->d[0] = e->x0; v->d[1] = e->x1; v->d[2] = e->y0; v->d[3] = e->y1; v->d[4] = e->z0 - pz; v->d[5] = e->z1 - pz; } }
            if (!ok) { e->f = -1; return 0; }
        }
        double dzc = (e->z0 + e->z1) / 2 - zc, dy = e->y1 - yt;
        if (had && (FABS(dzc) > 1 || FABS(dy) > 1) && S->bmoveN < 80) { SnEvent *v = ev_new(S, SN_EV_BMOVE, e->jid);
            if (v) { S->bmoveN++; v->i[0] = e->L; v->d[0] = dzc; v->d[1] = dy; v->d[2] = e->y0; v->d[3] = e->y1; v->d[4] = e->z0 - pz; v->d[5] = e->z1 - pz; } }
        if (e->ramp) {   /* final dedup in JS by rampSeen[n] */
            uint8_t *lg = e->nameId >= 0 ? &S->names[e->nameId].rampLogged : &e->rampLogged;
            if (!*lg) { SnEvent *v = ev_new(S, SN_EV_RAMPB, e->jid);
                if (v) { *lg = 1; v->d[0] = e->x0; v->d[1] = e->x1; v->d[2] = e->y0; v->d[3] = e->y1; v->d[4] = e->z1 - e->z0; } }
        }
    }
    return e->zero ? 0 : e;
}

/* ---- coins (forward) */
static void coin_visit(SnState *S, void *c);

/* overlapEach (bot.ts:145): a full array splits the range in halves down to depth 3; q 0 near, 1 far, 2 coins */
static void each(SnState *S, double pz, double zA, double zB, int mask, int q, int depth) {
    int n = overlap(S, pz, zA, zB, mask);
    if (n >= S->in.arrN) {
        ovf(S, SN_OVF_QUERY, q, zA, zB, depth, depth >= 3, 0);
        if (depth < 3) { double zm = (zA + zB) / 2; each(S, pz, zA, zm, mask, q, depth + 1); each(S, pz, zm, zB, mask, q, depth + 1); return; }
    }
    for (int i = 0; i < n; i++) {
        void *c = arrAt(S->in.arr, i);
        if (q == 2) { coin_visit(S, c); continue; }
        SnObj *e = take(S, c, pz);
        if (!e) continue;
        if (q == 0) {
            if (e->seen != S->frame) { e->seen = S->frame;
                if (S->listN < LISTN) S->list[S->listN++] = e; else ovf(S, SN_OVF_SNLIST, 0, 0, 0, 0, 1, 0); }
        } else if (e->inFar != S->farGen) {
            e->inFar = S->farGen;
            if (S->farN < LISTN) { S->far[S->farN++] = e; e->tfar = S->farGen; } else ovf(S, SN_OVF_SNLIST, 1, 0, 0, 0, 1, 0);
        }
    }
}

/* stable merge sorts of index arrays */
static int plat_lt(const SnPlat *a, const SnPlat *b) {   /* comparator a.x0 - b.x0 || a.z0 - b.z0 is negative */
    double d = a->x0 - b->x0;
    if (d < 0) return 1;
    if (d > 0) return 0;
    return a->z0 - b->z0 < 0;
}
static void sort_idx(SnState *S, int n, int plats) {
    int *a = S->idx, *b = S->idx2;
    for (int w = 1; w < n; w *= 2) {
        for (int lo = 0; lo < n; lo += 2 * w) {
            int mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n, i = lo, j = mid, o = lo;
            while (i < mid && j < hi) {
                int takeR = plats ? plat_lt(&S->plat[a[j]], &S->plat[a[i]]) : S->rparts[a[j]].z0 - S->rparts[a[i]].z0 < 0;
                b[o++] = takeR ? a[j++] : a[i++];
            }
            while (i < mid) b[o++] = a[i++];
            while (j < hi) b[o++] = a[j++];
        }
        int *t = a; a = b; b = t;
    }
    if (a != S->idx) for (int i = 0; i < n; i++) S->idx[i] = a[i];
}

/* the box of a list record, written to bxMem */
static void put_box(SnState *S, int nb, double x0, double x1, double y0, double y1, double z0, double z1) {
    float *o = S->in.bxMem + nb * 8;
    o[0] = (float)x0; o[1] = (float)x1; o[2] = (float)y0; o[3] = (float)y1; o[4] = (float)z0; o[5] = (float)z1; o[6] = 0; o[7] = 0;
}

/* sense (bot.ts:183) */
int sn_sense(SnState *S, double pz, double range, int frame, int forceFar, void *out) {
    begin(S, frame);
    int64_t t0 = now_ns(S);
    int far = frame - S->farAt >= 24 || forceFar;
    otmp_sweep(S, 1);
    if (far) { S->farN = 0; if (S->objUsed > OBJN / 2) obj_rebuild(S); }
    S->listN = 0;
    each(S, pz, -40, 360, S->in.obstMask, 0, 0);
    if (far) { S->farAt = frame; S->farN = 0; S->farGen++; each(S, pz, 340, range, S->in.obstMask, 1, 0); }
    for (int k = 0; k < S->farN; k++) { SnObj *e = S->far[k];
        if (e->seen != frame) { if (S->listN < LISTN) S->list[S->listN++] = e; else ovf(S, SN_OVF_SNLIST, 1, 0, 0, 0, 1, 0); } }
    int nb = 0, nr = 0, dropB = 0, goN = 0; double maxAhead = 0;
    S->nrp = 0; S->npl = 0;
    for (int k = 0; k < S->listN; k++) {
        SnObj *e = S->list[k];
        double z0 = e->z0 - pz, z1 = e->z1 - pz;
        if (z1 < -8 || e->x1 < -32 || e->x0 > 32) continue;
        if (e->ramp) {
            double l = JSROUND((e->x0 + e->x1) / 40);
            if (l > 1) l = 1;
            if (l < -1) l = -1;   /* Math.max(-1, Math.min(1, l)): NaN stays NaN */
            SnSpan *p = &S->rparts[S->nrp++]; p->l = l; p->z0 = z0; p->z1 = z1;
            continue;
        }
        if (nb >= S->in.maxB) { dropB++; continue; }
        if (e->y1 > 5 && e->y1 < 20 && e->y0 < 5 && z1 - z0 > 60) {
            SnPlat *p = &S->plat[S->npl++]; p->x0 = e->x0; p->x1 = e->x1; p->y0 = e->y0; p->y1 = e->y1; p->z0 = z0; p->z1 = z1; p->go = e->go;
            continue;
        }
        put_box(S, nb, e->x0, e->x1, e->y0, e->y1, z0, z1);
        S->boxGo0[nb] = goN; S->boxGoN[nb] = 1; S->boxGo[goN++] = e->go;
        nb++; if (z0 > maxAhead) maxAhead = z0;
    }
    /* platforms end to end: sorted by (x0, z0) and merged */
    for (int k = 0; k < S->npl; k++) S->idx[k] = k;
    sort_idx(S, S->npl, 1);
    for (int k = 0; k < S->npl; k++) {
        SnPlat p = S->plat[S->idx[k]];
        int g0 = goN; S->boxGo[goN++] = p.go;
        while (k + 1 < S->npl) {
            const SnPlat *q = &S->plat[S->idx[k + 1]];
            if (!(FABS(q->x0 - p.x0) < 1 && FABS(q->y1 - p.y1) < 0.5 && q->z0 <= p.z1 + 2)) break;
            if (q->z1 > p.z1) p.z1 = q->z1;
            S->boxGo[goN++] = q->go; k++;
        }
        if (nb >= S->in.maxB) { dropB += S->npl - k; break; }
        put_box(S, nb, p.x0, p.x1, p.y0, p.y1, p.z0, p.z1);
        S->boxGo0[nb] = g0; S->boxGoN[nb] = goN - g0;
        nb++; if (p.z0 > maxAhead) maxAhead = p.z0;
    }
    /* ramps: parts merged into a span per lane (gap 5), at most maxR. The span's z1 is the end of the ramp's side rails (LeftSide / RightSide,
       the last 60 of it): the planner builds the rails as [z1 - 60, z1] (planner.c RAILLEN), so a ramp's span must not be split */
    for (int k = 0; k < S->nrp; k++) S->idx[k] = k;
    sort_idx(S, S->nrp, 0);
    int open[4] = {-1, -1, -1, -1};
    for (int k = 0; k < S->nrp; k++) {
        const SnSpan *e = &S->rparts[S->idx[k]];
        int s = e->l != e->l ? 3 : (int)e->l + 1;
        int cur = open[s];
        if (cur >= 0 && e->z0 <= S->span[cur].z1 + 5) { if (e->z1 > S->span[cur].z1) S->span[cur].z1 = e->z1; }
        else if (nr < S->in.maxR) { S->span[nr] = *e; open[s] = nr++; }
    }
    for (int k = 0; k < nr; k++) { float *o = S->in.rpMem + k * 4;
        o[0] = (float)(S->span[k].l + 1); o[1] = (float)S->span[k].z0; o[2] = (float)S->span[k].z1; o[3] = 0; }
    S->nbLast = nb; S->pub.nb = nb;
    SnSenseOut *so = (SnSenseOut *)out;
    so->nb = nb; so->nr = nr; so->far = far; so->dropB = dropB; so->maxAhead = (float)maxAhead;
    S->st.sus += (int32_t)((now_ns(S) - t0) / 1000);
    fill_stats(S);
    return nb;
}

/* bxGo (bot.ts:1034): of the boxes holding this GameObject, the one nearest in z */
int sn_box_of_go(SnState *S, void *go) {
    if (!go) return -1;
    int k = -1; double bd = 1e9;
    for (int i = 0; i < S->nbLast; i++) {
        for (int j = 0; j < S->boxGoN[i]; j++) if (S->boxGo[S->boxGo0[i] + j] == go) {
            const float *b = S->in.bxMem + i * 8;
            double d = fmax3js(0, b[4], -(double)b[5]);
            if (d < bd) { bd = d; k = i; }
            break;
        }
    }
    return k;
}

/* ---- moving trains (mtOf, mtDist, mtOn in bot.ts) */
static SnTrain *mt_get(SnState *S, int id) {
    if (id < 0) return 0;
    SnTrain *t = &S->mt[id % MTN];
    return t->used && t->id == id ? t : 0;
}
/* mtDist: the train's memory is read once a frame, on first use */
static double mt_dist(SnState *S, SnTrain *t, int frame) {
    if (t->f != frame) {
        t->f = frame;
        t->sh = *(const uint8_t *)((const char *)t->p + 0xd0);
        if (t->sh) t->d = *(const float *)((const char *)t->p + 0xcc);
    }
    t->lastUse = S->tick;
    return t->d;
}
/* frees a train no valid coin refers to (first a destroyed one, then the least recently used); -1 none */
static int mt_evict(SnState *S) {
    for (int k = 0; k < MTN; k++) S->mtRef[k] = 0;
    for (int k = 0; k < COINN; k++) { const SnCoin *c = &S->coin[k]; if (c->used && c->valid && c->mt >= 0) S->mtRef[c->mt % MTN] = 1; }
    for (int k = 0; k < S->ctmpN; k++) { const SnCoin *c = &S->ctmp[k]; if (c->valid && c->mt >= 0) S->mtRef[c->mt % MTN] = 1; }
    int best = -1, bestDead = 0;
    for (int k = 0; k < MTN; k++) {
        const SnTrain *t = &S->mt[k];
        if (!t->used || S->mtRef[k]) continue;
        int dead = !CPTR(t->p);
        if (best < 0 || (dead && !bestDead) || (dead == bestDead && t->lastUse < S->mt[best].lastUse)) { best = k; bestDead = dead; }
    }
    if (best < 0) return -1;
    SnTrain *t = &S->mt[best];
    S->in.gchFree(t->gch);
    SnEvent *e = ev_new(S, SN_EV_MTFREE, -1);
    if (e) { e->i[0] = t->id; e->d[0] = (double)(uintptr_t)t->p; e->d[1] = t->lastUse; }
    t->used = 0;
    return best;
}
/* mtFor (bot.ts:245): the train an item rides; -1 none, -2 no room in the train table (the coin is left out) */
static int mt_for(SnState *S, void *c, int jid) {
    if (!alive(c)) { S->st.sd++; return -1; }
    void *go = S->in.getGameObject(c, 0);
    if (!alive(go)) { S->st.sd++; return -1; }
    void *mo = S->in.gcip(go, S->in.mtType, 0); S->st.sg++;
    if (!mo) return -1;
    int fr = -1;
    for (int k = 0; k < MTN; k++) { SnTrain *t = &S->mt[k];
        if (t->used && t->p == mo) { t->lastUse = S->tick; return t->id; }
        if (!t->used && fr < 0) fr = k; }
    float s = *(const float *)((const char *)mo + 0xa8);
    if (!(s >= 0 && s < 5)) { lerr(S, SN_LERR_MTSPEED, 0, s); return -1; }
    if (fr < 0) fr = mt_evict(S);
    if (fr < 0) { lerr(S, SN_LERR_TRAINS, MTN, 0); return -2; }
    SnTrain *t = &S->mt[fr];
    int gen = t->id / MTN + (t->p ? 1 : 0);
    t->p = mo; t->gch = S->in.gchNew(mo, 0); t->s = s; t->d = 0; t->f = -1; t->sh = 0; t->used = 1; t->lastUse = S->tick;
    t->id = fr + MTN * (gen & 0x3fffff);
    SnEvent *e = ev_new(S, SN_EV_MTNEW, jid);
    if (e) { e->i[0] = t->id; e->i[1] = *(const uint8_t *)((const char *)mo + 0xd0);
        e->d[0] = s; e->d[1] = *(const float *)((const char *)mo + 0xac); e->d[2] = *(const float *)((const char *)mo + 0xcc); }
    return t->id;
}
static double znow(SnState *S, double z, int mt, int ds, double dr, int frame) {   /* zNow */
    SnTrain *t = mt_get(S, mt);
    return t && ds != 0 ? z + mt_dist(S, t, frame) - dr : z;
}
int sn_mt(SnState *S, int mt, int frame, void *out) {
    SnTrain *t = mt_get(S, mt);
    if (!t) return -1;
    SnMtOut *o = (SnMtOut *)out;
    o->d = mt_dist(S, t, frame); o->sh = t->sh; o->s = t->s;
    return 0;
}

/* ---- coin table (coinCache): same addressing; valid 0 = deleted, the cell (and its name) stays till a rebuild */
static SnCoin *coin_find(SnState *S, void *key, int *freeSlot) {
    int bits = log2i(COINN); uint32_t h = hptr(key, bits);
    *freeSlot = -1;
    for (int k = 0; k < COINN; k++) {
        SnCoin *r = &S->coin[(h + (uint32_t)k) & (COINN - 1)];
        if (!r->used) { *freeSlot = (int)(r - S->coin); return 0; }
        if (r->key == key) return r;
    }
    return 0;
}
static void coin_blank(SnCoin *r, void *key, void *nat) {
    zero8(r, sizeof(SnCoin)); r->used = 1; r->key = key; r->native = nat; r->mt = -1; r->z = -1e300; r->ds = 1;
}
static void coin_rebuild(SnState *S, double pz) {
    int half = COINN / 2, bits = log2i(COINN), n = 0;
    for (int k = 0; k < COINN; k++) { SnCoin *r = &S->coin[k]; if (r->used && !(!r->valid && r->z < pz - 5)) n++; }
    int thr = 1 << 30;   /* no age limit while the coins behind us were enough */
    if (n > half) for (thr = 3000; thr > 1; thr /= 2) {
        int m = 0; for (int k = 0; k < COINN; k++) { SnCoin *r = &S->coin[k]; if (r->used && !(!r->valid && r->z < pz - 5) && S->tick - r->hit <= thr) m++; }
        if (m <= half) break;
    }
    n = 0;
    for (int k = 0; k < COINN; k++) { SnCoin *r = &S->coin[k];
        if (r->used && !(!r->valid && r->z < pz - 5) && S->tick - r->hit <= thr) copy8(&S->scr.c[n++], r, sizeof(SnCoin));
        r->used = 0; r->key = 0; }
    for (int i = 0; i < n; i++) {
        uint32_t h = hptr(S->scr.c[i].key, bits);
        for (int k = 0; k < COINN; k++) { SnCoin *r = &S->coin[(h + (uint32_t)k) & (COINN - 1)];
            if (!r->used) { copy8(r, &S->scr.c[i], sizeof(SnCoin)); break; } }
    }
    S->coinUsed = n; S->st.rebuildC++;
}
static inline int okPos(double x, double y, double z, double pz, double range) { return z > pz - 6 && z < pz + range + 10 && FABS(x) < 33 && y > 2 && y < 202; }
/* one collider of the coin query: senseCoins' callback (bot.ts:260-297) */
static void coin_visit(SnState *S, void *c) {
    double pz = S->curPz, range = S->curRange; int frame = S->frame;
    if (!alive(c)) { S->st.sd++; return; }
    void *nat = CPTR(c);
    int slot; SnCoin *r = coin_find(S, c, &slot);
    if (!r && S->ctmpN) for (int k = 0; k < S->ctmpN; k++) if (S->ctmp[k].key == c) { r = &S->ctmp[k]; break; }
    if (r && r->native != nat) {   /* another object at this address: a new coin */
        if (r->named || r->valid) alias_ev(S, 1, r->jid, c, r->native, nat);
        int sk = r->seenK; coin_blank(r, c, nat); r->seenK = sk;
    }
    if (!r) {
        if (slot >= 0) { r = &S->coin[slot]; S->coinUsed++; }
        else { r = S->ctmpN < SCRN ? &S->ctmp[S->ctmpN++] : 0; ovf(S, SN_OVF_SNCOIN, 2, 0, 0, 0, r ? 0 : 1, 0); if (!r) return; }
        coin_blank(r, c, nat);
    }
    r->hit = S->tick;
    if (r->seenK == S->callGen) return;
    r->seenK = S->callGen;
    int ni = S->ciN, nc = S->ccN;   /* items, coins so far */
    if (ni + nc >= S->in.maxC) { ovf(S, SN_OVF_MAXC, 2, 0, 0, 0, 0, range); return; }
    SnCoin *e = r->valid ? r : 0;
    double zc0 = e ? znow(S, e->z, e->mt, e->ds, e->dr, frame) : 0;
    int stale = e && (zc0 > pz + range + 10 || FABS(e->x) > 33 || e->y < -12 || e->y > 202);
    if (stale && S->staleN < 30) { SnEvent *v = ev_new(S, SN_EV_CSTALE, e->jid);
        if (v) { SnTrain *t = mt_get(S, e->mt); S->staleN++; v->d[0] = e->x; v->d[1] = e->y; v->d[2] = zc0 - pz; v->d[3] = t ? t->s : 0; } }
    int fresh = !e || zc0 < pz - 5 || stale;
    SnTrain *et = e ? mt_get(S, e->mt) : 0;
    if (fresh || frame - e->f > 120 || (et && e->ds == 0 && (mt_dist(S, et, frame), et->sh != 0))) {
        if (!alive(c)) { S->st.sd++; return; }
        float b[6]; S->in.getBounds(c, b, 0); S->st.sb++;
        if (S->pub.cextN < 40) {
            double hx = b[3], hy = b[4], hz = b[5];
            if (hx > 0.2 && hx < 8) {
                S->pub.cextN++; if (hx > S->pub.coinHalfW) S->pub.coinHalfW = (float)hx;
                if (S->pub.cextN <= 6 || S->pub.cextN == 40) { SnEvent *v = ev_new(S, SN_EV_CEXT, -1);
                    if (v) { v->d[0] = hx; v->d[1] = hy; v->d[2] = hz; v->d[3] = S->pub.coinHalfW; } }
            }
        }
        if (!r->named) {   /* entOf */
            NInfo nf;
            if (resolve(S, c, &nf)) return;
            r->named = 1; r->nameId = nf.nameId; r->jid = nf.jid; r->w = SN_NF_W(nf.flags); r->extId = SN_NF_EXT(nf.flags);
            r->notify = (nf.flags & SN_NF_NOTIFY) != 0; r->nmLogged = 0;
            S->st.so++;
            if (r->notify) S->in.objCb(c, nf.go, r->jid);
        }
        double cx = b[0], cy = b[1], cz = b[2];
        if (!okPos(cx, cy, cz, pz, range) || S->cposN < 25) {
            if (!alive(c)) { S->st.sd++; return; }
            void *tr = S->in.getTransform(c, 0);
            if (!alive(tr)) { S->st.sd++; return; }
            float t[3]; S->in.getPosition(tr, t, 0); S->st.sp++;
            double tx = t[0], ty = t[1], tz = t[2];
            int bad = !okPos(cx, cy, cz, pz, range), first = S->cposN < 60;
            S->cposN++;
            if (first || (bad && S->cposBad < 40)) { SnEvent *v = ev_new(S, SN_EV_CPOS, r->jid);
                if (v) { if (!first) S->cposBad++; v->i[0] = bad; v->d[0] = cx; v->d[1] = cy; v->d[2] = cz - pz; v->d[3] = tx; v->d[4] = ty; v->d[5] = tz - pz; } }
            if (bad) { if (!okPos(tx, ty, tz, pz, range)) { r->valid = 0; return; } cx = tx; cy = ty; cz = tz; }
        }
        if (FABS(cx - 20 * JSROUND(cx / 20)) > 2.5 && S->offLaneN < 60) { SnEvent *v = ev_new(S, SN_EV_COFF, r->jid);
            if (v) { S->offLaneN++; v->d[0] = cx; v->d[1] = cy; v->d[2] = cz - pz; } }
        double hy = b[4], hx = b[3];
        SnExt *x = r->extId > 0 && r->extId < EXTN ? &S->ext[r->extId] : 0;
        if (hy > 0.5 && hy < 40 && hx > 0.5 && hx < 15 && okPos(b[0], b[1], b[2], pz, range)) { if (x) { x->hy = hy; x->hx = hx; x->set = 1; } }
        else if (x && x->set) { hy = x->hy; hx = x->hx; } else hy = hx = 0;
        int mt;
        if (fresh) { mt = mt_for(S, c, r->jid); if (mt == -2) { r->valid = 0; return; } }
        else mt = e->mt;
        SnTrain *t = mt_get(S, mt);
        if (t && !fresh && S->mtChkN < 40) { SnEvent *v = ev_new(S, SN_EV_MTCOIN, -1);
            if (v) { S->mtChkN++; v->d[0] = t->s; v->d[1] = zc0 - pz; v->d[2] = cz - pz; v->d[3] = mt_dist(S, t, frame); } }
        r->f = frame; r->x = cx; r->y = cy; r->z = cz; r->mt = t ? mt : -1;
        r->dr = t ? mt_dist(S, t, frame) : 0; r->ds = t ? t->sh != 0 : 1; r->hy = hy; r->hx = hx; r->valid = 1;
        uint8_t *lg = r->nameId >= 0 ? &S->names[r->nameId].coinLogged : &r->nmLogged;
        if (!*lg && alive(c)) {   /* first sight of the name: nm, L 22 (final dedup in JS by seenNm) */
            float b2[6]; S->in.getBounds(c, b2, 0); S->st.sb++;
            SnEvent *v = ev_new(S, SN_EV_NM, r->jid);
            if (v) { *lg = 1; v->i[0] = 22; v->d[0] = r->x; v->d[1] = r->y; v->d[2] = r->z - pz; v->d[3] = b2[4]; }
        }
        e = r;
    }
    double zc = znow(S, e->z, e->mt, e->ds, e->dr, frame);
    double ln = JSROUND(e->x / 20) + 1; ln = ln > 2 ? 2 : ln < 0 ? 0 : ln;
    int keep = zc > pz + 5 && FABS(e->x) < 30 && FABS(e->y) < 200;
    SnCoinOut *it = 0;
    if (e->w && keep) it = &S->citem[S->ciN++];   /* unshift */
    else if (keep && ni + nc < S->in.maxC - 8) it = &S->ccoin[S->ccN++];   /* push */
    if (!it) return;
    it->z = e->z; it->x = e->x; it->y = e->y; it->dr = e->dr; it->key = c; it->l = (int)ln + 8 * e->w;
    it->mt = e->mt; it->ds = e->ds; it->jid = e->jid; it->hy = (float)e->hy; it->hx = (float)e->hx;
}

/* senseCoins (bot.ts:258); returns the length of the coin list */
int sn_coins(SnState *S, double pz, double range, int frame) {
    begin(S, frame);
    int64_t t0 = now_ns(S);
    S->ctmpN = 0;
    if (S->coinUsed > COINN / 2) coin_rebuild(S, pz);
    S->callGen++; S->curPz = pz; S->curRange = range;
    S->ciN = 0; S->ccN = 0;
    each(S, pz, 0, range, 1 << 22, 2, 0);
    int ni = S->ciN, nc = S->ccN, n = 0;
    for (int k = ni - 1; k >= 0; k--) copy8(&S->clist[n++], &S->citem[k], sizeof(SnCoinOut));
    for (int k = 0; k < nc; k++) copy8(&S->clist[n++], &S->ccoin[k], sizeof(SnCoinOut));
    S->clistN = n; S->pub.clistN = n;
    S->st.cus += (int32_t)((now_ns(S) - t0) / 1000);
    fill_stats(S);
    return n;
}
/* cn (bot.ts:885) from the coin list into cnMem */
int sn_cn(SnState *S, double pz, int frame) {
    int nc = 0;
    for (int k = 0; k < S->clistN; k++) {
        const SnCoinOut *c = &S->clist[k];
        double dz = znow(S, c->z, c->mt, c->ds, c->dr, frame) - pz;
        if (dz < 3) continue;
        SnTrain *t = mt_get(S, c->mt);
        float *o = S->in.cnMem + nc * SN_CNS;
        o[0] = (float)c->l; o[1] = (float)c->y; o[2] = (float)dz; o[3] = (float)c->x;
        o[4] = t && c->ds != 0 && (mt_dist(S, t, frame), t->sh != 0) ? t->s : 0.0f;
        o[5] = c->hy; o[6] = c->hx;
        nc++;
    }
    return nc;
}

/* ---- origin shift (bot.ts:558-559) and death (491-492) */
static void drop_all(SnState *S, int death) {
    for (int k = 0; k < OBJN; k++) { S->obj[k].f = -1; if (death) S->obj[k].seen = -1; }
    otmp_sweep(S, 0);
    for (int k = 0; k < COINN; k++) S->coin[k].valid = 0;
    S->ctmpN = 0;
    S->farN = 0; S->farAt = -999; S->clistN = 0; S->pub.clistN = 0;
}
void sn_shift(SnState *S, double sh) {
    if (sh != sh) { drop_all(S, 0); return; }
    for (int k = 0; k < OBJN; k++) if (S->obj[k].used) { S->obj[k].z0 += sh; S->obj[k].z1 += sh; }
    for (int k = 0; k < SCRN; k++) if (S->otmp[k].used) { S->otmp[k].z0 += sh; S->otmp[k].z1 += sh; }
    for (int k = 0; k < COINN; k++) if (S->coin[k].used) S->coin[k].z += sh;
    for (int k = 0; k < S->ctmpN; k++) S->ctmp[k].z += sh;
    for (int k = 0; k < S->clistN; k++) S->clist[k].z += sh;
}
void sn_reset(SnState *S) { drop_all(S, 1); }

/* ---- start-up check (spec section 1): the same queries as JS, read without touching the tables */
int sn_probe(SnState *S, double pz, double range, int step, void *out) {
    S->evN = 0; S->evLost = 0; S->lerrMask = 0;
    for (int k = 0; k < 8; k++) S->ovfAt[k] = -1;
    SnProbeHdr *h = (SnProbeHdr *)out;
    char *rec = (char *)out + sizeof(SnProbeHdr);
    h->n = h->cnt = h->err = 0; h->step = step;
    if (step == SN_PROBE_OBJ) {
        int n = overlap(S, pz, -40, 360, S->in.obstMask), m = n < SN_PROBE_K ? n : SN_PROBE_K;
        h->n = n; h->cnt = m;
        for (int i = 0; i < m; i++) {
            SnProbeObj *o = (SnProbeObj *)rec + i;
            void *c = arrAt(S->in.arr, i);
            o->ptr = c; o->L = o->parLen = o->nameLen = 0; o->alive = 0;
            for (int k = 0; k < 6; k++) o->b[k] = 0;
            if (!alive(c)) continue;
            float b[6]; S->in.getBounds(c, b, 0);
            o->b[0] = (double)b[0] - b[3]; o->b[1] = (double)b[0] + b[3]; o->b[2] = (double)b[1] - b[4];
            o->b[3] = (double)b[1] + b[4]; o->b[4] = (double)b[2] - b[5]; o->b[5] = (double)b[2] + b[5];
            o->alive = -1;
            void *go = S->in.getGameObject(c, 0);
            if (!alive(go)) continue;
            const uint16_t *nc, *pc = S->empty; int nl, pl = 0;
            if (str_of(S, S->in.getName(go, 0), &nc, &nl, SN_PROBE_NAME)) { o->nameLen = nl; h->err = SN_PERR_NAME; return SN_PERR_NAME; }
            if (!alive(c)) continue;
            void *tr = S->in.getTransform(c, 0);
            if (!alive(tr)) continue;
            void *par = S->in.getParent(tr, 0);
            if (par) {
                if (!alive(par)) continue;
                if (str_of(S, S->in.getName(par, 0), &pc, &pl, SN_PROBE_NAME)) { o->parLen = pl; h->err = SN_PERR_NAME; return SN_PERR_NAME; }
            }
            o->L = S->in.getLayer(go, 0); o->parLen = pl; o->nameLen = nl; o->alive = 1;
            for (int k = 0; k < pl; k++) o->par[k] = pc[k];
            for (int k = 0; k < nl; k++) o->name[k] = nc[k];
        }
        return 0;
    }
    if (step == SN_PROBE_L13) {
        int n = overlap(S, pz, 0, range, 1 << 13), m = n < SN_PROBE_K ? n : SN_PROBE_K;
        h->n = n; h->cnt = m;
        for (int i = 0; i < m; i++) ((void **)rec)[i] = arrAt(S->in.arr, i);
        return 0;
    }
    if (step == SN_PROBE_COIN) {
        int n = overlap(S, pz, 0, range, 1 << 22), m = n < SN_PROBE_CK ? n : SN_PROBE_CK;
        h->n = n; h->cnt = m;
        for (int i = 0; i < m; i++) {
            SnProbeCoin *o = (SnProbeCoin *)rec + i;
            void *c = arrAt(S->in.arr, i);
            o->ptr = c; o->train = 0; o->pos[0] = o->pos[1] = o->pos[2] = 0; o->alive = 0; o->pad = 0;
            if (!alive(c)) continue;
            o->alive = -1;
            void *tr = S->in.getTransform(c, 0);
            if (!alive(tr)) continue;
            float t[3]; S->in.getPosition(tr, t, 0);
            o->pos[0] = t[0]; o->pos[1] = t[1]; o->pos[2] = t[2];
            if (!alive(c)) continue;
            void *go = S->in.getGameObject(c, 0);
            if (!alive(go)) continue;
            o->train = S->in.gcip(go, S->in.mtType, 0); o->alive = 1;
        }
        return 0;
    }
    h->err = SN_PERR_STEP;
    return SN_PERR_STEP;
}

/* ---- set-up and access */
int sn_state_size(void) { return (int)sizeof(SnState); }
int sn_init(SnState *S, const SnInit *in) {
    if (in->stateSize < (int)sizeof(SnState)) return SN_ESIZE;
    if (in->ver != SN_VER) return SN_EVER;
    if (!in->overlap5 || (in->has6 && !in->overlap6) || !in->getBounds || !in->getGameObject || !in->getTransform || !in->getPosition
        || !in->getParent || !in->getName || !in->getLayer || !in->gcip || !in->gchNew || !in->gchFree || !in->nameCb || !in->objCb
        || !in->arr || !in->mtType || !in->bxMem || !in->rpMem || !in->cnMem) return SN_EFN;
    if (in->maxB < 1 || in->maxB > SN_MAXB || in->maxR < 1 || in->maxR > SN_MAXR || in->maxC < 9 || in->maxC > SN_MAXC
        || in->cns != SN_CNS || in->arrN < 1 || in->arrN > (1 << 20)) return SN_ELIM;
    if (*(const uint64_t *)((const char *)in->arr + 0x18) != (uint64_t)in->arrN) return SN_EARR;
    zero8(S, sizeof(SnState));
    copy8(&S->in, in, sizeof(SnInit));
    S->farAt = -999; S->st.frame = -1;
    for (int k = 0; k < SCRN; k++) S->otmp[k].tfar = -1;
    for (int k = 0; k < 8; k++) S->ovfAt[k] = -1;
    return SN_EOK;
}
void sn_set_has6(SnState *S, int has6) { S->in.has6 = has6 && S->in.overlap6 ? 1 : 0; }
void *sn_events(SnState *S, int *n) { if (n) *n = S->evN; return S->ev; }
void *sn_coinlist(SnState *S) { return S->clist; }
void *sn_stats(SnState *S) { fill_stats(S); return &S->st; }
void *sn_state(SnState *S) { return &S->pub; }
