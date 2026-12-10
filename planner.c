
#define STEPS 200
/* sideways offset left to the target lane, by steps remaining. A lane change covers a fixed stretch of track, not a
   fixed time: sideways speed is half the forward speed (measured over 150 lane changes at speeds 140..250: 0.49..0.51),
   the step of the press counts two thirds. At 250 that is 20 -> 15.9 -> 9.6 -> 3.4 -> 0, at 150 seven steps
   (the fixed five-step table was a step too fast there: second lane change planned too early before a gate, died). */
#define LOFF0(c) ((c) >= nL ? 20.0f : (c) <= 0 ? 0.0f : lof[nL - (c)])
#define LOFF(c) lofT[(c) < 0 ? 0 : (c) > 15 ? 15 : (c)]   /* LOFF0 tabled once per call */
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
/* part of the step that passes before a front edge reaches us (the height at that moment decides: on top or crash) */
#define FRAC(f) ((f) < 0 ? 0.0f : (f) > 1 ? 1.0f : (f))
/* super-sneakers jump: rise per step, measured (0.2 -> 12 -> 21.9 -> 26.9 -> ... -> 40.2), then an ordinary fall */
#define CJD(k) ((k) == 1 ? 11.8f : (k) == 2 ? 9.9f : (k) == 3 ? 5.0f : (k) == 4 ? 4.0f : (k) == 5 ? 3.1f : (k) == 6 ? 2.3f : (k) == 7 ? 1.7f : (k) == 8 ? 1.1f : (k) == 9 ? 0.7f : (k) == 10 ? 0.3f : (k) == 11 ? 0.1f : 0.0f)
/* a train roof (from the ground up to 20..60), or a tunnel roof up high (70..92 over all lanes): after a pogo stick the runner falls from 160 onto a tunnel roof and runs along it (seen); the model called that a crash and the board was used for nothing */
#define HROOF(q) ((q)[3] - (q)[2] >= 10 && (q)[3] >= 40 && (q)[3] <= 130 && ((q)[2] >= 60 ? (q)[1] - (q)[0] >= 15 : (q)[1] - (q)[0] >= 50))   /* also the top of a gate over all lanes (38.9..53.9): a sneakers jump came down on it and rolled on (seen) */
#define SUPB(q) ((q)[3] >= 20 && (q)[3] < 60 && (q)[2] < 4)
#define PLAT(q) ((q)[3] > 5 && (q)[3] < 20 && (q)[2] < 5 && (q)[5] - (q)[4] > 60)   /* long low box: a platform, not a barrier */
typedef struct { float y, vy, score; signed char lane, lc, ldir, air, dive, roll; unsigned char p0, p1, sh, gl, tv, cv; } S;   /* tv: steps of forward travel since the lane change began (the game allows turning back only after a minimum) */   /* sh: steps on which the plan had no safety step before an obstacle */
static void cp(S *d, const S *s) { *d = *s; }
/* one box as seen during one step (built once per step, the same for every state): front/back edge at the start and end of the step */
typedef struct { float sc; int ix; } SP;
typedef struct { float x0, x1, y0, y1, ab, mg, fP, eP, fE, eE, f0; unsigned char early, plat, low, side, land, roof; } BR;
/* field by field: the source was just written byte by byte, a whole-struct load of it would stall on store forwarding */
static inline void cpf(S *d, const S *s) { d->y = s->y; d->vy = s->vy; d->score = s->score; d->lane = s->lane; d->lc = s->lc; d->ldir = s->ldir; d->air = s->air; d->dive = s->dive; d->roll = s->roll; d->p0 = s->p0; d->p1 = s->p1; d->sh = s->sh; d->gl = s->gl; d->tv = s->tv; }

/* bx: nb * 8 floats  x0 x1 y0 y1 z0 z1 w flag   (z relative to the runner, w = own speed of the box towards us, flag 1 = ramp part)
   rp: nr * 4 floats  lane r0 r1 unused          (ramp: surface rises from the ground at r0 to roof height at r1)
   cn: nc * 4 floats  lane y z x   (lane + 8: power-up, + 16: token)
   st: lane lc ldir y vy air dive roll speed grav v0 canAct dt diveV forgivingJumpSteps ... (the whole layout: tests/st_format.h).
       From [24] on: values the bot reads from the game's own objects; 0 there means "not read", and the model keeps its own number
   out: [0] action now (0 none 1 L 2 R 3 U 4 D) [1] steps survived [2] max states [3] plan length [4] score*10, then (step, action) pairs
        [30] box-steps left out because a step's list was full (LCAP) [31] step at which the time budget stopped the search (0 = it ran out)
        [32] passes: 1 quick, 2 full, 3 full stopped by the budget short of the quick pass, whose answer was kept [33] search time, us (-1: no clock)
        [34] 1 = [36..43] hold the plan's state after its first step (as floats): y vy x air dive roll lane lc. The bot checks the game against it
        [44] when the way ends (not when the budget stopped the search): what killed the successors of the last states alive, a mask of DK_*
        [45] how many successors died there [46] the same mask for the chosen plan's last state alone. For the bot's board call (a ceiling
        over the head alone is no reason for the board) and for ranking dead ends by outcome (clean < stumble < death: the outcome model) */
#define DK_FRONT 1   /* ran into a box */
#define DK_LOW 2     /* a low barrier not cleared */
#define DK_SIDE 4    /* moved sideways into a box */
#define DK_HEAD 8    /* only the head margin reaches a box already over us (its front behind us when the step began) and above the body itself */
#define DK_LAND 16   /* came down short of a roof's front */
#define DK_RAMP 32   /* under a ramp */
#define DK_PICK 64   /* a pickup, in the no-pickups mode */
/* W: beam width (at most MAXS), H: the furthest step searched (at most STEPS) */
static int plan1(const float *bx, int nb, const float *rp, int nr, const float *cn, int nc, const float *st, char *work, int W, int H, unsigned long long dline) {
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
    int lcapDrop = 0, cutAt = 0, s0n = 0, s0i = -1, dC = 0, dN = 0; unsigned char dcs[MAXS];   /* tpar2: GEN (score, index) pairs for the beam cut */   /* stF: per step 1 = coins, 2 = ramps, 4 = power-up near */
    float pk = st[23] > 0.5f ? st[23] : 7.0f;   /* sideways distance at which a coin is picked up (its collider's half-width plus the runner's radius and a margin); used by the no-pickups mode */
    /* the game's own curve for the jump in progress (super-sneakers jump, pogo stick: CustomJumping follows an AnimationCurve, not gravity), read by the bot from the state object: cin[0] steps known, cin[1+i] height at the end of step i, cin[65+i] vertical speed there. Kept in the work buffer at 1 MiB, 0 when there is none */
    const float *cin = (const float *)(work + (1 << 20)); int cK = (int)cin[0];
    int hiOK = st[3] > 40.0f;
    float minT = st[21];   /* forward travel a lane change needs before it can be turned back (the game's MinimumTravelBeforeAllowingLaneChange); negative = never */
    int avoid = st[20] > 1.5f ? 2 : st[20] > 0.5f;   /* 2: every pickup costs heavily instead (the fallback when no route is free of them) */   /* st[20]: the mode in which picking up a coin, power-up or token counts as a crash */
    float v = st[8], g = st[9], v0s = st[10], dt = st[12], diveV = st[13];
    /* st[18]: steps the super sneakers still last (0 = not known / not worn), st[19]: the normal take-off speed. A jump
       planned for after they run out is a normal jump (jumped onto a roof counting on a second high jump, the sneakers
       ended 10 frames later, died in a gate). A jump already in the air keeps its curve (measured). */
    int snk = (int)st[18]; float v0n = st[19] > 1 ? st[19] : v0s;
    int canAct = st[11] > 0.5f; int sinceLane = (int)st[16], lastDir = (int)st[17];
    /* from the game (0 = not read). [30] the forgiving-jump window in frames (config GroundedTimeExtensionForForgivingJumps / frame time).
       get_CanJump (0x1f484c8) takes a press while TimeSinceGroundedLast < the window; that time grows by the frame time after the move
       (UpdateGroundedInfo from StickToGround / FallingState.OnAfterMovement) and a press runs one frame after it is sent (the input
       queue), so after a step whose last nf frames fell the presses of the next k steps are taken while nf + 1 + 3k < window (report J2/J3).
       Not read: the old 2 steps for every nf.
       [51] steps a roll stays low, sent only when the config ends rolls by RollDuration (_endRollAutomatically, RollingState.OnAfterMovement
       0x202a8bc); the game's own config ends them on the clip's RollFinished event, that clip's 11 steps stay then. Every roll start uses it.
       [31] RunStateInfo.DisallowJump: set by CustomJumpingState.SetupJump (0x2028d44) from the jump's settings and cleared only by a motor
       reset, so it holds for every step of the plan (get_CanJump refuses any jump while it is set) */
    int fjP[4], rollN = st[51] >= 1 ? (st[51] > 60 ? 60 : (int)st[51]) : 11, noJ = st[31] > 0.5f;
    { int nf; for (nf = 0; nf < 4; nf++) { float k = st[30] > 0 ? (st[30] - nf - 1) / 3.0f : 2; fjP[nf] = k <= 0 ? 0 : k > 20 ? 20 : (int)k + (k - (int)k > 0.001f); } }
    /* [35] the jump follows the ability's curve (JumpCurveOverride: 2 set, 1 none, 0 not read). The game picks the curve by that override
       (CharacterMotor.Jump 0x1f4845c, report D4); without the flag the model's old test (a take-off speed above a 31 high jump) stays */
    int cvF = st[35] > 1.5f ? 2 : st[35] > 0.5f ? 1 : 0;
#define CURVEJ(v0) (cvF ? (cvF == 2 && (v0) == v0s && !(snk > 0 && i >= snk)) : (v0) * (v0) > 2 * g * 31)
    /* [39]/[42] the top of the capsule over the feet standing / rolling (CharacterController height + skin width; UpdateCollision 0x1f4a7fc
       sets the height from the abilities' ColliderHeight, a roll shrinks it). The planner keeps its old margins over it: 14 and 5 were
       the measured 9.2 and 4.7 plus 4.8 / 0.3 (report R8) */
    float hdRun = (st[39] > 3 && st[39] < 40 ? st[39] : 9.2f) + 4.8f, hdRoll = (st[42] > 1 && st[42] < 40 ? st[42] : 4.7f) + 0.3f;
    /* The margins, as explicit quantities (report 4.4). [55] steps of slack wanted before an obstacle: a box that would be hit that many steps
       further on marks the step (sHit), it does not kill. 1 (also when not sent) is one planner step = three frames; the bot asks for 2 after
       a lost frame and while the board cannot be called. [56] 1 = one frame of margin on top: a box (not a roof or platform) that went past
       less than one frame of travel ago, a low barrier cleared by less than one frame of the vertical motion and a box overhead within one
       frame of it mark the step as well. Marks only rank the survivors (fewest first), they never end a route */
    int slk = st[55] > 1.5f ? 2 : 1, fm = st[56] > 0.5f;
    int i, b, k, s, a, n, m, alive = 0, maxn = 1, N = STEPS, nB = 0, kk;
    float lof[8], lofT[16]; int nL; signed char bkC[16];   /* bkC[lc]: the step of a lane change that matches the sideways offset of turning back from lc */
    float vd = v * dt; int npw = 0, pwS[8], pwL[8]; float pwY[8], pwW[8];
    /* [52] the duration of a lane change begun now (GetLaneChangeDuration 0x1f4922c: LaneChangeDuration / max(1, speed / MinSpeed)). The game
       moves x linearly over it (ApplyLaneChangeVelocity 0x1f4aec0, LaneChangeXCurve is a straight line): 20 * dt / T a step. Not read: the
       measured half the forward speed, at least 3 */
    { float dL = st[52] > 0.05f && st[52] < 2 ? 20.0f * dt / st[52] : 0.5f * v * dt, o; if (!(st[52] > 0.05f && st[52] < 2) && dL < 3.0f) dL = 3.0f; o = 20.0f - 0.66f * dL; lof[0] = 20.0f; nL = 1;
      while (nL < 6 && o > 0.5f) { lof[nL++] = o; o -= dL; }
      lof[nL++] = 0.0f; for (i = nL; i < 8; i++) lof[i] = 0.0f; }   /* lc runs nL .. 1, the last step stands in the lane (offset 0) */
    { float *lt = lofT; int c, lc; for (c = 0; c < 16; c++) lt[c] = LOFF0(c);
      for (lc = 0; lc < 16; lc++) { float off = 20.0f - LOFF(lc), bd = 100; int bc = 1; for (c = 1; c < nL; c++) { float e = LOFF(c) - off; if (e < 0) e = -e; if (e < bd) { bd = e; bc = c; } } bkC[lc] = (signed char)bc; } }
    if (hdr[1] != 0x5AB07) { for (i = 0; i < HS; i++) hgen[i] = 0; hdr[0] = 0; hdr[1] = 0x5AB07; }
    G = hdr[0];
    for (i = 0; i < STEPS; i++) { lcnt[i] = 0; }
    for (i = 0; i < STEPS * 3; i++) { cLo[i] = 0; cHi[i] = 0; cY[i] = 0; cX[i] = 0; }
    for (b = 0; b < nb; b++) {
        const float *q = bx + b * 8;
        float ab = (v + q[6]) * dt; int ilo, ihi;
        if (q[7] != 0) continue;
        if (ab < 0.5f) ab = 0.5f;
        { float mg = q[3] < 20 ? 6.0f : 3.0f, zf = fm ? ab / 3 : 0;   /* low obstacles get extra room in front and behind */
          if (q[5] + 3 + zf < 0) continue;
          if (q[5] + mg + zf < 0) continue;
          ilo = (int)((q[4] - mg) / ab) - slk; if (ilo < 0) ilo = 0;
          ihi = (int)((q[5] + mg + zf) / ab); if (ihi >= STEPS) ihi = STEPS - 1; }
        for (i = ilo; i <= ihi; i++) { if (lcnt[i] < LCAP) list[i * LCAP + lcnt[i]++] = (short)b; else lcapDrop++; }   /* a full list hides the box in that step: counted for the bot's log */
    }
    { int acc = 0; for (i = STEPS - 1; i >= 0; i--) { acc += lcnt[i]; if (i + 17 < STEPS) acc -= lcnt[i + 17]; ahead[i] = (short)acc; } }
    for (k = 0; k < nc; k++) {
        const float *q = cn + k * 4; int l = (int)q[0]; int si = (int)(q[2] / vd);
        /* lane + 8: a power-up or token, worth far more than a coin and matched by its real height */
        if (l >= 8) { if (npw < 8 && q[2] >= 0 && si < STEPS && (l & 7) <= 2) { pwS[npw] = si; pwL[npw] = l & 7; pwY[npw] = q[1]; pwW[npw] = l >= 16 ? 8.0f : 30.0f; npw++; } continue; }
        if (q[2] < 0 || si >= STEPS || l < 0 || l > 2) continue;
        /* coins keep their real place: lines that cross from lane to lane and arcs that follow a jump are only
           collected where the runner really is (two bins "low/high per lane" missed both kinds) */
        if (cLo[si * 3 + l] < 250) { cLo[si * 3 + l]++; cY[si * 3 + l] += q[1]; cX[si * 3 + l] += q[3]; }
    }
    for (i = 0; i < STEPS * 3; i++) if (cLo[i] > 1) { cY[i] /= cLo[i]; cX[i] /= cLo[i]; }
    for (i = 0; i < STEPS; i++) for (k = 0; k < 3; k++) {
        float lx = (k - 1) * 20.0f, sv = 0, pv = 0, sr = 0, te = (float)(i + 1); int kk; unsigned char hb = 0;
        for (kk = 0; kk < lcnt[i]; kk++) {
            const float *q = bx + list[i * LCAP + kk] * 8; float ab = (v + q[6]) * dt;
            if (!(q[0] < lx + 3 && q[1] > lx - 3)) continue;
            if (q[4] - ab * te > 6 || q[5] - ab * (te - 1) < -6) continue;
            if (q[3] < 20 && (!PLAT(q) || q[4] - ab * te > -12)) hb |= 1;   /* low: can be jumped (a platform only at its front: along its top the open jump gate made sneakers hop all the way) */
            if (PLAT(q) && q[4] - ab * te <= -5 && q[5] - ab * te >= 4 && q[3] > pv) pv = q[3];
            if (hiOK && HROOF(q) && q[4] - ab * te <= 0 && q[5] - ab * te >= 0 && q[3] > pv) pv = q[3];   /* a high roof is walkable like a platform: only for a runner already up there. As a roof it outranked the trains under it (runner on a train roof read the tunnel roof at 92 as its floor and fell: 24 recorded states lost their way out) */
            if (q[2] >= 4 && q[2] < 20) hb |= 2;            /* bar: can be rolled under */
            if (q[3] > 31 && q[2] < 60) hb |= 8;            /* sticks up above roof level */
            if (q[3] >= 20 && q[3] <= 31 && q[2] < 4) hb |= 16;   /* train front: a high (power-up) jump can land on it */
            /* the game holds the runner while its axis is over the box, with no margin at either end (read from the game code) */
            if (SUPB(q) && q[4] - ab * te <= 0 && q[5] - ab * te >= 0 && q[3] > sv) sv = q[3];
            if (SUPB(q) && q[5] - ab * te < 0 && q[5] - ab * (te - 1) >= 0) { int fo = (int)((q[5] - ab * (te - 1)) / (ab / 3)); if (fo > 3) fo = 3; if (fo > supF[i * 3 + k]) supF[i * 3 + k] = (unsigned char)fo; }   /* the roof ends inside this step: frames of it that still have the roof under the axis */
            if (SUPB(q) && q[4] - ab * te <= 2 && q[5] - ab * (te - 1) >= -2 && q[3] > sr) sr = q[3];   /* with a margin at both ends */
        }
        sup[i * 3 + k] = sv; supR[i * 3 + k] = sr; pf[i * 3 + k] = pv; hasB[i * 3 + k] = hb;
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
    for (i = 0; i < STEPS * 3; i++) { rh[i] = 0; rw[i] = -1000; }
    for (k = 0; k < nr; k++) { const float *q = rp + k * 4; int l = (int)q[0]; if (l < 0 || l > 2) continue;
        for (i = 0; i < STEPS; i++) { float te = (float)(i + 1), r1 = q[2] - vd * te, hh; if (r1 - 90 > 2 || r1 < -7.5f) continue;   /* -7.5: the 2.2 hole between a ramp's top and its train is bridged by the game's second ground ray */
            /* measured on the real ramps: the slope is ~62 long and reaches roof height 24 before the end of its parts */
            hh = 29.2f - 29.0f * (r1 - 24.0f) / 62.0f; if (hh > 29.2f) hh = 29.2f; if (hh > rw[i * 3 + l]) rw[i * 3 + l] = hh; if (hh < 0.2f) hh = 0.2f; if (hh > rh[i * 3 + l]) rh[i * 3 + l] = hh; } }
    for (i = 0; i < STEPS; i++) { unsigned char f = 0; for (k = 0; k < 3; k++) { if (cLo[i * 3 + k]) f |= 1; if (rw[i * 3 + k] != -1000) f |= 2; }
        for (k = 0; k < npw; k++) if (pwS[k] == i || pwS[k] + 1 == i || pwS[k] == i + 1) f |= 4;
        stF[i] = f; }
    cur[0].lane = (signed char)st[0]; cur[0].lc = (signed char)st[1]; cur[0].ldir = (signed char)st[2];
    /* a lane change under way, from the game's LaneStateInfo ([26] elapsed, [27] duration, [28] source in lane units, [29] target + 1): x is
       20 * lerp(source, target, elapsed / duration). The offset left is matched to the nearest step of the table, as the bot did from x */
    if (st[27] > 0.01f && st[29] > 0.5f && st[29] < 3.5f) { float p = st[26] / st[27], tx = (st[29] - 1) * 20.0f, x, off; int c, bi = 1;
        p = p < 0 ? 0 : p > 1 ? 1 : p; x = (st[28] + (st[29] - 1 - st[28]) * p) * 20.0f; off = tx > x ? tx - x : x - tx;
        if (off > 1) { for (c = 1; c < nL - 1; c++) { float e1 = lof[c] - off, e2 = lof[bi] - off; if ((e1 < 0 ? -e1 : e1) < (e2 < 0 ? -e2 : e2)) bi = c; }
            cur[0].lane = (signed char)(st[29] + 0.5f); cur[0].lc = (signed char)(off > (lof[0] + lof[1]) / 2 ? nL : nL - bi); cur[0].ldir = (signed char)(tx > x ? 1 : -1); } }
    cur[0].y = st[3]; cur[0].vy = st[4]; cur[0].air = (signed char)st[5]; cur[0].dive = (signed char)st[6]; cur[0].roll = (signed char)st[7];
    if (cK < 0 || cK > 60) cK = 0;
    cur[0].score = 0; cur[0].sh = 0; { float tv0 = st[1] > 0 ? (st[22] >= minT ? 60 : st[22] / (v * dt)) : 0; cur[0].tv = (unsigned char)(tv0 > 60 ? 60 : tv0 < 0 ? 0 : tv0); }   /* travel already past the minimum: turning back is open now (rounded down to whole steps it read 0 after the first three frames, the turn-back the plan relied on was refused and the runner ran into a train's side: died) */ cur[0].gl = (unsigned char)!(st[5] > 0.5f); cur[0].p0 = (unsigned char)(st[5] > 0.5f && st[4] <= 0 && !(st[6] > 0.5f) ? st[14] : 0); cur[0].p1 = (unsigned char)(st[5] > 0.5f && !(st[6] > 0.5f) ? st[15] : 0);
    cur[0].cv = (unsigned char)(cK > 0 && st[5] > 0.5f); if (cur[0].cv) cur[0].p1 = 0;   /* on the curve: it replaces the fitted sneakers table */
    n = 1;
    /* plan only as far as the world is actually known: up to the end of the farthest sensed obstacle. Beyond it the
       model would see empty track that is not really empty, and the steps there only reward wishful routes. */
    { float zmax = 0; for (b = 0; b < nb; b++) { const float *q = bx + b * 8; if (q[7] == 0 && q[5] > zmax) zmax = q[5]; }
      for (k = 0; k < nr; k++) if (rp[k * 4 + 2] > zmax) zmax = rp[k * 4 + 2];
      N = (int)(zmax / vd) + 2; if (N < 20) N = 20; if (N > STEPS) N = STEPS; if (N > H) N = H; hdr[2] = N; }
    for (i = 0; i < N; i++) {
        float te = (float)(i + 1);
        /* out of time: keep what the steps so far found (alive = the steps searched), the bot sees out[31] and does not take it for a dead end */
        if (dline && i > 0 && tick_now() > dline) { cutAt = i; break; }
        m = 0; G++; dC = 0; dN = 0; for (k = 0; k < n && k < MAXS; k++) dcs[k] = 0;
        { int nbr = 0;
          for (kk = 0; kk < lcnt[i]; kk++) {
            const float *q = bx + list[i * LCAP + kk] * 8; float ab = (v + q[6]) * dt, mg = q[3] < 20 ? 6.0f : 3.0f; BR *r = brec + nbr; int early;
            if (q[5] - ab * (te - 1) < -mg) {   /* not level with us during this step: with the frame margin, one that left less than a frame ago still marks it (roofs and platforms: their end behind us is where we walk off) */
                if (!fm || q[5] - ab * (te - 1) < -mg - ab / 3 || SUPB(q) || PLAT(q) || HROOF(q)) continue;
                early = 1; }
            else early = q[4] - ab * te > mg;
            if (early && q[4] - ab * te > mg + ab * slk) continue;
            r->x0 = q[0]; r->x1 = q[1]; r->y0 = q[2]; r->y1 = q[3]; r->ab = ab; r->mg = mg; r->early = (unsigned char)early;
            r->fP = q[4] - ab * (te - 1); r->eP = q[5] - ab * (te - 1); r->fE = q[4] - ab * te; r->eE = q[5] - ab * te;
            r->f0 = (q[4] - ab * (te - 1) - 2) / ab;
            r->plat = (unsigned char)PLAT(q); r->low = (unsigned char)(q[3] < 20 && !PLAT(q)); r->side = (unsigned char)((q[3] >= 20 && q[3] <= 31) || PLAT(q));
            r->land = (unsigned char)((q[3] >= 20 && q[3] <= 30 && q[5] - q[4] > 20) || (hiOK && HROOF(q))); r->roof = (unsigned char)(q[3] >= 20);
            nbr++; }
          nB = nbr; }
        for (s = 0; s < n; s++) for (a = 0; a < 5; a++) {
            S t; float cost = 0, xa, xb, xmin, xmax, lx, yPrev, yRaw, Sf, lo, hi, rr = 0; int sl, dead = 0, wasAir, edgeJ = 0, jl = 0, dl = 0, sHit = 0, lcB = 0, dk = 0; const float h3 = dt / 3;
            unsigned int h; int key, yb, vb;
            if (i == 0 && a && !canAct) continue;
            cp(&t, &cur[s]);
            if (a == 1 || a == 2) {
                int d = a == 1 ? -1 : 1, nl = t.lane + d;
                if (nl < 0 || nl > 2) continue;
                if (!(ahead[i] > 0 || nr > 0 || coinA[i])) continue;
                if (t.lc == 1 && d != -t.ldir) continue;
                if (t.lc > 1) {
                    /* turning back in the middle of a lane change (ChangeLane's reversal branch): only against the current direction and after the minimum travel; the target becomes the lane on that side, the sideways speed stays, the roll is kept. On the last step (lc 1, already standing in the lane) the change is over by the time the press lands: that is a fresh change with its slow first step, not a turn-back (counted as a turn-back it was one step too fast in the plan; the press was put off by a step and the runner hit a gate wall: died) */
                    int bc;
                    if (t.ldir == 0 || d != -t.ldir || minT < 0 || t.tv * vd < minT || t.lc >= nL) continue;
                    bc = bkC[t.lc];
                    t.lane = (signed char)nl; t.ldir = (signed char)d; t.lc = (signed char)bc;
                } else {
                t.tv = 0; t.lane = (signed char)nl; t.lc = (signed char)nL; t.ldir = (signed char)d; if (t.roll > 0 && !t.dive) t.roll = (signed char)(t.air ? -t.roll : -2);   /* a lane change ends the roll (ChangeLane: Rolling -> Running). On the ground the roll clip is cut 2-5 frames later and a new roll is clean after that; in the air nothing cuts it, so a roll started before the old clip runs out dies with it */ }
            } else if (a == 3) {
                float v0 = (snk > 0 && i >= snk) ? v0n : v0s;
                if (noJ) continue;
                if (t.air && !(t.p0 > 0 && !t.dive)) continue;
                /* a jump taken after running off an edge (the game's forgiving window) is a last resort: its end is not
                   known to the frame (planned for the last step of the window, the game no longer took it, died) */
                if (t.air) sHit = 1;
                if (avoid && coinA[i]) { /* no-pickups mode: a jump over coins is a reason to jump */ } else if (t.y > 20 ? !(endA[i * 3 + t.lane] || (lowA[i * 3 + t.lane] & 8)) : !((lowA[i * 3 + t.lane] & (1 | 64)) || (CURVEJ(v0) && (lowA[i * 3 + t.lane] & 32)))) continue;
                if (t.y > 20 && (sup[i * 3 + t.lane] < 20 || (i + 1 < STEPS && sup[(i + 1) * 3 + t.lane] < 20))) edgeJ = 1;
                if (t.y > 20 && t.lc > 0 && t.lc < nL && sup[i * 3 + t.lane] < 20) continue;   /* sliding sideways off a roof: the game no longer takes the jump (seen) */
                t.air = 1; t.vy = v0; if (t.roll > 0) { int lk = CURVEJ(v0) ? 5 : 4; t.roll = (signed char)-((t.roll > 8 && t.roll + 1 > lk) ? t.roll + 1 : lk); } t.dive = 0;   /* a jump out of a roll: the clip's end event comes 9-12 frames after the jump (sneakers 12-15); a roll younger than 9 frames may keep its own clock */ t.p0 = 0; jl = 1; if (CURVEJ(v0)) { t.p1 = 1; t.vy = 0; }
            } else if (a == 4) {
                if (t.air) {
                    /* roll in mid-air = fast descent. Worth trying when it gets us down before an obstacle, under a bar,
                       or onto a roof that is below us now or shortly (searching it everywhere only bloats the search) */
                    int j3 = i + 3 < STEPS ? i + 3 : STEPS - 1;
                    if (t.dive || t.y < 1.5f || t.roll != 0) continue;
                    if (t.y > 70) continue;   /* up where only a pogo stick gets us a dive is not the dive we know: it came down at -317 instead of -87 (planned a landing with it, died) */   /* rolled off a roof end: the game takes no dive until the roll is over (4 presses ignored, died) */   /* works at any fall speed, it only has to come before touchdown */
                    if (!((lowA[i * 3 + t.lane] & 6) || (!avoid && t.y > 12 && (lowA[i * 3 + t.lane] & 128)) || (t.y > 31 && (sup[i * 3 + t.lane] >= 20 || sup[j3 * 3 + t.lane] >= 20)))) continue;
                    t.dive = 1; t.p1 = 0; t.roll = (signed char)rollN; dl = 1; t.vy -= g * h3; t.y += t.vy * h3; t.y -= (2.0f / 3) * dt * diveV + g * dt * dt / 3; t.vy = -diveV - (2.0f / 3) * g * dt; }   /* one frame of the old fall, then Velocity.y = DiveSpeed (whatever the fall speed was) and two dive frames */   /* the game sets the dive speed even on a faster fall (Dive: Velocity.y = DiveSpeed, no comparison) */   /* the dive bites a little into the step: first drop measured 3.7, then 5.1, 5.7 */   /* the roll timer starts at the dive, not at touchdown (measured) */
                else { if (t.roll != 0 || !(lowA[i * 3 + t.lane] & (t.y > 20 ? 10 : 2))) continue; t.roll = (signed char)rollN; }   /* on a roof: also under a gate lintel / tunnel edge */
            }
            if (a) cost = a <= 2 ? 0.30f + 0.0002f * i : 0.40f + 0.0004f * i;   /* a jump or roll costs more than a lane change (was 0.08): in the air there is no steering, so when a sidestep does the same job it is the safer move. Survival is not affected, and one coin (1.5) still pays for either */
            /* hopping back and forth between routes that are worth the same: a second lane change within a second of the last
               one must buy something real (survival is not affected, costs only rank the survivors) */
            if (a && a <= 2) { if (lastDir && a != lastDir) { if (i + sinceLane < 40) cost += 0.4f; }   /* straight back where we came from within 2 s. With the 0.30 base this stays under one coin (0.8): it only breaks ties between equal routes, it must not outweigh coins (rows of coins in a tunnel were skipped when it was 2.0) */
                               else if (i + sinceLane < 20) cost += 0.2f; }
            if (a == 4 && t.air) cost += 0.15f;
            if (edgeJ) cost += 1.5f;
            xa = (t.lane - 1) * 20.0f - t.ldir * LOFF(t.lc);
            lcB = t.lc; if (lcB > 0 && t.tv < 60) t.tv++;
            if (t.lc > 0) t.lc--;
            xb = (t.lane - 1) * 20.0f - t.ldir * LOFF(t.lc);
            xmin = (xa < xb ? xa : xb) - 3; xmax = (xa > xb ? xa : xb) + 3;
            sl = (LOFF(t.lc) > 10.0f) ? t.lane - t.ldir : t.lane;   /* which train is under our feet: trains are 8.5 wide each side, lanes 20 apart */
            lx = (sl - 1) * 20.0f;
            yPrev = t.y; wasAir = t.air;
            if (!t.air || t.dive) t.cv = 0;   /* a dive or a touchdown ends the curve */
            if (t.air && t.cv) { int ci2 = i < cK ? i : cK - 1; t.y = cin[1 + ci2]; t.vy = cin[65 + ci2]; if (i + 1 >= cK) t.cv = 0; }   /* the curve, then gravity from its last speed (the game: after progress 1 it applies gravity) */
            else if (t.air && t.p1) { t.y += CJD(t.p1); t.vy = 0; if (++t.p1 > 13) t.p1 = 0; }
            else if (t.air) { if (jl) { t.y += (2.0f / 3) * dt * t.vy - g * dt * dt / 3; t.vy -= (2.0f / 3) * g * dt; } else if (!dl) { t.y += t.vy * dt - (2.0f / 3) * g * dt * dt; t.vy -= g * dt; } if (t.p0) t.p0--; }   /* the game's own integration, three frames to a step: each frame the speed first, then the position (read from UpdateMovement / ApplyGravity); a jump takes effect one frame into the step */   /* jl: the jump starts a third of a step late (measured y 3.0, vy 83 one tick after take-off) */
            yRaw = t.y;
            /* coming down past the roof we are leaving sideways: the game decides frame by frame, from the exact x. Reaching roof
               height while the axis is still within 9.5 of the old lane's centre is a landing on that roof (the dive ends in a
               roll and the runner then slides off its side, falling from rest: dived left off a train at 250, touched its edge
               at x 8, rolled off and fell slowly into a barrier, died). 9.5..10.5 is a side impact: stumble, back to the old lane */
            if (wasAir && t.vy <= 0 && lcB > 0 && t.ldir != 0) { int ol = t.lane - t.ldir, f; float top = (ol >= 0 && ol <= 2) ? supR[i * 3 + ol] : 0, yp = yPrev;
                if (top >= 20) for (f = 1; f <= 3; f++) { float xf = xa + (xb - xa) * f / 3.0f, yf = yPrev + (yRaw - yPrev) * f / 3.0f, xo = xf - (ol - 1) * 20.0f; if (xo < 0) xo = -xo;
                    if (yp >= top - 0.3f && yf <= top + 0.2f && xo < 10.5f) {
                        t.y = top; t.air = 0; t.vy = 0; t.p0 = 0; t.gl = 1; if (t.dive) { t.dive = 0; if (t.roll <= 0) t.roll = (signed char)rollN; } sHit = 1;
                        if (xo > 9.5f) { float bd = 100; int c, bc = 1; for (c = 1; c < nL; c++) { float d = LOFF(c) - xo; if (d < 0) d = -d; if (d < bd) { bd = d; bc = c; } }
                            t.lane = (signed char)ol; t.ldir = (signed char)-t.ldir; t.lc = (signed char)bc; sl = ol; }
                        break; }
                    yp = yf; } }
            Sf = 0.2f;
            if (t.lc > 0 && LOFF(t.lc) <= 10.0f && LOFF(t.lc + 1) > 10.0f && t.ldir != 0) {   /* over the gap between two lanes: walking is carried across only roof to roof, and nothing can be landed on here */
                float a1 = sup[i * 3 + t.lane - t.ldir], a2 = sup[i * 3 + t.lane];
                if (!t.air && a1 >= 20 && a1 <= yPrev + 3.5f && a2 >= 20 && a2 <= yPrev + 3.5f) Sf = a2;
            } else if (sup[i * 3 + sl] >= 20 && sup[i * 3 + sl] <= yPrev + 3.5f) Sf = sup[i * 3 + sl];
            else if (pf[i * 3 + sl] > 0 && pf[i * 3 + sl] <= yPrev + 1.0f) Sf = pf[i * 3 + sl];
            if (pf[i * 3 + sl] > Sf && pf[i * 3 + sl] >= 20 && pf[i * 3 + sl] <= yPrev + 1.0f) Sf = pf[i * 3 + sl];   /* up on a tunnel roof the train roof below must not win */   /* a station platform: run on it once on top (landed from a jump); from the track its front is a wall */
            (void)lx;
            if (t.lc == 0 || (t.air && yPrev > 23.5f)) { float hh = rh[i * 3 + sl]; if (hh <= yPrev + 8 && hh > Sf) { float hp = i > 0 ? rh[(i - 1) * 3 + sl] : hh - 29.0f * vd / 62.0f; if (hp < 0.2f) hp = 0.2f; Sf = hh; rr = hh > hp ? hh - hp : 0; } }   /* rr: how far the slope rose under us during this step */
            if (!t.air) {
                if (Sf >= t.y - 1.0f && Sf <= t.y + 8) { t.y = Sf; t.gl = 1; }
                else if (Sf < t.y - 1.0f) {
                    /* frames of this step that fall: the frame after the last floor contact has no gravity (the game skips it), the fall starts from rest in the one after. Forward off a roof end the frame is known from where the roof ends */
                    int fo = (yPrev >= 20 && t.lc == 0 && !(a == 1 || a == 2)) ? supF[i * 3 + sl] : -1, nf = fo < 0 ? 1 : fo > 0 ? (fo >= 2 ? 0 : 1) : t.gl ? 2 : 3;
                    if (nf > 0) { t.air = 1; t.vy = -g * h3 * nf; t.y -= g * h3 * h3 * nf * (nf + 1) / 2; t.p0 = (unsigned char)fjP[nf]; }
                    t.gl = 0; }   /* walking off an edge: the first frame past it has no gravity yet, then the fall starts from rest (it was -23 and 0.9 at once: the plan ran 5-7 frames ahead of the game) */   /* walking off an edge: drops 0.9, 1.3, 1.8 per step (measured); a jump is still accepted for a moment */
            } else if (t.y <= Sf && yPrev >= Sf - 2.5f - rr) { int dvE = t.dive && Sf >= 20 && sup[(i + 1 < STEPS ? i + 1 : STEPS - 1) * 3 + sl] < 20; t.y = Sf; t.air = 0; t.vy = 0; t.p0 = 0; t.gl = 1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0;
                /* a dive that comes down on a roof which ends within the next step: the game lands it as a roll and rolls it straight off the end, in the air, where no jump is taken (planned a jump from the roof the step after, fell in front of a jump barrier: died) */
                if (dvE) { t.air = 1; t.gl = 0; t.roll = (signed char)rollN; sHit = 1; }   /* a dive longer than the roll clip gets a new full roll at touchdown */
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
            if (wasAir && t.air && t.vy <= 0 && sup[i * 3 + sl] < 20 && supR[i * 3 + sl] >= 20 && yPrev >= supR[i * 3 + sl] - 0.3f && t.y < supR[i * 3 + sl]) { int dvC = t.dive; t.y = supR[i * 3 + sl]; t.air = 0; t.vy = 0; t.p0 = 0; t.gl = 1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0; sHit = 1;
                if (dvC) { t.air = 1; t.gl = 0; t.roll = (signed char)rollN; }   /* caught out of a dive the runner is Rolling, and it rolls off the end in the air: the game's grace jump after an edge is only for Falling, so no jump is taken (planned a jump the step after, fell in front of a jump barrier: died) */ }
            /* a roof edge holds further out than its 8.5 half-width (landed on the old lane's roof at 11 from its centre, the fall stopped and the next blocker was met from above): coming down through the old roof's height in that band is not something to plan on */
            /* touching down in the band 1..2 outside a roof's side edge (9.5..10.5 from either lane centre) is a side impact in the game: a stumble, and the lane change is cancelled, the runner goes back to the lane it came from */
            if (wasAir && !t.air && t.y >= 20 && t.lc > 0 && t.ldir != 0) { float La = LOFF(t.lc + 1), Lb = LOFF(t.lc);
                if (Lb < 10.5f && La > 9.5f) { int bc = bkC[t.lc < 0 ? 0 : t.lc > 15 ? 15 : t.lc]; sHit = 1;
                    t.lane = (signed char)(t.lane - t.ldir); t.ldir = (signed char)-t.ldir; t.lc = (signed char)bc; } }
            lo = (wasAir || t.air) ? (yPrev < t.y ? yPrev : t.y) : t.y;   /* running up a ramp: only where we are now counts */
            hi = (yPrev > t.y ? yPrev : t.y) + ((t.roll > 0 && !t.dive) ? hdRoll : hdRun)   /* low only while rolling on a surface: a dive under a gate lintel was a crash (seen) */;
            for (kk = 0; kk < nB && !dead; kk++) {
                const BR *r = brec + kk; float tol;
                if (r->x1 <= xmin || r->x0 >= xmax) continue;
                if (r->f0 >= 1 && xa != xb && (r->x1 <= xb - 3 || r->x0 >= xb + 3)) continue;   /* moving sideways, and its front only arrives after this step ends (within the margin): only where the step ends counts. Fronts that arrive inside the step keep the whole sweep (a later press against a gate wall died) */   /* earlier: only where we are from the moment its front arrives counts (a barrier met just after a lane change was counted against the whole sideways sweep; the board was called for nothing) */
                /* One step of slack: an obstacle that would be hit if we were one step further on (frame times jitter by about
                   a frame, a planner step is three) is not a crash but a marked step. Marked steps cost score and, at the
                   end, the plan with the fewest of them wins, whatever its score: a route keeps its safety step wherever
                   one exists and goes without only where there is no other way (it used to be a hard rule plus a second,
                   exact planner call when everything died). */
                /* roofs can be landed on from above (or walked onto from a ramp); arriving at the front of one while
                   below its top is a crash, not a landing; low obstacles need clearance */
                tol = r->low ? -2.0f : ((!wasAir && !t.air) || (r->fP < -3 && xa > r->x0 - 1 && xa < r->x1 + 1)) ? 2.5f : (xa > r->x0 - 1 && xa < r->x1 + 1) ? 0.3f : -0.5f;   /* coming in from the side in the air: must be clearly above the edge (stumbles seen at +0.1) */   /* ...nor is drifting into its side */
                if (r->side && yPrev >= r->y1 - 6 && (!wasAir ? (xb < r->x0 || xb > r->x1) : (xb < r->x0 - 2.5f || xb > r->x1 + 2.5f))) continue;   /* stepping sideways off this roof: its side is not in the way */
                if (r->early) { if (lo < r->y1 - tol && hi > r->y0) sHit = 1; continue; }
                /* coming down over the front of a roof: what counts is the height at the moment the front arrives, whatever
                   the height at the end of the step (it used to be checked only when the step ended below the top: 0.02 of
                   height switched between no margin and a 1.5 margin) */
                if (wasAir && r->land && yPrev >= r->y1 - 0.3f && xa > r->x0 - 1 && xa < r->x1 + 1) {
                    float f0 = r->f0;
                    if (f0 > 0 && f0 <= 1 && yPrev + (yRaw - yPrev) * f0 < r->y1 + 0.2f) { dead = 1; dk = DK_LAND; break; }
                }
                if (lo < r->y1 - tol && hi > r->y0) {   /* in the air under a lintel / tunnel edge: keep a margin, routes that scrape it fail in the game */
                    /* a roof whose end is already under/behind us: nothing to land on and nothing to hit, we drop past its back */
                    if (wasAir && r->roof && yPrev >= r->y1 - 0.3f && r->eE < 4) continue;
                    if (r->plat && r->eE < 4 && xa > r->x0 - 1 && xa < r->x1 + 1 && yPrev >= r->y0) continue;   /* walked off the end of a platform */
                    /* came down onto the front edge of a roof from above: the game lands these */
                    if (wasAir && r->land && yPrev >= r->y1 - 0.3f && yPrev + (t.y - yPrev) * FRAC(r->f0) >= r->y1 + 0.2f   /* +1.5: arrived 0.3 under the edge where the plan had us above it (stumble) */ && t.vy <= 0 && xa > r->x0 - 1 && xa < r->x1 + 1) { t.y = r->y1; t.air = 0; t.vy = 0; t.p0 = 0; lo = r->y1; if (t.dive && t.roll == 0) t.roll = (signed char)rollN; t.dive = 0; }
                    else { dead = 1;   /* hi minus the margin over the capsule: the body's own top. A ceiling only when the box's front was already
                        behind us as the step began (report C2-ceil): a front that arrives within the margin is a frontal hit (R8 keeps the 14 for it) */
                        dk = r->fP < 0 && hi - ((t.roll > 0 && !t.dive) ? 0.3f : 4.8f) <= r->y0 ? DK_HEAD : r->low ? DK_LOW : !(xa > r->x0 - 1 && xa < r->x1 + 1) ? DK_SIDE : DK_FRONT; }
                }
                else if (fm && (wasAir || t.air)) { float yf = (yRaw > yPrev ? yRaw - yPrev : yPrev - yRaw) / 3;   /* one frame of this step's vertical motion */
                    if (r->low ? (lo - yf < r->y1 - tol && hi > r->y0) : (r->y0 > lo && hi + yf > r->y0)) sHit = 1; }
            }
            if (nr && ((stF[i] & 2) || t.y < -1004.0f)) for (kk = 0; kk < 3 && !dead; kk++) {
                float lxr = (kk - 1) * 20.0f;
                if (!(xmin < lxr + 8.5f && xmax > lxr - 8.5f)) continue;
                if (t.y < rw[i * 3 + kk] - 4) { dead = 1; dk = DK_RAMP; }
            }
            if (dead) { dC |= dk; dN++; if (s < MAXS) dcs[s] |= (unsigned char)dk; continue; }
            if (avoid == 1 && (stF[i] & 5)) { float ya = (yPrev < t.y ? yPrev : t.y) - 3.0f, yb2 = (yPrev > t.y ? yPrev : t.y) + 12.0f;
                for (kk = 0; kk < 3; kk++) { int ci = i * 3 + kk; if (cLo[ci] && cX[ci] > xmin + 3 - pk && cX[ci] < xmax - 3 + pk && cY[ci] > ya && cY[ci] < yb2) dead = 1; }
                for (kk = 0; kk < npw; kk++) if ((pwS[kk] == i || pwS[kk] + 1 == i || pwS[kk] == i + 1) && (pwL[kk] == sl || pwL[kk] == t.lane) && t.y + 7.0f - pwY[kk] < 12.0f && pwY[kk] - t.y - 7.0f < 12.0f) dead = 1;
                if (dead) { dC |= DK_PICK; dN++; if (s < MAXS) dcs[s] |= DK_PICK; continue; } }
            if (sHit) { t.score -= 6.0f; if (t.sh < 250) t.sh++; }
            t.score += 1.0f - cost + ((t.y > 25 && (!t.air || (t.y > 29 && (sup[i * 3 + sl] >= 20 || sup[(i + 8 < STEPS ? i + 8 : STEPS - 1) * 3 + sl] >= 20)))) ? 0.6f : 0.0f);
            if (stF[i] & 4) for (kk = 0; kk < npw; kk++) if ((pwS[kk] == i || pwS[kk] + 1 == i) && pwL[kk] == sl && t.y + 7.0f - pwY[kk] < 12.0f && pwY[kk] - t.y - 7.0f < 12.0f) t.score += avoid ? -60.0f : pwW[kk];
            if (stF[i] & 1) { float ya = (yPrev < t.y ? yPrev : t.y) - 3.0f, yb2 = (yPrev > t.y ? yPrev : t.y) + 12.0f;   /* body 9 tall plus the coin's own size */
              for (kk = 0; kk < 3; kk++) { int ci = i * 3 + kk; if (cLo[ci] && cX[ci] > xmin - 4 && cX[ci] < xmax + 4 && cY[ci] > ya && cY[ci] < yb2) t.score += (avoid ? -20.0f : 1.5f) * cLo[ci]   /* a line of coins (0.7 a step) outweighs the roof bonus (0.6 a step): the goal is coins */; } }
            /* after a roll the character stands for a moment before the next one can start: a second roll chained onto
               the first left it upright for a frame under a bar (died twice). Negative = steps of that pause left. */
            if (t.roll > 0) { t.roll--; if (t.roll == 0 && !t.air) t.roll = -1; } else if (t.roll < 0) t.roll++;   /* low for the moves of press+1..+35 (11 whole steps), one standing step, then Down is free again (RollFinished clears the flag) */
            yb = (int)(t.y / 1.5f); if (yb < 0) yb = 0; if (yb > 63) yb = 63;
            vb = t.air ? (int)((t.vy + 320) / 10) : 0; if (vb < 0) vb = 0; if (vb > 63) vb = 63;
            key = t.lane | (t.lc << 2) | ((t.lc > 0 && t.ldir > 0) ? 32 : 0) | (t.air << 6) | (t.dive << 7) | ((t.roll + 16) << 26) | (yb << 12) | (vb << 18) | ((t.p0 > 0) << 24) | (t.p1 << 25) | (t.gl << 8);
            h = ((unsigned int)key * 2654435761u) >> 19;
            for (;;) {
                if (hgen[h] != G) {
                    if (m < GEN) { hgen[h] = G; hkey[h] = key; hidx[h] = (short)m; cpf(&nxt[m], &t); tpar[m] = (short)s; tact[m] = (unsigned char)a; m++; }
                    break;
                }
                if (hkey[h] == key) { int j = hidx[h]; if (t.score > nxt[j].score) { cpf(&nxt[j], &t); tpar[j] = (short)s; tact[j] = (unsigned char)a; } break; }
                h = (h + 1) & (HS - 1);
            }
        }
        if (m == 0) break;
        if (m > W) {   /* keep the MAXS best by score: quickselect over indices, then compact */
            /* the roof bonus must not crowd out the routes that stay low: if the roofs end in a dead end those are the
               only ones left. The RSV best states of every lane x level (ground / roof height) cell always stay in the beam. */
            int lo2, hi2 = m - 1, kth = W - 1, q2, nres = 0, c2, r2; unsigned char rsv[GEN]; short top[6 * RSV]; int tc[6]; SP *sp = (SP *)tpar2;
            for (c2 = 0; c2 < 6; c2++) tc[c2] = 0;
            for (q2 = 0; q2 < m; q2++) {
                int c = nxt[q2].lane * 2 + (nxt[q2].y >= 15 ? 1 : 0), p; short *tp; rsv[q2] = 0;
                if (c < 0 || c > 5) continue;
                tp = top + c * RSV; p = tc[c];
                if (p == RSV) { if (nxt[tp[RSV - 1]].score >= nxt[q2].score) continue; p = RSV - 1; } else tc[c]++;
                while (p > 0 && nxt[tp[p - 1]].score < nxt[q2].score) { tp[p] = tp[p - 1]; p--; }
                tp[p] = (short)q2;
            }
            for (c2 = 0; c2 < 6; c2++) for (r2 = 0; r2 < tc[c2]; r2++) { rsv[top[c2 * RSV + r2]] = 1; sel[nres++] = top[c2 * RSV + r2]; }
            lo2 = nres; r2 = nres;
            for (q2 = 0; q2 < m; q2++) if (!rsv[q2]) sel[r2++] = (short)q2;
            for (q2 = 0; q2 < m; q2++) { sp[q2].sc = nxt[sel[q2]].score; sp[q2].ix = sel[q2]; }   /* the same quickselect on (score, index) pairs: no indirection */
            while (lo2 < hi2) {
                float pv = sp[(lo2 + hi2) >> 1].sc; int a2 = lo2, b2 = hi2;
                while (a2 <= b2) { while (sp[a2].sc > pv) a2++; while (sp[b2].sc < pv) b2--; if (a2 <= b2) { SP tt = sp[a2]; sp[a2] = sp[b2]; sp[b2] = tt; a2++; b2--; } }
                if (kth <= b2) hi2 = b2; else if (kth >= a2) lo2 = a2; else break;
            }
            for (q2 = 0; q2 < W; q2++) { int o = sp[q2].ix; cp(&cur[q2], &nxt[o]); par[i * MAXS + q2] = tpar[o]; actA[i * MAXS + q2] = tact[o]; }
            tmp = cur; cur = nxt; nxt = tmp;   /* cur now holds the compacted set (swapped back below) */
            m = W;
        } else { for (k = 0; k < m; k++) { par[i * MAXS + k] = tpar[k]; actA[i * MAXS + k] = tact[k]; } }
        tmp = cur; cur = nxt; nxt = tmp; n = m; alive = i + 1; if (n > maxn) maxn = n;
        if (i == 0) { for (k = 0; k < n && k < MAXS; k++) cp(&s0[k], &cur[k]); s0n = k; }
    }
    hdr[0] = G;
    out[0] = 0; out[1] = alive >= N ? STEPS : alive;   /* STEPS = survives to the end of the known world */ out[2] = maxn; out[3] = 0; out[4] = 0;
    out[30] = lcapDrop; out[31] = cutAt; out[34] = 0;
    out[44] = out[45] = out[46] = 0; if (alive < N && !cutAt) { out[44] = dC; out[45] = dN; out[46] = dcs[0]; }
    if (alive > 0) {
        int best = 0, idx, cnt = 0, total = 0;
        for (s = 1; s < n; s++) if (cur[s].sh < cur[best].sh || (cur[s].sh == cur[best].sh && cur[s].score > cur[best].score)) best = s;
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
        if (s0i >= 0 && s0i < s0n) {   /* lane is the target lane (0..2), lc the steps of the change left: x sits LOFF(lc) short of the target */
            const S *p = &s0[s0i]; float *of = (float *)(out + 36);
            of[0] = p->y; of[1] = p->air ? p->vy : 0; of[2] = (p->lane - 1) * 20.0f - (p->lc > 0 ? p->ldir * LOFF(p->lc) : 0); of[3] = p->air; of[4] = p->dive; of[5] = p->roll; of[6] = p->lane; of[7] = p->lc; out[34] = 1;
        }
    }
    return out[0];
}

/* Two passes. The quick one (beam of 80, 5 s ahead) answers almost every call: measured on 2048 recorded states it picks the
   same first action as the full search in 99.6 % of them. When it finds no way to live through its horizon the full search
   (whole beam, the whole known world) runs, so a way out that only the wide beam finds is not lost. The search took 9-20 ms in
   the game, which made the game drop a frame per plan and run a third further per step than the model assumes (died). */
#ifndef QW
#define QW 80
#endif
#ifndef QH
#define QH 100
#endif
/* st[54]: the time budget of both passes together, ms (0 = none: offline replays stay deterministic). The game's frame waits for the
   plan; past ~20 ms the next frame is long and the runner goes further per step than the plan assumed (report 4.8). A full pass the
   budget stops short of where the quick pass got keeps the quick pass's answer. */
int plan(const float *bx, int nb, const float *rp, int nr, const float *cn, int nc, const float *st, char *work) {
    int *out = (int *)work, *hdr = (int *)(work + 256), q[64], qh2, qh3, i, a, cut;
    unsigned long long t0 = tick_now(), hz = tick_hz(), dline = 0;
    if (hz && st[54] > 0.0001f) dline = t0 + (unsigned long long)(st[54] * 0.001f * (float)hz);
    a = plan1(bx, nb, rp, nr, cn, nc, st, work, QW, QH, dline);
    if (out[1] >= STEPS || out[31]) out[32] = 1;
    else {
        for (i = 0; i < 64; i++) q[i] = out[i];
        qh2 = hdr[2]; qh3 = hdr[3];
        a = plan1(bx, nb, rp, nr, cn, nc, st, work, MAXS, STEPS, dline);
        cut = out[31]; out[32] = 2;
        if (cut && out[1] < q[1]) { for (i = 0; i < 64; i++) out[i] = q[i]; hdr[2] = qh2; hdr[3] = qh3; a = out[0]; out[31] = cut; out[32] = 3; }
    }
    out[33] = hz ? (int)((tick_now() - t0) * 1000000ull / hz) : -1;
    return a;
}
