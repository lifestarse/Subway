
#define STEPS 200
/* sideways offset left to the target lane, by steps remaining. A lane change covers a fixed stretch of track, not a
   fixed time: sideways speed is half the forward speed (measured over 150 lane changes at speeds 140..250: 0.49..0.51),
   the step of the press counts two thirds. At 250 that is 20 -> 15.9 -> 9.6 -> 3.4 -> 0, at 150 seven steps
   (the fixed five-step table was a step too fast there: second lane change planned too early before a gate, died). */
#define LOFF0(c) ((c) >= nL ? 20.0f : (c) <= 0 ? 0.0f : lof[nL - (c)])
/* Math.Round as the game's lane code has it: a half goes to the even lane (ChangeLane 0x1f4959c..0x1f496b4, CancelLaneChanging 0x1f4adf0..0x1f4ae48) */
#ifdef PLANNER_CHECK
int planner_check_fail;   /* test builds only: moves the prefilter would refuse that reached the hash (see "prefilter") */
#endif
static inline int rne(float x) { int n = (int)x; float f = x - (float)n; return f > 0.5f ? n + 1 : f < -0.5f ? n - 1 : f == 0.5f ? n + (n & 1) : f == -0.5f ? n - (n & 1) : n; }
#define LCN(r, v) ((r) <= 0.01f ? 1 : (r) / (v) > 98 ? 99 : 1 + (int)((r) / (v) + 0.999f))   /* lc of a change that is rem short of its lane at v a step: steps left, plus the one standing in the lane with the flag still up */
/* beam: the MAXS best states (by score) of up to GEN successors are kept per step */
#ifndef MAXS
#define MAXS 200
#endif
#ifndef GEN
#define GEN (5 * MAXS)
#endif
#ifndef HS
#define HS 8192
#endif
#define LCAP 30
/* The search's own clock, for its time budget (st[54]): the CPU's virtual counter, readable from user space on arm64 Linux/Android
   (what the vDSO's clock uses). No libc in the freestanding build, and TinyCC (the fallback build) has no arm64 inline asm: there,
   and on other targets, no clock and no budget. */
#if defined(__aarch64__) && !defined(__TINYC__)
static inline unsigned long long tick_now(void) { unsigned long long v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); return v; }
static inline unsigned long long tick_hz(void) { unsigned long long v; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v)); return v; }
#else
static inline unsigned long long tick_now(void) { return 0; }
static inline unsigned long long tick_hz(void) { return 0; }
#endif
#ifndef RSV
#define RSV 10
#endif
/* forks per search: a dive caught or not by a roof end (report R7) runs both ways; past this many the catch is taken as before */
#define EVMAX 1024
/* part of the step that passes before a front edge reaches us (the height at that moment decides: on top or crash) */
#define FRAC(f) ((f) < 0 ? 0.0f : (f) > 1 ? 1.0f : (f))
/* a ramp's half-width about its lane's centre (its collider bounds as logged: Top x -8.5..8.5, kill f151080; the bot sends no ramp x) */
#define RAMPHW 8.5f
/* a ramp's side rails: every Train_Ramp carries two EntityChildColliders, LeftSide and RightSide, axis-aligned boxes 3.2 x 28 x 60 at its
   lane's centre -+ 7.1..10.3 (RAILC -+ RAILHW), y -4.5..23.5 (RAILT), over the last 60 (RAILLEN) of the span the bot sends: r1 - 60 .. r1
   (near dumps of the stumbles f84690, f642371, f471451 and the rampb lines: at f84690 the lead-in Capsule begins at z -33.7 and RightSide is
   z 4.1..64.1, 37.8 past the span's start). The top is 23.5 along the whole length, a box and not a slanted plate: the side hit of f84690
   came at y 9.2 by the rail's front end. The bot sends no boxes for them: the rail pass in plan() builds them from rp[2] */
#define RAILC 8.7f
#define RAILHW 1.6f
#define RAILT 23.5f
#define RAILLEN 60.0f
/* the half-width a runner coming in from the side lands on under the rails' top. On the lead-in capsule (radius 9.9, round across the lane)
   the contact normal is more sideways than 0.5 past 0.5 * (9.9 + capR + skin) = 6.1 from its axis, a side / corner impact and no landing
   (f471451: CornerLeft + lowerFrontal coming down onto it at 6.5..6.8, where RAMPHW let the plan land with 0.34 to spare); along the rails
   the same number is their inner face less half a radius, 7.1 - 0.5 * capR. RAMPSD: at 6.1 off the axis the capsule's round top lies that
   much under the surface on the axis, (12.1 - sqrt(12.1^2 - 6.1^2)) * 1.124 */
#define RAMPLW 6.1f
#define RAMPSD 1.85f
/* the ramp's body over the rails' top: where its surface is higher than 23.5 its sides (the lane's centre -+ RAMPHW) stand clear of the rails
   between their top and the surface, RampCollider's (y up to 29.3, z r1 - 61.1 .. r1 - 14.6 at f84690) and Top's (y 1.2..29.2, r1 - 23 .. r1 - 5).
   RAMPTE: Top ends that much before the rails and the span; RAMPZF: the surface of the model passes RAILT that far before the span's end */
#define RAMPTE 5.0f
#define RAMPZF (24.0f + (29.2f - RAILT) * 62.0f / 29.0f)
/* over a rail's id in eh (S.eh): the hit was a side hit on that rail or its ramp's body moving into the ramp from outside with no cancel
   (the back zone), the capsule held at the face; only then is the check under that ramp off (there). Rail ids are at most
   1024 + 1 + 63 * 2 + 1, under this bit; eh is not in the state's hash */
#define EHSLIDE 0x8000
/* a train roof's half-width about its lane's centre (the trains' boxes: x -8.5..8.5, 11.5..28.5). Coming down on its side edge the capsule's
   bottom touches it from up to a radius out; past half a radius the contact normal is more sideways than 0.5, a side impact (stumble) in the
   game (OnControllerColliderHit: |normal.x| > 0.5, 0x1f44fcc..0x1f44fdc and 0x1f451ac), within it a landing. capR is st[40] (R = capR as in
   hitKind: whether the skin widens it is not known offline) */
#define ROOFHW 8.5f
/* super-sneakers jump: rise per step, measured (0.2 -> 12 -> 21.9 -> 26.9 -> ... -> 40.2), then an ordinary fall */
#define CJD(k) ((k) == 1 ? 11.8f : (k) == 2 ? 9.9f : (k) == 3 ? 5.0f : (k) == 4 ? 4.0f : (k) == 5 ? 3.1f : (k) == 6 ? 2.3f : (k) == 7 ? 1.7f : (k) == 8 ? 1.1f : (k) == 9 ? 0.7f : (k) == 10 ? 0.3f : (k) == 11 ? 0.1f : 0.0f)
/* a train roof (from the ground up to 20..60), or a tunnel roof up high (70..92 over all lanes): after a pogo stick the runner falls from 160 onto a tunnel roof and runs along it (seen); the model called that a crash and the board was used for nothing */
#define HROOF(q) ((q)[3] - (q)[2] >= 10 && (q)[3] >= 40 && (q)[3] <= 130 && ((q)[2] >= 60 ? (q)[1] - (q)[0] >= 15 : (q)[1] - (q)[0] >= 50))   /* also the top of a gate over all lanes (38.9..53.9): a sneakers jump came down on it and rolled on (seen) */
#define SUPB(q) ((q)[3] >= 20 && (q)[3] < 60 && (q)[2] < 4)
#define PLAT(q) ((q)[3] > 5 && (q)[3] < 20 && (q)[2] < 5 && (q)[5] - (q)[4] > 60)   /* long low box: a platform, not a barrier */
typedef struct { float y, vy, score, rem, rate; signed char lane, lc, ldir, air, dive, roll; unsigned short eh, em; unsigned char p0, p1, sh, gl, tv, cv, sw, sn, fd, jc; unsigned short ev, cy; unsigned char sr, so; } S;   /* so: Round(SourceLanePosition, motor+0x120) is the target lane of the change in progress: it was turned back before the middle between the lanes, and until it ends a turn-back press changes nothing (ChangeLane 0x1f49820..0x1f49834) */   /* sr: the lane change in progress began on a ramp (LaneStateInfo.StartedOnRamp, motor+0x130): StickToGround stays on through it */   /* p1: the step of a planned curve jump (cin[130..]; without that block the fitted table), cy: its take-off height * 64; cv: on the curve of the jump in progress (cin[0..]) */   /* jc: JumpCount > 0 (a jump since the last touchdown: get_CanJump refuses), p0: steps of the forgiving window left (TimeSinceGroundedLast, counted only in Falling and an airborne roll; Jumping, Diving and a curve hold it) */   /* fd: the fast dive is still armed (any touchdown disarms it), ev: the last roof-end fork on the path, id * 2 + 1 for the branch the roof did not catch (0 = none) */   /* sw: steps of the stumble window left (a stumble inside it kills), sn: stumbles on the plan so far */   /* tv: steps of forward travel since the lane change began (the game allows turning back only after a minimum) */   /* sh: steps on which the plan had no safety step before an obstacle */   /* rem: how far x still is from the target lane's centre during a lane change, rate: how far it moves a step (the game's own phase, not steps of a table); eh: the box (index + 1) a side or corner stumble came from since the last lane-change press (at the root the game's EntityHitThisMove, st[70]; a ramp's rail: an id past the boxes', with EHSLIDE after a back-zone hit into the ramp); em: the box a margin-only stumble was charged for (the real contact a step later is the same hit, not a second one) */
static void cp(S *d, const S *s) { *d = *s; }
/* one box as seen during one step (built once per step, the same for every state): front/back edge at the start and end of the step */
typedef struct { float sc; int ix; } SP;
typedef struct { float x0, x1, y0, y1, ab, mg, fP, eP, fE, eE, f0; short id; unsigned char early, plat, low, side, land, roof; } BR;
/* field by field: the source was just written byte by byte, a whole-struct load of it would stall on store forwarding. Every field: cv was
   left out once, and a slot kept the cv of an earlier call (a plan hung at the top of a curve it was not on, then dropped to cin[0]: f134952) */
static inline void cpf(S *d, const S *s) { d->y = s->y; d->vy = s->vy; d->score = s->score; d->rem = s->rem; d->rate = s->rate; d->eh = s->eh; d->em = s->em; d->lane = s->lane; d->lc = s->lc; d->ldir = s->ldir; d->air = s->air; d->dive = s->dive; d->roll = s->roll; d->p0 = s->p0; d->p1 = s->p1; d->sh = s->sh; d->gl = s->gl; d->tv = s->tv; d->cv = s->cv; d->sw = s->sw; d->sn = s->sn; d->fd = s->fd; d->jc = s->jc; d->ev = s->ev; d->cy = s->cy; d->sr = s->sr; d->so = s->so; }

/* bx: nb * 8 floats  x0 x1 y0 y1 z0 z1 w flag   (z relative to the runner, w = own speed of the box towards us, flag 1 = ramp part)
   rp: nr * 4 floats  lane r0 r1 unused          (ramp: surface rises from the ground at r0 to roof height at r1; r1 is also where its side
       rails end, LeftSide / RightSide z1: the rails are built from it, r1 - RAILLEN .. r1)
   cn: nc entries of st[66] floats (0 = 4: snaps before format 68)  lane y z x, then [4] the _speed of the moving train the item rides (0 = none),
       [5] [6] its collider's half-height and half-width (bounds extents, 0 = not read)   (lane + 8: power-up, + 16: token)
   st: lane lc ldir y vy air dive roll speed grav v0 canAct dt diveV forgivingJumpSteps ... (the whole layout: tests/st_format.h).
       From [24] on: values the bot reads from the game's own objects; 0 there means "not read", and the model keeps its own number
   out: [0] action now (0 none 1 L 2 R 3 U 4 D) [1] steps survived [2] max states [3] plan length [4] score*10, then (step, action) pairs
        [30] box-steps left out because a step's list was full (LCAP) [31] step at which the time budget stopped the search (0 = it ran out)
        [32] passes: 1 quick, 2 full, 3 full stopped by the budget no further than the quick pass, whose answer was kept (the bot takes its dead end as one) [33] search time, us (-1: no clock)
        [34] 1 = [36..43] hold the plan's state after its first step (as floats): y vy x air dive roll lane lc. The bot checks the game against it
        [44] when the way ends (not when the budget stopped the search): what killed the successors of the last states alive, a mask of DK_*
        [45] how many successors died there [46] the same mask for the chosen plan's last state alone. For the bot's board call (a ceiling
        over the head alone is no reason for the board) and for ranking dead ends by outcome (clean < stumble < death: the outcome model)
         [47] stumbles on the chosen plan (each one a hit the game survives, outside the stumble window) */
#define DK_FRONT 1   /* ran into a box */
#define DK_LOW 2     /* a low barrier not cleared */
#define DK_SIDE 4    /* moved sideways into a box */
#define DK_HEAD 8    /* only the head margin reaches a box already over us (its front behind us when the step began) and above the body itself */
#define DK_LAND 16   /* came down short of a roof's front */
#define DK_RAMP 32   /* under a ramp */
#define DK_PICK 64   /* a pickup, in the no-pickups mode */
#define DK_STUM 128  /* a stumble inside the stumble window (or two at once): the game kills on the second one */
/* What the game makes of a box the capsule touches (report C1/C5/C9). CharacterCollision.OnControllerColliderHit (0x1f44dec) sorts a hit by its
   normal, CharacterMotor.CheckFrontalImpact (0x1f4b6cc) and CheckSideImpact (0x1f4bd04) act on it; CharacterInfo.Motor_OnImpact (0x1f7395c)
   makes it a stumble, Motor_OnFrontalImpact (0x1f739ac) a death. feet: the capsule's bottom at the contact, hb: the body's height used for the
   overlap, hC: the collider's own height (the step-up limit scales with it), x: the axis at the contact, xb: at the end of the step */
typedef struct { float capR, hC, upR, lowR, cW, cD; } HM;
enum { OC_KILL, OC_LOWER, OC_STUM, OC_STUMC, OC_CLEAR };   /* OC_CLEAR: the feet are over the top, no contact at all */
/* a ramp's surface (the feet on it) with r1 of its span still ahead: the slope's line and the lead-in capsule's, the lower; see the ramps' precompute */
static float rampSurf(float r1, float capR, float skin) {
    float hh = 29.2f - 29.0f * (r1 - 24.0f) / 62.0f, hc = -23.5f + 9.9f + 17.7f / 34.5f * (97.8f - r1 - 9.9f) + (9.9f + capR + skin) * 1.12391f - capR;
    if (hc < hh) hh = hc;
    return hh > 29.2f + skin ? 29.2f + skin : hh; }
static int hitKind(const BR *r, const BR *all, int nAll, const HM *m, float feet, float hb, float dy, float x, float xb, int chg, int ldir) {
    float ov0, ov1, frac, pt; int z;
    /* the axis beside the box by more than half the radius: the normal is more sideways than 0.5, a side impact at any height, a stumble
       (SetSideImpactDepth 0x1f453e4: zones of lerp(CornerImpactRegionDepthMin, Max) by the speed, at most half the box). The middle cancels
       the lane change, back to the lane it came from; the front zone only when moving towards the box; the back zone never */
    if (x < r->x0 - 0.5f * m->capR || x > r->x1 + 0.5f * m->capR) {
        float len = r->eP - r->fP, d = m->cD < len / 2 ? m->cD : len / 2, past = -(r->fP + r->fE) / 2, left = (r->eP + r->eE) / 2;
        int tow = (x < r->x0 && ldir > 0) || (x > r->x1 && ldir < 0);
        if (!chg) return OC_STUM;
        if (past < d) return tow ? OC_STUMC : OC_STUM;
        return left < d ? OC_STUM : OC_STUMC;
    }
    /* a front: the middle of the overlap over the feet, as a part of the height. Over UpperImpactMinHeight it is UpperFrontal; under it the game
       sets the runner on the top when the top is within LowerImpactHeightRatioThreshold of the collider's height over the feet and nothing is
       in the way up there (CanGetOverEdge 0x1f45490: a ray 2 forward at top + ratio * height): LowerFrontal, a stumble. Else Frontal. dy: the
       frame margin, the step-up has to hold one frame of the vertical motion lower as well */
    ov0 = feet > r->y0 ? feet : r->y0; ov1 = feet + hb < r->y1 ? feet + hb : r->y1;
    if (ov1 <= ov0 && feet >= r->y1) return OC_CLEAR;   /* called for a box that only lo of the step reached: at the contact the feet are over it (a phantom stumble, f133182 step 4) */
    /* a top low enough over the feet meets the capsule's round bottom with normal.z >= -0.8 and (not beside it, above) |normal.x| <= 0.5: not an
       impact, only ground contact (OnControllerColliderHit 0x1f44fc4..0x1f44fdc, 0x1f451d0 -> 0x1f452f4); the controller slides up onto the top
       (G5, f5239: landing on the next lane's roof as its front arrived was two stumbles in the plan, none in the game). PROVISIONAL (pending the
       live ImpactFrameState log): the gate is the game's, the height is geometry. An edge h over the bottom of a sphere of radius R gives
       normal.y = (R - h) / R >= 0.6: h <= 0.4 R (taken); if PhysX reports it for the radius plus the skin (st[41]), h <= R - 0.6 (R + skin),
       0.68 instead of 0.8. Against either limit: an arrival 0.3 under a roof's edge stumbled (f125936 -> f125940, the 0.3 is the model's y at the
       front, not read from the game); to settle with the limit: the contact's normal and vertical speed in ImpactFrameState on such an arrival.
       dy: one frame of the vertical motion lower, as the step-up below */
    if (r->y1 <= feet - dy + 0.4f * m->capR) return OC_CLEAR;
    frac = ov1 > ov0 ? ((ov0 + ov1) / 2 - feet) / hb : (r->y0 >= feet + hb / 2 ? 1.0f : 0.0f);
    if (frac <= m->upR && r->y1 <= feet - dy + m->lowR * m->hC) {
        float ry = r->y1 + m->lowR * m->hC; int k, fr = 1;
        for (k = 0; k < nAll; k++) { const BR *o = all + k; if (o == r || o->x1 <= x - m->capR || o->x0 >= x + m->capR) continue;
            if (o->y0 <= ry && o->y1 >= ry && o->fP <= r->fP + 2 + m->capR && o->eP >= r->fP) { fr = 0; break; } }
        if (fr) return OC_LOWER;
    }
    /* a front met during a lane change within CornerImpactRegionWidth of the box's side edge (SetFrontalImpactOffset 0x1f4560c): a stumble, for
       Frontal and UpperFrontal alike. The zone comes from the hit point, the left corner tested first (0x1f4561c..0x1f45648: on a box narrower
       than two widths, a TrainGapCollider, both overlap and it is the left one). Moving away from the box the change goes on, and the plan has
       to be clear of it by the end of the step; moving towards it (left corner going right, right corner going left) the game turns the change
       back (ChangeLane(trunc(source - target)), 0x1f4b894..0x1f4b8d4) while the box holds the runner in z: not modelled, it stays a crash.
       Narrower than the game: CheckFrontalImpact (0x1f4b6cc) takes any corner during a change as OnImpactFrontalLaneChange (Motor_OnImpact
       0x1f7395c, a stumble), either direction, wherever the step ends. Kept narrow on purpose: the wide rule, with the sweep from a high box's
       front arrival, made board call f73587 live (the game killed) and dropped the stumble live1 had in 7 plans (stumplan f13781..f23010).
       Also not modelled: NoCornerCollision (0x1f4ba70), entity type 3 (no turn-back, 0x1f4b768), the entity's _collisionDirections
       (EntityChildCollider +0x28: a corner only on a side whose bit is set, else a kill; taken as All, as with no component, 0x1f45060).
       A ramp's side rails (LeftSide / RightSide) are not boxes here: the rail pass in plan() has their own rule, the corner on the
       outer side only (f642371: RightSide met head-on while changing lane to the right gave fOff 2, RightCorner) */
    pt = x < r->x0 ? r->x0 : x > r->x1 ? r->x1 : x;
    z = pt < r->x0 + m->cW ? 1 : pt > r->x1 - m->cW ? 2 : 0;
    if (chg && ((z == 1 && ldir < 0 && xb + m->capR <= r->x0) || (z == 2 && ldir > 0 && xb - m->capR >= r->x1))) return OC_STUM;
    return OC_KILL;
}
/* W: beam width (at most MAXS), H: the furthest step searched (at most STEPS) */
/* the step a point d ahead is level with (the largest j with ab * j + ex[j] <= d; ab: the relative travel a step at the speed now, ex: the extra
   travel from the speed ramp, exS below). Without a ramp (ex all 0) the old (int)(d / ab) */
static inline int zStep(float d, float ab, const float *ex) { int j = (int)(d / ab);
    if (j > STEPS) { if (ab * STEPS + ex[STEPS] <= d) return j; j = STEPS; }
    while (j > 0 && ab * j + ex[j] > d) j--;
    return j; }
#ifndef BARE_ROOF
#define BARE_ROOF 0   /* 1: the bare mode keeps the roof bonus. Off it is survival alone; known cost: one recorded state (live1 forkplan.f23209) then plans through a roof-end fork whose other branch dies */
#endif
/* na: the moves tried, 5 = all, 1 = none (the passive run of the bare mode, plan()) */
static inline __attribute__((always_inline)) int plan1x(const float *bx, int nb, const float *rp, int nr, const float *cn, int nc, const float *st, char *work, int W, int H, unsigned long long dline, const int na) {
    int *out = (int *)work;                 /* result: first 256 bytes of the work buffer (8 arguments: all in registers) */
    int *hdr = (int *)(work + 256);         /* no static data: everything lives in the caller's work buffer */
    S *cur = (S *)(work + 272), *nxt = cur + GEN, *tmp;
    int G;
    short *tpar = (short *)(nxt + GEN); unsigned char *tact = (unsigned char *)(tpar + GEN); short *sel = (short *)(tact + GEN + (GEN & 1)); short *par = sel + GEN;
    unsigned char *actA = (unsigned char *)(par + STEPS * MAXS);
    int *hkey = (int *)(actA + STEPS * MAXS);
    int *hgen = hkey + HS;
    short *hidx = (short *)(hgen + HS);
    short *list = hidx + HS;
    unsigned char *lcnt = (unsigned char *)(list + STEPS * LCAP);
    unsigned char *cLo = lcnt + STEPS, *cHi = cLo + STEPS * 3;
    short *ahead = (short *)(cHi + STEPS * 3);
    float *sup = (float *)(ahead + STEPS);                       /* roof height under lane l at step i, 0 = none */
    unsigned char *hasB = (unsigned char *)(sup + STEPS * 3);    /* bit0: obstacle at body height in lane, bit1: one that can be rolled under */
    unsigned char *lowA = hasB + STEPS * 3;                      /* the same, OR-ed over the next 8 steps */
    unsigned char *endA = lowA + STEPS * 3;                      /* roof under this lane ends within the next steps */
    unsigned char *coinA = endA + STEPS * 3;
    float *rh = (float *)(coinA + STEPS + 8 - ((STEPS) & 7)), *rw = rh + STEPS * 3;
    float *pf = rw + STEPS * 3;
    float *cY = pf + STEPS * 3, *cX = cY + STEPS * 3, *supR = cX + STEPS * 3;   /* supR: roof under the lane at any point of the step, no margins */            /* mean height and sideways position of the coins in a (step, lane) cell; cLo = their number */                                  /* station platform under lane l at step i (low, long, walkable on top), 0 = none */
    unsigned char *supF = cHi;
    BR *brec = (BR *)(supR + STEPS * 3); unsigned char *stF = (unsigned char *)(brec + LCAP); float *tpar2 = (float *)(stF + STEPS);
    S *s0 = (S *)(tpar2 + 2 * GEN);   /* the states after the first step, kept for the prediction the bot checks (out[34..43]) */
    unsigned short *evA = (unsigned short *)(s0 + MAXS), *evB = evA + STEPS * MAXS, *evM = evB + STEPS * MAXS; unsigned char *evOk = (unsigned char *)(evM + GEN);   /* per step and slot: the fork tag of the state kept (evA) and of one merged into it (evB, the merge: evM); evOk: 2 * EVMAX */
    int br, frk = 0, eid = 0, evN = 1;   /* br 1: the second run of a move, the branch the roof end did not catch; frk: this move forked (eid) */
    int lcapDrop = 0, cutAt = 0, s0n = 0, s0i = -1, dC = 0, dN = 0, fr0v = 1; unsigned char dcs[MAXS]; float fr0[16][8];   /* fr0: the first step frame by frame (out[49..56]) of the states after step 0 by slot; fr0v: the slots still are those of s0 */   /* tpar2: GEN (score, index) pairs for the beam cut */   /* stF: per step 1 = coins, 2 = ramps, 4 = power-up near */
    /* pickups (report abil-3): ObjectDetector::CheckCollisions 0x1f93638 casts a thin ray each frame over the frame's travel (a second one along the movement),
       from the runner plus PickupDetector::GetRaycastOutOffset 0x25c41e8: y = abilities ColliderHeight * 0.5 (st[67]; 9: CharacterMotorConfig +0x64, the
       dumped config). An item is taken where that ray meets its collider: within its half-height of the ray's height over the step and its half-width of the
       runner's x. Coins share one collider (cext: half 6.5, 10, 6.5 when not sent); a power-up whose size was not sent takes the coin's. The detector's x and
       z offsets (+0x2c, +0x34) and its type (+0x80) are not read: taken as 0 and set */
    int cs = st[66] > 4.5f && st[66] < 16.5f ? (int)st[66] : 4;
    float pkR = (st[67] > 1 && st[67] < 50 ? st[67] : 9.0f) * 0.5f, chy = 0, chx = 0;
    /* the game's own curve for the jump in progress (super-sneakers jump, pogo stick: CustomJumping follows an AnimationCurve, not gravity), read by the bot from the state object: cin[0] steps known, cin[1+i] height at the end of step i, cin[65+i] vertical speed there. Kept in the work buffer at 1 MiB, 0 when there is none */
    const float *cin = (const float *)(work + (1 << 20)); int cK = (int)cin[0];
    /* cin[130..]: the jump a press starts while the abilities carry a JumpCurveOverride (super sneakers), built by the bot from the game's curve, JumpHeight and
       T = sqrt(2 H / |config gravity|) (Jump 0x1f48404 -> ForceCustomJump 0x1f48bc8): cin[130] steps, cin[131+k] height over the take-off at the end of step k (the
       press step first; the jump starts a frame into it), cin[195+k] vertical speed there. The last step holds the gravity frames after the curve's end. 0 steps:
       not sent (snaps from before it, or the bot could not read the curve and logged that): the fitted table CJD and the old test for a curve jump stand in */
    int cjK = (int)cin[130]; const float *cjY = cin + 131, *cjV = cin + 195;
    int hiOK = st[3] > 40.0f;
    float minT = st[21];   /* forward travel a lane change needs before it can be turned back (the game's MinimumTravelBeforeAllowingLaneChange); negative = never */
    const int bare = st[73] > 0.5f;   /* format 74: survival only (see below, "bare") */
    const float roofB = bare && !BARE_ROOF ? 0.0f : 0.6f;
    int avoid = bare ? 0 : st[20] > 1.5f ? 2 : st[20] > 0.5f;   /* 2: every pickup costs heavily instead (the fallback when no route is free of them) */   /* st[20]: the mode in which picking up a coin, power-up or token counts as a crash */
    float v = st[8], g = st[9], v0s = st[10], dt = st[12], diveV = st[13], diveB = st[36] > 0 ? st[36] : st[13];   /* diveV: DiveSpeed now (fast after a flight or a pogo jump), diveB: the config's, all that is left after a touchdown (UpdateMovement 0x1f4a13c..0x1f4a144: SetFastDive(false)) */
    /* st[18]: steps the super sneakers still last (0 = not known / not worn), st[19]: the normal take-off speed. A jump
       planned for after they run out is a normal jump (jumped onto a roof counting on a second high jump, the sneakers
       ended 10 frames later, died in a gate). A jump already in the air keeps its curve (measured). */
    int snk = (int)st[18]; float v0n = st[19] > 1 ? st[19] : v0s;
    int canAct = st[11] > 0.5f; int sinceLane = (int)st[16], lastDir = (int)st[17];
    /* from the game (0 = not read). [30] the forgiving-jump window in frames (config GroundedTimeExtensionForForgivingJumps / frame time).
       get_CanJump (0x1f484c8) takes a press while TimeSinceGroundedLast < the window; that time grows by the frame time after the move
       (UpdateGroundedInfo from StickToGround / FallingState.OnAfterMovement) and a press runs one frame after it is sent (the input
       queue), so after a step whose last nf frames fell the presses of the next k steps are taken while nf + 1 + 3k < window (report J2/J3).
       Not read: the old 2 steps for every nf. [14] the window left now (TimeSinceGroundedLast, any airborne state), [32] JumpCount.
       [51] steps a roll stays low: RollDuration where the config ends rolls by it (_endRollAutomatically, RollingState.OnAfterMovement
       0x202a8bc), else the RollFinished clip as the bot measures it (flag rise to fall). Every roll start uses it. 11 (a 34-frame clip)
       only for snapshots older than the field.
       [31] RunStateInfo.DisallowJump: set by CustomJumpingState.SetupJump (0x2028d44) from the jump's settings, cleared by its OnExit
       (0x2028ee0): SwitchState (0x1f4786c) out of CustomJumping, on the first frame past the curve's end that falls (OnAfterMovement 0x202904c ->
       CheckFalling 0x1f4b698) or lands (SwitchState(9)), or a dive (Dive 0x1f48c9c). get_CanJump (0x1f484c8) refuses any jump while it is set.
       The plan holds it while the root's curve runs (t.cv: the curve's last step, a dive and a roll end it); with no curve sent, for the whole plan */
    int fjP[4], rollN = st[51] >= 1 ? (st[51] > 60 ? 60 : (int)st[51]) : 11, noJ = st[31] > 0.5f;
    { int nf; for (nf = 0; nf < 4; nf++) { float k = st[30] > 0 ? (st[30] - nf - 1) / 3.0f : 2; fjP[nf] = k <= 0 ? 0 : k > 20 ? 20 : (int)k + (k - (int)k > 0.001f); } }
    /* [35] the jump follows the ability's curve (JumpCurveOverride: 2 set, 1 none, 0 not read). The game picks the curve by that override
       (CharacterMotor.Jump 0x1f4845c, report D4); without the flag the model's old test (a take-off speed above a 31 high jump) stays */
    int cvF = st[35] > 1.5f ? 2 : st[35] > 0.5f ? 1 : 0;
#define CURVEJ(v0) (cjK > 0 ? ((v0) == v0s && !(snk > 0 && i >= snk)) : cvF ? (cvF == 2 && (v0) == v0s && !(snk > 0 && i >= snk)) : (v0) * (v0) > 2 * g * 31)   /* the last: snaps with neither the table nor st[35] */
    /* [39]/[42] the top of the capsule over the feet standing / rolling (CharacterController height + skin width; UpdateCollision 0x1f4a7fc
       sets the height from the abilities' ColliderHeight, a roll shrinks it). The planner keeps its old margins over it: 14 and 5 were
       the measured 9.2 and 4.7 plus 4.8 / 0.3 (report R8) */
    float hTopRun = st[39] > 3 && st[39] < 40 ? st[39] : 9.2f, hTopRoll = st[42] > 1 && st[42] < 40 ? st[42] : 4.7f, hdRun = hTopRun + 4.8f, hdRoll = hTopRoll + 0.3f, hwX = 3.0f;   /* hwX: the half-width a box is tested with = the capsule radius + 1 of side margin (report C7; was a bare 3) */
    /* The margins, as explicit quantities (report 4.4). [55] steps of slack wanted before an obstacle: a box that would be hit that many steps
       further on marks the step (sHit), it does not kill. 1 (also when not sent) is one planner step = three frames; the bot asks for 2 after
       a lost frame and while the board cannot be called. [56] 1 = one frame of margin on top: a box (not a roof or platform) that went past
       less than one frame of travel ago, a low barrier cleared by less than one frame of the vertical motion and a box overhead within one
       frame of it mark the step as well. Marks only rank the survivors (fewest first), they never end a route */
    int slk = st[55] > 1.5f ? 2 : 1, fm = st[56] > 0.5f;
    /* The outcome of a hit (report C1/C2/C4/C5/C9, hitKind above). [40] capsule radius, [41] skin width; [57] the stumble window, s
       (StumbleConfig.Duration of the Default group: StumbleBehaviour.Stumble 0x1f891cc kills on a second stumble while the first one's group
       timer runs); [37] stumble state + 1 and [38] the window left now, s (state 1 with its group active: the next stumble kills);
       [58] UpperImpactMinHeight, [59] LowerImpactHeightRatioThreshold, [60] CornerImpactRegionWidth, [61]/[62] CornerImpactRegionDepthMin/Max
       (CharacterMotorConfig +0x6c..+0x7c); the side zones scale with (ForwardSpeedTarget [43] - start [45]) / (end [46] - start).
       Not read: the values of the game's config as dumped (instances.jsonl), 2.0 / 0.2 for the capsule (report R8) */
    /* StickToGround 0x1f4b02c (called from Running and Rolling after the move): ray 1 goes down from the capsule's centre, h + 1 long (0x1f4b1cc), so it
       finds ground up to h / 2 + 1 under the feet; if it misses, ray 2 starts config.SkipHolesLookaheadDistance (+0x20) further on in z (0x1f4b1fc,
       0x1f4b248) and is h / 2 + 0.5 long (0x1f4b2ac): a surface from 0.5 under the feet up to the centre. A hit sets Grounded and Velocity.y =
       min(.., -0.01) (0x1f4b3c8..0x1f4b3e0), the position is not touched: with no floor contact gravity adds g * dt each frame and the runner sinks at
       that speed, grounded. Off when config.StickToGround (+0x1c) is clear and during a lane change that did not start on a ramp (0x1f4b08c /
       0x1f4b3a0: IsChangingLane +0x108 without StartedOnRamp +0x130, which ChangeLane 0x1f49654 copies from TouchingRamp +0xde).
       [68] the lookahead, [69] 1 = read, + 2 StickToGround on, + 4 StartedOnRamp now. Not read: 4 and on, the game's config as dumped */
    /* the runner's feet rest one skin width over any surface (report G10: y 0.2 on the track, 29.4 on a roof at 29.2; [41], not read: 0.2 as logged):
       every support below is the surface's top + skinW. A LowerFrontal teleport alone goes to the top itself (CheckFrontalImpact 0x1f4b840) */
    float skinW = st[41] > 0 && st[41] < 5 ? st[41] : 0.2f;
    float skipZ = ((int)st[69] & 1) && st[68] >= 0 && st[68] < 50 ? st[68] : 4.0f; int stkOn = ((int)st[69] & 1) ? ((int)st[69] & 2) != 0 : 1;
    float brg[STEPS * 3], brH[STEPS * 3], gpS[STEPS * 2], rlF[STEPS * 3], rlE[STEPS * 3]; unsigned char rlK[STEPS * 3];   /* rlF / rlE: front and end of the ramp side rails that reach this step in this lane, relative to the runner as the step begins (1e9 = none), rlK: their ramp */
    unsigned char brN[STEPS * 3], rmF[STEPS * 3], supA[STEPS * 3], plF[STEPS * 3], edF[STEPS * 3];   /* brg / brH: top of the train roof / high roof ray 2 finds from every frame of the step that needs it (0 = none), brN: those frames; rmF: frames of the step a ramp that ends in it is still under the axis (supF for roofs, plF for platforms and high roofs); edF: a support's end passes the axis inside the step; gpS: top of a box over the line between two lanes (TrainGapCollider) */
    HM hmR, hmL; int winS, sw0 = 0;
    { float capR = st[40] > 0.1f && st[40] < 20 ? st[40] : 2.0f, skin = st[41] > 0 && st[41] < 5 ? st[41] : 0.2f, wd = st[57] > 0.1f && st[57] < 60 ? st[57] : 5.0f, tS;
      float s0 = st[45] > 1 ? st[45] : 140.0f, s1 = st[46] > s0 ? st[46] : 250.0f, sv = st[43] > 1 ? st[43] : v;
      tS = s1 > s0 ? (sv - s0) / (s1 - s0) : 0; tS = tS < 0 ? 0 : tS > 1 ? 1 : tS;
      hmR.capR = capR; hwX = capR + 1.0f; hmR.hC = hTopRun - skin; hmR.upR = st[58] > 0.1f && st[58] < 1 ? st[58] : 0.66f; hmR.lowR = st[59] > 0.1f && st[59] < 1.5f ? st[59] : 0.72f;
      hmR.cW = st[60] > 0.5f && st[60] < 20 ? st[60] : 5.66f;
      { float d0 = st[61] > 0.5f && st[61] < 60 ? st[61] : 8.0f, d1 = st[62] >= d0 && st[62] < 60 ? st[62] : (d0 > 13.0f ? d0 : 13.0f); hmR.cD = d0 + (d1 - d0) * tS; }
      hmL = hmR; hmL.hC = hTopRoll - skin;
      winS = (int)(wd / dt + 0.999f); if (winS > 250) winS = 250; if (winS < 1) winS = 1;
      if (st[37] > 1.5f && st[37] < 2.5f && st[38] > 0) { float k = st[38] / dt + 0.999f; sw0 = k > 250 ? 250 : (int)k; } }
    int i, b, k, s, a, n, m, alive = 0, maxn = 1, N = STEPS, nB = 0, kk;
    float lof[8], dL, crate; int nL, pr0 = 0;   /* lof: the bot's table, only to read a bare lc (st[1]); dL, crate: sideways travel a step of a lane change and of a cancelled one */
    float vd = v * dt; int npw = 0, pwS[8]; float pwY[8], pwW[8], pwX[8], pwHY[8], pwHX[8];
    /* The forward speed over the horizon (report SPD-1). SpeedController.UpdateSpeedTarget (0x1f9c160) sets ForwardSpeedTarget = Min + clamp(curve(E / T),
       0, 1) * (Max - Min) every frame the motor can accelerate (get_CanAccelerate 0x1f477f0), E (ElapsedRunTime) growing by the frame time (UpdateMovement
       0x1f49f38), and Running (grounded), Jumping and Rolling take it as Velocity.z (AccelerateToTargetSpeed 0x1f4b68c). So the speed grows by a, the
       target's slope, up to where the curve ends. [64] that end, Min + clamp(curve(1), 0, 1) * (Max - Min) (CurveAtTime 0x2028ce8 clamps E / T to 1;
       Max for a linear curve; older snaps sent Max), [65] a, u/s^2, from the live curve (0 = not accelerating). The time left to E = T is not sent:
       a is held until v reaches the end. [64] = 0 (not read, older snaps): the default config's linear curve from [44..47], a = (end - start) / T
       while E < T, up to end. A falling target is not followed. Falling, Diving and a curve jump hold Velocity.z and the landing catches up with
       the target; the table is one for all routes, so on the ramp alone a route is off by a * t_air^2 / 2 there (0.3 after a second in the air).
       A target raised while in the air (a headstart's end: AdjustSpeedTarget 0x1f4a7d0 adds to E before FinishFlight) is the airborne branch
       below. exS[j]: the travel beyond v * dt * j after j steps */
    float spA = 0, spMax = 0, exS[STEPS + 1];
    if (st[64] > 1) { spMax = st[64]; spA = st[65]; }
    else if (st[45] > 1 && st[46] > st[45] && st[47] > 0 && st[44] >= 0 && st[44] < st[47]) { spMax = st[46]; spA = (st[46] - st[45]) / st[47]; }
    if (!(spA > 0) || v >= spMax) spA = 0;
    { float tc = spA > 0 ? (spMax - v) / spA : 0;
      for (i = 0; i <= STEPS; i++) { float t = i * dt; exS[i] = spA <= 0 ? 0 : t <= tc ? 0.5f * spA * t * t : 0.5f * spA * tc * tc + (spMax - v) * (t - tc); } }
    /* An airborne start under a target above Velocity.z (report SPD-1 / SPD-2, a headstart's end: 55..110 over it): Falling, Diving and a curve hold
       Velocity.z and the touchdown takes the target (st[43], read), which grows on with the ramp meanwhile. The touchdown is the start's own fall
       by gravity, frame by frame, down to y 0: a roof under it lands earlier, so the plan's catch-up comes late there (still nearer than none). One
       table for all routes: a dive lands sooner, a jump later. Off for a target under v + 1 (a rising Jumping takes the target as it goes) */
    if (st[5] > 0.5f && st[43] > v + 1 && st[43] < 5000 && g > 0) {
        float h = dt / 3, yf = st[3], vyf = st[4], tL = -1, vE = spA > 0 ? spMax : st[43], ac = 0; int f;
        for (f = 1; f <= 3 * STEPS && tL < 0; f++) { vyf -= g * h; yf += vyf * h; if (yf <= 0) tL = f * h; }
        if (tL < 0) tL = 3 * STEPS * h;
        exS[0] = 0;
        for (i = 0; i < STEPS; i++) { for (f = 1; f <= 3; f++) { float tf = i * dt + f * h, vt = st[43] + spA * tf; ac += ((tf > tL ? (vt < vE ? vt : vE) : v) - v) * h; } exS[i + 1] = ac; } }
    /* [52] the duration of a lane change begun now (GetLaneChangeDuration 0x1f4922c: LaneChangeDuration / max(1, speed / MinSpeed)). The game
       moves x linearly over it (ApplyLaneChangeVelocity 0x1f4aec0, LaneChangeXCurve is a straight line): 20 * dt / T a step, for as many steps
       as that takes (report L1, L6: no floor, no cap on the steps). Not read: the measured half the forward speed, at least 3.
       A change is followed by its exact offset (S.rem / S.rate); lof is the bot's table, used only to read a bare lc (st[1]) when the game's
       LaneStateInfo was not read (old snaps, tests).
       [63] a cancelled change (CancelLaneChanging 0x1f4ad74, after a side hit) goes back at 0.5 s a lane whatever the speed (fmov 0.5 at
       0x1f4ae68: Duration = 0.5 * |target - x / 20|, report L3): 20 * dt / 0.5 a step, 2.0 at 20 fps steps. Not read: 0.5 */
    { float o; dL = st[52] > 0.05f && st[52] < 2 ? 20.0f * dt / st[52] : 0.5f * v * dt; if (!(st[52] > 0.05f && st[52] < 2) && dL < 3.0f) dL = 3.0f; o = 20.0f - 0.66f * dL; lof[0] = 20.0f; nL = 1;
      while (nL < 6 && o > 0.5f) { lof[nL++] = o; o -= dL; }
      lof[nL++] = 0.0f; for (i = nL; i < 8; i++) lof[i] = 0.0f;   /* lc runs nL .. 1, the last step stands in the lane (offset 0) */
      crate = 20.0f * dt / (st[63] > 0.05f && st[63] < 5 ? st[63] : 0.5f); }
    if (hdr[1] != 0x5AB07) { for (i = 0; i < HS; i++) hgen[i] = 0; hdr[0] = 0; hdr[1] = 0x5AB07; }
    G = hdr[0];
    for (i = 0; i < STEPS; i++) { lcnt[i] = 0; }
    for (i = 0; i < STEPS * 3; i++) { cLo[i] = 0; cHi[i] = 0; cY[i] = 0; cX[i] = 0; plF[i] = 0; edF[i] = 0; }
    for (b = 0; b < nb; b++) {
        const float *q = bx + b * 8;
        float ab = (v + q[6]) * dt; int ilo, ihi;
        if (q[7] != 0) continue;
        if (ab < 0.5f) ab = 0.5f;
        { float mg = q[3] < 20 ? 6.0f : 3.0f, zf = fm ? ab / 3 : 0;   /* low obstacles get extra room in front and behind */
          if (q[5] + 3 + zf < 0) continue;
          if (q[5] + mg + zf < 0) continue;
          ilo = zStep(q[4] - mg, ab, exS) - slk; if (ilo < 0) ilo = 0;
          ihi = zStep(q[5] + mg + zf, ab, exS); if (ihi >= STEPS) ihi = STEPS - 1; }
        for (i = ilo; i <= ihi; i++) { if (lcnt[i] < LCAP) list[i * LCAP + lcnt[i]++] = (short)b; else lcapDrop++; }   /* a full list hides the box in that step: counted for the bot's log */
    }
    { int acc = 0; for (i = STEPS - 1; i >= 0; i--) { acc += lcnt[i]; if (i + 17 < STEPS) acc -= lcnt[i + 17]; ahead[i] = (short)acc; } }
    /* bare (st[73]): no goals. No item of cn is read, so coins, power-ups and tokens score nothing and open no move (coinA, lowA bits 64 / 128), and the
       no-pickups mode (st[20]) is off. What is left ranks survivors by forks, stumbles, marked steps, the costs of the moves (the roof bonus only with BARE_ROOF) */
    if (bare) nc = 0;
    for (k = 0; k < nc; k++) {
        /* on a moving train (report W1) the item comes towards us: MovingTrain::Update 0x1f57c64 puts _pickups at _pickupOffset + forward * _speed * (train z -
           body z), so it meets the runner after dz / (1 + _speed) of the runner's own travel, whatever the speed does meanwhile */
        const float *q = cn + k * cs; int l = (int)q[0]; float w = cs > 4 && q[4] > 0 && q[4] < 5 ? q[4] : 0, hy = cs > 5 && q[5] > 0.5f && q[5] < 40 ? q[5] : 0, hx = cs > 6 && q[6] > 0.5f && q[6] < 15 ? q[6] : 0; int si = zStep(q[2] / (1 + w), vd, exS);
        /* lane + 8: a power-up or token, worth far more than a coin and matched by its real height */
        if (l >= 8) { if (npw < 8 && q[2] >= 0 && si < STEPS && (l & 7) <= 2) { pwS[npw] = si; pwY[npw] = q[1]; pwX[npw] = q[3]; pwHY[npw] = hy; pwHX[npw] = hx; pwW[npw] = l >= 16 ? 8.0f : 30.0f; npw++; } continue; }
        if (q[2] < 0 || si >= STEPS || l < 0 || l > 2) continue;
        if (st[72] > 0.5f) continue;   /* Magnet active (format 73): the coins come to the runner anyway, a plain coin is worth nothing to the plan */
        if (hy > chy) { chy = hy; } if (hx > chx) { chx = hx; }
        /* coins keep their real place: lines that cross from lane to lane and arcs that follow a jump are only
           collected where the runner really is (two bins "low/high per lane" missed both kinds) */
        if (cLo[si * 3 + l] < 250) { cLo[si * 3 + l]++; cY[si * 3 + l] += q[1]; cX[si * 3 + l] += q[3]; }
    }
    for (i = 0; i < STEPS * 3; i++) if (cLo[i] > 1) { cY[i] /= cLo[i]; cX[i] /= cLo[i]; }
    if (!(chy > 0)) { chy = 10.0f; } if (!(chx > 0)) { chx = 6.5f; }
    for (k = 0; k < npw; k++) { if (!(pwHY[k] > 0)) { pwHY[k] = chy; } if (!(pwHX[k] > 0)) { pwHX[k] = chx; } }
    for (i = 0; i < STEPS; i++) for (k = 0; k < 3; k++) {
        float lx = (k - 1) * 20.0f, sv = 0, pv = 0, sr = 0, te = (float)(i + 1); int kk; unsigned char hb = 0, sa = 0;
        for (kk = 0; kk < lcnt[i]; kk++) {
            const float *q = bx + list[i * LCAP + kk] * 8; float ab = (v + q[6]) * dt, zS = ab * (te - 1) + exS[i], zE = ab * te + exS[i + 1];   /* travelled at the step's start and end (zStep) */
            if (!(q[0] < lx + hwX && q[1] > lx - hwX)) continue;
            if (q[4] - zE > 6 || q[5] - zS < -6) continue;
            if (q[3] < 20 && (!PLAT(q) || q[4] - zE > -12)) hb |= 1;   /* low: can be jumped (a platform only at its front: along its top the open jump gate made sneakers hop all the way) */
            if (PLAT(q) && q[4] - zE <= -5 && q[5] - zE >= 0 && q[3] > pv) pv = q[3];   /* to its end, as a roof (StickToGround's ray 1 from the axis, 0x1f4b02c): it was 4 short, the fall began a frame early */
            if (hiOK && HROOF(q) && q[4] - zE <= 0 && q[5] - zE >= 0 && q[3] > pv) pv = q[3];   /* a high roof is walkable like a platform: only for a runner already up there. As a roof it outranked the trains under it (runner on a train roof read the tunnel roof at 92 as its floor and fell: 24 recorded states lost their way out) */
            if (q[2] >= 4 && q[2] < 20) hb |= 2;            /* bar: can be rolled under */
            if (q[3] > 31 && q[2] < 60) hb |= 8;            /* sticks up above roof level */
            if (q[3] >= 20 && q[3] <= 31 && q[2] < 4) hb |= 16;   /* train front: a high (power-up) jump can land on it */
            /* the game holds the runner while its axis is over the box, with no margin at either end (read from the game code) */
            if (SUPB(q) && q[4] - zE <= 0 && q[5] - zE >= 0 && q[3] > sv) sv = q[3];
            if (SUPB(q) && q[5] - zE < 0 && q[5] - zS >= 0) { int fo = (int)((q[5] - zS) / ((ab + (exS[i + 1] - exS[i])) / 3)); if (fo > 3) fo = 3; if (fo > supF[i * 3 + k]) supF[i * 3 + k] = (unsigned char)fo; }   /* the roof ends inside this step: frames of it that still have the roof under the axis */
            if ((SUPB(q) || PLAT(q) || (hiOK && HROOF(q))) && q[5] - zE < 0 && q[5] - zS >= 0) { int fo = (int)((q[5] - zS) / ((ab + (exS[i + 1] - exS[i])) / 3)); if (fo > 3) fo = 3; edF[i * 3 + k] = 1; if (!SUPB(q) && fo > plF[i * 3 + k]) plF[i * 3 + k] = (unsigned char)fo; }   /* the same for any support (edF: its end is in this step) */
            if (SUPB(q) && q[4] - zE <= 2 && q[5] - zS >= -2 && q[3] > sr) sr = q[3];   /* with a margin at both ends */
            if (SUPB(q) && q[4] - zS > 0 && q[4] - zE <= 0) { float fx = (q[4] - zS) / ((ab + (exS[i + 1] - exS[i])) / 3); int fa = (int)fx; if (fa < fx) fa++; if (fa > 3) fa = 3; if (fa > sa) sa = (unsigned char)fa; }   /* its front passes the axis inside this step: the first frame it is under */
        }
        sup[i * 3 + k] = sv; supR[i * 3 + k] = sr; supA[i * 3 + k] = sa; pf[i * 3 + k] = pv; hasB[i * 3 + k] = hb;
    }
    for (k = 0; k < 3; k++) {
        int cacc = 0;
        for (i = STEPS - 1; i >= 0; i--) {
            unsigned char o = 0, e = 0; int j;
            for (j = i; j < i + 8 && j < STEPS; j++) o |= hasB[j * 3 + k];
            for (j = i + 3; j < i + 14 && j < STEPS; j++) { if (hasB[j * 3 + k] & 1) o |= 4; if (hasB[j * 3 + k] & 16) o |= 32; }
            for (j = i + 1; j < i + 7 && j < STEPS; j++) if (sup[j * 3 + k] < 20) e = 1;
            for (j = i + 1; j < i + 12 && j < STEPS; j++) if (cLo[j * 3 + k] && cY[j * 3 + k] > 13 && cY[j * 3 + k] < 30) o |= 64;   /* coins on a jump arc: worth a jump with nothing to jump over */
            for (j = i + 1; j < i + 14 && j < STEPS; j++) if (cLo[j * 3 + k] && cY[j * 3 + k] < 13) o |= 128;   /* coins at ground level ahead: worth a dive from the air (after the last train of a chain the runner jumped or fell over the row of coins behind it: without this the dive was only tried before obstacles and roofs) */
            lowA[i * 3 + k] = o; endA[i * 3 + k] = e;
        }
        (void)cacc;
    }
    { int acc = 0; for (i = STEPS - 1; i >= 0; i--) { acc += cLo[i * 3] + cLo[i * 3 + 1] + cLo[i * 3 + 2]; coinA[i] = acc > 0; if (i + 20 < STEPS) { int j = i + 20; acc -= cLo[j * 3] + cLo[j * 3 + 1] + cLo[j * 3 + 2]; } } }
    /* a power-up counts like coins here: lane changes stay allowed on the empty stretch before it. Without this the
       last moment to turn towards a power-up was the end of the coins before it, however far ahead it lay. */
    for (k = 0; k < npw; k++) for (i = pwS[k] > 20 ? pwS[k] - 20 : 0; i <= pwS[k] && i < STEPS; i++) coinA[i] = 1;
    for (i = 0; i < STEPS * 3; i++) { rh[i] = 0; rw[i] = -1000; rmF[i] = 0; rlF[i] = 1e9f; rlE[i] = 0; rlK[i] = 0; }
    for (k = 0; k < nr; k++) { const float *q = rp + k * 4; int l = (int)q[0]; if (l < 0 || l > 2) continue;
        for (i = 0; i < STEPS; i++) { float te = (float)(i + 1), r1 = q[2] - (vd * te + exS[i + 1]), hh;
            /* its side rails, the last RAILLEN of the span, where the capsule can reach them during this step. One pair a step and lane is enough:
               ramps of one lane lie further apart than a step's reach */
            { float zS = vd * (te - 1) + exS[i], f = q[2] - RAILLEN - zS, e = q[2] - zS; if (f - hmR.capR <= (q[2] - r1) - zS && e + hmR.capR >= 0 && f < rlF[i * 3 + l]) { rlF[i * 3 + l] = f; rlE[i * 3 + l] = e; rlK[i * 3 + l] = (unsigned char)k; } }
            if (r1 - 90 > 2) continue;
            /* past its end a ramp holds nothing; the 2.2 hole between its top and its train is bridged by StickToGround's second ray, like any hole (brg below) */
            if (r1 < 0) { float r0 = q[2] - (vd * (te - 1) + exS[i]); if (r0 >= 0) { int fo = (int)(r0 / ((vd + (exS[i + 1] - exS[i])) / 3)); if (fo > 3) fo = 3; edF[i * 3 + l] = 1; if (fo > rmF[i * 3 + l]) rmF[i * 3 + l] = (unsigned char)fo; } continue; }
            /* measured on the real ramps: the slope is ~62 long and reaches roof height 24 before the end of its parts. Below ~12 the floor is the
               ramp's lead-in capsule, steeper: Collider.bounds of Rigidbody/Capsule (live1 log rampb / bmove, the dump holds no collider geometry) x 10.1..29.9
               (radius 9.9), y -23.5..14, 54.3 long from the span's start (f4542: capsule z 1833.3, rails end 1931.1: 97.8 before its end), so its axis rises
               17.7 over 34.5 (1 / cos = 1.12391); the feet ride (radius + capR + skin) / cos - capR over the axis. Above the crossing (~38.8) the line again */
            hh = rampSurf(r1, hmR.capR, skinW); if (hh > rw[i * 3 + l]) rw[i * 3 + l] = hh; if (hh < skinW) hh = skinW; if (hh > rh[i * 3 + l]) rh[i * 3 + l] = hh; } }
    /* ray 2 (report G1): over a hole the first frame past the edge is free (no gravity after a frame with floor contact, Grounded stays), every later
       frame needs the ray to hit or the runner is Falling for good (UpdateMovement 0x1f4a0e8 clears Grounded, CheckFalling 0x1f4b698). So a step
       holds only if one box lies under axis + skipZ from the first such frame to the step's end. In step 0 a support's end in it (edF) gives that frame
       too; none and still grounded: the free frame was the snap's, every frame needs the ray */
    for (i = 0; i < STEPS; i++) for (k = 0; k < 3; k++) { int o = i * 3 + k, fo = supF[o] > rmF[o] ? supF[o] : rmF[o], pS = i > 0 ? (sup[o - 3] >= 20 || rw[o - 3] != -1000) : fo > 0 || edF[o], n1 = pS ? fo + 2 : 1, kk; float lx = (k - 1) * 20.0f, bv = 0, hv = 0;
        for (kk = 0; kk < lcnt[i]; kk++) { const float *q = bx + list[i * LCAP + kk] * 8; float ab = (v + q[6]) * dt, zS = ab * i + exS[i], zE = ab * (i + 1) + exS[i + 1], fr = (zE - zS) / 3;
            if (!(q[0] < lx + hwX && q[1] > lx - hwX) || q[5] - zE < skipZ) continue;
            if (SUPB(q) && n1 <= 3 && q[4] - (zS + n1 * fr) <= skipZ && q[3] > bv) bv = q[3];
            if (hiOK && HROOF(q) && q[4] - (zS + fr) <= skipZ && q[3] > hv) hv = q[3]; }
        brg[o] = sup[o] >= 20 ? 0 : bv; brH[o] = hv; brN[o] = (unsigned char)(n1 > 3 ? 0 : 4 - n1); }
    for (i = 0; i < STEPS; i++) for (k = 0; k < 2; k++) { float gx = k * 20.0f - 10.0f, gv = 0; int kk;
        for (kk = 0; kk < lcnt[i]; kk++) { const float *q = bx + list[i * LCAP + kk] * 8; float zE = (v + q[6]) * dt * (i + 1) + exS[i + 1];
            if (SUPB(q) && q[0] < gx && q[1] > gx && q[4] - zE <= 0 && q[5] - zE >= 0 && q[3] > gv) gv = q[3]; }
        gpS[i * 2 + k] = gv; }
    for (i = 0; i < STEPS; i++) { unsigned char f = 0; for (k = 0; k < 3; k++) { if (cLo[i * 3 + k]) f |= 1; if (rw[i * 3 + k] != -1000) f |= 2; if (rlF[i * 3 + k] < 1e8f) f |= 8; }
        for (k = 0; k < npw; k++) if (pwS[k] == i) f |= 4;
        stF[i] = f; }
    cur[0].lane = (signed char)st[0]; cur[0].lc = (signed char)st[1]; cur[0].ldir = (signed char)st[2]; cur[0].rem = cur[0].lc > 0 ? LOFF0(cur[0].lc) : 0; cur[0].rate = dL; pr0 = cur[0].lc >= nL; cur[0].so = 0;   /* the bot's lc nL: pressed, the press step still to come */
    /* a lane change under way, from the game's LaneStateInfo ([26] elapsed, [27] duration, [28] source in lane units, [29] target + 1): x is
       20 * lerp(source, target, elapsed / duration) and moves 20 * |target - source| / duration a second (a turn-back keeps the speed of a new
       change, a cancelled one goes back slower). Taken as it is (report L5, board audit H: the nearest step of the table was up to 3 off and
       flipped outcomes). Still flagged with x already in the lane: lc 1, as the game still refuses a press the same way then */
    if (st[27] > 0.01f && st[29] > -0.5f && st[29] < 2.5f) {   /* [29] 0..2: a change to the left lane counts too (> 0.5 left it to the table) */ float p = st[26] / st[27], tx = (st[29] - 1) * 20.0f, x, off, fr = st[29] - 1 - st[28], rt;
        p = p < 0 ? 0 : p > 1 ? 1 : p; x = (st[28] + fr * p) * 20.0f; off = tx > x ? tx - x : x - tx; if (fr < 0) fr = -fr; rt = 20.0f * fr / st[27] * dt;
        cur[0].lane = (signed char)(st[29] + 0.5f); cur[0].rem = off > 0.01f ? off : 0; cur[0].rate = rt > 0.05f ? rt : dL;
        cur[0].ldir = (signed char)(st[29] - 1 > st[28] ? 1 : -1); cur[0].lc = (signed char)LCN(cur[0].rem, cur[0].rate); pr0 = 0; cur[0].so = (unsigned char)(rne(st[28]) == (int)(st[29] + 0.5f) - 1); }
    cur[0].y = st[3]; cur[0].vy = st[4]; cur[0].air = (signed char)st[5]; cur[0].dive = (signed char)st[6]; cur[0].roll = (signed char)st[7];
    if (cK < 0 || cK > 60) cK = 0;
    if (cjK < 0 || cjK > 60) cjK = 0;
    cur[0].score = 0; cur[0].eh = (unsigned short)(st[70] >= 0.5f && st[70] < nb + 0.5f ? (int)(st[70] + 0.5f) : 0); cur[0].em = 0;   /* eh: the game's own EntityHitThisMove (st[70]), a side or corner hit before this plan; 0 = none or not read */
    /* EntityHitThisMove set on something that is no box in bx (st[71] & 4), and a ramp's side rail right beside the capsule: taken as that rail
       (ehit f642371 came with box -1), so the rail pass does not charge the hit the game has already counted. PROVISIONAL: the flag does not
       name the entity; only with a rail within a radius + 1 of the axis in x and level with it in z */
    if (((int)st[71] & 4) && cur[0].eh == 0) { float x = (cur[0].lane - 1) * 20.0f - (cur[0].lc > 0 ? cur[0].ldir * cur[0].rem : 0), bd = 1e9f, bo = 0; int bi = 0, bs = 0;
        for (k = 0; k < 3; k++) { int sd; if (rlF[k] > 1e8f || rlF[k] - hmR.capR > 0 || rlE[k] + hmR.capR < 0) continue;
            for (sd = -1; sd <= 1; sd += 2) { float x0 = (k - 1) * 20.0f + sd * RAILC - RAILHW, x1 = x0 + 2 * RAILHW, d = x < x0 ? x0 - x : x > x1 ? x - x1 : 0; if (d < bd) { bd = d; bi = nb + 1 + rlK[k] * 2 + (sd > 0); bs = sd; bo = sd > 0 ? x - x1 : x0 - x; } } }
        /* still changing lane towards the ramp from outside the rail's outer face: the hit did not cancel (the back zone), the capsule is held
           at the face (EHSLIDE). PROVISIONAL as the rest */
        if (bd <= hmR.capR + 1.0f) cur[0].eh = (unsigned short)(bi | (cur[0].lc > 0 && cur[0].ldir == -bs && bo > 0 ? EHSLIDE : 0)); }
    cur[0].sh = 0; cur[0].sw = (unsigned char)sw0; cur[0].sn = 0; cur[0].ev = 0; cur[0].fd = (unsigned char)(diveV > diveB + 0.5f || diveV < diveB - 0.5f); { float tv0 = cur[0].lc > 0 ? (st[22] >= minT ? 60 : st[22] / (v * dt)) : 0; cur[0].tv = (unsigned char)(tv0 > 60 ? 60 : tv0 < 0 ? 0 : tv0); }   /* travel already past the minimum: turning back is open now (rounded down to whole steps it read 0 after the first three frames, the turn-back the plan relied on was refused and the runner ran into a train's side: died) */ cur[0].sr = (unsigned char)(cur[0].lc > 0 && ((int)st[69] & 5) == 5); cur[0].gl = (unsigned char)!(st[5] > 0.5f); cur[0].p0 = (unsigned char)(st[5] > 0.5f ? st[14] : 0); cur[0].jc = (unsigned char)(st[32] >= 0.5f); cur[0].p1 = (unsigned char)(st[5] > 0.5f && !(st[6] > 0.5f) ? st[15] : 0);
    cur[0].cv = (unsigned char)(cK > 0); cur[0].cy = 0; if (cur[0].cv || cjK > 0) cur[0].p1 = 0;   /* on the curve, also on the ground (a touchdown before its end does not end it, below). st[15], the phase in the fitted table, counts only in snaps without both blocks */
    n = 1;
    /* plan only as far as the world is actually known: up to the end of the farthest sensed obstacle. Beyond it the
       model would see empty track that is not really empty, and the steps there only reward wishful routes. */
    { float zmax = 0; for (b = 0; b < nb; b++) { const float *q = bx + b * 8; if (q[7] == 0 && q[5] > zmax) zmax = q[5]; }
      for (k = 0; k < nr; k++) if (rp[k * 4 + 2] > zmax) zmax = rp[k * 4 + 2];
      N = zStep(zmax, vd, exS) + 2; if (N < 20) N = 20; if (N > STEPS) N = STEPS; if (N > H) N = H; hdr[2] = N; }
    for (i = 0; i < N; i++) {
        float te = (float)(i + 1), vdi = vd + exS[i + 1] - exS[i]; const int iN = i + 1 < STEPS ? i + 1 : STEPS - 1;   /* vdi: the travel of this step */
        /* out of time: keep what the steps so far found (alive = the steps searched), the bot sees out[31] and does not take it for a dead end (bot.ts, lowerBound) */
        if (dline && i > 0 && tick_now() > dline) { cutAt = i; break; }
        m = 0; G++; dC = 0; dN = 0; for (k = 0; k < n && k < MAXS; k++) dcs[k] = 0;
        { int nbr = 0;
          for (kk = 0; kk < lcnt[i]; kk++) {
            const float *q = bx + list[i * LCAP + kk] * 8; float ab0 = (v + q[6]) * dt, zS = ab0 * (te - 1) + exS[i], zE = ab0 * te + exS[i + 1], ab = ab0 + (exS[i + 1] - exS[i]), mg = q[3] < 20 ? 6.0f : 3.0f; BR *r = brec + nbr; int early;   /* ab: relative travel of this step */
            if (q[5] - zS < -mg) {   /* not level with us during this step: with the frame margin, one that left less than a frame ago still marks it (roofs and platforms: their end behind us is where we walk off) */
                if (!fm || q[5] - zS < -mg - ab / 3 || SUPB(q) || PLAT(q) || HROOF(q)) continue;
                early = 1; }
            else early = q[4] - zE > mg;
            if (early && q[4] - zE > mg + ab * slk) continue;
            r->id = list[i * LCAP + kk]; r->x0 = q[0]; r->x1 = q[1]; r->y0 = q[2]; r->y1 = q[3]; r->ab = ab; r->mg = mg; r->early = (unsigned char)early;
            r->fP = q[4] - zS; r->eP = q[5] - zS; r->fE = q[4] - zE; r->eE = q[5] - zE;
            r->f0 = (q[4] - zS - 2) / ab;
            r->plat = (unsigned char)PLAT(q); r->low = (unsigned char)(q[3] < 20 && !PLAT(q)); r->side = (unsigned char)((q[3] >= 20 && q[3] <= 31) || PLAT(q));
            r->land = (unsigned char)((q[3] >= 20 && q[3] <= 30 && q[5] - q[4] > 20) || (hiOK && HROOF(q))); r->roof = (unsigned char)(q[3] >= 20);
            nbr++; }
          nB = nbr; }
        for (s = 0; s < n; s++) for (a = 0; a < na; a++) for (br = 0, frk = 0; br <= frk; br++) {
            S t; float cost = 0, xa, xb, xmin, xmax, lx, yPrev, yRaw, Sf, lo, hi, rr = 0; int sl, dead = 0, wasAir, edgeJ = 0, jl = 0, dl = 0, sHit = 0, lcB = 0, dk = 0, stum = 0, eff = 0, canc = 0, prs = 0, pz, flp = 0, rlC = 0, rlB = 0; float xcan = 0, xs, remP, yAct, cvY = 0, cvV = 0; int cvOn; const float h3 = dt / 3;
            float vJ = 0, dvS = 0, fq[8]; int nfS = 0, cjS = 0;   /* for the frames of the first step (fq, below): the jump's speed, the dive's, the falling frames off an edge, a curve jump */
            unsigned int h; int key, yb, vb;
            if (i == 0 && a && !canAct) continue;
            int pre = 1;   /* prefilter: the moves the legality filters below refuse, tested on cur[s] before the 48-byte copy (same tests, read-only;
               -6.5 % planner time, outputs bit-identical). It mirrors those filters: change both together. Built with -DPLANNER_CHECK
               (test.sh, replay.sh) it refuses nothing and counts the moves it would refuse that reach the hash (planner_check_fail) */
            if (a) { const S *c = &cur[s]; const int o = i * 3 + c->lane; pre = 0; do {   /* a continue below leaves the do: pre stays 0 */
              if (a <= 2) { int d = a == 1 ? -1 : 1, nl = c->lane + d;
                if (nl < 0 || nl > 2 || !(ahead[i] > 0 || nr > 0 || coinA[i]) || (c->lc == 1 && d != -c->ldir)) continue;
                if (c->lc > 1 && (c->ldir == 0 || d != -c->ldir || minT < 0 || c->tv * vdi < minT || c->so)) continue; }
              else if (a == 3) { float v0 = (snk > 0 && i >= snk) ? v0n : v0s;
                if (noJ && (c->cv || cK <= 0)) continue;
                if (c->air && !(c->p0 > 0 && !c->jc)) continue;
                if (avoid && coinA[i]) { } else if (c->y > 20 ? !(endA[o] || (lowA[o] & 8)) : !((lowA[o] & (1 | 64)) || (CURVEJ(v0) && (lowA[o] & 32)))) continue;
                if (c->y > 20 && c->lc > 0 && sup[o] < 20) continue; }
              else if (c->air) { int j3 = i + 3 < STEPS ? i + 3 : STEPS - 1;
                if (c->dive || c->roll != 0) continue;
                if (!((lowA[o] & 6) || (!avoid && c->y > 12 && (lowA[o] & 128)) || (c->y > 31 && (sup[o] >= 20 || sup[j3 * 3 + c->lane] >= 20)))) continue; }
              else if (c->roll != 0 || !(lowA[o] & (c->y > 20 ? 10 : 2))) continue;
              pre = 1; } while (0); }
#ifndef PLANNER_CHECK
            if (!pre) continue;
#endif
            cp(&t, &cur[s]); if (t.sw) t.sw--; yAct = t.y; if (br) t.ev = (unsigned short)(eid * 2 + 1);   /* y as the step begins: a dive moves t.y before yPrev is taken */
            xs = (t.lane - 1) * 20.0f - (t.lc > 0 ? t.ldir * t.rem : 0);   /* x as the step begins */
            if (a == 1 || a == 2) {
                int d = a == 1 ? -1 : 1, nl = t.lane + d;
                if (nl < 0 || nl > 2) continue;
                if (!(ahead[i] > 0 || nr > 0 || coinA[i])) continue;
                if (t.lc == 1 && d != -t.ldir) continue;
                if (t.lc > 1) {
                    /* turning back in the middle of a lane change (ChangeLane's reversal branch 0x1f4953c..0x1f49890): only against the current direction and after the minimum travel (RunDistanceWhileLaneChanging, not reset here); the roll is kept. TargetLane = Round(x / 20), plus the press's direction when Round(old source) differs from it; source = x / 20. A change A -> B turned back comes to A wherever it was; the press after that goes to B again only if the first came past the middle (source rounds to B). Turned back before the middle (so), the next press is taken and changes nothing (live1: all 21 "no effect" rejects, the runner went back into the lane it was leaving): not planned. Duration = T * the part of a lane left and Elapsed = 0: the speed of a new change. The press is taken a frame into the step (the input queue), so one frame still goes the old way and two come back, dL/3 net (report L2: a whole step back put the plan 5.8 ahead of the game, f73581; died at f73597). On the last step (lc 1, already standing in the lane) the change is over by the time the press lands: that is a fresh change with its slow first step, not a turn-back (counted as a turn-back it was one step too fast in the plan; the press was put off by a step and the runner hit a gate wall: died) */
                    float r1;
                    if (t.ldir == 0 || d != -t.ldir || minT < 0 || t.tv * vdi < minT) continue;
                    if (t.so) continue;
                    r1 = t.rem - t.rate / 3; if (r1 < 0) r1 = 0; t.so = (unsigned char)(r1 >= 10.0f);   /* the new source: x as the press is taken */
                    t.lane = (signed char)nl; t.ldir = (signed char)d; t.rem = 20.0f - r1; t.rate = dL; t.eh = 0; t.em = 0; prs = 1;
                } else {
                /* StartedOnRamp = TouchingRamp at the press (ChangeLane 0x1f49624 / 0x1f49654): a ramp under the capsule's centre or met by the ray forward from it, both 50 long (UpdateMovement 0x1f4a248 / 0x1f4a39c) */
                { int jr = i + (int)(50.0f / vd), o = i * 3 + t.lane; if (jr >= STEPS) jr = STEPS - 1; jr = jr * 3 + t.lane; t.sr = (unsigned char)(rw[o] != -1000 || (rw[jr] != -1000 && rw[jr] >= t.y + (t.roll > 0 ? hmL.hC : hmR.hC) / 2)); }
                t.tv = 0; t.so = 0; t.lane = (signed char)nl; t.lc = 1; t.rem = 20.0f; t.rate = dL; t.eh = 0; t.em = 0; prs = 1; t.ldir = (signed char)d; if (t.roll > 0 && !t.dive) t.roll = (signed char)(t.air ? -t.roll : -2);   /* a lane change ends the roll (ChangeLane: Rolling -> Running). On the ground the roll clip is cut 2-5 frames later and a new roll is clean after that; in the air nothing cuts it, so a roll started before the old clip runs out dies with it */ }
            } else if (a == 3) {
                float v0 = (snk > 0 && i >= snk) ? v0n : v0s; const int air0 = t.air;   /* air0: airborne before this jump (t.air is set below) */
                if (noJ && (t.cv || cK <= 0)) continue;
                if (t.air && !(t.p0 > 0 && !t.jc)) continue;   /* get_CanJump 0x1f484c8 reads no state: a dive (DivingState.ProcessInput 0x2029c80 swallows only Down) jumps while the window holds. With JumpCount > 0 or the window gone the game asks get_HasMultiJumpsRemaining 0x1f498b8 (JumpCount < JumpLimit, JumpLimit > 1; then AirJumpHeight): double-jump abilities (st[33], st[34]) are not modelled */
                /* a jump taken after running off an edge (the game's forgiving window) is a last resort: its end is not
                   known to the frame (planned for the last step of the window, the game no longer took it, died) */
                if (t.air) sHit = 1;
                if (avoid && coinA[i]) { /* no-pickups mode: a jump over coins is a reason to jump */ } else if (t.y > 20 ? !(endA[i * 3 + t.lane] || (lowA[i * 3 + t.lane] & 8)) : !((lowA[i * 3 + t.lane] & (1 | 64)) || (CURVEJ(v0) && (lowA[i * 3 + t.lane] & 32)))) continue;
                if (t.y > 20 && (sup[i * 3 + t.lane] < 20 || (i + 1 < STEPS && sup[(i + 1) * 3 + t.lane] < 20))) edgeJ = 1;
                if (t.y > 20 && t.lc > 0 && sup[i * 3 + t.lane] < 20) continue;   /* sliding sideways off a roof: the game no longer takes the jump (seen) */
                t.air = 1; t.vy = v0; vJ = v0; if (t.roll > 0) { int lk = CURVEJ(v0) ? 5 : 4; t.roll = (signed char)-(t.roll + 1 < lk ? t.roll + 1 : lk); } t.dive = 0;   /* a jump out of a roll: the clip's end event comes 9-12 frames after the jump (sneakers 12-15), never after the clip's own end (rollend log: 12-14 frames at any age, report R5) */   /* JumpCount 1; TimeSinceGroundedLast stands still while rising (Jumping ticks it only once CheckFalling makes it Falling, 0x202a688): a full window from the ground */ if (!air0) t.p0 = (unsigned char)fjP[0]; t.jc = 1; jl = 1; t.cv = 0; t.p1 = 0; if (CURVEJ(v0)) { cjS = 1; t.p1 = 1; t.vy = 0; t.cy = (unsigned short)(t.y <= 0 ? 0 : t.y >= 1023 ? 65535 : t.y * 64 + 0.5f); }   /* a new jump replaces the curve of the old one */
            } else if (a == 4) {
                if (t.air) {
                    /* roll in mid-air = fast descent. Worth trying when it gets us down before an obstacle, under a bar,
                       or onto a roof that is below us now or shortly (searching it everywhere only bloats the search) */
                    int j3 = i + 3 < STEPS ? i + 3 : STEPS - 1;
                    if (t.dive || t.roll != 0) continue;   /* any height: Dive 0x1f48c9c asks only Grounded (+0xd0), t.air here (report R4; was: not under y 1.5) */
                    /* no height limit: the -317 from pogo height (was: no dive over 70) was the fast dive, diveV now (Dive 0x1f48c9c: no height check) */   /* rolled off a roof end: the game takes no dive until the roll is over (4 presses ignored, died) */   /* works at any fall speed, it only has to come before touchdown */
                    if (!((lowA[i * 3 + t.lane] & 6) || (!avoid && t.y > 12 && (lowA[i * 3 + t.lane] & 128)) || (t.y > 31 && (sup[i * 3 + t.lane] >= 20 || sup[j3 * 3 + t.lane] >= 20)))) continue;
                    { const float dv = t.fd ? diveV : diveB; dvS = dv; t.dive = 1; t.p1 = 0; t.roll = (signed char)rollN; dl = 1; t.vy -= g * h3; t.y += t.vy * h3; t.y -= (2.0f / 3) * dt * dv + g * dt * dt / 3; t.vy = -dv - (2.0f / 3) * g * dt; } }   /* one frame of the old fall, then Velocity.y = DiveSpeed (whatever the fall speed was) and two dive frames */   /* the game sets the dive speed even on a faster fall (Dive: Velocity.y = DiveSpeed, no comparison) */   /* the dive bites a little into the step: first drop measured 3.7, then 5.1, 5.7 */   /* the roll timer starts at the dive, not at touchdown (measured) */
                else { if (t.roll != 0 || !(lowA[i * 3 + t.lane] & (t.y > 20 ? 10 : 2))) continue; t.roll = (signed char)rollN; t.cv = 0; t.p1 = 0; }   /* on the ground Dive 0x1f48c9c switches to Rolling: a curve still running ends */   /* on a roof: also under a gate lintel / tunnel edge */
            }
            if (a) cost = a <= 2 ? 0.30f + 0.0002f * i : 0.40f + 0.0004f * i;   /* a jump or roll costs more than a lane change (was 0.08): in the air there is no steering, so when a sidestep does the same job it is the safer move. Survival is not affected, and one coin (1.5) still pays for either */
            /* hopping back and forth between routes that are worth the same: a second lane change within a second of the last
               one must buy something real (survival is not affected, costs only rank the survivors) */
            if (a && a <= 2) { if (lastDir && a != lastDir) { if (i + sinceLane < 40) cost += 0.4f; }   /* straight back where we came from within 2 s. With the 0.30 base this stays under one coin (0.8): it only breaks ties between equal routes, it must not outweigh coins (rows of coins in a tunnel were skipped when it was 2.0) */
                               else if (i + sinceLane < 20) cost += 0.2f; }
            if (a == 4 && t.air) cost += 0.15f;
            if (edgeJ) cost += 1.5f;
            xa = xs;
            lcB = t.lc; if (lcB > 0 && t.tv < 60) t.tv++;
            remP = t.rem;   /* from the target as the step begins (after a turn-back: from the new one) */
            pz = prs || (i == 0 && pr0);   /* a press is handed over in this step: x stands in its first frame */
            if (t.lc > 0) {   /* the press step moves two of its three frames; the step after x reaches the lane the flag is still up (ApplyLaneChangeVelocity clears it once Elapsed > Duration and x is there, 0x1f4af54) */
                if (pz) t.rem -= (2.0f / 3) * t.rate; else if (t.rem <= 0.01f) t.lc = 0; else t.rem -= t.rate;
                if (t.rem < 0.01f) t.rem = 0;
                if (t.lc) t.lc = (signed char)LCN(t.rem, t.rate); }
            xb = (t.lane - 1) * 20.0f - (t.lc > 0 ? t.ldir * t.rem : 0);
            xmin = (xa < xb ? xa : xb) - hwX; xmax = (xa > xb ? xa : xb) + hwX;
            sl = (t.lc > 0 && t.rem > 10.0f) ? t.lane - t.ldir : t.lane;   /* which train is under our feet: trains are 8.5 wide each side, lanes 20 apart */
            lx = (sl - 1) * 20.0f;
            yPrev = t.y; wasAir = t.air;
            if (t.dive || cK <= 0) t.cv = 0;   /* a dive ends the curve; no curve sent: none to follow (cin[0] is not a height) */
            /* on a curve the game sets the height itself each frame, y = min(start + curve * H, cap) (CustomJumpingState.OnBeforeMovement 0x2028ef8), until JumpT reaches 1;
               the frames after that are gravity from the curve's last speed, and the bot's tables end with them. A touchdown before JumpT 1 does not end the jump
               (OnAfterMovement 0x202914c: nothing below JumpT 1; report D10): a floor that came up under the runner holds him and the curve lifts him off again where it
               is higher. The step count goes on meanwhile */
            cvOn = 0;
            if (t.cv) { int ci2 = i < cK ? i : cK - 1; cvY = cin[1 + ci2]; cvV = cin[65 + ci2]; cvOn = 1; if (i + 1 >= cK) t.cv = 0; }
            else if (t.p1 && cjK > 0) { cvY = t.cy / 64.0f + cjY[t.p1 - 1]; cvV = cjV[t.p1 - 1]; cvOn = 1; if (++t.p1 > cjK) t.p1 = 0; }
            if (cvOn && !t.air && cvY > t.y + 0.05f) t.air = 1;
            if (cvOn && t.air) { t.y = cvY; t.vy = cvV; }
            else if (cvOn) { }
            else if (t.air && t.p1) { cjS = 1; t.y += CJD(t.p1); t.vy = 0; if (++t.p1 > 13) t.p1 = 0; }   /* no table from the bot: the fitted one (H 40, T 0.632, gravity 200 only) */
            else if (t.air) { if (jl) { t.y += (2.0f / 3) * dt * t.vy - g * dt * dt / 3; t.vy -= (2.0f / 3) * g * dt; } else if (!dl) { t.y += t.vy * dt - (2.0f / 3) * g * dt * dt; t.vy -= g * dt; } if (t.p0 && !t.dive && !(t.jc && t.vy > 0)) t.p0--; }   /* the game's own integration, three frames to a step: each frame the speed first, then the position (read from UpdateMovement / ApplyGravity); a jump takes effect one frame into the step */   /* jl: the jump starts a third of a step late (measured y 3.0, vy 83 one tick after take-off) */
            yRaw = t.y;
            /* a ramp's side rails (RAILC, RAILHW, RAILT; EntityChildCollider LeftSide / RightSide of Train_Ramp), built from rp: no boxes, as their
               corner rule is not hitKind's, and before the support below, as a side hit stops the runner short of where the step would end.
               A side hit (the capsule's edge reaches the rail in x while level with it in z, or the rail's front arrives beside the axis by more
               than half a radius) is a stumble, and in the front or middle zone, moving towards the rail, it cancels the lane change
               (f84690: off the own ramp to the right at y 9.2, RightSide sDepth 1 FrontCorner -> stumble + CancelLaneChanging 0x1f4ad74, back in lane 0).
               The rail's front end met head-on while changing lane outwards over it (RightSide going right, LeftSide going left) is its one
               corner (_collisionDirections through SetFrontalImpactOffset 0x1f4560c; f642371: frontal 1, fOff 2 RightCorner at x 8.8 y 5.1):
               a stumble, the change goes on (x 17.9 two frames later). PROVISIONAL, no game data: head-on going inwards or with no change
               under way is taken as a crash (as a box's corner met moving towards it; the game may only stumble), coming down onto a rail's
               top from above as a stumble without a cancel. The feet at or over RAILT - 0.4 radius pass over it (hitKind's round-bottom rule,
               PROVISIONAL here as there; leaving a ramp sideways in the air over 23.5 is clean as before). A rail beside or around the capsule as the step
               begins is no new contact, and one that has already been hit is ignored until the next press, as any entity (eh; the id is past the
               boxes': nb + 1 + ramp * 2 + side). The enum values (fOff 2 = RightCorner, sDepth 1 = FrontCorner) are by their order in the dump */
            if (!dead && (stF[i] & 8)) { const HM *hm = (t.roll > 0 && !t.dive) ? &hmL : &hmR; const float cR = hm->capR, rT = RAILT - 0.4f * cR; int chg = lcB > 0 && t.ldir != 0, air2 = wasAir || t.air, k3, bK = 0, bId = 0, bSd = 0, bL = 0; float yE = air2 ? yRaw : yPrev, bFc = 2, bXq = 0, bX0 = 0, bX1 = 0, bFP = 0, bEP = 0;
                /* on the ground the support of this step is not known yet: the surface of the ramp under the axis as the step begins, if it holds */
                if (!air2) { int sa = xa < -10.0f ? 0 : xa > 10.0f ? 2 : 1; float hs = rh[i * 3 + sa], da = xa - (sa - 1) * 20.0f; if (da < 0) da = -da;
                    if (rw[i * 3 + sa] != -1000 && da <= RAMPHW && hs <= yPrev + 8 && hs > yPrev) yE = hs; }
                /* every rail the step's sweep meets gives its first contact (kind 1 side, 2 front end, 3 onto its top from above, 4 the body's side over
                   the rails' top, below); only the earliest of the step counts. The capsule stops at the first rail it meets: of two ramps in neighbouring lanes, staggered by 30 so that
                   their rails stand side by side in z, the outer rail is behind the inner one (x 9.7..12.9 against 7.1..10.3), and charging both
                   made two stumbles out of the one side hit of f84690, a crash (cause 128) */
                for (k3 = 0; k3 < 3; k3++) { int o = i * 3 + k3, sd; float fP = rlF[o], eP = rlE[o];
                    if (fP > 1e8f) continue;
                    for (sd = -1; sd <= 1; sd += 2) { float x0 = (k3 - 1) * 20.0f + sd * RAILC - RAILHW, x1 = x0 + 2 * RAILHW, f0, f1, g, xq, fc = -1, yq, zF = fP, zE = eP; int id = nb + 1 + rlK[o] * 2 + (sd > 0), kind = 0;
                        if ((xa > xb ? xa : xb) + cR <= x0 || (xa < xb ? xa : xb) - cR >= x1) continue;
                        f0 = (fP - cR) / vdi; f1 = (eP + cR) / vdi; if (f0 > 1 || f1 < 0) continue; if (f0 < 0) f0 = 0; if (f1 > 1) f1 = 1;
                        g = pz ? (f0 * 3 > 1 ? (f0 * 3 - 1) / 2 : 0) : f0; xq = xa + (xb - xa) * g;   /* a press step: x stands in its first frame */
                        if (xq + cR > x0 && xq - cR < x1) {   /* over the rail's strip as its front arrives: beside the capsule already as the step begins, no new contact */
                            if (fP - cR >= 0) { fc = f0; kind = xq >= x0 - 0.5f * cR && xq <= x1 + 0.5f * cR ? 2 : 1; } }
                        else if (xa != xb) { g = ((xb > xa ? x0 - cR : x1 + cR) - xa) / (xb - xa); if (g >= 0 && g <= 1) { float fg = pz ? (1 + 2 * g) / 3 : g; if (fg >= f0 && fg <= f1) { fc = fg; xq = xa + (xb - xa) * g; kind = 1; } } }
                        if (kind) { yq = yPrev + (yE - yPrev) * fc; if (yq >= rT) { if (air2 && yq < RAILT + 0.5f) sHit = 1; kind = 0; } }
                        /* the feet pass under the top less 0.4 radius later in the step while the capsule is still over the strip: the contact is there,
                           whether the rail was beside it as the step began or its side or front was passed over. Dropping the rail for the step made the
                           next one find it around the capsule (no new contact) and the runner fell through it to die under the ramp behind (cause 32)
                           from a start 1 higher than the stumble. The axis within half a radius of the strip: onto its top (PROVISIONAL, no game data:
                           a stumble without a cancel); further out the round bottom meets the top's edge more sideways than 0.5, a side hit */
                        if (!kind && yPrev >= rT && yE < rT) { float fv = (yPrev - rT) / (yPrev - yE), gv = pz ? (fv * 3 > 1 ? (fv * 3 - 1) / 2 : 0) : fv, xv = xa + (xb - xa) * gv;
                            if (fv >= f0 && fv <= f1 && xv + cR > x0 && xv - cR < x1) { fc = fv; xq = xv; kind = xv >= x0 - 0.5f * cR && xv <= x1 + 0.5f * cR ? 3 : 1; } }
                        /* the side of the ramp's body over the rails' top (kind 4, RAMPTE): the capsule's edge reaches it from outside where the surface there
                           is over RAILT and the feet are under it less 0.4 radius, having passed over the rail. Left unchecked, a runner coming in from the
                           next lane at y 24..28 near the ramp's end ran through the body clean (the check under a ramp keeps to RAMPHW there and the crossing
                           check reads the surface at the step's end, gone when the ramp ends inside it); the game meets the face with |normal.x| > 0.5, a side
                           impact. One entity with the rail of that side (a hit on RightSide stumbles on Train_Ramp, the child collider's parent): one id (PROVISIONAL) */
                        { float xf = (k3 - 1) * 20.0f + sd * (RAMPHW + cR);
                          if (sd > 0 ? xa > xf && xb < xf : xa < xf && xb > xf) { float g4 = (xf - xa) / (xb - xa), f4 = pz ? (1 + 2 * g4) / 3 : g4, r4 = eP - f4 * vdi, h4 = rampSurf(r4, hmR.capR, skinW);
                              if (r4 >= RAMPTE && h4 > RAILT && yPrev + (yE - yPrev) * f4 < h4 - 0.4f * cR && (!kind || f4 < fc)) {
                                  kind = 4; fc = f4; xq = xf; x0 = (k3 - 1) * 20.0f - RAMPHW; x1 = x0 + 2 * RAMPHW; zF = eP - RAMPZF; zE = eP - RAMPTE; } } }
                        if (!kind || (t.eh & ~EHSLIDE) == id || fc >= bFc) continue;
                        bFc = fc; bK = kind; bId = id; bSd = sd; bL = k3; bXq = xq; bX0 = x0; bX1 = x1; bFP = zF; bEP = zE; } }
                if (bK == 2 && !(chg && t.ldir == bSd)) { dead = 1; dk = DK_RAMP; }
                /* a side hit moving towards the rail cancels the change in the front or middle zone (on the body's side the zones of one face from where
                   the surface passes RAILT to Top's end, RAMPZF .. RAMPTE before the span's end: PROVISIONAL, two colliders taken as one); so does coming down onto the rail's top while
                   moving into its ramp where the ramp is already over the rails' top: from the rail the capsule meets the side of the ramp's body
                   (Top), one side hit (taken as the one stumble), the way back to the lane it left (PROVISIONAL) */
                else if (bK) { stum++; t.eh = (unsigned short)bId; rlB = bK == 4;
                    if (chg && (bK == 1 || bK == 4 ? (bXq < bX0 && t.ldir > 0) || (bXq > bX1 && t.ldir < 0) : bK == 3 && t.ldir == -bSd && rh[i * 3 + bL] >= RAILT)) { float past = bFc * vdi - bFP, left = bEP - bFc * vdi;
                        if (past < hm->cD || left >= hm->cD) { canc = 1; rlC = 1; xcan = t.ldir > 0 ? bX0 - cR : bX1 + cR; }
                        else if (t.ldir == -bSd) t.eh |= EHSLIDE; } }   /* the back zone moving into the ramp from outside: held at the face (the check under a ramp) */
                if (rlC) { xb = xcan; xmin = (xa < xb ? xa : xb) - hwX; xmax = (xa > xb ? xa : xb) + hwX; sl = xb < -10.0f ? 0 : xb > 10.0f ? 2 : 1; lx = (sl - 1) * 20.0f; } }
            /* coming down past the roof we are leaving sideways: the game decides frame by frame, from the exact x. Reaching roof
               height while the axis is still within 9.5 of the old lane's centre is a landing on that roof (the dive ends in a
               roll and the runner then slides off its side, falling from rest: dived left off a train at 250, touched its edge
               at x 8, rolled off and fell slowly into a barrier, died). Half a radius to a radius past the roof's edge is a side impact: stumble, back to the old lane */
            if (wasAir && t.vy <= 0 && lcB > 0 && t.ldir != 0) { int ol = t.lane - t.ldir, f; float top = (ol >= 0 && ol <= 2) ? supR[i * 3 + ol] : 0, yp = dl ? yAct : yPrev, yB = yp;   /* a dive step: its frames go down from where the step began (yPrev is already after them) */
                if (top >= 20) for (f = 1; f <= 3; f++) { float xf = xa + (xb - xa) * f / 3.0f, yf = yB + (yRaw - yB) * f / 3.0f, xo = xf - (ol - 1) * 20.0f; if (xo < 0) xo = -xo;
                    if (yp >= top - 0.3f && yf <= top + skinW && xo < ROOFHW + hmR.capR && (sup[i * 3 + ol] >= 20 || f <= supF[i * 3 + ol])) {   /* a roof that ends inside the step holds only the frames it is still under the axis */
                        t.y = top + skinW; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.gl = 1; sHit = 1;
                        if (t.dive) { t.dive = 0; if (t.roll <= 0) t.roll = (signed char)rollN;
                            if (sup[i * 3 + ol] < 20) { t.air = 1; t.gl = 0; t.roll = (signed char)rollN; t.p0 = cur[s].p0; } }   /* caught out of a dive on a roof that ends in this step: Rolling, off the end in the air; the jump window off the end is what TimeSinceGroundedLast (+0xd4) left before the dive: Diving neither counts nor clears it and the touchdown frame only clears JumpCount (0x1f4a164); off the end StickToGround finds no ground and the time runs on (0x1f4b3e8). Seen dying here: dives late in a fall, the window long gone (f105657) */
                        if (xo > ROOFHW + 0.5f * hmR.capR) { stum++; flp = 1;   /* cancelled: to Round(source) from the contact at 0.5 s a lane (CancelLaneChanging 0x1f4ad74); so: that is the target it has, only the speed changes */
                            if (t.so) t.rem = 20.0f - xo; else { t.lane = (signed char)ol; t.ldir = (signed char)-t.ldir; t.rem = xo; remP = 20.0f - remP; sl = ol; }
                            t.rate = crate; t.lc = (signed char)LCN(t.rem, crate); t.so = (unsigned char)(t.rem < 10.0f); }
                        break; }
                    yp = yf; } }
            Sf = skinW;
            if (t.lc > 0 && t.rem <= 10.0f && remP > 10.0f && t.ldir != 0) {   /* over the gap between two lanes: walking is carried across only roof to roof, and nothing can be landed on here */
                float a1 = sup[i * 3 + t.lane - t.ldir], a2 = sup[i * 3 + t.lane], gp = gpS[i * 2 + (t.ldir > 0 ? t.lane - 1 : t.lane)];
                /* by geometry (report G5): the game closes the line between two trains with a box of its own where they overlap in z (TrainGapCollider, x 8.5..11.5); without one the two roof edges, 3 apart, still carry the capsule */
                if (!t.air && gp >= 20 && gp <= yPrev + 3.5f) Sf = gp + skinW;
                else if (!t.air && a1 >= 20 && a1 <= yPrev + 3.5f && a2 >= 20 && a2 <= yPrev + 3.5f) Sf = a2 + skinW;
            } else if (sup[i * 3 + sl] >= 20 && sup[i * 3 + sl] <= yPrev + 3.5f) Sf = sup[i * 3 + sl] + skinW;
            else if (pf[i * 3 + sl] > 0 && pf[i * 3 + sl] <= yPrev + 1.0f) Sf = pf[i * 3 + sl] + skinW;
            if (pf[i * 3 + sl] > Sf && pf[i * 3 + sl] >= 20 && pf[i * 3 + sl] <= yPrev + 1.0f) Sf = pf[i * 3 + sl] + skinW;   /* up on a tunnel roof the train roof below must not win */   /* a station platform: run on it once on top (landed from a jump); from the track its front is a wall */
            /* a ramp holds the runner wherever the axis is over its width (RAMPHW each side of its lane's centre), during a lane change too
               (board audit G, f151071: coming back onto the ramp sideways it was no support, the runner sank under it and every way back died):
               its collider is there whatever the lane state. What a lane change turns off is StickToGround, the pull down onto the ground
               (0x1f4b08c..0x1f4b0a0: skipped while LaneStateInfo.IsChangingLane, motor+0x108, unless StartedOnRamp, motor+0x130), and a ramp
               only rises under the runner. The axis' distance to sl's centre is rem on the target lane, 20 - rem on the one it leaves. Off
               that width the change meets the ramp's side, so it holds there only from above the rails, in the air. The rails themselves
               (23.5 high over the last 60 of the span) are the pass above. Coming in from the side under their top the ramp carries only
               within RAMPLW (hwL; over the rails' top the whole RAMPHW, as before), and where the axis crosses into that width under the
               surface the capsule has met the ramp's side: out of the air onto the lead-in capsule, short by no more than
               LowerImpactHeightRatioThreshold of the collider's height, the game sets the runner on the ramp with a stumble (f471451: CornerLeft +
               lowerFrontal, lfRootY 11.2, running on the ramp at y 11.4 a frame later; PROVISIONAL: one observation, so only from the air and
               only on the capsule's stretch, the surface under 12.5 where the axis crosses: f471451 crossed at 9.8 with 15.07 at the step's end). Short by
               more it is no support: the runner stays under the surface, and short by more than 4 the check under a ramp below finds the crash (board
               audit G, f151071) whatever the phase of the step grid, as an axis that crossed into the width in a step is within it as the step ends.
               A crash charged at the crossing itself decided nothing that check did not (a sweep of 36288 scenes over speed, height, vertical speed
               and phase: one death three steps earlier, the same cause) and was dropped */
            { float dB = rlC ? (xcan > lx ? xcan - lx : lx - xcan) : t.lc > 0 && t.ldir != 0 ? (sl == t.lane ? t.rem : 20.0f - t.rem) : 0, dA = xa - lx, hwL = rh[i * 3 + sl] >= RAILT ? RAMPHW : RAMPLW, rmp; int lft = 0;
              if (dA < 0) dA = -dA;
              rmp = dB <= (dB >= dA && !wasAir ? RAMPHW : hwL);   /* leaving on the ground: the ramp still carries out to its width (f84690: y 9.2 at x 4.4 and on); coming in: only within hwL.
                 From the lane's centre too: a snap taken as the change begins (st[26] 0, f642367) moves 6.6 in its first step, past RAMPLW, and the game
                 still had the runner on the lead-in (f642370 x 6.6 y 5.1, f642371 x 8.8 y 5.1); a guard for dA > 0 dropped him off it, in the air */
              /* the axis crossed into the width during this step: on the ramp only if the feet were on or over its surface right then
                 (came down onto its top); under it the capsule met its side (f151071: the turn-back L came back at 5.5 under a surface at 10.8) */
              if (rmp && dA > hwL && dA > dB) { float fx = (dA - hwL) / (dA - dB), h1 = rh[i * 3 + sl], h0 = i > 0 ? rh[(i - 1) * 3 + sl] : h1 - 29.0f * vd / 62.0f, hc = h0 + (h1 - h0) * fx; int cap = hwL < RAMPHW && hc < 12.5f;   /* cap: on the lead-in capsule's stretch at the crossing (f471451: 9.8 there, 15.07 at the step's end) */
                float hs = hc - (cap ? RAMPSD : 0), yq = yPrev + (yRaw - yPrev) * fx;
                if (yq < hs) { const HM *hm = (t.roll > 0 && !t.dive) ? &hmL : &hmR;
                    if (wasAir && cap && rw[i * 3 + sl] != -1000 && hs - yq <= hm->lowR * hm->hC) lft = 1;
                    else rmp = 0; } }
              if (lft) { float hh = rh[i * 3 + sl]; Sf = hh; t.y = hh; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.p1 = 0; t.cv = 0; t.gl = 1; t.dive = 0; if (t.roll > 0) t.roll = -2; stum++; } else
            if (!rlB && (rmp || (t.air && yPrev > 23.5f))) { float hh = rh[i * 3 + sl];   /* rlB: the body's side met under its top this step, no landing on it */ if (hh <= yPrev + 8 && hh > Sf) { float hp = i > 0 ? rh[(i - 1) * 3 + sl] : hh - 29.0f * vd / 62.0f; if (hp < skinW) hp = skinW; Sf = hh; rr = hh > hp ? hh - hp : 0; } } }   /* rr: how far the slope rose under us during this step */
            if (!t.air) {
                if (Sf >= t.y - 1.0f && Sf <= t.y + 8) { t.y = Sf; t.gl = 1; }
                else if (Sf < t.y - 1.0f) {
                    /* StickToGround (see skipZ above), on unless a lane change that did not start on a ramp is under way. Ray 1 (report G2): ground within
                       h / 2 + 1 under the feet keeps the runner grounded, sinking g * dt a frame. Ray 2 (G1): so does a surface skipZ ahead */
                    int o3 = i * 3 + sl, stk = stkOn && !(lcB > 0 && !t.sr), fS = supF[o3] > rmF[o3] ? supF[o3] : rmF[o3]; if (plF[o3] > fS) fS = plF[o3]; float hc = t.roll > 0 ? hmL.hC : hmR.hC, sink = (g * h3 + 0.01f) * h3;
                    if (stk && Sf - skinW >= t.y - (hc / 2 + 1)) { t.y -= (t.gl ? 2 : 3) * sink; t.gl = 0; if (t.y <= Sf) { t.y = Sf; t.gl = 1; } }
                    else if (stk && ((brg[o3] >= t.y - 0.5f && brg[o3] <= t.y + hc / 2) || (brH[o3] >= t.y - 0.5f && brH[o3] <= t.y + hc / 2))) { t.y -= brN[o3] * sink; t.gl = 0; }
                    else {
                    /* frames of this step that fall. The first frame without floor contact (A) is free: Grounded stays as |vy| = 0.01 is not > MinimalVerticalSpeed
                       (0x1f4a0e8..0x1f4a100), ApplyGravity adds nothing after a frame with Bottom (0x1f4b638); gravity, Falling (CheckFalling 0x1f4b698) from A + 1.
                       A support's end in this step (edF) gives A from where it ends (fS frames still under the axis); none and grounded: A is behind us (at the
                       snap), all 3 fall. The same during a lane change (neither reads the lane state; live1 L722, L873: lc 3, 3 frames). PROVISIONAL: A = the first
                       frame the axis is past the box end (PhysX CCT contact, not in the game code). Off sideways (the step over the line between two lanes,
                       as Sf above) the frame is not known here: the old guess, A = frame 2 */
                    int fo = !(a == 1 || a == 2) && !(t.lc > 0 && t.rem <= 10.0f && remP > 10.0f && t.ldir != 0) ? fS : -1, nf = fo < 0 ? 1 : fo > 0 ? (fo >= 2 ? 0 : 1) : t.gl && edF[o3] ? 2 : 3;
                    nfS = nf; if (nf > 0) { t.air = 1; t.vy = -g * h3 * nf; t.y -= g * h3 * h3 * nf * (nf + 1) / 2; t.p0 = (unsigned char)fjP[nf]; }
                    t.gl = 0; } }   /* walking off an edge: the first frame past it has no gravity yet, then the fall starts from rest (it was -23 and 0.9 at once: the plan ran 5-7 frames ahead of the game) */   /* walking off an edge: drops 0.9, 1.3, 1.8 per step (measured); a jump is still accepted for a moment */
            } else if (t.y <= Sf && yPrev >= Sf - 2.5f - rr && !(br && t.dive && Sf >= 20 && sup[iN * 3 + sl] < 20 && !supF[iN * 3 + sl])) { int dvE = t.dive && Sf >= 20 && sup[iN * 3 + sl] < 20; t.y = Sf;
                /* the roof ends within a frame after this step (report R7): a frame of jitter and the dive is past it before it reaches the top.
                   Forked: the second run of this move (br) skips the landing and the dive goes on past the end; the plan takes the dive only if both live */
                if (dvE && !br && !supF[iN * 3 + sl] && evN < EVMAX) { frk = 1; eid = evN++; t.ev = (unsigned short)(eid * 2); } t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.gl = 1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0;
                /* a dive that comes down on a roof which ends within the next step: the game lands it as a roll and rolls it straight off the end, in the air; the jump window off the end is what TimeSinceGroundedLast (+0xd4) left before the dive: Diving neither counts nor clears it and the touchdown frame only clears JumpCount (0x1f4a164); off the end StickToGround finds no ground and the time runs on (0x1f4b3e8). Seen dying here: dives late in a fall, the window long gone (planned a jump from the roof the step after, fell in front of a jump barrier: died) */
                if (dvE) { t.air = 1; t.gl = 0; t.roll = (signed char)rollN; t.p0 = cur[s].p0; sHit = 1; }   /* a dive longer than the roll clip gets a new full roll at touchdown */
                /* touching down on the last two steps of a roof is as tight as passing an obstacle without the safety step:
                   one late frame and the roof is gone (fell in front of the next train after a frame hitch, died) */
                if (Sf >= 20 && sup[(i + 2 < STEPS ? i + 2 : STEPS - 1) * 3 + sl] < 20) sHit = 1;
                /* same at the other end: coming down within two steps behind the front of a roof. A frame hitch
                   moved the touchdown in front of the train (fell 2 short of its front after a sneakers jump, died) */
                if (Sf >= 20 && wasAir && i >= 2 && sup[(i - 2) * 3 + sl] < 20) sHit = 1; }
            /* coming down through roof height over the last bit of a roof that the model does not count as support: the game
               may still catch us there. That stops the fall and leaves the runner rolling off the end with no dive
               (dived past a roof end to roll under a bar, touched the last 4 units, fell slowly into the bar, died) */
            /* the game code: any touch of the capsule's round bottom is a landing, up to 2 past a roof's end. The fall stops, a dive ends in a roll, and the runner walks off the end from rest */
            /* only if roof height is crossed in a frame that still has the roof under the axis (supF): over the whole step the 2 let a dive
               that came down a frame after the end 'land' on it (f133176: planned a dive onto the end, it fell past and died) */
            if (wasAir && t.air && t.vy <= 0 && sup[i * 3 + sl] < 20 && supR[i * 3 + sl] >= 20 && yPrev >= supR[i * 3 + sl] - 0.3f && t.y < supR[i * 3 + sl] + skinW && 3 * (yPrev - supR[i * 3 + sl] - skinW) <= supF[i * 3 + sl] * (yPrev - t.y) && !(br && t.dive)) { int dvC = t.dive;
                /* a dive that meets the top this close to the end may as well pass it (f133197: 0.2 past the end by the plan, not caught, died): forked as above */
                if (dvC && !br && evN < EVMAX) { frk = 1; eid = evN++; t.ev = (unsigned short)(eid * 2); }
                t.y = supR[i * 3 + sl] + skinW; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.gl = 1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0; sHit = 1;
                if (dvC) { t.air = 1; t.gl = 0; t.roll = (signed char)rollN; t.p0 = cur[s].p0; }   /* caught out of a dive the runner is Rolling, and it rolls off the end in the air: get_CanJump reads no state (0x1f484c8), the window is the one left before the dive (see above) */ }
            /* a roof edge holds further out than its 8.5 half-width (landed on the old lane's roof at 11 from its centre, the fall stopped and the next blocker was met from above): coming down through the old roof's height in that band is not something to plan on */
            /* touching down in the band half a radius to a radius outside a roof's side edge (from either lane centre) is a side impact in the game: a stumble, and the lane change is cancelled, the runner goes back to the lane it came from */
            if (wasAir && !t.air && !flp && t.y >= 20 && t.lc > 0 && t.ldir != 0) { float La = remP, Lb = t.rem;   /* !flp: not the same touch-down counted twice (the roof-side landing above has turned the change back already) */
                /* x at the touchdown frame (the first frame at or under the top), not the band crossed anywhere in the step: f48114 crossed the top in
                   the first frame already over its own roof, the plan stumbled at the edge it left behind and died */
                float y0 = dl ? yAct : yPrev, fr = y0 - yRaw > 0 ? (y0 - t.y) / (y0 - yRaw) : 1; int fk = (int)(fr * 3); if (fk < fr * 3) fk++; if (fk < 0) fk = 0; if (fk > 3) fk = 3;   /* 0: under the top as the step begins, met at its start */
                { float xt = La + (Lb - La) * fk / 3.0f;
                if (fk >= supA[i * 3 + sl] && xt < ROOFHW + hmR.capR && xt > ROOFHW + 0.5f * hmR.capR) { stum++;   /* cancelled: back to the old lane (Round(source); so: the target stays) at 0.5 s a lane */
                    if (t.so) t.rem = Lb; else { t.lane = (signed char)(t.lane - t.ldir); t.ldir = (signed char)-t.ldir; t.rem = 20.0f - Lb; }
                    t.rate = crate; t.lc = (signed char)LCN(t.rem, crate); t.so = (unsigned char)(t.rem < 10.0f); } } }
            lo = (wasAir || t.air) ? (yPrev < t.y ? yPrev : t.y) : t.y;   /* running up a ramp: only where we are now counts */
            hi = (yPrev > t.y ? yPrev : t.y) + ((t.roll > 0 && !t.dive) ? hdRoll : hdRun)   /* low only while rolling on a surface: a dive under a gate lintel was a crash (seen) */;
            for (kk = 0; kk < nB && !dead; kk++) {
                const BR *r = brec + kk; float tol;
                if (r->x1 <= xmin || r->x0 >= xmax) continue;
                if (r->f0 >= 1 && xa != xb && (r->x1 <= xb - hwX || r->x0 >= xb + hwX)) continue;   /* moving sideways, and its front only arrives after this step ends (within the margin): only where the step ends counts. Fronts that arrive inside the step: a low barrier's below, a high box keeps the whole sweep */   /* earlier: only where we are from the moment its front arrives counts (a barrier met just after a lane change was counted against the whole sideways sweep; the board was called for nothing) */
                if (r->low && r->f0 > 0 && r->f0 < 1 && xa != xb) { float xf = xa + (xb - xa) * (pz ? (r->f0 * 3 > 1 ? (r->f0 * 3 - 1) / 2 : 0) : r->f0);
                    if (r->x1 <= (xf < xb ? xf : xb) - hwX || r->x0 >= (xf > xb ? xf : xb) + hwX) continue; }   /* a low barrier whose front arrives inside the step: only the sweep from that moment on counts (board audit F, f46059: a barrier met just after a lane change was charged with the whole sweep). On a press step x stands still in the first frame (the input queue) and moves in the other two: xf and xF below. High boxes keep the whole sweep (a press against a gate wall died, 2f2e803). Before its front reaches the capsule a high box has no overlap in z and no contact either (OnControllerColliderHit 0x1f44dec runs only on a Move contact), so this is stricter than the game: the false side stumble on the pole of f13849 stays. Taking it for high boxes too (p6) lost the stumble live1 had in 7 plans before real stumbles (stumplan f13781..f23010: the game's x about a frame behind the plan's, the front about a frame early) and, with the wide corner rule, made board call f73587 live where the game killed */
                /* One step of slack: an obstacle that would be hit if we were one step further on (frame times jitter by about
                   a frame, a planner step is three) is not a crash but a marked step. Marked steps cost score and, at the
                   end, the plan with the fewest of them wins, whatever its score: a route keeps its safety step wherever
                   one exists and goes without only where there is no other way (it used to be a hard rule plus a second,
                   exact planner call when everything died). */
                /* roofs can be landed on from above (or walked onto from a ramp); arriving at the front of one while
                   below its top is a crash, not a landing; low obstacles need clearance */
                tol = r->low ? -2.0f : ((!wasAir && !t.air) || (r->fP < -3 && xa > r->x0 - 1 && xa < r->x1 + 1)) ? 2.5f : (xa > r->x0 - 1 && xa < r->x1 + 1) ? 0.3f : -0.5f;   /* coming in from the side in the air: must be clearly above the edge (stumbles seen at +0.1) */   /* ...nor is drifting into its side */
                if (r->side && yPrev >= r->y1 - 6 && (!wasAir ? (xb < r->x0 || xb > r->x1) : (xb < r->x0 - 2.5f || xb > r->x1 + 2.5f))) continue;   /* stepping sideways off this roof: its side is not in the way */
                if (wasAir && !t.air && r->roof && r->fP < -3 && t.y >= r->y1 && t.y <= r->y1 + skinW + 0.001f && xb > r->x0 - 1 && xb < r->x1 + 1) continue;   /* set on this roof's top this step (the landings copy the top): its side was not met, the sweep only began outside its edge (f48114) */
                if (r->early) { if (lo < r->y1 - tol && hi > r->y0) sHit = 1; continue; }
                /* coming down over the front of a roof: what counts is the height at the moment the front arrives, whatever
                   the height at the end of the step (it used to be checked only when the step ended below the top: 0.02 of
                   height switched between no margin and a 1.5 margin) */
                if (wasAir && r->land && yPrev >= r->y1 - 0.3f && xa > r->x0 - 1 && xa < r->x1 + 1) {
                    float f0 = r->f0, yA = yPrev + (yRaw - yPrev) * f0;
                    /* coming down short of a roof's top as its front arrives (report C4): within LowerImpactHeightRatioThreshold of the height under
                       it the game sets the runner on the roof and it stumbles (LowerFrontal: an arrival 0.3 under the edge stumbled, f125936 -> f125940
                       the same on a barrier); lower, a frontal hit. Clean down to hitKind's 0.4 radius gate under the top (less one frame of the vertical
                       motion with the frame margin; PROVISIONAL there), a landing on the top */
                    if (f0 > 0 && f0 <= 1 && yA < r->y1 + skinW) {
                        const HM *hm = (t.roll > 0 && !t.dive) ? &hmL : &hmR;
                        int oc = hitKind(r, brec, nB, hm, yA, hm->hC, fm ? (yRaw > yPrev ? yRaw - yPrev : yPrev - yRaw) / 3 : 0, xa + (xb - xa) * f0, xb, lcB > 0 && t.ldir != 0, t.ldir);
                        /* the feet over the top itself, less than a skin width short of resting on it (report G10: a step off a roof into a short hole during a lane change, 0.06 down, f199203):
                           the box's face is all under the feet and the capsule's round bottom meets the edge. PROVISIONAL (pending the live ImpactFrameState log, G4/C8): OnControllerColliderHit's early exit
                           (0x1f44fc4..0x1f44fe4) needs normal.z >= -0.8 (.rodata 0xceaf9c), |normal.x| <= 0.5 and the contact point at or over centre.y - height/2 + 0.9 radius
                           (0xceadd8); a contact under that point with such a normal goes to the ground branch (0x1f451d0 -> 0x1f452f4): no impact, a landing (hitKind's 0.4 radius rule) */
                        if (oc == OC_CLEAR) { t.y = r->y1 + skinW; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.gl = 1; lo = r->y1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0; sHit = 1; }
                        else {
                        if (oc != OC_LOWER) { dead = 1; dk = DK_LAND; break; }
                        t.y = r->y1; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.p1 = 0; t.cv = 0; t.gl = 1; t.dive = 0; if (t.roll > 0) t.roll = -2; lo = r->y1; stum++; continue; } }   /* LowerFrontal: Teleport onto the top, Velocity.y 0, Running (CheckFrontalImpact 0x1f4b840..0x1f4b88c) */
                }
                if (lo < r->y1 - tol && hi > r->y0) {   /* in the air under a lintel / tunnel edge: keep a margin, routes that scrape it fail in the game */
                    /* a roof whose end is already under/behind us: nothing to land on and nothing to hit, we drop past its back */
                    if (wasAir && r->roof && yPrev >= r->y1 - 0.3f && r->eE < 4) continue;
                    if (r->fP < 0 && yPrev >= r->y1 - 0.3f && r->eE < 4) continue;   /* the same for any box we stand on or over as it ends (set on a barrier's top by a LowerFrontal) */
                    if (r->plat && r->eE < 4 && xa > r->x0 - 1 && xa < r->x1 + 1 && yPrev >= r->y0) continue;   /* walked off the end of a platform */
                    /* came down onto the front edge of a roof from above: the game lands these */
                    if (wasAir && r->land && yPrev >= r->y1 - 0.3f && yPrev + (t.y - yPrev) * FRAC(r->f0) >= r->y1 + skinW   /* +1.5: arrived 0.3 under the edge where the plan had us above it (stumble) */ && t.vy <= 0 && xa > r->x0 - 1 && xa < r->x1 + 1) { t.y = r->y1 + skinW; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; lo = r->y1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0; }
                    else {
                        const HM *hm = (t.roll > 0 && !t.dive) ? &hmL : &hmR; const float hT = (t.roll > 0 && !t.dive) ? hTopRoll : hTopRun, hM = (t.roll > 0 && !t.dive) ? hdRoll : hdRun;
                        int air2 = wasAir || t.air, inX = xa > r->x0 && xa < r->x1, chg = lcB > 0 && t.ldir != 0, oc, real;
                        float fc = (r->fP - hm->capR) / r->ab, fq = r->fP < 0 ? 0 : FRAC(fc), yF = yPrev + (yRaw - yPrev) * fq, xF = xa + (xb - xa) * (pz ? (fq * 3 > 1 ? (fq * 3 - 1) / 2 : 0) : fq), sx0, sx1, dyf = fm ? (yRaw > yPrev ? yRaw - yPrev : yPrev - yRaw) / 3 : 0;
                        /* over us already as the step began (its front behind the axis), in the air: a ceiling (report C2-ceil / C5). The head meeting it
                           from below is no hit at all (OnControllerColliderHit leaves early for that normal, 0x1f44fd4..0x1f44fe4): the capsule stops
                           under it and the vertical speed goes on (MotorState.OnCollision 0x20294f8 skips a downward normal); a curve jump holds that
                           height (CustomJumpingState.OnCollision 0x20291a4, the bot caps the curve). The head margin is for fronts that arrive. On the
                           ground the margin stays as before (a roll ended under a bar: standing up there died twice), and so it does for a jump taken
                           under the box (standing up into it from a roll) */
                        if (r->fP < 0 && inX && r->y0 >= yPrev + hT - 0.05f) { if (t.y + hT > r->y0) t.y = r->y0 - hT; if (!cur[s].air) sHit = 1; continue; }   /* on the ground too (report C5: on a roof at 29.2 under a bar at 38.9 the body's top is 38.4, no roll is needed), a marked step there; hT is this step's own height, so standing up from a roll into a bar is still a crash below */
                        /* coming down at the end of the step onto the top of a low box already under us (above it when its front arrived): the bottom
                           of the capsule meets the top, a landing (Bottom). Marked: the model used to call it a crash. Roofs and platforms keep their
                           own support rules (their ends: report group C) */
                        if (air2 && !r->roof && !r->plat && t.vy <= 0 && r->fE < 0 && r->eE >= 0 && xb > r->x0 && xb < r->x1 && yF >= r->y1 - 0.3f && t.y < r->y1 + skinW) {
                            t.y = r->y1 + skinW; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.gl = 1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0; lo = r->y1; sHit = 1; continue; }   /* a touchdown keeps a running curve, as every other landing (report D10/D13) */
                        /* inside it already, or under it on the ground: what the model does not follow, a crash as before. hi minus the margin over
                           the capsule is the body's own top: DK_HEAD when only the margin reaches a box over us (no board for that) */
                        if (r->fP < 0 && inX) { dead = 1; dk = hi - (hM - hT) <= r->y0 ? DK_HEAD : r->low ? DK_LOW : DK_FRONT; break; }
                        /* a front that the real capsule meets (radius, its own height, the contact at the moment the front reaches it): the game's
                           outcome. One that only the margins reach (head 4.8 / 0.3, 2 over a low barrier, the box half-width 3, the slack in z): the
                           outcome with the margins taken as real, the worst a frame's jitter can bring. A crash there stays a crash (R8 keeps the 14
                           for fronts); a stumble there counts as one (it may be clean, but it is planned as the stumble it may be), the runner
                           left where the model has it */
                        sx0 = (xa < xb ? xa : xb) - hm->capR; sx1 = (xa > xb ? xa : xb) + hm->capR;
                        if (r->low) { sx0 = (xF < xb ? xF : xb) - hm->capR; sx1 = (xF > xb ? xF : xb) + hm->capR; }   /* a low barrier: only from where its front meets the capsule (board audit F) */
                        real = fc <= 1 && sx1 > r->x0 && sx0 < r->x1 && yF < r->y1 - (tol > 0 ? tol : 0) && yF + hT > r->y0;
                        if (real) oc = hitKind(r, brec, nB, hm, yF, hm->hC, dyf, xF, xb, chg, t.ldir);
                        else { float fp = yF + (tol < 0 ? tol : 0); oc = hitKind(r, brec, nB, hm, fp, yF + hM - fp, dyf, xF, xb, chg, t.ldir); }
                        if (oc == OC_KILL) { dead = 1; dk = r->low ? DK_LOW : DK_FRONT; break; }
                        /* the box this lane change already stumbled on: the game ignores it until the next press (EntityHitThisMove, motor+0x128: CheckSideImpact
                           0x1f4bd04 and the corners in CheckFrontalImpact 0x1f4b6cc; ChangeLane clears it). Going back slowly after a cancel the runner stays by its side */
                        if (oc == OC_CLEAR) { if (t.vy <= 0 && t.y < r->y1 + skinW && xb > r->x0 && xb < r->x1 && r->eE > 0) { t.y = r->y1 + skinW; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.gl = 1; lo = r->y1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0; } sHit = 1; continue; }
                        if (oc != OC_LOWER && t.eh == r->id + 1) continue;   /* side and corner hits only, changing lane or not (0x1f4bd34..0x1f4bd48 compares before any IsChangingLane check) */
                        if (!real) { sHit = 1; if (t.em != r->id + 1) { stum++; t.em = (unsigned short)(r->id + 1); } continue; }   /* a margin contact does not set eh: the real one a step later still cancels the change, but it is charged once */
                        if (oc != OC_LOWER) t.eh = (unsigned short)(r->id + 1);
                        if (t.em != r->id + 1) stum++; else eff = 1;
                        if (oc == OC_STUMC) { canc = 1; xcan = xF < r->x0 ? r->x0 - hm->capR : r->x1 + hm->capR; }   /* the side stops the capsule at its radius */
                        if (oc == OC_LOWER) { t.y = r->y1; t.air = 0; t.fd = 0; t.jc = 0; t.vy = 0; t.p0 = 0; t.p1 = 0; t.cv = 0; t.gl = 1; t.dive = 0; if (t.roll > 0) t.roll = -2; lo = r->y1; }
                    }
                }
                else if (fm && (wasAir || t.air)) { float yf = (yRaw > yPrev ? yRaw - yPrev : yPrev - yRaw) / 3;   /* one frame of this step's vertical motion */
                    if (r->low ? (lo - yf < r->y1 - tol && hi > r->y0) : (r->y0 > lo && hi + yf > r->y0)) sHit = 1; }
            }
            /* a stumble (report C2): the first one opens the window (Duration of the stumble config), a second inside it kills (DeathDelay later,
               StumbleBehaviour.Stumble 0x1f891cc), and so do two at once. A side hit in the middle zone cancels the lane change: back to the lane it
               came from, as CancelLaneChanging (0x1f4ad74) does. Costly: a stumble is taken only where no clean way is left */
            if (!dead && (stum || eff)) { if (stum > 1 || (stum && t.sw > 0)) { dead = 1; dk = DK_STUM; }
                else { if (stum) { t.sw = (unsigned char)winS; if (t.sn < 250) t.sn++; t.score -= 200.0f; }   /* about a whole plan's worth: the beam keeps a stumbling state only where clean ones run short */
                    if (canc && t.ldir != 0) { int nl = t.lane - t.ldir; float off = (nl - 1) * 20.0f - xcan; if (off < 0) off = -off; if (off > 20) off = 20;
                        /* back from where the side stopped it, at 0.5 s a lane whatever the speed (CancelLaneChanging: Duration = 0.5 * |target - x / 20|, report L3: the plan had it back in the lane 3x too soon) */
                        if (t.so) t.rem = 20.0f - off;   /* Round(source) is the target already: it stays */
                        else { t.lane = (signed char)nl; t.ldir = (signed char)-t.ldir; t.rem = off; }
                        t.rate = crate; t.lc = (signed char)LCN(t.rem, crate); t.so = (unsigned char)(t.rem < 10.0f); } } }
            /* under a ramp: where the step ends the axis is within its landing width (RAMPLW, over the rails' top RAMPHW) below its surface. A
               backstop only: the strip out to the rails' outer face (6.1..12.3) belongs to the rail pass and to the crossing check at the support
               above; with RAMPHW + the radius here the outcome of one lane change past a rail's front end depended on the phase of the step grid
               (f642371: clean or cause 32 by where a step ended, a stumble in the game). The whole sideways sweep plus 3 used to count, so a
               runner moving off a ramp's edge died under it with the step's end height (f151071: cause 32, while the game's kill was the train
               in the lane it went to). A lane with no ramp (rw -1000) keeps RAMPHW + the radius: there the check is the fall through the world
               (under -1004), which every axis reaches within 10 of some lane's centre; with RAMPLW a runner left between two lanes by a change
               turned back every step fell on forever alive, and such phantoms won the beam (stumplan f664377, f664383, f875475 of the run of
               2026-12-11: L / R on every step from 3.2 s on, the runner at y -1031 and lower) */
            if (nr && ((stF[i] & 2) || t.y < -1004.0f)) for (kk = 0; kk < 3 && !dead; kk++) {
                float lxr = (kk - 1) * 20.0f, dx = xb - lxr;
                if (dx < 0) dx = -dx;
                if (dx >= (rw[i * 3 + kk] == -1000 ? RAMPHW + hmR.capR : rh[i * 3 + kk] >= RAILT ? RAMPHW : RAMPLW)) continue;
                /* a side hit on this ramp's rail or body that went on into it (the back zone: no cancel): the game holds the capsule at the face and
                   it slides along to the end, past which the change goes on; the model's axis is already inside, which is no crash (eh with EHSLIDE).
                   Only that hit, moving into the ramp from outside, and only while its rail is level with the step (rlF: the face's run): any rail
                   contact used to turn the check off until the next press, and a runner gone on the ground into the lead-in under its surface whose
                   rail's front then came up beside him as he moved away from it (a front corner, no cancel) ran on at y 0.2 inside the ramp, alive,
                   in some phases of the step grid and dead (cause 32) in the others (dz 29/30 against 28/31).
                   PROVISIONAL: the sliding is not modelled, only the false crash is kept off */
                if ((t.eh & EHSLIDE) && rlF[i * 3 + kk] < 1e8f && ((((int)t.eh & ~EHSLIDE) - nb - 1) >> 1) == rlK[i * 3 + kk]) continue;
                if (t.y < rw[i * 3 + kk] - 4) { dead = 1; dk = DK_RAMP; }
            }
            if (dead) { dC |= dk; dN++; if (s < MAXS) dcs[s] |= (unsigned char)dk; continue; }
            /* the pickup ray over this step: its height from yPrev to t.y (plus pkR), its x over the step's sweep (xmin/xmax carry a 3 margin for boxes). One test
               for the no-pickups mode and for the score: the step the item's centre is passed in (si) */
            { float rLo = (yPrev < t.y ? yPrev : t.y) + pkR, rHi = (yPrev > t.y ? yPrev : t.y) + pkR, xL = xmin + hwX, xH = xmax - hwX;
#define PICK(cy, cx, hy, hx) ((cy) - (hy) < rHi && (cy) + (hy) > rLo && (cx) + (hx) > xL && (cx) - (hx) < xH)
            if (avoid == 1 && (stF[i] & 5)) {
                for (kk = 0; kk < 3; kk++) { int ci = i * 3 + kk; if (cLo[ci] && PICK(cY[ci], cX[ci], chy, chx)) dead = 1; }
                for (kk = 0; kk < npw; kk++) if (pwS[kk] == i && PICK(pwY[kk], pwX[kk], pwHY[kk], pwHX[kk])) dead = 1;
                if (dead) { dC |= DK_PICK; dN++; if (s < MAXS) dcs[s] |= DK_PICK; continue; } }
            if (sHit) { t.score -= 6.0f; if (t.sh < 250) t.sh++; }
            t.score += 1.0f - cost + ((t.y > 25 && (!t.air || (t.y > 29 && (sup[i * 3 + sl] >= 20 || sup[(i + 8 < STEPS ? i + 8 : STEPS - 1) * 3 + sl] >= 20)))) ? roofB : 0.0f);
            if (stF[i] & 4) for (kk = 0; kk < npw; kk++) if (pwS[kk] == i && PICK(pwY[kk], pwX[kk], pwHY[kk], pwHX[kk])) t.score += avoid ? -60.0f : pwW[kk];
            if (stF[i] & 1)
              for (kk = 0; kk < 3; kk++) { int ci = i * 3 + kk; if (cLo[ci] && PICK(cY[ci], cX[ci], chy, chx)) t.score += (avoid ? -20.0f : 1.5f) * cLo[ci]   /* a line of coins (0.7 a step) outweighs the roof bonus (0.6 a step): the goal is coins */; }
#undef PICK
            }
            /* after a roll the character stands for a moment before the next one can start: a second roll chained onto
               the first left it upright for a frame under a bar (died twice). Negative = steps of that pause left. */
            if (t.roll > 0) { t.roll--; if (t.roll == 0 && !t.air) t.roll = -1; } else if (t.roll < 0) t.roll++;   /* low for the moves of press+1..+clip (rollN whole steps), one standing step, then Down is free again (RollFinished clears the flag) */
            /* the first step frame by frame, for the bot's drift check (bot.ts): y, vy, x and air after its frames 1 and 2 (frame 3 is the step's end,
               out[36..43]). In a frame the game moves the motor first (UpdateMovement), then hands over the queued press (ProcessQueueInput, which the
               bot's hook follows): a press sent with this plan moves nothing in frame 1 and has set its speed by then (Jump: CharacterMotor.ForceRelativeJump 0x1f41830 stores Velocity.y = v0;
               Dive: -DiveSpeed), frames 2 and 3 move with it under gravity. The closed forms of the step above, a frame at a time */
            if (i == 0) {
                const S *c0 = &cur[s]; float y = yAct, vy = c0->air ? c0->vy : 0, ar, xE = (t.lane - 1) * 20.0f - (t.lc > 0 ? t.ldir * t.rem : 0), x1; int f;
                for (f = 1; f <= 2; f++) {
                    ar = c0->air;
                    if (cvOn || cjS) { y = yAct + (t.y - yAct) * f / 3.0f; vy = t.vy; ar = t.air; }   /* a curve jump: its table holds the steps' ends only */
                    else if (jl) { if (f == 2) { vy = vJ - g * h3; y += vy * h3; } else vy = vJ; ar = f == 2 || c0->air; }
                    else if (dl) { if (f == 1) { vy -= g * h3; y += vy * h3; vy = -dvS; } else { vy = -dvS - g * h3; y += vy * h3; } ar = 1; }
                    else if (c0->air) { vy -= g * h3; y += vy * h3; ar = 1; }
                    else if (nfS > 0) { int mf = f - (3 - nfS); if (mf > 0) { vy = -g * h3 * mf; y = yAct - g * h3 * h3 * mf * (mf + 1) / 2; ar = 1; } }   /* off an edge: 3 - nf frames still on it */
                    else { y = yAct + (t.y - yAct) * f / 3.0f; vy = 0; ar = 0; }   /* ground to ground: a ramp's rise taken evenly */
                    if (!t.air && ar && !cvOn && !cjS && vy <= 0 && y <= t.y) { y = t.y; vy = 0; ar = 0; }   /* came down inside the step */
                    fq[(f - 1) * 4] = y; fq[(f - 1) * 4 + 1] = ar ? vy : 0; fq[(f - 1) * 4 + 3] = ar;
                }
                /* x: the press's step stands in frame 1 (a turn-back still goes the old way there), the two frames after it share the step's travel */
                if (prs && c0->lc > 1) { float o1 = c0->rate / 3; if (o1 > c0->rem) o1 = c0->rem; x1 = xs + c0->ldir * o1; fq[2] = x1; fq[6] = x1 + (xE - x1) / 2; }
                else if (prs || (pr0 && lcB > 0)) { fq[2] = xs; fq[6] = xs + (xE - xs) / 2; }
                else { fq[2] = xs + (xE - xs) / 3; fq[6] = xs + (xE - xs) * 2 / 3; }
            }
            yb = (int)(t.y / 1.5f); if (yb < 0) yb = 0; if (yb > 63) yb = 63;
            vb = t.air ? (int)((t.vy + 320) / 10) : 0; if (vb < 0) vb = 0; if (vb > 63) vb = 63;
            /* bits 0..23 exact; p0 > 0, fd, p1 (up to cjK), roll (up to +-rollN), lc past 7 and rem do not fit the rest: hashed into bits 24..31 and compared on the state itself below
               (lc exactly, rem to 2 units as y to 1.5: a cancelled or slow lane change has its own x, a merge by lc capped at 7 dropped a survivable one) */
#ifdef PLANNER_CHECK
            if (!pre) planner_check_fail++;
#endif
            key = t.lane | ((t.lc > 7 ? 7 : t.lc) << 2) | ((t.lc > 0 && t.rate < 0.75f * dL) << 10) | ((t.lc > 0 && t.ldir > 0) ? 32 : 0) | (t.air << 6) | (t.dive << 7) | (yb << 12) | (vb << 18) | (t.gl << 8) | ((t.sw > 0) << 9) | (t.jc << 11)
                | (int)((((unsigned int)(t.p0 > 0) | ((unsigned int)t.fd << 1) | ((unsigned int)t.p1 << 2) | ((unsigned int)(unsigned char)t.roll << 10) | ((unsigned int)(unsigned char)t.lc << 18) | ((unsigned int)(t.rem * 0.5f) << 26)) * 2654435761u) & 0xff000000u);
            h = ((unsigned int)key * 2654435761u) >> 19;
            for (;;) {
                if (hgen[h] != G) {
                    if (m < GEN) { hgen[h] = G; hkey[h] = key; hidx[h] = (short)m; cpf(&nxt[m], &t); if (i == 0 && m < 16) { int q3; for (q3 = 0; q3 < 8; q3++) fr0[m][q3] = fq[q3]; } tpar[m] = (short)s; tact[m] = (unsigned char)a; evM[m] = 0; m++; }
                    break;
                }
                /* the same state from here on: a fork-clear path (ev 0) is kept over one through a roof-end fork whatever their scores. The plan ranks
                   dead-branch forks before the score (report R7) and the forked branch stays credited through the kept state (evM); by score alone a
                   caught branch's roof bonus took the clear path's slot (forkplan.f9650: the clear D@0.50 route merged into a caught state 0.5 higher, then
                   every final state carried a dead-branch fork) */
                if (hkey[h] == key && nxt[hidx[h]].roll == t.roll && nxt[hidx[h]].p1 == t.p1 && nxt[hidx[h]].fd == t.fd && (nxt[hidx[h]].p0 > 0) == (t.p0 > 0) && nxt[hidx[h]].lc == t.lc && (t.lc == 0 || (int)(nxt[hidx[h]].rem * 0.5f) == (int)(t.rem * 0.5f))) { int j = hidx[h], wn = (t.ev == 0) != (nxt[j].ev == 0) ? t.ev == 0 : t.score > nxt[j].score; unsigned short lt = wn ? nxt[j].ev : t.ev, kt = wn ? t.ev : nxt[j].ev;
                    if (lt && lt != kt && !evM[j]) evM[j] = lt;   /* the branch merged away lives on in the state kept (the same state from here on) */
                    if (wn) { cpf(&nxt[j], &t); tpar[j] = (short)s; tact[j] = (unsigned char)a; if (i == 0 && j < 16) { int q3; for (q3 = 0; q3 < 8; q3++) fr0[j][q3] = fq[q3]; } } break; }
                h = (h + 1) & (HS - 1);
            }
        }
        if (m == 0) break;
        if (m > W) {   /* keep the MAXS best by score: quickselect over indices, then compact */
            /* the roof bonus must not crowd out the routes that stay low: if the roofs end in a dead end those are the
               only ones left. The RSV best states of every lane x level (ground / roof height) cell always stay in the beam. */
            int lo2, hi2 = m - 1, kth = W - 1, q2, nres = 0, c2, r2; if (i == 0) fr0v = 0; unsigned char rsv[GEN]; short top[6 * RSV]; int tc[6]; SP *sp = (SP *)tpar2;
            const int rsvN = W >= 6 * RSV ? RSV : W >= 24 ? W / 12 : 1;   /* a beam narrower than the reserve (the bare mode's narrow pass): the reserve shrinks with it */
            for (c2 = 0; c2 < 6; c2++) tc[c2] = 0;
            float scD[GEN];
            for (q2 = 0; q2 < m; q2++) {
                int c = nxt[q2].lane * 2 + (nxt[q2].y >= 15 ? 1 : 0), p; short *tp; const float sq = nxt[q2].score; rsv[q2] = 0; scD[q2] = sq;
                if (c < 0 || c > 5) continue;
                tp = top + c * RSV; p = tc[c];
                if (p == rsvN) { if (scD[tp[rsvN - 1]] >= sq) continue; p = rsvN - 1; } else tc[c]++;
                while (p > 0 && scD[tp[p - 1]] < sq) { tp[p] = tp[p - 1]; p--; }
                tp[p] = (short)q2;
            }
            for (c2 = 0; c2 < 6; c2++) for (r2 = 0; r2 < tc[c2]; r2++) { rsv[top[c2 * RSV + r2]] = 1; sel[nres++] = top[c2 * RSV + r2]; }
            lo2 = nres; r2 = nres;
            for (q2 = 0; q2 < m; q2++) if (!rsv[q2]) sel[r2++] = (short)q2;
            for (q2 = 0; q2 < m; q2++) { sp[q2].sc = scD[sel[q2]]; sp[q2].ix = sel[q2]; }   /* the same quickselect on (score, index) pairs: no indirection */
            while (lo2 < hi2) {
                float pv = sp[(lo2 + hi2) >> 1].sc; int a2 = lo2, b2 = hi2;
                while (a2 <= b2) { while (sp[a2].sc > pv) a2++; while (sp[b2].sc < pv) b2--; if (a2 <= b2) { SP tt = sp[a2]; sp[a2] = sp[b2]; sp[b2] = tt; a2++; b2--; } }
                if (kth <= b2) hi2 = b2; else if (kth >= a2) lo2 = a2; else break;
            }
            for (q2 = 0; q2 < W; q2++) { int o = sp[q2].ix; cp(&cur[q2], &nxt[o]); par[i * MAXS + q2] = tpar[o]; actA[i * MAXS + q2] = tact[o]; evA[i * MAXS + q2] = nxt[o].ev; evB[i * MAXS + q2] = evM[o]; }
            tmp = cur; cur = nxt; nxt = tmp;   /* cur now holds the compacted set (swapped back below) */
            m = W;
        } else { for (k = 0; k < m; k++) { par[i * MAXS + k] = tpar[k]; actA[i * MAXS + k] = tact[k]; evA[i * MAXS + k] = nxt[k].ev; evB[i * MAXS + k] = evM[k]; } }
        tmp = cur; cur = nxt; nxt = tmp; n = m; alive = i + 1; if (n > maxn) maxn = n;
        if (i == 0) { for (k = 0; k < n && k < MAXS; k++) cp(&s0[k], &cur[k]); s0n = k; }
    }
    hdr[0] = G;
    out[0] = 0; out[1] = alive >= N ? STEPS : alive;   /* STEPS = survives to the end of the known world */ out[2] = maxn; out[3] = 0; out[4] = 0;
    out[30] = lcapDrop; out[31] = cutAt; out[34] = 0; out[35] = 0; out[47] = 0; out[48] = 0;
    out[44] = out[45] = out[46] = 0; if (alive < N && !cutAt) { out[44] = dC; out[45] = dN; out[46] = dcs[0]; }
    if (alive > 0) {
        int best = 0, idx, cnt = 0, total = 0; unsigned char okP[MAXS]; okP[0] = 0;   /* n >= 1 whenever alive > 0; set here too for the W = 1 instance (gcc -Wmaybe-uninitialized) */
        /* a plan through a roof-end fork only if the other branch also lives to the end: some final state's path carries its tag (report R7).
           okP: the forks on the path whose other branch died (0 = clear); the tag of the last fork rides on every state after it, so a fork counts once */
        for (s = 0; s < n; s++) okP[s] = 0;
        if (evN > 1) {
            for (k = 0; k < 2 * evN; k++) evOk[k] = 0;
            for (s = 0; s < n; s++) for (k = alive - 1, idx = s; k >= 0; idx = par[k * MAXS + idx], k--) { evOk[evA[k * MAXS + idx]] = 1; evOk[evB[k * MAXS + idx]] = 1; }
            for (s = 0; s < n; s++) { int pt = 0; for (k = alive - 1, idx = s; k >= 0; idx = par[k * MAXS + idx], k--) { int tg = evA[k * MAXS + idx]; if (tg && tg != pt && !evOk[tg ^ 1] && okP[s] < 255) okP[s]++; pt = tg; } }
        }
        /* fewest forks with a dead other branch first (none clear: the fewest, and out[48] says so), then fewest stumbles (each one is a hit the game
           survives only once in its window), then fewest marked steps, then the score */
        for (s = 1; s < n; s++) if (okP[s] < okP[best] || (okP[s] == okP[best] && (cur[s].sn < cur[best].sn || (cur[s].sn == cur[best].sn && (cur[s].sh < cur[best].sh || (cur[s].sh == cur[best].sh && cur[s].score > cur[best].score)))))) best = s;
        out[47] = cur[best].sn; out[48] = okP[best];
        hdr[3] = cur[best].sh; if (alive < N && !cutAt && best < MAXS) out[46] = dcs[best];
        out[4] = (int)(cur[best].score * 10);
        idx = best;
        for (k = alive - 1; k >= 0; k--) { if (actA[k * MAXS + idx]) total++; idx = par[k * MAXS + idx]; }
        idx = best; cnt = total;
        for (k = alive - 1; k >= 0; k--) {
            int ac = actA[k * MAXS + idx];
            if (ac) { cnt--; if (cnt < 12) { out[5 + cnt * 2] = k; out[6 + cnt * 2] = ac; } if (k == 0) out[0] = ac; }
            if (k == 0) s0i = idx;
            idx = par[k * MAXS + idx];
        }
        out[3] = total < 12 ? total : 12;
        if (s0i >= 0 && s0i < s0n) {   /* lane is the target lane (0..2), lc the steps of the change left: x sits rem short of the target */
            const S *p = &s0[s0i]; float *of = (float *)(out + 36);
            of[0] = p->y; of[1] = p->air ? p->vy : 0; of[2] = (p->lane - 1) * 20.0f - (p->lc > 0 ? p->ldir * p->rem : 0); of[3] = p->air; of[4] = p->dive; of[5] = p->roll; of[6] = p->lane; of[7] = p->lc; out[34] = 1;
            /* out[49..56]: y, vy, x, air after frame 1, then after frame 2 of that step (out[35] = 1: there) */
            if (fr0v && s0i < 16) { float *o2 = (float *)(out + 49); for (k = 0; k < 8; k++) o2[k] = fr0[s0i][k]; out[35] = 1; }
        }
    }
    return out[0];
}

static int plan1(const float *bx, int nb, const float *rp, int nr, const float *cn, int nc, const float *st, char *work, int W, int H, unsigned long long dline) {
    return plan1x(bx, nb, rp, nr, cn, nc, st, work, W, H, dline, 5);
}
static int plan0(const float *bx, int nb, const float *rp, int nr, const float *st, char *work, int H) {
    return plan1x(bx, nb, rp, nr, bx, 0, st, work, 1, H, 0ull, 1);
}

/* Two passes. The quick one (beam of 80, 5 s ahead) answers almost every call: measured on 2048 recorded states it picks the
   same first action as the full search in 99.6 % of them. When it finds no way to live through its horizon the full search
   (whole beam, the whole known world) runs, so a way out that only the wide beam finds is not lost. The search took 9-20 ms in
   the game, which made the game drop a frame per plan and run a third further per step than the model assumes (died). */
#ifndef BARE_W
#define BARE_W 16   /* the bare mode's narrow pass (plan()); 0 = none */
#endif
#ifndef QW
#define QW 80
#endif
#ifndef QH
#define QH 100
#endif
/* st[54]: the time budget of both passes together, ms (0 = none: offline replays stay deterministic). The game's frame waits for the
   plan; past ~20 ms the next frame is long and the runner goes further per step than the plan assumed (report 4.8). A full pass the
   budget stops no further than where the quick pass got keeps the quick pass's answer. */
int plan(const float *bx, int nb, const float *rp, int nr, const float *cn, int nc, const float *st, char *work) {
    int *out = (int *)work, *hdr = (int *)(work + 256), q[64], qh2, qh3, i, a, cut;
    unsigned long long t0 = tick_now(), hz = tick_hz(), dline = 0;
    if (hz && st[54] > 0.0001f) dline = t0 + (unsigned long long)(st[54] * 0.001f * (float)hz);
    /* bare (st[73]): with no goals a run that presses nothing and lives through the quick horizon with no stumble and no marked step is a plan no
       search improves on in what the plan ranks first (forks, stumbles, marked steps): one state a step instead of the beam. out[32] = 0 */
    if (st[73] > 0.5f) {
        a = plan0(bx, nb, rp, nr, st, work, QH);
        if (out[1] >= STEPS && out[47] == 0 && out[48] == 0 && hdr[3] == 0 && !out[31]) { out[32] = 0; out[33] = hz ? (int)((tick_now() - t0) * 1000000ull / hz) : -1; return a; }
        /* then a narrow beam: with nothing to collect any clean way through the horizon (no fork, stumble or marked step) is an answer, the best one
           is not needed. Only where the narrow beam finds none do the two passes below run. out[32] = 0 as well (out[2] tells: 1 state = the passive run) */
        if (BARE_W > 0) {
            a = plan1(bx, nb, rp, nr, cn, nc, st, work, BARE_W, QH, dline);
            if (out[1] >= STEPS && out[47] == 0 && out[48] == 0 && hdr[3] == 0 && !out[31]) { out[32] = 0; out[33] = hz ? (int)((tick_now() - t0) * 1000000ull / hz) : -1; return a; }
        }
    }
    a = plan1(bx, nb, rp, nr, cn, nc, st, work, QW, QH, dline);
    /* a quick answer that lives only through a stumble, or only through a roof-end fork whose other branch dies (out[48], report R7), is not
       taken as it is: the full search may find a clean way the narrow beam dropped */
    if ((out[1] >= STEPS && out[47] == 0 && out[48] == 0) || out[31]) out[32] = 1;
    else {
        for (i = 0; i < 64; i++) q[i] = out[i];
        qh2 = hdr[2]; qh3 = hdr[3];
        a = plan1(bx, nb, rp, nr, cn, nc, st, work, MAXS, STEPS, dline);
        cut = out[31]; out[32] = 2;
        if (cut && out[1] <= q[1]) { for (i = 0; i < 64; i++) out[i] = q[i]; hdr[2] = qh2; hdr[3] = qh3; a = out[0]; out[31] = cut; out[32] = 3; }
        /* the full search keeps a dead-branch fork where the quick one lived through its horizon with fewer (the wide beam can lose the
           other branch's survivors the narrow one kept): the quick answer, passes 4 */
        else if (!cut && q[1] >= STEPS && q[48] < out[48]) { for (i = 0; i < 64; i++) out[i] = q[i]; hdr[2] = qh2; hdr[3] = qh3; a = out[0]; out[32] = 4; }
    }
    out[33] = hz ? (int)((tick_now() - t0) * 1000000ull / hz) : -1;
    return a;
}
