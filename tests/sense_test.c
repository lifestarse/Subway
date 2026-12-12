/* tests/sense_test.c: host test of sense.c (spec section 7, steps 2-3).
   A fake game with the same prototypes and object layouts (+0x10 m_CachedPtr, Il2CppString +0x10/+0x14, Il2CppArray +0x18/+0x20,
   MovingTrain +0xa8/+0xac/+0xcc/+0xd0) drives sense.c (included, so the tests also reach its static helpers).
   Default build: logic checks, then the 2000-frame scenario; the world and the C output go to JSON for tests/sense_ref.js,
   which runs the bot.ts code (HEAD) on the same world and compares frame by frame.
   -DSN_SMALL: tiny tables, overflow checks of every table and of the event buffer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef SN_SMALL
#define OBJN 64
#define COINN 64
#define NAMEN 16
#define NAMEPOOL 256
#define MTN 2
#define EVN 64
#define EVRES 8
#define SCRN 4
#endif
#include "../sense.c"

/* ---------------- checks */
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------------- fake il2cpp objects */
enum { TY_COLL = 0x5101, TY_GO, TY_TR, TY_PT, TY_TRAIN, TY_TYPE };
typedef struct FHdr { void *klass, *monitor, *cached; int32_t type, idx; } FHdr;
typedef struct FStr { void *klass, *monitor; int32_t len; uint16_t ch[]; } FStr;
typedef struct FTrainObj { FHdr h; uint8_t p0[0xa8 - sizeof(FHdr)]; float speed, wagons; uint8_t p1[0xcc - 0xb0]; float dist; uint8_t show, p2[7]; } FTrainObj;
_Static_assert(offsetof(FHdr, cached) == 0x10, "m_CachedPtr");
_Static_assert(offsetof(FStr, len) == 0x10 && offsetof(FStr, ch) == 0x14, "Il2CppString");
_Static_assert(offsetof(FTrainObj, speed) == 0xa8 && offsetof(FTrainObj, wagons) == 0xac && offsetof(FTrainObj, dist) == 0xcc && offsetof(FTrainObj, show) == 0xd0, "MovingTrain");

#define NTMAX 2000
#define INCMAX 6000
#define BIG 1000000
typedef struct { int t; double d[3]; } FMv;
typedef struct { int t0, t1, n, kind; } FGb;           /* reads at a time in [t0, t1): the first n are garbage */
typedef struct FInc {                                   /* one object at a collider address (slot) */
    int slot, from, to, ghost1;                         /* alive in [from, to); returned by queries while dead until ghost1 */
    int hide0, hide1;                                   /* not returned by queries (inactive), still alive */
    int goDead0, goDead1, parDead0, parDead1, tbad0, tbad1, badLen;
    uint32_t native; int L, train, hasPar;
    char par[400], name[400];
    float c[3], h[3];
    int nmv, ngb; FMv mv[4]; FGb gb[2];
    FHdr go, tr, pt; FStr *sName, *sPar;
} FInc;
typedef struct { float s, wagons; float dist[NTMAX]; uint8_t show[NTMAX]; FTrainObj obj; } FTrn;

static struct {
    int nInc, nSlot, nTr, nSh, T;
    FInc *inc; FHdr *coll; int *cur, *rcT, *rc, *hits;
    FTrn *tr; struct { int t; double sh; } sh[8];
    double Wt;
    void *arr; int arrN;
    FHdr mtType;
    long hN, hLive; int hTrain[8192]; uint8_t hUsed[8192];
    long ghostRet, queryOver, garbRead, tbadRead, o5calls, o6calls, clockN;
} G;
static int viol; static char violMsg[300];
static void violate(const char *fn, const char *why) { if (!viol++) snprintf(violMsg, sizeof violMsg, "%s: %s (T %d)", fn, why, G.T); }
static FHdr *chk(const void *p, int type, const char *fn) {
    FHdr *h = (FHdr *)p;
    if (!h) { violate(fn, "null object"); return 0; }
    if (h->type != type) { violate(fn, "wrong object type"); return 0; }
    if (!h->cached) { violate(fn, "destroyed object (managed exception in the game)"); return 0; }
    return h;
}

static void w_reset(int arrN) {
    if (!G.inc) {
        G.inc = calloc(INCMAX, sizeof(FInc)); G.coll = calloc(INCMAX, sizeof(FHdr)); G.cur = calloc(INCMAX, sizeof(int));
        G.rcT = calloc(INCMAX, sizeof(int)); G.rc = calloc(INCMAX, sizeof(int)); G.hits = calloc(INCMAX, sizeof(int)); G.tr = calloc(8, sizeof(FTrn));
    }
    for (int i = 0; i < G.nInc; i++) { free(G.inc[i].sName); free(G.inc[i].sPar); }
    G.nInc = G.nSlot = G.nTr = G.nSh = 0; G.T = 0; G.Wt = 0;
    free(G.arr); G.arrN = arrN;
    G.arr = calloc(1, 0x20 + 8 * (size_t)arrN); *(uint64_t *)((char *)G.arr + 0x18) = (uint64_t)arrN;
    G.mtType.type = TY_TYPE; G.mtType.cached = (void *)1;
    for (int i = 0; i < INCMAX; i++) G.rcT[i] = -1;
}
/* an object; slot -1: a new collider address. par 0: no parent */
static int w_obj(int slot, int from, int to, int L, const char *par, const char *name, float cx, float cy, float cz, float hx, float hy, float hz) {
    FInc *n = &G.inc[G.nInc]; memset(n, 0, sizeof *n);
    if (slot < 0) slot = G.nSlot++;
    n->slot = slot; n->from = from; n->to = to; n->ghost1 = to; n->native = 0x1000 + 16 * (uint32_t)G.nInc; n->L = L; n->train = -1;
    n->goDead0 = n->goDead1 = n->parDead0 = n->parDead1 = n->tbad0 = n->tbad1 = n->hide0 = n->hide1 = -1;
    n->hasPar = par != 0; snprintf(n->par, sizeof n->par, "%s", par ? par : ""); snprintf(n->name, sizeof n->name, "%s", name);
    n->c[0] = cx; n->c[1] = cy; n->c[2] = cz; n->h[0] = hx; n->h[1] = hy; n->h[2] = hz;
    return G.nInc++;
}
__attribute__((unused)) static void w_move(int i, int t, double dx, double dy, double dz) { FInc *n = &G.inc[i]; n->mv[n->nmv].t = t; n->mv[n->nmv].d[0] = dx; n->mv[n->nmv].d[1] = dy; n->mv[n->nmv].d[2] = dz; n->nmv++; }
static void w_garb(int i, int t0, int t1, int nr, int kind) { FInc *n = &G.inc[i]; n->gb[n->ngb].t0 = t0; n->gb[n->ngb].t1 = t1; n->gb[n->ngb].n = nr; n->gb[n->ngb].kind = kind; n->ngb++; }
/* a moving train: distance d0, falls by rate each frame it shows; show switches at the times in sw (first value show0) */
static int w_train(float s, float wagons, float d0, double rate, int show0, const int *sw, int nsw, int NT) {
    FTrn *t = &G.tr[G.nTr]; memset(t, 0, sizeof *t);
    t->s = s; t->wagons = wagons;
    int sh = show0, k = 0; float d = d0;
    for (int T = 0; T < NT; T++) {
        while (k < nsw && sw[k] <= T) { sh = !sh; k++; }
        if (T > 0 && sh) d = (float)((double)d - rate);
        t->dist[T] = d; t->show[T] = (uint8_t)sh;
    }
    t->obj.h.type = TY_TRAIN; t->obj.h.cached = (void *)1; t->obj.h.idx = G.nTr;
    return G.nTr++;
}
static FStr *mkstr(const char *s, int badLen) {
    int n = (int)strlen(s); FStr *o = calloc(1, sizeof(FStr) + 2 * (size_t)n + 2);
    o->len = badLen ? badLen : n; for (int k = 0; k < n; k++) o->ch[k] = (uint8_t)s[k];
    return o;
}
static void w_finalize(void) {
    for (int i = 0; i < G.nInc; i++) { FInc *n = &G.inc[i];
        free(n->sName); free(n->sPar);
        n->sName = mkstr(n->name, n->badLen); n->sPar = mkstr(n->par, 0);
        n->go.type = TY_GO; n->go.idx = i; n->tr.type = TY_TR; n->tr.idx = i; n->pt.type = TY_PT; n->pt.idx = i; }
    for (int s = 0; s < G.nSlot; s++) { G.coll[s].type = TY_COLL; G.coll[s].idx = s; }
}
static inline int inwin(int T, int a, int b) { return T >= a && T < b; }
static void world_at(int T) {
    G.T = T; G.Wt = 0;
    for (int k = 0; k < G.nSh; k++) if (G.sh[k].t <= T) G.Wt += G.sh[k].sh;
    for (int s = 0; s < G.nSlot; s++) G.cur[s] = -1;
    for (int i = 0; i < G.nInc; i++) if (G.inc[i].from <= T) G.cur[G.inc[i].slot] = i;
    for (int s = 0; s < G.nSlot; s++) {
        int i = G.cur[s];
        if (i < 0) { G.coll[s].cached = 0; continue; }
        FInc *n = &G.inc[i]; int al = T < n->to;
        G.coll[s].cached = al ? (void *)(uintptr_t)n->native : 0;
        n->go.cached = al && !inwin(T, n->goDead0, n->goDead1) ? (void *)(uintptr_t)(n->native + 1) : 0;
        n->tr.cached = al ? (void *)(uintptr_t)(n->native + 2) : 0;
        n->pt.cached = !inwin(T, n->parDead0, n->parDead1) ? (void *)(uintptr_t)(n->native + 3) : 0;
    }
    for (int k = 0; k < G.nTr; k++) { FTrn *t = &G.tr[k]; int TT = T < NTMAX ? T : NTMAX - 1;
        t->obj.speed = t->s; t->obj.wagons = t->wagons; t->obj.dist = t->dist[TT]; t->obj.show = t->show[TT]; }
}
static void true_center(const FInc *n, float o[3]) {
    double a[3] = { n->c[0], n->c[1], n->c[2] };
    for (int k = 0; k < n->nmv; k++) if (n->mv[k].t <= G.T) for (int j = 0; j < 3; j++) a[j] += n->mv[k].d[j];
    a[2] += G.Wt;
    if (n->train >= 0) a[2] += G.tr[n->train].dist[G.T < NTMAX ? G.T : NTMAX - 1];
    for (int j = 0; j < 3; j++) o[j] = (float)a[j];
}
static uint32_t qkey(int s) { return (uint32_t)((uint32_t)s ^ (uint32_t)G.T * 7919u) * 0x9E3779B1u; }
static int qcmp(const void *a, const void *b) { uint32_t x = qkey(*(const int *)a), y = qkey(*(const int *)b); return x < y ? -1 : x > y; }
static int fk_query(SnV3 c, SnV3 h, void *arr, SnQ4 q, int mask, const char *fn) {
    if (arr != G.arr) violate(fn, "not the pinned array");
    if (q.x != 0 || q.y != 0 || q.z != 0 || q.w != 1) violate(fn, "rotation");
    double lo[3] = { (double)c.x - h.x, (double)c.y - h.y, (double)c.z - h.z }, hi[3] = { (double)c.x + h.x, (double)c.y + h.y, (double)c.z + h.z };
    int n = 0;
    for (int s = 0; s < G.nSlot; s++) {
        int i = G.cur[s]; if (i < 0) continue;
        const FInc *v = &G.inc[i]; int al = G.T < v->to;
        if (!al && !(G.T < v->ghost1)) continue;
        if (inwin(G.T, v->hide0, v->hide1)) continue;
        if (!((mask >> v->L) & 1)) continue;
        float cc[3]; true_center(v, cc); int in = 1;
        for (int j = 0; j < 3; j++) if (!((double)cc[j] + v->h[j] >= lo[j] && (double)cc[j] - v->h[j] <= hi[j])) in = 0;
        if (!in) continue;
        G.hits[n++] = s; if (!al) G.ghostRet++;
    }
    qsort(G.hits, n, sizeof(int), qcmp);
    if (n > G.arrN) { G.queryOver++; n = G.arrN; }
    for (int k = 0; k < n; k++) ((void **)((char *)G.arr + 0x20))[k] = &G.coll[G.hits[k]];
    return n;
}
static int fk_overlap6(SnV3 c, SnV3 h, void *arr, SnQ4 q, int mask, int qti, void *mi) {
    G.o6calls++; if (qti != 2) violate("overlap6", "qti"); if (mi) violate("overlap6", "mi");
    return fk_query(c, h, arr, q, mask, "overlap6");
}
static int fk_overlap5(SnV3 c, SnV3 h, void *arr, SnQ4 q, int mask, void *mi) {
    G.o5calls++; if (mi) violate("overlap5", "mi");
    return fk_query(c, h, arr, q, mask, "overlap5");
}
static FInc *inc_of_coll(void *c, const char *fn) { FHdr *h = chk(c, TY_COLL, fn); return h ? &G.inc[G.cur[h->idx]] : 0; }
static void garbage(int kind, float *b) {
    static const float K[4][6] = { {0}, { -1001233.0f, 0, 0, 0.5f, 0.5f, 0.5f }, { 7e28f, 7e28f, 7e28f, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 } };
    for (int j = 0; j < 6; j++) b[j] = K[kind][j];
}
static void fk_bounds(void *c, float *b, void *mi) {
    FInc *n = inc_of_coll(c, "get_bounds"); if (mi) violate("get_bounds", "mi");
    if (!n) { for (int j = 0; j < 6; j++) b[j] = 0; return; }
    int s = n->slot; if (G.rcT[s] != G.T) { G.rcT[s] = G.T; G.rc[s] = 0; }
    int k = G.rc[s]++;
    for (int g = 0; g < n->ngb; g++) if (inwin(G.T, n->gb[g].t0, n->gb[g].t1) && k < n->gb[g].n) {
        if (n->gb[g].kind == 4) { true_center(n, b); b[1] = -12.5f - n->h[1]; b[3] = n->h[0]; b[4] = n->h[1]; b[5] = n->h[2]; }   /* just under inQ: y1 -12.5 */
        else garbage(n->gb[g].kind, b);
        G.garbRead++; return; }
    true_center(n, b); b[3] = n->h[0]; b[4] = n->h[1]; b[5] = n->h[2];
}
static void *fk_gameObject(void *c, void *mi) { (void)mi; FInc *n = inc_of_coll(c, "Component.get_gameObject"); return n ? &n->go : 0; }
static void *fk_transform(void *c, void *mi) { (void)mi; FInc *n = inc_of_coll(c, "Component.get_transform"); return n ? &n->tr : 0; }
static void fk_position(void *tr, float *v, void *mi) {
    (void)mi; FHdr *h = chk(tr, TY_TR, "Transform.get_position_Injected"); v[0] = v[1] = v[2] = 0;
    if (!h) return;
    FInc *n = &G.inc[h->idx];
    if (inwin(G.T, n->tbad0, n->tbad1)) { G.tbadRead++; return; }
    true_center(n, v);
}
static void *fk_parent(void *tr, void *mi) { (void)mi; FHdr *h = chk(tr, TY_TR, "Transform.get_parent"); if (!h) return 0; FInc *n = &G.inc[h->idx]; return n->hasPar ? &n->pt : 0; }
static void *fk_name(void *o, void *mi) {
    (void)mi; FHdr *h = (FHdr *)o;
    if (!h || (h->type != TY_GO && h->type != TY_PT)) { violate("Object.get_name", "not a GameObject or Transform"); return 0; }
    if (!h->cached) { violate("Object.get_name", "destroyed object"); return 0; }
    FInc *n = &G.inc[h->idx]; return h->type == TY_GO ? n->sName : n->sPar;
}
static int fk_layer(void *go, void *mi) { (void)mi; FHdr *h = chk(go, TY_GO, "GameObject.get_layer"); return h ? G.inc[h->idx].L : -1; }
static void *fk_gcip(void *go, void *type, void *mi) {
    (void)mi; FHdr *h = chk(go, TY_GO, "GameObject.GetComponentInParent");
    if (type != &G.mtType) violate("GetComponentInParent", "type");
    if (!h) return 0;
    FInc *n = &G.inc[h->idx]; return n->train >= 0 ? &G.tr[n->train].obj : 0;
}
static uint32_t fk_gchNew(void *obj, int pinned) {
    FHdr *h = chk(obj, TY_TRAIN, "il2cpp_gchandle_new"); if (pinned) violate("il2cpp_gchandle_new", "pinned");
    if (G.hN >= 8191) { violate("il2cpp_gchandle_new", "too many"); return 0; }
    uint32_t id = (uint32_t)++G.hN; G.hUsed[id] = 1; G.hTrain[id] = h ? h->idx : -1; G.hLive++; return id;
}
static void fk_gchFree(uint32_t id) {
    if (!id || id > G.hN || !G.hUsed[id]) { violate("il2cpp_gchandle_free", "unknown or freed handle"); return; }
    G.hUsed[id] = 0; G.hLive--;
}
static int fk_clock(int clk, void *ts) { if (clk != 1) violate("clock_gettime", "clock"); int64_t *t = ts; G.clockN++; t[0] = G.clockN / 1000; t[1] = (G.clockN % 1000) * 1000; return 0; }

/* ---------------- the JS side stand-ins: name_cb / obj_cb as entOf parses names (bot.ts:124-139) */
#define NNAME 4096
static char *jsName[NNAME]; static int jsN;           /* names[] in JS: jid -> n */
static char *jsNm[1024]; static int jsNmN;            /* extOf slots: nm -> extId (1..) */
static struct { int L; char *par, *name; } seenKey[NNAME]; static int seenKeyN;
static char *seen13[NNAME]; static int seen13N;
static int ftN, mtN, nameCbN, nameCbNoTable, objCbN;
typedef struct { int pos, kind, jid, skip; } CbEv;    /* events sent from the callbacks; pos = event buffer index at the call */
enum { CB_L13 = 1, CB_FTRAIN, CB_MTRAIN6 };
static CbEv cbEv[8192]; static int cbN;
static SnState *curS;
static int ci_has(const char *s, const char *sub) {   /* /sub/i.test(s) */
    size_t n = strlen(sub);
    for (const char *p = s; *p; p++) { size_t k = 0; while (k < n && p[k] && (p[k] | 32) == (sub[k] | 32)) k++; if (k == n) return 1; }
    return 0;
}
static char *u16s(const uint16_t *p, int n) { char *s = malloc((size_t)n + 1); for (int k = 0; k < n; k++) s[k] = (char)p[k]; s[n] = 0; return s; }
static int js_jid(const char *n) { for (int k = 0; k < jsN; k++) if (!strcmp(jsName[k], n)) return k; jsName[jsN] = strdup(n); return jsN++; }
static void cb_push(int kind, int jid, int skip) { if (cbN < 8192) { cbEv[cbN].pos = curS ? curS->evN : 0; cbEv[cbN].kind = kind; cbEv[cbN].jid = jid; cbEv[cbN].skip = skip; cbN++; } }
static int fk_nameCb(const uint16_t *par, int pl, const uint16_t *name, int nl, int L, void *collider, void *go, int nameId) {
    nameCbN++;
    if (!par || !name) violate("name_cb", "null text");
    FInc *ci = inc_of_coll(collider, "name_cb collider");
    if (ci && go != &ci->go) violate("name_cb", "go is not the collider's");
    char *ps = u16s(par, pl), *ns = u16s(name, nl);
    if (nameId >= 0) {   /* once per (layer, parent, name) */
        for (int k = 0; k < seenKeyN; k++) if (seenKey[k].L == L && !strcmp(seenKey[k].par, ps) && !strcmp(seenKey[k].name, ns)) violate("name_cb", "name asked twice");
        if (seenKeyN < NNAME) { seenKey[seenKeyN].L = L; seenKey[seenKeyN].par = strdup(ps); seenKey[seenKeyN].name = strdup(ns); seenKeyN++; }
    } else nameCbNoTable++;
    char *n = malloc(strlen(ps) + strlen(ns) + 2); sprintf(n, "%s/%s", ps, ns);
    int ramp = !strcmp(ps, "Rigidbody") || ci_has(ns, "ramp");
    int skip = L == 13 && !ci_has(n, "bush") && !ci_has(n, "powerbox");
    int w = ci_has(n, "coin") ? 0 : ci_has(n, "token") ? 2 : 1;
    int notify = ci_has(n, "falling") || ci_has(n, "train_moving");
    /* nm = n.split("/")[1] || "" */
    const char *a = strchr(n, '/'); char nm[400] = "";
    if (a) { const char *b = strchr(a + 1, '/'); size_t len = b ? (size_t)(b - a - 1) : strlen(a + 1); if (len > 399) len = 399; memcpy(nm, a + 1, len); nm[len] = 0; }
    int ext = 0; for (int k = 0; k < jsNmN; k++) if (!strcmp(jsNm[k], nm)) ext = k + 1;
    if (!ext && jsNmN < 1023) { jsNm[jsNmN++] = strdup(nm); ext = jsNmN; }
    int jid = js_jid(n);
    if (L == 13) { int s = 0; for (int k = 0; k < seen13N; k++) if (!strcmp(seen13[k], n)) s = 1;
        if (!s) { seen13[seen13N++] = strdup(n); cb_push(CB_L13, jid, skip); } }
    free(ps); free(ns); free(n);
    return ramp | skip << 1 | notify << 2 | w << 3 | ext << 8 | jid << 18;
}
static void fk_objCb(void *collider, void *go, int jid) {
    objCbN++;
    FInc *ci = inc_of_coll(collider, "obj_cb collider");
    if (ci && go != &ci->go) violate("obj_cb", "go is not the collider's");
    if (jid < 0 || jid >= jsN) { violate("obj_cb", "jid"); return; }
    if (ftN < 6 && ci_has(jsName[jid], "falling")) { ftN++; cb_push(CB_FTRAIN, jid, 0); }
    if (mtN < 6 && ci_has(jsName[jid], "train_moving")) { mtN++; cb_push(CB_MTRAIN6, jid, 0); }
}
static void js_reset(void) {
    for (int k = 0; k < jsN; k++) free(jsName[k]);
    for (int k = 0; k < jsNmN; k++) free(jsNm[k]);
    for (int k = 0; k < seenKeyN; k++) { free(seenKey[k].par); free(seenKey[k].name); }
    for (int k = 0; k < seen13N; k++) free(seen13[k]);
    jsN = jsNmN = seenKeyN = seen13N = ftN = mtN = nameCbN = nameCbNoTable = objCbN = cbN = 0;
}

/* ---------------- state */
static char *stMem; static float *bxM, *rpM, *cnM;
static SnInit IN;
static SnState *st_new(int maxB, int maxR, int maxC) {
    if (!stMem) { stMem = aligned_alloc(64, ((size_t)sn_state_size() + 63) / 64 * 64); bxM = calloc(SN_MAXB * 8, 4); rpM = calloc(SN_MAXR * 4, 4); cnM = calloc(SN_MAXC * 7, 4); }
    memset(&IN, 0, sizeof IN);
    IN.overlap6 = fk_overlap6; IN.overlap5 = fk_overlap5; IN.getBounds = fk_bounds; IN.getGameObject = fk_gameObject; IN.getTransform = fk_transform;
    IN.getPosition = fk_position; IN.getParent = fk_parent; IN.getName = fk_name; IN.getLayer = fk_layer; IN.gcip = fk_gcip;
    IN.gchNew = fk_gchNew; IN.gchFree = fk_gchFree; IN.clock = fk_clock; IN.nameCb = fk_nameCb; IN.objCb = fk_objCb;
    IN.arr = G.arr; IN.mtType = &G.mtType; IN.bxMem = bxM; IN.rpMem = rpM; IN.cnMem = cnM;
    IN.arrN = G.arrN; IN.has6 = 1; IN.qti = 2; IN.obstMask = (1 << 10) | (1 << 13) | (1 << 21);
    IN.maxB = maxB; IN.maxR = maxR; IN.maxC = maxC; IN.cns = SN_CNS; IN.stateSize = sn_state_size(); IN.ver = SN_VER;
    SnState *S = (SnState *)stMem;
    int r = sn_init(S, &IN);
    CHECK(r == 0, "sn_init %d", r);
    curS = S; js_reset(); viol = 0;
    G.hN = G.hLive = 0; memset(G.hUsed, 0, sizeof G.hUsed); G.o5calls = G.o6calls = 0;
    return S;
}
/* the events of the last call */
static int evCount(SnState *S, int kind) { int n = 0, c = 0; SnEvent *e = sn_events(S, &n); for (int k = 0; k < n; k++) if (e[k].kind == kind) c++; return c; }
static SnEvent *evFind(SnState *S, int kind, int i0) { int n = 0; SnEvent *e = sn_events(S, &n); for (int k = 0; k < n; k++) if (e[k].kind == kind && (i0 < 0 || e[k].i[0] == i0)) return &e[k]; return 0; }
__attribute__((unused)) static int has_box(int nb, float x0, float x1, float z0, float z1) {
    for (int k = 0; k < nb; k++) { const float *b = bxM + 8 * k; if (b[0] == x0 && b[1] == x1 && b[4] == z0 && b[5] == z1) return 1; }
    return 0;
}

/* ================= logic checks (default build) ================= */
#ifndef SN_SMALL
static void t_init_errors(void) {
    w_reset(64); w_finalize();
    SnState *S = st_new(64, 8, 40);
    SnInit a = IN;
    a.stateSize = sn_state_size() - 1; CHECK(sn_init(S, &a) == SN_ESIZE, "ESIZE"); a = IN;
    a.ver = 99; CHECK(sn_init(S, &a) == SN_EVER, "EVER"); a = IN;
    a.gcip = 0; CHECK(sn_init(S, &a) == SN_EFN, "EFN"); a = IN;
    a.maxB = SN_MAXB + 1; CHECK(sn_init(S, &a) == SN_ELIM, "ELIM maxB"); a = IN;
    a.cns = 6; CHECK(sn_init(S, &a) == SN_ELIM, "ELIM cns"); a = IN;
    a.arrN = 63; CHECK(sn_init(S, &a) == SN_EARR, "EARR"); a = IN;
    a.has6 = 0; a.overlap6 = 0; CHECK(sn_init(S, &a) == 0, "has6 0 without overlap6");
}
/* hash table: bounded probe, lookups after a rebuild, a full table */
static void t_table(void) {
    w_reset(64); w_finalize();
    SnState *S = st_new(64, 8, 40);
    static char keys[OBJN + 8][32];
    int n = OBJN / 2 + 100, slot;
    for (int i = 0; i < n; i++) {
        void *k = keys[i];
        CHECK(!obj_find(S, k, &slot) && slot >= 0, "new key %d has a free cell", i);
        SnObj *r = &S->obj[slot]; r->used = 1; r->key = k; r->hit = i < 200 ? 10 : 5000; S->objUsed++;
    }
    int found = 0; for (int i = 0; i < n; i++) { SnObj *r = obj_find(S, keys[i], &slot); found += r && r->key == keys[i]; }
    CHECK(found == n, "all %d keys found (%d)", n, found);
    S->tick = 5001; obj_rebuild(S);
    CHECK(S->objUsed == n - 200, "rebuild by age kept %d of %d", S->objUsed, n - 200);
    int lost = 0, kept = 0;
    for (int i = 0; i < n; i++) { SnObj *r = obj_find(S, keys[i], &slot); if (i < 200) lost += r == 0; else kept += r != 0; }
    CHECK(lost == 200 && kept == n - 200, "after rebuild: dropped %d/200, found %d/%d", lost, kept, n - 200);
    for (int k = 0; k < OBJN; k++) if (!S->obj[k].used) { S->obj[k].used = 1; S->obj[k].key = (void *)(uintptr_t)(0x100000 + 16 * k); }
    SnObj *r = obj_find(S, keys[OBJN + 1], &slot);
    CHECK(!r && slot == -1, "full table: no record, no cell");
    /* halving: all records young -> thresholds go down to 1 */
    for (int k = 0; k < OBJN; k++) S->obj[k].hit = k < OBJN / 4 ? 4990 : 5001;
    S->tick = 5002; obj_rebuild(S);
    CHECK(S->objUsed == OBJN - OBJN / 4, "rebuild to threshold 1 keeps the last call's records (%d)", S->objUsed);
}
/* merge sort: stable, as Array.sort */
static void t_sort(void) {
    w_reset(64); w_finalize();
    SnState *S = st_new(64, 8, 40);
    uint32_t r = 7;
    for (int rep = 0; rep < 50; rep++) {
        int n = 1 + rep * 7;
        for (int k = 0; k < n; k++) { r = r * 1664525u + 1013904223u; S->rparts[k].z0 = (double)((r >> 24) % 9); S->rparts[k].l = k;
            S->plat[k].x0 = (double)((r >> 16) % 3) * 0.5; S->plat[k].z0 = (double)((r >> 8) % 5); S->plat[k].y0 = k; }
        for (int k = 0; k < n; k++) S->idx[k] = k;
        sort_idx(S, n, 0);
        int ok = 1; for (int k = 1; k < n; k++) { const SnSpan *a = &S->rparts[S->idx[k - 1]], *b = &S->rparts[S->idx[k]]; if (a->z0 > b->z0 || (a->z0 == b->z0 && a->l > b->l)) ok = 0; }
        CHECK(ok, "ramp sort stable, n %d", n);
        for (int k = 0; k < n; k++) S->idx[k] = k;
        sort_idx(S, n, 1);
        ok = 1; for (int k = 1; k < n; k++) { const SnPlat *a = &S->plat[S->idx[k - 1]], *b = &S->plat[S->idx[k]];
            if (a->x0 > b->x0 || (a->x0 == b->x0 && (a->z0 > b->z0 || (a->z0 == b->z0 && a->y0 > b->y0)))) ok = 0; }
        CHECK(ok, "platform sort stable, n %d", n);
    }
}
/* platforms end to end, ramps with rails, two ramps 22 apart, a ramp of the game's real parts; bxGo of a merged platform; names: "/" in a part, layers */
static void t_merge(void) {
    w_reset(64);
    int A = w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", -20, 5, 140, 10, 5, 40);      /* z 100..180, y 0..10 */
    int E = w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", -20, 5.3f, 140, 10, 5.3f, 40);/* same, y1 10.6: no merge, and it sorts between A and B */
    int B = w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", -20, 5, 220, 10, 5, 40);      /* 180..260 */
    int C = w_obj(-1, 0, BIG, 21, "Chunk_Q", "Roof", -20, 5, 300.75f, 10, 5, 39.25f); /* 261.5..340: gap 1.5 */
    int D = w_obj(-1, 0, BIG, 21, "Chunk_Q", "Roof", -20, 5, 382.5f, 10, 5, 37.5f);/* 345..420: gap 5 */
    w_obj(-1, 0, BIG, 10, "Chunk_R", "Ramp_Wood", 0, 6, 115, 9, 6, 15);            /* ramp 100..130, lane 0 */
    w_obj(-1, 0, BIG, 10, "Rigidbody", "Rail_L", -9.5f, 3, 115, 0.5f, 3, 17);      /* rails: 98..132 */
    w_obj(-1, 0, BIG, 10, "Rigidbody", "Rail_R", 9.5f, 3, 115, 0.5f, 3, 17);
    w_obj(-1, 0, BIG, 10, "Chunk_R", "ramp_small", 20, 6, 215, 9, 6, 15);          /* lane 1: 200..230 */
    w_obj(-1, 0, BIG, 10, "Chunk_R", "RAMP_B", 20, 6, 267, 9, 6, 15);              /* 252..282: 22 after */
    w_obj(-1, 0, BIG, 10, "Seg/A", "Ramp", -10, 6, 315, 0.5f, 6, 15);              /* x0 + x1 = -20: Math.round(-0.5) = -0, lane 0 */
    w_obj(-1, 0, BIG, 10, "Seg", "A/Ramp", -10, 6, 340, 0.5f, 6, 5);               /* the same n, another name record */
    /* a ramp with the game's part names and sizes (stumble at f84690), lane -1, 450..547.8. The span's z1 is the end of the side rails:
       the planner builds the rails as [z1 - 60, z1] (planner.c RAILLEN), so the span must not be split */
    const float rz = 450; int R[5];
    R[0] = w_obj(-1, 0, BIG, 10, "Rigidbody", "Capsule", -20, -4.75f, rz + 27.15f, 9.9f, 18.75f, 27.15f);   /* the lead-in: 0..54.3 */
    R[1] = w_obj(-1, 0, BIG, 10, "Rigidbody", "RampCollider", -20, 11.3f, rz + 59.95f, 8.5f, 18, 23.25f);   /* 36.7..83.2 */
    R[2] = w_obj(-1, 0, BIG, 10, "Rigidbody", "Top", -20, 15.2f, rz + 83.8f, 8.5f, 14, 9);                  /* 74.8..92.8 */
    R[3] = w_obj(-1, 0, BIG, 10, "Rigidbody", "LeftSide", -28.7f, 9.5f, rz + 67.8f, 1.6f, 14, 30);          /* 37.8..97.8 */
    R[4] = w_obj(-1, 0, BIG, 10, "Rigidbody", "RightSide", -11.3f, 9.5f, rz + 67.8f, 1.6f, 14, 30);
    w_finalize(); world_at(0);
    SnState *S = st_new(64, 8, 40);
    SnSenseOut o; int nb = sn_sense(S, 0, 1500, 1, 0, &o);
    CHECK(viol == 0, "fake game contract: %s", violMsg);
    CHECK(nb == 4 && o.nb == 4, "platform boxes %d (want A, E, B+C, D)", nb);
    CHECK(has_box(nb, -30, -10, 100, 180) && has_box(nb, -30, -10, 261.5f - 80 - 1.5f, 340) && has_box(nb, -30, -10, 345, 420), "merged platform boxes");
    int kA = sn_box_of_go(S, &G.inc[A].go), kB = sn_box_of_go(S, &G.inc[B].go), kC = sn_box_of_go(S, &G.inc[C].go), kD = sn_box_of_go(S, &G.inc[D].go), kE = sn_box_of_go(S, &G.inc[E].go);
    CHECK(kB >= 0 && kB == kC && kA != kB && kD != kB && kE != kA && kE >= 0, "bxGo: B and C share a box (%d %d %d %d %d)", kA, kB, kC, kD, kE);
    CHECK(sn_box_of_go(S, (void *)8) == -1 && sn_box_of_go(S, 0) == -1, "bxGo of an unknown go");
    for (int k = 0; k < 5; k++) CHECK(sn_box_of_go(S, &G.inc[R[k]].go) == -1, "ramp part %s made a box", G.inc[R[k]].name);
    CHECK(o.nr == 5, "ramp spans %d (want 5)", o.nr);
    float want[4][3] = { {1, 98, 132}, {2, 200, 230}, {2, 252, 282}, {1, 300, 345} };
    for (int k = 0; k < 4 && k < o.nr; k++) CHECK(rpM[4 * k] == want[k][0] && rpM[4 * k + 1] == want[k][1] && rpM[4 * k + 2] == want[k][2],
        "span %d: %g %g %g", k, rpM[4 * k], rpM[4 * k + 1], rpM[4 * k + 2]);
    const float *rr = rpM + 4 * 4; const FInc *cap = &G.inc[R[0]];
    for (int k = 3; k < 5; k++) { const FInc *sd = &G.inc[R[k]];
        CHECK(rr[0] == 0 && fabsf(rr[1] - (cap->c[2] - cap->h[2])) < 1e-3f && fabsf(rr[2] - (sd->c[2] + sd->h[2])) < 1e-3f,
            "real ramp: span %g %g %g, want lane 0, Capsule z0 .. %s z1", rr[0], rr[1], rr[2], sd->name); }
    CHECK(fabsf(rr[2] - rr[1] - 97.8f) < 1e-3f, "real ramp: length %g (want 97.8)", rr[2] - rr[1]);
    CHECK(S->nameN == 14 || S->nameN == 13, "name records %d", S->nameN);
    int same = 0; for (int k = 0; k < jsN; k++) if (!strcmp(jsName[k], "Seg/A/Ramp")) same++;
    CHECK(same == 1 && nameCbN == S->nameN, "\"Seg/A\" + \"Ramp\" and \"Seg\" + \"A/Ramp\": two name records (%d), one JS name", S->nameN);
    CHECK(o.maxAhead == 345, "maxAhead %g", o.maxAhead);
    /* the probe reads the same */
    static char pout[SN_PROBE_OUT];
    CHECK(sn_probe(S, 0, 1500, SN_PROBE_OBJ, pout) == 0, "probe 1");
    SnProbeHdr *h = (SnProbeHdr *)pout; SnProbeObj *po = (SnProbeObj *)(pout + 16);
    CHECK(h->n == 12 && h->cnt == 8 && po[0].alive == 1 && po[0].nameLen > 0, "probe 1: n %d cnt %d", h->n, h->cnt);
    CHECK(sn_probe(S, 0, 1500, 9, pout) == SN_PERR_STEP, "probe: bad step");
    CHECK(viol == 0, "fake game contract: %s", violMsg);
}
/* a name whose string length is outside 0..4096: skipped with lerr senseName; in the probe outside 0..512: error */
static void t_badname(void) {
    w_reset(64);
    int a = w_obj(-1, 0, BIG, 10, "P", "Bad", 0, 6, 100, 9, 6, 1); G.inc[a].badLen = 5000;
    int b = w_obj(-1, 0, BIG, 10, "P", "Probe", 20, 6, 120, 9, 6, 1); G.inc[b].badLen = 600;
    w_finalize(); world_at(0);
    SnState *S = st_new(64, 8, 40);
    SnSenseOut o; sn_sense(S, 0, 1500, 1, 0, &o);
    CHECK(o.nb == 1 && evFind(S, SN_EV_LERR, SN_LERR_NAME) && evCount(S, SN_EV_LERR) == 1, "bad length: skipped, one lerr (nb %d)", o.nb);
    static char pout[SN_PROBE_OUT];
    CHECK(sn_probe(S, 0, 1500, SN_PROBE_OBJ, pout) == SN_PERR_NAME, "probe: name length 600");
    CHECK(viol == 0, "fake game contract: %s", violMsg);
}
/* trains: ds false while hidden, re-read when shown, sn_mt, sn_cn cn[4]; the 5-argument query and forceFar */
static void t_train(void) {
    w_reset(64);
    int sw[1] = { 5 };
    int T0 = w_train(1.5f, 4, 300, 2.0, 0, sw, 1, 40);
    int c = w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 0, 25, 0, 2.5f, 2.5f, 0.4f); G.inc[c].train = T0;   /* z = 300 + d */
    int p = w_obj(-1, 0, BIG, 22, "Pickup", "Jetpack", 20, 5, 200, 4, 6, 2);
    w_finalize(); world_at(0);
    SnState *S = st_new(64, 8, 40);
    int n = sn_coins(S, 0, 1200, 1);
    CHECK(n == 2, "coin list %d", n);
    SnCoinOut *cl = sn_coinlist(S);
    CHECK(cl[0].l == 2 + 8 && cl[1].ds == 0 && cl[1].mt >= 0 && cl[1].z == 300, "item first (l %d), coin on the hidden train: ds 0 (ds %d mt %d z %g)", cl[0].l, cl[1].ds, cl[1].mt, cl[1].z);
    SnEvent *e = evFind(S, SN_EV_MTNEW, -1);
    CHECK(e && e->d[0] == 1.5 && e->d[1] == 4 && e->d[2] == 300 && e->i[1] == 0, "mtnew: speed, wagons, dist, show");
    CHECK(G.hLive == 1, "one train handle (%ld)", G.hLive);
    int nc = sn_cn(S, 0, 1);
    CHECK(nc == 2 && cnM[7 + 4] == 0 && cnM[7 + 2] == 300, "cn: hidden train, s 0, dz 300 (%g %g)", cnM[7 + 4], cnM[7 + 2]);
    for (int f = 2; f <= 8; f++) { world_at(f - 1); sn_coins(S, 0, 1200, f); }
    cl = sn_coinlist(S);
    CHECK(cl[1].ds == 1 && evCount(S, SN_EV_MTCOIN) == 0, "shown: re-read, ds 1");
    SnMtOut mo; CHECK(sn_mt(S, cl[1].mt, 8, &mo) == 0 && mo.sh == 1 && mo.s == 1.5f && mo.d == G.tr[T0].dist[7], "sn_mt d %g sh %d", mo.d, mo.sh);
    CHECK(sn_mt(S, cl[1].mt + MTN, 8, &mo) == -1 && sn_mt(S, -1, 8, &mo) == -1, "sn_mt of an unknown id");
    world_at(20); nc = sn_cn(S, 0, 21);
    double want = cl[1].z + G.tr[T0].dist[20] - cl[1].dr;
    CHECK(nc == 2 && cnM[7 + 4] == 1.5f && cnM[7 + 2] == (float)want, "cn on the moving train: s %g dz %g want %g", cnM[7 + 4], cnM[7 + 2], want);
    /* the 5-argument overload */
    sn_set_has6(S, 0); long o5 = G.o5calls; SnSenseOut so;
    sn_sense(S, 0, 1500, 21, 0, &so);
    CHECK(G.o5calls > o5 && so.far == 1, "has6 0: overlap5");
    sn_set_has6(S, 1); sn_sense(S, 0, 1500, 22, 0, &so); CHECK(so.far == 0, "no far update after 1 frame");
    sn_sense(S, 0, 1500, 23, 1, &so); CHECK(so.far == 1, "forceFar");
    static char pout[SN_PROBE_OUT];
    CHECK(sn_probe(S, 0, 1200, SN_PROBE_COIN, pout) == 0, "probe 3");
    SnProbeHdr *h = (SnProbeHdr *)pout; SnProbeCoin *pc = (SnProbeCoin *)(pout + 16);
    int okTrain = 0; for (int k = 0; k < h->cnt; k++) if (pc[k].ptr == &G.coll[G.inc[c].slot] && pc[k].train == &G.tr[T0].obj && pc[k].alive == 1) okTrain = 1;
    CHECK(h->n == 2 && okTrain, "probe 3: positions and train");
    (void)p;
    CHECK(viol == 0, "fake game contract: %s", violMsg);
}
#endif

/* ================= overflow checks (-DSN_SMALL) ================= */
#ifdef SN_SMALL
static void t_ovf_objects(void) {
    w_reset(512);
    for (int k = 0; k < 100; k++) w_obj(-1, 0, 10, 10, "Chunk", "Barrier", -30 + (k % 31) * 2, 6, 100 + (k / 31) * 3, 0.5f, 6, 0.5f);
    for (int k = 0; k < 40; k++) w_obj(-1, 10, BIG, 10, "Chunk", "Barrier", -30 + (k % 31) * 2, 6, 200 + (k / 31) * 3, 0.5f, 6, 0.5f);
    w_finalize(); world_at(0);
    SnState *S = st_new(512, 8, 40);
    SnSenseOut o; sn_sense(S, 0, 1500, 1, 0, &o);
    SnEvent *e = evFind(S, SN_EV_OVF, SN_OVF_SNOBJ);
    CHECK(e && e->i[1] == 100 - OBJN && e->i[3] == 100 - OBJN - SCRN, "SNOBJ: k %d lost %d", e ? e->i[1] : -1, e ? e->i[3] : -1);
    CHECK(o.nb == OBJN + SCRN && S->objUsed == OBJN, "full table: %d boxes from table and temporary records", o.nb);
    for (int f = 2; f <= 9; f++) { world_at(f - 1); sn_sense(S, 0, 1500, f, 0, &o); }
    CHECK(o.nb == OBJN + SCRN && S->st.rebuildO == 0, "frame 9: still %d, no rebuild between far updates", o.nb);
    for (int f = 10; f <= 24; f++) { world_at(f + 1); sn_sense(S, 0, 1500, f, 0, &o); }
    CHECK(o.nb == SCRN, "frame 24: the new objects only in temporary records (%d)", o.nb);
    world_at(30); sn_sense(S, 0, 1500, 25, 0, &o);   /* far update: the records not hit for 15 calls dropped, new objects fit */
    CHECK(S->st.rebuildO >= 1 && o.nb == 40 && !evFind(S, SN_EV_OVF, SN_OVF_SNOBJ), "rebuild: %d boxes, rebuilds %d, used %d", o.nb, S->st.rebuildO, S->objUsed);
    CHECK(viol == 0, "fake game contract: %s", violMsg);
}
static void t_ovf_coins(void) {
    w_reset(512);
    for (int k = 0; k < 100; k++) w_obj(-1, 0, 10, 22, "Coins", "Coin", -20 + (k % 3) * 20, 5, 50 + k * 5, 2.5f, 2.5f, 0.4f);
    for (int k = 0; k < 20; k++) w_obj(-1, 10, BIG, 22, "Coins", "Coin", -20 + (k % 3) * 20, 5, 1000 + k * 5, 2.5f, 2.5f, 0.4f);
    w_finalize(); world_at(0);
    SnState *S = st_new(512, 8, 200);
    int n = sn_coins(S, 0, 1200, 1);
    SnEvent *e = evFind(S, SN_EV_OVF, SN_OVF_SNCOIN);
    CHECK(e && e->i[1] == 100 - COINN && e->i[3] == 100 - COINN - SCRN, "SNCOIN: k %d lost %d", e ? e->i[1] : -1, e ? e->i[3] : -1);
    CHECK(n == COINN + SCRN, "coin list %d", n);
    world_at(30); n = sn_coins(S, 900, 1200, 2);   /* the old ones gone from the world, but hit in the last call: kept */
    CHECK(n == SCRN && S->st.rebuildC == 1 && S->coinUsed == COINN, "coin rebuild keeps the last call's records: list %d used %d", n, S->coinUsed);
    n = sn_coins(S, 900, 1200, 3);   /* age 2: dropped */
    CHECK(n == 20 && S->st.rebuildC == 2 && !evFind(S, SN_EV_OVF, SN_OVF_SNCOIN), "coin rebuild: list %d rebuilds %d used %d", n, S->st.rebuildC, S->coinUsed);
    CHECK(viol == 0, "fake game contract: %s", violMsg);
}
static void t_ovf_names(void) {
    w_reset(512);
    char nm[64];
    for (int k = 0; k < NAMEN + 4; k++) { snprintf(nm, sizeof nm, "Barrier_%d", k); w_obj(-1, 0, BIG, 10, "Chunk", nm, 0, 6, 100 + k * 10, 9, 6, 1); }
    w_obj(-1, 0, BIG, 10, "Chunk", "Ramp_Late", 20, 6, 400, 9, 6, 10);       /* past the name table: still a ramp */
    w_obj(-1, 0, BIG, 13, "Chunk", "Trigger_Late", -20, 6, 420, 9, 6, 1);    /* and still skipped */
    w_finalize(); world_at(0);
    SnState *S = st_new(512, 8, 40);
    SnSenseOut o; sn_sense(S, 0, 1500, 1, 0, &o);
    CHECK(S->nameN == NAMEN && evFind(S, SN_EV_LERR, SN_LERR_NAMES) && evCount(S, SN_EV_LERR) == 1, "names: %d records, one lerr senseNames", S->nameN);
    CHECK(o.nb == NAMEN + 4 && o.nr == 1, "names past the table: right flags (nb %d nr %d)", o.nb, o.nr);
    CHECK(nameCbNoTable == 6, "name_cb without a record: %d", nameCbNoTable);
    world_at(1); sn_sense(S, 0, 1500, 2, 0, &o);
    CHECK(o.nb == NAMEN + 4 && nameCbNoTable == 6, "known objects: no more name_cb (%d)", nameCbNoTable);
    /* the pool: long names fill it before the count does */
    w_reset(512);
    char longn[200];
    for (int k = 0; k < 6; k++) { memset(longn, 'a' + k, 100); longn[100] = 0; w_obj(-1, 0, BIG, 10, "P", longn, 0, 6, 100 + k * 10, 9, 6, 1); }
    memset(longn, 'z', 199); longn[199] = 0;
    int big = w_obj(-1, 0, BIG, 10, "Rigidbody", "x", 0, 6, 300, 9, 6, 1); snprintf(G.inc[big].name, sizeof G.inc[big].name, "%s%s", longn, longn);   /* 398 > 255: no table */
    w_finalize(); world_at(0);
    S = st_new(512, 8, 40);
    sn_sense(S, 0, 1500, 1, 0, &o);
    CHECK(S->poolUsed <= NAMEPOOL && S->nameN == NAMEPOOL / 101 && evFind(S, SN_EV_LERR, SN_LERR_NAMES), "pool: %d names, %d units", S->nameN, S->poolUsed);
    CHECK(o.nb == 6 && o.nr == 1 && nameCbNoTable == 6 - NAMEPOOL / 101 + 1, "pool full / long part: flags right (nb %d nr %d, %d calls)", o.nb, o.nr, nameCbNoTable);
    CHECK(viol == 0, "fake game contract: %s", violMsg);
}
static void t_ovf_trains(void) {
    w_reset(512);
    int c[4], T[3];
    for (int k = 0; k < 3; k++) { T[k] = w_train(1.0f + k * 0.5f, 3, 0, 0, 1, 0, 0, 40);
        c[k] = w_obj(-1, 0, BIG, 22, "Coins", "Coin", 0, 25, 200 + k * 50, 2.5f, 2.5f, 0.4f); G.inc[c[k]].train = T[k]; }
    w_finalize(); world_at(0);
    SnState *S = st_new(512, 8, 40);
    int n = sn_coins(S, 0, 1200, 1);
    CHECK(n == 2 && evCount(S, SN_EV_MTNEW) == 2 && evFind(S, SN_EV_LERR, SN_LERR_TRAINS), "train table full: %d coins, lerr senseTrains", n);
    CHECK(G.hLive == 2, "handles %ld", G.hLive);
    SnCoinOut *cl = sn_coinlist(S); int id0 = -1;
    for (int k = 0; k < n; k++) if (cl[k].key == &G.coll[G.inc[c[0]].slot]) id0 = cl[k].mt;
    sn_reset(S);   /* death: no valid coin refers to a train now */
    G.tr[T[0]].obj.h.cached = 0;  /* the first train is destroyed: evicted first */
    world_at(1); G.tr[T[0]].obj.h.cached = 0;
    G.inc[c[0]].to = 0; world_at(1); G.tr[T[0]].obj.h.cached = 0;
    n = sn_coins(S, 0, 1200, 1);
    SnEvent *e = evFind(S, SN_EV_MTFREE, -1);
    CHECK(n == 2 && e && (int)e->i[0] == id0 && evCount(S, SN_EV_MTNEW) == 1 && G.hLive == 2, "eviction: mtfree of the destroyed train, %d coins, handles %ld", n, G.hLive);
    SnMtOut mo; CHECK(sn_mt(S, id0, 2, &mo) == -1, "an evicted train's id is unknown");
    CHECK(viol == 0, "fake game contract: %s", violMsg);
}
static void t_ovf_events(void) {
    w_reset(512);
    for (int k = 0; k < 60; k++) { int i = w_obj(-1, 0, BIG, 10, "Chunk", "Barrier", -30 + (k % 31) * 2, 6, 100 + (k / 31) * 3, 0.5f, 6, 0.5f); w_garb(i, 0, 1, 1, 1); }
    for (int k = 0; k < 400; k++) w_obj(-1, 0, BIG, 21, "Debris", "bit", -30 + (k % 31) * 2, 1, 600 + (k / 31) * 2, 0.5f, 0.5f, 0.5f);   /* far: query ovf, SNOBJ */
    w_finalize(); world_at(0);
    G.arrN = 300; free(G.arr); G.arr = calloc(1, 0x20 + 8 * 300); *(uint64_t *)((char *)G.arr + 0x18) = 300;
    SnState *S = st_new(512, 8, 40);
    SnSenseOut o; sn_sense(S, 0, 1500, 1, 0, &o);
    int n; SnEvent *ev = sn_events(S, &n);
    int resv = 1; for (int k = EVN - EVRES; k < n; k++) if (ev[k].kind != SN_EV_OVF && ev[k].kind != SN_EV_LERR && ev[k].kind != SN_EV_ALIAS && ev[k].kind != SN_EV_MTNEW && ev[k].kind != SN_EV_MTFREE) resv = 0;
    CHECK(n <= EVN && S->evLost == 60 - (EVN - EVRES) && evCount(S, SN_EV_BBAD) == EVN - EVRES && resv, "events: %d in the buffer, %d bbad, %d lost", n, evCount(S, SN_EV_BBAD), S->evLost);
    CHECK(evFind(S, SN_EV_OVF, SN_OVF_QUERY) && evFind(S, SN_EV_OVF, SN_OVF_SNOBJ), "the reserve keeps ovf after a full buffer");
    CHECK(S->bbadN == EVN - EVRES && ((SnStats *)sn_stats(S))->evLost == S->evLost, "bbadN counts written events only (%d)", S->bbadN);
    CHECK(viol == 0, "fake game contract: %s", violMsg);
}
#endif

/* ================= the 2000-frame scenario ================= */
#ifndef SN_SMALL
#define NT 2000
static struct { int dead, shk, cn; double pz, sh, range, crange; } SC[NT];
static uint32_t rng = 12345;
static int rndi(int n) { rng = rng * 1664525u + 1013904223u; return (int)((rng >> 8) % (uint32_t)n); }
static const char *ITEMS[] = { "Pickup/SuperSneakers", "Pickup/Pogostick", "Pickup/Jetpack", "Pickup/Magnet", "Tokens/Token_Letter", "CoinMagnetHolder/Magnet" };
static int coinLine(double u, int lane, float y, const char *par, const char *name) {
    int first = -1;
    for (int k = 0; k < 5; k++) { int i = w_obj(-1, 0, BIG, 22, par, name, 20.0f * lane, y, (float)(u + 12 * k), 2.5f, 2.5f, 0.4f); if (first < 0) first = i; }
    return first;
}
static void build_world(void) {
    w_reset(300);
    /* schedule: run 1 from z 49200 (origin shift at 200), death 700..709, run 2 from 1500 back (NaN shift), death 740..744 (revive),
       origin shift at 1300, flight 1500..1599 (coins only, every 4th coin tick, range 700) */
    double u = 49200, W = 0; int coinTick = 0;
    G.sh[0].t = 200; G.sh[0].sh = -48999.75; G.sh[1].t = 1300; G.sh[1].sh = -3000.5; G.nSh = 2;
    for (int t = 0; t < NT; t++) {
        SC[t].dead = (t >= 700 && t < 710) || (t >= 740 && t < 745);
        SC[t].shk = 0;
        for (int k = 0; k < G.nSh; k++) if (G.sh[k].t == t) { W += G.sh[k].sh; SC[t].shk = 1; SC[t].sh = G.sh[k].sh; }
        if (SC[t].dead) continue;
        int flight = t >= 1500 && t < 1600;
        if (t == 710) { u = 50566; SC[t].shk = 2; }
        else if (t > 0) u += flight ? 6 : 4.1;
        SC[t].pz = W + u;
        SC[t].range = flight ? 0 : 1500 + (t * 37) % 1100;
        SC[t].crange = 0;
        if (flight) { if (coinTick++ % 4 == 0) SC[t].crange = 700; }
        else if (coinTick++ % 6 == 0) SC[t].crange = SC[t].range < 1200 ? SC[t].range : 1200;
        SC[t].cn = !flight;
    }
    /* trains: T1 slow, hidden 0..59 and 600..899; T2 a bad _speed; T3 always shown */
    int sw1[3] = { 60, 600, 900 };
    int T1 = w_train(0.5f, 3, 800, 2.05, 0, sw1, 3, NT);
    int T2 = w_train(7.0f, 2, 0, 0, 1, 0, 0, NT);
    int T3 = w_train(1.0f, 5, 0, 4.1, 1, 0, 0, NT);
    /* the track */
    int ci = 0;
    for (double z = 48800; z < 58800; z += 40 + rndi(20) + rndi(64) / 37.0, ci++) {
        int lane = rndi(3) - 1; float x = 20.0f * lane; char par[64]; snprintf(par, sizeof par, "Chunk_%d", ci % 37);
        switch (rndi(10)) {
        case 0: case 1: case 2: case 3: w_obj(-1, 0, BIG, 10, par, ci % 3 ? "Barrier_Low" : "barrier_high", x, 6, (float)z, 9.4f, 6, 0.45f); break;
        case 4: case 5: w_obj(-1, 0, BIG, 10, par, "Train_Standing", x, 11, (float)(z + 60), 10, 11, 60); break;
        case 6: w_obj(-1, 0, BIG, 21, par, "Roof", x, 7, (float)(z + 50), 10, 7, 50); break;
        case 7: w_obj(-1, 0, BIG, 13, "Stumble", "Trigger", x, 5, (float)z, 9, 5, 1); break;
        case 8: w_obj(-1, 0, BIG, 10, par, "Ramp_Std", x, 6, (float)(z + 15), 9, 6, 15);
                w_obj(-1, 0, BIG, 10, "Rigidbody", "Rail_L", x - 9.5f, 3, (float)(z + 15), 0.5f, 3, 17);
                w_obj(-1, 0, BIG, 10, "Rigidbody", "Rail_R", x + 9.5f, 3, (float)(z + 15), 0.5f, 3, 17); break;
        default: break;
        }
        if (rndi(2)) coinLine(z + 10, rndi(3) - 1, ci & 1 ? 5 : 25, ci % 5 ? "Coins_Line" : "CoinsArc", ci % 5 ? "Coin" : "coin_gold");
        if (ci % 9 == 0) { const char *it = ITEMS[(ci / 9) % 6]; char p[64], n[64]; const char *s = strchr(it, '/');
            snprintf(p, sizeof p, "%.*s", (int)(s - it), it); snprintf(n, sizeof n, "%s", s + 1);
            w_obj(-1, 0, BIG, 22, p, n, 20.0f * (rndi(3) - 1), 6, (float)(z + 30), 4, 6, 2); }
    }
    /* platforms end to end (and one that breaks the merge), as in t_merge */
    for (int k = 0; k < 2; k++) { float z0 = k ? 55000 : 50000;
        w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", -20, 5, z0 + 40, 10, 5, 40);
        w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", -20, 5.3f, z0 + 40, 10, 5.3f, 40);
        w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", -20, 5, z0 + 120, 10, 5, 40);
        w_obj(-1, 0, BIG, 21, "Chunk_Q", "Roof", -20, 5, z0 + 200.75f, 10, 5, 39.25f);
        w_obj(-1, 0, BIG, 21, "Chunk_Q", "Roof", -20, 5, z0 + 282.5f, 10, 5, 37.5f); }
    /* exact limits: platforms 2 apart, ramps 5 and 5.5 apart */
    w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", 20, 5, 55540, 10, 5, 40);
    w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", 20, 5, 55622, 10, 5, 40);
    w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", 20, 5, 56040, 10, 5, 40);           /* x0 0.7 apart: merged */
    w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", 20.7f, 5, 56120, 10, 5, 40);
    w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", 0, 5, 56340, 10, 5, 40);            /* y1 0.55 apart: not merged */
    w_obj(-1, 0, BIG, 21, "Chunk_P", "Roof", 0, 5.275f, 56420, 10, 5.275f, 40);
    w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 0, 2.5f, 51100, 2.5f, 0.4f, 0.4f);   /* y 2.5: okPos needs y > 2 */
    w_obj(-1, 0, BIG, 10, "Chunk_R", "Ramp_Wood", -20, 6, 55815, 9, 6, 15);
    w_obj(-1, 0, BIG, 10, "Chunk_R", "Ramp_Wood", -20, 6, 55850, 9, 6, 15);
    w_obj(-1, 0, BIG, 10, "Chunk_R", "Ramp_Wood", -20, 6, 55885.5f, 9, 6, 15);
    /* ramps with rails, two ramps 22 apart, a ramp at x0 + x1 = -20 */
    w_obj(-1, 0, BIG, 10, "Chunk_R", "Ramp_Wood", 0, 6, 50415, 9, 6, 15);
    w_obj(-1, 0, BIG, 10, "Rigidbody", "Rail_L", -9.5f, 3, 50415, 0.5f, 3, 17);
    w_obj(-1, 0, BIG, 10, "Rigidbody", "Rail_R", 9.5f, 3, 50415, 0.5f, 3, 17);
    w_obj(-1, 0, BIG, 10, "Chunk_R", "ramp_small", 20, 6, 50615, 9, 6, 15);
    w_obj(-1, 0, BIG, 10, "Chunk_R", "RAMP_B", 20, 6, 50667, 9, 6, 15);
    w_obj(-1, 0, BIG, 10, "Chunk_R", "Ramp_Edge", -10, 6, 51715, 0.5f, 6, 15);
    w_obj(-1, 0, BIG, 10, "Chunk_R", "Ramp_Wood", -20, 6, 54015, 9, 6, 15);
    /* zero extents; garbage bounds: corrected on the second read, three bad reads, zeros */
    w_obj(-1, 0, BIG, 10, "Chunk_Z", "Marker", 0, 5, 50200, 0, 5, 0);
    w_garb(w_obj(-1, 0, BIG, 10, "Chunk_B", "Barrier_Garb", 0, 6, 50900, 9.4f, 6, 0.5f), 0, 400, 1, 1);
    w_garb(w_obj(-1, 0, BIG, 10, "Chunk_C", "Barrier_Garb3", 20, 6, 50700, 9.4f, 6, 0.5f), 0, 50, 3, 2);
    w_garb(w_obj(-1, 0, BIG, 10, "Chunk_C", "Barrier_Zeros", -20, 6, 53000, 9.4f, 6, 0.5f), 0, NT, 1, 3);
    /* more colliders than ARRN in one place (also more than MAXB boxes) */
    for (int k = 0; k < 320; k++) w_obj(-1, 0, BIG, 21, "Debris", "bit", -30 + (k % 31) * 2, 1, 51200 + (k / 31) * 2, 0.5f, 0.5f, 0.5f);
    /* destroyed; returned by the query while destroyed; parent / GameObject destroyed while new */
    w_obj(-1, 0, 150, 10, "Chunk_D", "Barrier_Dies", 0, 6, 50300, 9.4f, 6, 0.5f);
    { int g = w_obj(-1, 0, 160, 10, "Chunk_G", "Ghost", 20, 6, 50350, 9.4f, 6, 0.5f); G.inc[g].ghost1 = 200; }
    { int g = w_obj(-1, 0, BIG, 10, "Chunk_PD", "ParentDead", -20, 6, 51000, 9.4f, 6, 0.5f); G.inc[g].parDead0 = 0; G.inc[g].parDead1 = 250; }
    { int g = w_obj(-1, 0, BIG, 10, "Chunk_GD", "GoDead", 0, 6, 51050, 9.4f, 6, 0.5f); G.inc[g].goDead0 = 0; G.inc[g].goDead1 = 260; }
    /* pooled: met again ahead while its record lies behind */
    w_move(w_obj(-1, 0, BIG, 10, "Chunk_PL", "Barrier_Pooled", 0, 6, 50200, 9.4f, 6, 0.5f), 300, 0, 0, 1200);
    /* movement between reads */
    w_move(w_obj(-1, 0, BIG, 10, "Chunk_M", "Mover", -20, 6, 50800, 9.4f, 6, 0.5f), 120, 0, 0, 3);
    w_move(w_obj(-1, 0, BIG, 10, "Chunk_M", "Lifter", 20, 6, 51600, 9.4f, 6, 0.5f), 230, 0, 2, 0);
    w_move(w_obj(-1, 0, BIG, 10, "Chunk_M", "Nudge", 0, 6, 51700, 9.4f, 6, 0.5f), 250, 0, 0, 1.2);
    w_garb(w_obj(-1, 0, BIG, 10, "Chunk_U", "Barrier_Under", -20, 6, 50950, 9.4f, 6, 0.5f), 0, NT, 1, 4);
    /* last near at frame 15 of the 30-frame run, inactive over the death, near again at frame 15 after the revive: the old seen equals the frame */
    { int x = w_obj(-1, 0, BIG, 10, "Chunk_X", "Blinker", -20, 6, 50900, 9.4f, 6, 0.5f); G.inc[x].hide0 = 725; G.inc[x].hide1 = 759; }
    /* names: empty parent and no parent, a long name, "/" in the parent, layer 13 that is not skipped, falling trains */
    w_obj(-1, 0, BIG, 10, "", "Barrier_Low", 20, 6, 50150, 9.4f, 6, 0.5f);
    w_obj(-1, 0, BIG, 10, 0, "Barrier_Low", -20, 6, 50160, 9.4f, 6, 0.5f);
    { char ln[310]; memset(ln, 'x', 300); memcpy(ln, "Long", 4); ln[300] = 0; w_obj(-1, 0, BIG, 10, "LongParent", ln, 0, 6, 50450, 9.4f, 6, 0.5f); }
    w_obj(-1, 0, BIG, 10, "Seg/A", "Ramp", 0, 6, 52715, 9, 6, 15);
    w_obj(-1, 0, BIG, 13, "Bush_Cluster", "trigger", 0, 5, 50550, 9, 5, 1);
    w_obj(-1, 0, BIG, 13, "Props", "PowerBox_1", 20, 5, 51450, 9, 5, 1);
    w_obj(-1, 0, BIG, 13, "Props", "Lamp", 20, 5, 51460, 9, 5, 1);
    w_obj(-1, 0, BIG, 10, "FallingTrain_A", "hull", -20, 11, 50760, 10, 11, 50);
    w_obj(-1, 0, BIG, 10, "Falling_B", "hull", 20, 11, 56000, 10, 11, 50);
    /* moving trains as obstacles: 7 before the first death (the first 6 logged), one first met after the second death */
    for (int k = 0; k < 7; k++) { char p[40]; snprintf(p, sizeof p, "Train_Moving_%d", k); w_obj(-1, 0, BIG, 10, p, "body", 20.0f * (k % 3 - 1), 11, 49500 + 300 * k, 10, 11, 50); }
    G.inc[w_obj(-1, 0, BIG, 10, "Train_Moving_T1", "body", 20, 11, 50100, 10, 11, 60)].train = T1;
    G.inc[w_obj(-1, 0, BIG, 10, "Train_Moving_T3", "body", 20, 11, 52800 + 4510, 10, 11, 100)].train = T3;
    w_obj(-1, 0, BIG, 10, "Train_Moving_late", "body", 0, 11, 55000, 10, 11, 50);
    /* another wrapper at a used address: an obstacle and a coin */
    { int a = w_obj(-1, 0, 300, 10, "Chunk_7", "Barrier_Low", 20, 6, 50500, 9.4f, 6, 0.5f);
      w_obj(G.inc[a].slot, 305, BIG, 10, "Other", "Ramp_Alias", 0, 6, 51415, 9, 6, 15);
      int c = w_obj(-1, 0, 350, 22, "Coins_Line", "Coin", 0, 5, 50250, 2.5f, 2.5f, 0.4f);
      w_obj(G.inc[c].slot, 355, BIG, 22, "Pickup", "Jetpack", -20, 6, 51300, 4, 6, 2); }
    /* coins: pooled forward, garbage bounds (transform used), transform bad too, off lane, stale, "/" in the parent */
    w_move(w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 20, 5, 50100, 2.5f, 2.5f, 0.4f), 250, 0, 0, 900);
    w_garb(w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", -20, 5, 50600, 2.5f, 2.5f, 0.4f), 0, NT, 1, 1);
    { int c = w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 0, 5, 50650, 2.5f, 2.5f, 0.4f); w_garb(c, 0, NT, 1, 3); G.inc[c].tbad0 = 0; G.inc[c].tbad1 = 400; }
    w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 7, 5, 50720, 2.5f, 2.5f, 0.4f);
    w_move(w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 0, 5, 54700, 2.5f, 2.5f, 0.4f), 1520, 0, 0, -500);
    w_obj(-1, 0, BIG, 22, "Pick/ups", "Magnet", 20, 5, 51800, 4, 6, 2);
    w_obj(-1, 0, BIG, 22, "Pick", "ups/Magnet", 20, 5, 51850, 4, 6, 2);
    for (int k = 0; k < 20; k++) w_obj(-1, 0, BIG, 22, "Pickup", "Magnet", 20.0f * (k % 3 - 1), 6, (float)(52000 + 5 * k), 4, 6, 2);
    for (int k = 0; k < 90; k++) w_obj(-1, 0, BIG, 22, "CoinsArc", "coin_gold", 20.0f * (k % 3 - 1), 5, (float)(51900 + 4 * k), 2.5f, 2.5f, 0.4f);   /* more than MAXC */
    w_obj(-1, 0, BIG, 22, "Pickup", "Hoverboard", 0, 5, 52950, 0.3f, 0.3f, 0.3f);   /* extents out of range: extOf / zeros */
    /* coins on trains */
    for (double z = 50000; z <= 50600; z += 60) G.inc[w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 0, 25, (float)(z - 800), 2.5f, 2.5f, 0.4f)].train = T1;
    for (double z = 51700; z <= 52300; z += 100) G.inc[w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 0, 25, (float)(z - 800), 2.5f, 2.5f, 0.4f)].train = T1;
    for (double z = 52600; z <= 53000; z += 100) G.inc[w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", -20, 25, (float)(z - 800), 2.5f, 2.5f, 0.4f)].train = T1;
    G.inc[w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 20, 5, 50300, 2.5f, 2.5f, 0.4f)].train = T2;
    for (double z = 52400; z <= 53000; z += 50) G.inc[w_obj(-1, 0, BIG, 22, "Coins_Line", "Coin", 20, 25, (float)(z + 4510), 2.5f, 2.5f, 0.4f)].train = T3;
    G.inc[w_obj(-1, 0, BIG, 22, "Pickup", "SuperSneakers", 20, 25, (float)(52700 + 4510), 4, 6, 2)].train = T3;
    w_finalize();
}
static void jstr(FILE *f, const char *s) { fputc('"', f); for (; *s; s++) { if (*s == '"' || *s == '\\') fputc('\\', f); fputc(*s, f); } fputc('"', f); }
static void dump_world(FILE *f) {
    fprintf(f, "{\"NT\":%d,\"arrN\":%d,\"maxB\":%d,\"maxR\":%d,\"maxC\":%d,\"shifts\":[", NT, G.arrN, IN.maxB, IN.maxR, IN.maxC);
    for (int k = 0; k < G.nSh; k++) fprintf(f, "%s[%d,%.17g]", k ? "," : "", G.sh[k].t, G.sh[k].sh);
    fprintf(f, "],\"trains\":[");
    for (int k = 0; k < G.nTr; k++) { FTrn *t = &G.tr[k]; fprintf(f, "%s{\"s\":%.9g,\"wagons\":%.9g,\"dist\":[", k ? "," : "", t->s, t->wagons);
        for (int T = 0; T < NT; T++) fprintf(f, "%s%.9g", T ? "," : "", t->dist[T]);
        fprintf(f, "],\"show\":["); for (int T = 0; T < NT; T++) fprintf(f, "%s%d", T ? "," : "", t->show[T]); fprintf(f, "]}"); }
    fprintf(f, "],\"incs\":[");
    for (int i = 0; i < G.nInc; i++) { FInc *n = &G.inc[i];
        fprintf(f, "%s{\"slot\":%d,\"from\":%d,\"to\":%d,\"ghost1\":%d,\"hide\":[%d,%d],\"goDead\":[%d,%d],\"parDead\":[%d,%d],\"tbad\":[%d,%d],\"native\":%u,\"L\":%d,\"train\":%d,\"hasPar\":%d,\"par\":",
            i ? "," : "", n->slot, n->from, n->to, n->ghost1, n->hide0, n->hide1, n->goDead0, n->goDead1, n->parDead0, n->parDead1, n->tbad0, n->tbad1, n->native, n->L, n->train, n->hasPar);
        jstr(f, n->par); fprintf(f, ",\"name\":"); jstr(f, n->name);
        fprintf(f, ",\"c\":[%.9g,%.9g,%.9g],\"h\":[%.9g,%.9g,%.9g],\"mv\":[", n->c[0], n->c[1], n->c[2], n->h[0], n->h[1], n->h[2]);
        for (int k = 0; k < n->nmv; k++) fprintf(f, "%s[%d,%.17g,%.17g,%.17g]", k ? "," : "", n->mv[k].t, n->mv[k].d[0], n->mv[k].d[1], n->mv[k].d[2]);
        fprintf(f, "],\"gb\":[");
        for (int k = 0; k < n->ngb; k++) fprintf(f, "%s[%d,%d,%d,%d]", k ? "," : "", n->gb[k].t0, n->gb[k].t1, n->gb[k].n, n->gb[k].kind);
        fprintf(f, "]}"); }
    fprintf(f, "],\"sched\":[");
    for (int t = 0; t < NT; t++) { char sh[40]; if (SC[t].shk == 2) snprintf(sh, sizeof sh, "\"nan\""); else snprintf(sh, sizeof sh, "%.17g", SC[t].shk ? SC[t].sh : 0.0);
        fprintf(f, "%s{\"dead\":%d,\"pz\":%.17g,\"shift\":%s,\"range\":%.17g,\"crange\":%.17g,\"cn\":%d}", t ? "," : "", SC[t].dead, SC[t].pz, sh, SC[t].range, SC[t].crange, SC[t].cn); }
    fprintf(f, "]}\n");
}
static int train_of(const void *p) { for (int k = 0; k < G.nTr; k++) if (p == &G.tr[k].obj) return k; return -1; }
static int slot_of(const void *p) { const FHdr *h = p; return h ? h->idx : -1; }
/* the events of the last call with the callback events in their places */
static void dump_events(FILE *f, SnState *S, int *first) {
    int n = 0; SnEvent *e = sn_events(S, &n); int c = 0;
    for (int k = 0; k <= n; k++) {
        for (; c < cbN && cbEv[c].pos <= k; c++) {
            fprintf(f, "%s{\"cb\":%d,\"n\":", *first ? "" : ",", cbEv[c].kind); jstr(f, jsName[cbEv[c].jid]); fprintf(f, ",\"skip\":%d}", cbEv[c].skip); *first = 0; }
        if (k == n) break;
        fprintf(f, "%s{\"k\":%d,\"n\":", *first ? "" : ",", e[k].kind); *first = 0;
        if (e[k].jid >= 0 && e[k].jid < jsN && e[k].kind != SN_EV_OVF && e[k].kind != SN_EV_LERR && e[k].kind != SN_EV_CEXT && e[k].kind != SN_EV_MTCOIN && e[k].kind != SN_EV_MTFREE) jstr(f, jsName[e[k].jid]); else fprintf(f, "null");
        fprintf(f, ",\"f\":%d,\"i\":[%d,%d,%d,%d,%d,%d],\"d\":[", e[k].f, e[k].i[0], e[k].i[1], e[k].i[2], e[k].i[3], e[k].i[4], e[k].i[5]);
        for (int j = 0; j < 10; j++) fprintf(f, "%s%.17g", j ? "," : "", e[k].kind == SN_EV_ALIAS || e[k].kind == SN_EV_MTFREE ? 0.0 : e[k].d[j]);
        fprintf(f, "]}");
    }
    cbN = 0;
}
static int scenario(const char *worldPath, const char *outPath) {
    build_world();
    SnState *S = st_new(120, 6, 72);
    FILE *fw = fopen(worldPath, "w"), *fo = fopen(outPath, "w");
    if (!fw || !fo) { printf("cannot write %s / %s\n", worldPath, outPath); return 1; }
    dump_world(fw); fclose(fw);
    int frame = 0, dead = 0, deaths = 0, again = 0; int regAt[8]; for (int k = 0; k < 8; k++) regAt[k] = -1;
    for (int t = 0; t < NT; t++) {
        world_at(t);
        if (SC[t].dead) {
            if (!dead) { dead = 1; deaths++; frame = 0; sn_reset(S); mtN = 0; }
            fprintf(fo, "{\"t\":%d,\"dead\":1}\n", t); continue;
        }
        dead = 0; frame++;
        if (SC[t].shk) sn_shift(S, SC[t].shk == 2 ? NAN : SC[t].sh);
        fprintf(fo, "{\"t\":%d,\"f\":%d,\"ev\":[", t, frame);
        int first = 1; SnSenseOut so; memset(&so, 0, sizeof so);
        cbN = 0;
        if (SC[t].range > 0) { sn_sense(S, SC[t].pz, SC[t].range, frame, 0, &so); dump_events(fo, S, &first); fprintf(fo, "%s{\"mark\":1}", first ? "" : ","); first = 0; }
        int ncl = -1;
        if (SC[t].crange > 0) { ncl = sn_coins(S, SC[t].pz, SC[t].crange, frame); dump_events(fo, S, &first);
            int ne = 0; SnEvent *ev = sn_events(S, &ne);   /* a train registered before a death is not registered again */
            for (int k = 0; k < ne; k++) if (ev[k].kind == SN_EV_MTNEW) { SnTrain *tr = mt_get(S, ev[k].i[0]); int ti = tr ? train_of(tr->p) : -1;
                if (ti >= 0) { if (regAt[ti] >= 0) again++; regAt[ti] = deaths; } } }
        fprintf(fo, "]");
        if (SC[t].range > 0) {
            fprintf(fo, ",\"s\":{\"nb\":%d,\"nr\":%d,\"far\":%d,\"dropB\":%d,\"maxA\":%.9g,\"bx\":[", so.nb, so.nr, so.far, so.dropB, so.maxAhead);
            for (int k = 0; k < so.nb * 8; k++) fprintf(fo, "%s%.9g", k ? "," : "", bxM[k]);
            fprintf(fo, "],\"rp\":["); for (int k = 0; k < so.nr * 4; k++) fprintf(fo, "%s%.9g", k ? "," : "", rpM[k]);
            fprintf(fo, "],\"bog\":{");   /* box of every GameObject in a box: sn_box_of_go */
            int fst = 1, goN = so.nb ? S->boxGo0[so.nb - 1] + S->boxGoN[so.nb - 1] : 0;
            for (int g = 0; g < goN; g++) { const FHdr *h = S->boxGo[g]; fprintf(fo, "%s\"%d\":%d", fst ? "" : ",", h->idx, sn_box_of_go(S, S->boxGo[g])); fst = 0; }
            fprintf(fo, "}}");
        }
        if (ncl >= 0) {
            SnCoinOut *cl = sn_coinlist(S); SnPub *pb = sn_state(S);
            fprintf(fo, ",\"c\":{\"n\":%d,\"cextN\":%d,\"chw\":%.9g,\"cl\":[", ncl, pb->cextN, pb->coinHalfW);
            for (int k = 0; k < ncl; k++) { SnTrain *tr = mt_get(S, cl[k].mt);
                fprintf(fo, "%s[%.17g,%.17g,%.17g,%.17g,%d,%d,%d,%d,%.9g,%.9g,%d]", k ? "," : "", cl[k].z, cl[k].x, cl[k].y, cl[k].dr, slot_of(cl[k].key), cl[k].l,
                    tr ? train_of(tr->p) : -1, cl[k].ds, cl[k].hy, cl[k].hx, (cl[k].jid >= 0 && cl[k].jid < jsN) ? cl[k].jid : -1); }
            fprintf(fo, "]}");
        }
        if (SC[t].cn) {
            int nc = sn_cn(S, SC[t].pz, frame);
            fprintf(fo, ",\"cn\":["); for (int k = 0; k < nc * 7; k++) fprintf(fo, "%s%.9g", k ? "," : "", cnM[k]); fprintf(fo, "]");
        }
        fprintf(fo, "}\n");
        if (viol) break;
    }
    fprintf(fo, "{\"end\":1,\"names\":["); for (int k = 0; k < jsN; k++) { if (k) fputc(',', fo); jstr(fo, jsName[k]); }
    SnStats *st = sn_stats(S);
    fprintf(fo, "],\"cov\":{\"ghostRet\":%ld,\"queryOver\":%ld,\"garbRead\":%ld,\"tbadRead\":%ld,\"nameCbNoTable\":%d,\"handles\":%ld,\"aliasN\":%d,\"names\":%d}}\n",
        G.ghostRet, G.queryOver, G.garbRead, G.tbadRead, nameCbNoTable, G.hLive, st->aliasN, S->nameN);
    fclose(fo);
    CHECK(viol == 0, "fake game contract: %s", violMsg);
    CHECK(G.hLive == 2 && again == 0 && regAt[0] == 0 && regAt[2] == 2, "train handles %ld (T1, T3; T2 has a bad _speed); T1 met before the deaths not registered again (%d)", G.hLive, again);
    CHECK(G.o5calls == 0, "has6: no 5-argument calls");
    printf("sense_test: scenario %d frames, %d objects, %d names, %ld garbage reads, %ld queries over ARRN\n", NT, G.nInc, jsN, G.garbRead, G.queryOver);
    return 0;
}
#endif

int main(int argc, char **argv) {
#ifdef SN_SMALL
    (void)argc; (void)argv;
    t_ovf_objects(); t_ovf_coins(); t_ovf_names(); t_ovf_trains(); t_ovf_events();
    printf("sense_test (small tables OBJN %d COINN %d NAMEN %d NAMEPOOL %d MTN %d EVN %d SCRN %d): %d checks, %d failed\n", OBJN, COINN, NAMEN, NAMEPOOL, MTN, EVN, SCRN, checks, fails);
#else
    t_init_errors(); t_table(); t_sort(); t_merge(); t_badname(); t_train();
    if (argc >= 3) scenario(argv[1], argv[2]);
    printf("sense_test: %d checks, %d failed\n", checks, fails);
#endif
    return fails ? 1 : 0;
}
