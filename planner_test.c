
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include "tests/st_format.h"
#include "tests/boardcall_snaps.h"
int plan(const float *bx, int nb, const float *rp, int nr, const float *cn, int nc, const float *st, char *work);
static char *work; static const char *AN = ".LRUD";
/* the scenarios below give the first 20 (run) or 24 (runc) fields of st (the layout of tests/st_format.h); the planner reads all ST_MAX: the rest is "not known" */
static float stFull[ST_MAX];
static float *padN(const float *s, int n) { int i; for (i = 0; i < ST_MAX; i++) stFull[i] = i < n ? s[i] : ST_DEF[i]; return stFull; }
static void run(const char *name, float *bx, int nb, float *rp, int nr, float *st) {
    int *out = (int *)work; clock_t c = clock(); int i;
    st = padN(st, 20);
    plan(bx, nb, rp, nr, 0, 0, st, work);
    printf("%-34s act=%c alive=%d states=%d score=%.1f  %.2fms  plan:", name, AN[out[0]], out[1], out[2], out[4] / 10.0, 1000.0 * (clock() - c) / CLOCKS_PER_SEC);
    for (i = 0; i < out[3]; i++) printf(" %c@%.2f", AN[out[6 + i * 2]], out[5 + i * 2] * 0.05);
    printf("\n");
}
static void runc(const char *name, float *bx, int nb, float *cn, int nc, float *st) {
    int *out = (int *)work; int i;
    st = padN(st, 24);
    plan(bx, nb, 0, 0, cn, nc, st, work);
    printf("%-34s act=%c alive=%d states=%d score=%.1f  plan:", name, AN[out[0]], out[1], out[2], out[4] / 10.0);
    for (i = 0; i < out[3]; i++) printf(" %c@%.2f", AN[out[6 + i * 2]], out[5 + i * 2] * 0.05);
    printf("\n");
}
/* The 14 board calls of the run of 2026-12-09 (logs/board-audit-20261209.md, table 1), replayed from the planner input
   the bot had at the call. A false call (no hit came, the board ran its full time) should see a way out: no board
   call (alive 60 or more). A real save (the kill came 10-29 frames later) must still read as death. Known-fail: wrong
   today; printed, but does not fail the run until fixed (then it prints FIXED: drop it from the list). A way that lives only through a
   planned stumble counts as wrong in both kinds (STUM-PLAN when not a known fail). */
enum { FALSE_CALL, REAL_HIT };
static const struct { int f, expect, knownFail; const char *why; } BC_EXPECT[] = {
    { 43572, FALSE_CALL, 0, "D: low barrier mid-jump, height not interpolated (13.50 vs 13.6); clean now: at the contact the feet are over the top (OC_CLEAR, C3). The outcome uses the height as the front meets the capsule (yF); lo = min(yPrev, y) only marks steps now, so the old interpolation patch (by the fitted mg) is not ported" },
    { 46059, FALSE_CALL, 0, "F: sideways pass checked over the whole step during a lane change; clean now: a low barrier's sweep counts from its front's arrival (C3)" },
    { 48114, FALSE_CALL, 0, "C/F: side hit judged by x over the whole step, turn-back lagged in the game; clean now: the side band is judged at the touchdown frame and the roof landed on is not met by its own side (C)" },
    { 57522, FALSE_CALL, 0, "E: a ceiling over the head is no hit (C2-ceil, planner.c); the snap carries the unraised ceiling" },
    { 73587, REAL_HIT, 0, "B: turn-back modelled too fast (the bot's error was earlier); the turn-back press nets dL/3 now (C3). p6 made it live (alive 200) by either of two rules together: the wide corner rule (any corner a stumble) and the sweep from a high box's front arrival; both are back to HEAD (narrow corner, low boxes only): alive 3, cause 129, as the game killed" },
    { 76284, FALSE_CALL, 1, "D: dive onto a train nose too strict (short by about 1.3); lives only as a LowerFrontal stumble (C4), the game had no contact. By the game's own rule (frontal if the contact normal.z < -0.8, 0x1f44fc4) the model's path is frontal too: its bottom sphere meets the top edge at normal (z -0.90, y 0.45), 1.1 under the top. The path or the train's z in the snap is off, not the rule" },
    { 105657, REAL_HIT, 0, "C: stands on the old lane's roof to the end of the step" },
    { 124782, FALSE_CALL, 1, "B/F/H: zig-zag past a standing train, a close pass; lives only as a stumble (C3), the game had no contact. B, F modelled; H needs LaneStateInfo, which this format-24 snap lacks" },
    { 133182, REAL_HIT, 1, "C: phantom landing of a dive on a roof end, fixed (a roof end holds only the frames it is under the axis: f133179.prev lost the route). This snap lives another way: the dive lands on the track, a sneakers jump clears the lane-0 barrier; the game never tried it (the board was called), open" },
    { 134952, REAL_HIT, 0, "A: cpf() does not copy cv" },
    { 151071, REAL_HIT, 0, "G: ramp not support during a lane change; now the ramp holds when it is come down onto from above (guard), and the runner moving off its edge is not under it: the death is the lane-2 train front (cause 1), as in the game" },
    { 185931, REAL_HIT, 1, "C: dive moves y before yPrev is taken, fixed at the decision frame (guard f185922). This snap has no dive: it lives through a LowerFrontal stumble on the middle train's front (hitKind, not group C), the game killed" },
    { 186336, FALSE_CALL, 1, "B/F/H: feint before a train, a close pass; lives only as a stumble (C3), the game had no contact. B, F modelled; H needs LaneStateInfo, which this format-24 snap lacks" },
    { 193365, FALSE_CALL, 1, "D: pogo take-off, roof with fE < mg taken as an obstacle; the rule is right now (the height at the front's arrival decides: guard), this old snap lacks the CustomJumping curve: by gravity the model is at 78.9 where the game logged 90.1, the tunnel roof's front meets it under the top" },
};
static int boardCalls(void) {
    int k, j, bad = 0, *out = (int *)work; float st[ST_MAX];
    for (k = 0; k < N_BC_SNAPS; k++) {
        const BCSnap *c = &BC_SNAPS[k]; int e = -1, ok, i;
        for (j = 0; j < (int)(sizeof BC_EXPECT / sizeof BC_EXPECT[0]); j++) if (BC_EXPECT[j].f == c->f) e = j;
        if (e < 0 || st_pad(st, c->st, c->nst)) { printf("board call f%d: no expectation or bad st\n", c->f); bad++; continue; }
        st[54] = 0;   /* no time budget: the scenarios check the search, not the machine */
        memset(work, 0, 2 << 20); if (c->ncin) memcpy(work + (1 << 20), c->cin, c->ncin * sizeof(float));   /* a clean buffer: stale states must not decide */
        plan(c->bx, c->nb, c->rp, c->nr, c->cn, c->nc, st, work);
        /* strict both ways: in none of these did the game stumble first (bot.jsonl: no stumble event before the kills, none during the
           false calls), so a way that lives only through a planned stumble is not the game's outcome. It prints STUM-PLAN and fails */
        ok = BC_EXPECT[e].expect == FALSE_CALL ? out[1] >= 60 && out[47] == 0 : out[1] < 10;
        printf("board call f%-6d %-10s alive=%-3d (logged %d) stum=%d cause=%-3d/%-3d %-10s %s  plan:", c->f, BC_EXPECT[e].expect == FALSE_CALL ? "false" : "real hit", out[1], c->logged, out[47], out[44], out[46],
               ok ? (BC_EXPECT[e].knownFail ? "FIXED" : "ok") : (BC_EXPECT[e].knownFail ? "KNOWN-FAIL" : out[47] > 0 ? "STUM-PLAN" : "FAIL"), BC_EXPECT[e].why);
        for (i = 0; i < out[3]; i++) printf(" %c@%.2f", AN[out[6 + i * 2]], out[5 + i * 2] * 0.05);
        printf("\n");
        if (!ok && !BC_EXPECT[e].knownFail) bad++;
    }
    return bad;
}
/* What the bot's fault guards take from the planner (bot.ts): the state predicted after the first step (out[34..43]), the time budget
   (st[54], out[31..33]) and the count of boxes a full step list left out (out[30]) */
static int guards(void) {
    int *out = (int *)work, bad = 0, i, a; float *pr = (float *)(out + 36);
    float s[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99}, *st;
    static const char *what[] = {"none", "L", "R", "U", "D"};
    struct { const char *n; float b[8]; } cs[] = { {"jump blocker @30", {-9.4f, 9.4f, -0.4f, 11.6f, 30, 32, 0, 0}}, {"roll bar @25", {-9.7f, 9.7f, 10.4f, 29.2f, 25, 27, 0, 0}},
        {"train lane0 @40", {-8.5f, 8.5f, 1.2f, 29.2f, 40, 600, 0, 0}}, {"open track", {-8.5f, 8.5f, 1.2f, 29.2f, 1500, 1600, 0, 0}} };
    for (i = 0; i < 4; i++) {
        int ok; st = padN(s, 20); a = plan(cs[i].b, 1, 0, 0, 0, 0, st, work);
        ok = out[34] == 1 && (a == 3 ? pr[3] == 1 && pr[1] > 0 && pr[0] > 0.2f :
                              a == 4 ? pr[5] > 0 && pr[3] == 0 :
                              a == 1 || a == 2 ? pr[7] > 0 && (a == 1 ? pr[2] < 0 && pr[2] > -20 : pr[2] > 0 && pr[2] < 20) :
                              pr[3] == 0 && pr[2] == 0 && pr[6] == 1);
        printf("guard: prediction after %-18s act=%-4s y=%.1f vy=%.1f x=%.1f air=%.0f dive=%.0f roll=%.0f lane=%.0f lc=%.0f  %s\n", cs[i].n, what[a], pr[0], pr[1], pr[2], pr[3], pr[4], pr[5], pr[6], pr[7], ok ? "ok" : "FAILED");
        if (!ok) bad++;
    }
    /* board audit C (f185931, decided at f185922): changing lane off a train whose roof ends within the step, 2.5 over it. A dive now is caught
       on that roof's end (its first frames cross the top while the axis is still over it), rolls off and meets the barrier: it must not be chosen
       (yPrev is taken after the dive frames, the old-lane check missed the crossing and the plan dived through the roof) */
    { static const float s85[] = {0,4,-1,31.760025024414062,-80.4239730834961,1,0,0,250,200,89.44271850585938,1,0.05000000074505806,90,0,0,1,1,0,89.44271850585938,0,1.5,8.330999374389648,9.200000762939453};
      static const float b85[] = {11.5,28.5,1.2,29.2,107.9,283.9,0,0,-8.5,8.5,1.2,29.2,-76,12,0,0,8.5,11.5,1.2,29.2,107.9,160,0,0,-29.4,-10.6,-0.4,11.6,159.6,161.6,0,0,-8.5,8.5,1.2,29.2,72,160,0,0,-30,30,70,92,284.9,464.9,0,0,11.5,28.5,1.2,29.2,1285.3,1355.7,0,0,-11.5,-8.5,1.2,29.2,999.7,1039.4,0,0,7,13,-0.3,38.1,1631.9,1637.9,0,0,-30,30,70,92,1544.9,1724.9,0,0,-13,-7,-0.3,38.1,1541.9,1547.9,0,0,-28.5,-11.5,1.2,29.2,1285.3,1373.3,0,0,-8.5,8.5,1.2,29.2,709.2,797.2,0,0,-8.5,8.5,1.2,29.2,999.7,1087.7,0,0,-28.5,-11.5,1.2,29.2,980.7,1039.4,0,0,11.5,28.5,1.2,29.2,423.6,511.6,0,0};
      static const float c85[] = {17,7,329.9,0,1,6,655.7,0,1,6,916.2,0,0,6,1171.9,-20,1,6,976.2,0,1,6,856.2,0,2,6,340.1,20,2,6,310.1,20,0,8,75.3,-20,0,6,1141.9,-20,0,6,1201.9,-20,1,6,886.2,0,1,6,946.2,0,1,6,565.7,0,1,35,616.4,0,1,6,625.7,0,2,35,269.9,20,2,35,119.9,20,0,22.9,124.2,-20,0,14.1,91.6,-20,1,6,685.7,0,1,6,595.7,0,1,35,646.4,0,1,35,706.4,0,1,35,676.4,0,2,6,400.1,20,2,6,370.1,20,2,35,239.9,20,0,14.4,238.3,-20,0,14.4,238.3,-20,0,7.9,254.6,-20,0,7.9,254.6,-20,2,35,209.9,20,0,19.5,222,-20,0,19.5,222,-20,0,23.3,205.7,-20,0,23.3,205.7,-20,2,35,179.9,20,0,25.8,189.4,-20,0,25.8,189.4,-20,0,27,173.1,-20,0,27,173.1,-20,2,35,149.9,20,0,26.9,156.8,-20,0,25.5,140.5,-20,0,25.5,140.5,-20,0,26.9,156.8,-20,0,19.1,107.9,-20,0,19.1,107.9,-20,0,22.9,124.2,-20,0,14.1,91.6,-20,0,8,75.3,-20};
      int ok; st = padN(s85, 24); a = plan(b85, 16, 0, 0, c85, 52, st, work); ok = a != 4 && out[1] >= 60;
      printf("guard: dive off a train whose roof ends now (f185922): act %s alive %d  %s\n", what[a], out[1], ok ? "ok" : "FAILED"); if (!ok) bad++; }
    /* no budget: never stopped; a budget of 1 us stops at the first step check (only where the planner has a clock: arm64) */
    st = padN(s, 20); plan(cs[2].b, 1, 0, 0, 0, 0, st, work);
    if (out[31] || out[32] < 1 || out[32] > 2) { printf("guard: no budget, yet out[31]=%d out[32]=%d FAILED\n", out[31], out[32]); bad++; }
    stFull[54] = 0.001f; plan(cs[2].b, 1, 0, 0, 0, 0, stFull, work); stFull[54] = 0;
    if (out[33] >= 0) { int ok = out[31] == 1 && out[32] == 1 && out[1] >= 1; printf("guard: budget 1us: cut at step %d, passes %d, alive %d, %d us  %s\n", out[31], out[32], out[1], out[33], ok ? "ok" : "FAILED"); if (!ok) bad++; }
    else printf("guard: no clock on this target, budget not tested\n");
    /* the cause of a dead end (out[44..46]). Falling under a tunnel roof that only the head margin reaches is no hit at all (report C2-ceil: the
       head touching a roof from below is not an impact in the game); rising under it the runner is held under the roof, the vertical speed goes on.
       A wall across all lanes is a crash */
    { float sc[20] = {1, 0, 0, 60.7f, -20, 1, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99}, roof[8] = {-30, 30, 70, 92, -50, 600, 0, 0}, wall[8] = {-30, 30, 1.2f, 29.2f, 12, 300, 0, 0}; int ok;
      st = padN(sc, 20); plan(roof, 1, 0, 0, 0, 0, st, work); ok = out[1] >= 200 && out[44] == 0 && out[47] == 0;
      printf("guard: falling under a ceiling: alive %d cause %d stumbles %d  %s\n", out[1], out[44], out[47], ok ? "ok" : "FAILED"); if (!ok) bad++;
      sc[3] = 55; sc[4] = 80; st = padN(sc, 20); st[11] = 0; plan(roof, 1, 0, 0, 0, 0, st, work); ok = out[1] >= 200 && out[34] == 1 && pr[0] <= 70 - 9.2f + 0.01f && pr[1] > 0;
      printf("guard: rising under a ceiling: alive %d, after one step y %.1f vy %.1f (held under 70 - 9.2)  %s\n", out[1], pr[0], pr[1], ok ? "ok" : "FAILED"); if (!ok) bad++;
      st = padN(s, 20); plan(wall, 1, 0, 0, 0, 0, st, work); ok = out[1] < 10 && (out[44] & 1) && !(out[44] & 8) && out[46];
      printf("guard: cause at a wall: alive %d cause %d n %d best %d  %s\n", out[1], out[44], out[45], out[46], ok ? "ok" : "FAILED"); if (!ok) bad++;
      /* an overhead bar across all lanes still ahead, no press possible: its front arrives, a frontal hit and not a ceiling (no board skip) */
      { float zs[3] = {2, 6, 10}; int k; for (k = 0; k < 3; k++) { float bar[8] = {-30, 30, 10.4f, 29.2f, zs[k], zs[k] + 2, 0, 0};
          st = padN(s, 20); st[11] = 0; plan(bar, 1, 0, 0, 0, 0, st, work); ok = out[1] < 10 && out[44] && !(out[44] & 8) && !(out[46] & 8);
          printf("guard: cause at an overhead bar @%.0f, no press: alive %d cause %d best %d  %s\n", zs[k], out[1], out[44], out[46], ok ? "ok" : "FAILED"); if (!ok) bad++; } }
      st = padN(s, 20); plan(cs[3].b, 1, 0, 0, 0, 0, st, work); ok = out[1] >= 200 && out[44] == 0 && out[45] == 0;
      printf("guard: no cause on a way that does not end: cause %d  %s\n", out[44], ok ? "ok" : "FAILED"); if (!ok) bad++; }
    /* the outcomes of a hit (report C1/C2/C5/C9): no press possible, the hit cannot be avoided. Falling at 8.4 into a jump barrier 3.2 under its
       top: LowerFrontal, set on the top and a stumble (logged f125936 -> f125940); inside the stumble window (st[37] state 1 + 1, st[38] s left)
       the same hit kills (DK_STUM). A lane change into a train's side: a stumble, the change cancelled (back in the old lane); in the window,
       death. A lane change that meets a barrier's front within CornerImpactRegionWidth of its edge while moving away: a stumble */
    { float sl[20] = {1, 0, 0, 8.4f, -13, 1, 0, 0, 200, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, bj[8] = {-9.4f, 9.4f, -0.4f, 11.6f, 4, 6, 0, 0};
      float sd[20] = {0, 4, -1, 0.2f, 0, 0, 0, 0, 200, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, tr[8] = {-28.5f, -11.5f, 1.2f, 29.2f, -100, 600, 0, 0};
      int ok, k;
      for (k = 0; k < 2; k++) {
        st = padN(sl, 20); if (k) { st[37] = 2; st[38] = 3; } plan(bj, 1, 0, 0, 0, 0, st, work);
        ok = k ? out[1] < 10 && (out[44] & 128) : out[1] >= 200 && out[47] == 1 && out[34] == 1 && pr[0] > 11 && pr[3] == 0;
        printf("guard: falling into a barrier 3.2 under its top%s: alive %d stumbles %d cause %d, y after %.1f  %s\n", k ? ", stumble window open" : "", out[1], out[47], out[44], pr[0], ok ? "ok" : "FAILED"); if (!ok) bad++;
        st = padN(sd, 20); if (k) { st[37] = 2; st[38] = 3; } plan(tr, 1, 0, 0, 0, 0, st, work);
        ok = k ? out[1] < 10 && (out[44] & 128) : out[1] >= 200 && out[47] == 1;
        printf("guard: lane change into a train's side%s: alive %d stumbles %d cause %d  %s\n", k ? ", stumble window open" : "", out[1], out[47], out[44], ok ? "ok" : "FAILED"); if (!ok) bad++; }
      /* @26.5: the capsule still overlaps the barrier's edge when its front arrives. @30 it is clear of it by then (only the margins reach it:
         board audit F, the sweep before the front arrives no longer counts for a low barrier) and the plan may as well jump */
      { float cb[8] = {-9.4f, 9.4f, -0.4f, 11.6f, 26.5f, 28.5f, 0, 0}; st = padN(s, 20); plan(cb, 1, 0, 0, 0, 0, st, work); }
      ok = out[1] >= 200 && out[47] == 1 && out[0] == 1;
      printf("guard: barrier @26.5, a lane change meets its corner: act %s alive %d stumbles %d  %s\n", what[out[0]], out[1], out[47], ok ? "ok" : "FAILED"); if (!ok) bad++; }
    /* the margins (st[55], st[56]) only mark steps: the same scenarios live as long with two steps of slack and the frame margin, and the
       plan that has to pass a train's front close (a press at the last step) counts at least as many marked steps */
    for (i = 0; i < 3; i++) { int a1, t1, a2, t2, ok, *hdr = (int *)(work + 256);
      st = padN(s, 20); plan(cs[i].b, 1, 0, 0, 0, 0, st, work); a1 = out[1]; t1 = hdr[3];
      st = padN(s, 20); st[55] = 2; st[56] = 1; plan(cs[i].b, 1, 0, 0, 0, 0, st, work); a2 = out[1]; t2 = hdr[3]; ok = a1 == a2 && t2 >= t1;
      printf("guard: margins on %-18s alive %d -> %d, marked steps %d -> %d  %s\n", cs[i].n, a1, a2, t1, t2, ok ? "ok" : "FAILED"); if (!ok) bad++; }
    /* a gate wall in the lane being left (2f2e803): v 250, a change from lane 1 to lane 2 under way, x 8 -> 14.6 in the step, the wall's
       front arriving inside it. A high box keeps the whole sweep of the step (only a low barrier's counts from its front's arrival): a
       stumble at all three, with the frame margin and without. Stricter than the game from @8.75 on (the sweep from the front's arrival
       clears it, no contact): taking that for high boxes lost the stumble live1 had in 7 plans (stumplan f13781..f23010) */
    { float sg[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99}, T = 0.27f / (250.0f / 140.0f), zs[3] = {6, 10.75f, 14};
      int k, *hdr = (int *)(work + 256);
      for (k = 0; k < 3; k++) { float gw[8] = {-8.5f, 8.5f, -0.3f, 38.1f, zs[k], zs[k] + 6, 0, 0}; int ok, m0;
        st = padN(sg, 20); st[21] = 1.5f; st[22] = 12; st[52] = T; st[26] = 0.4f * T; st[27] = T; st[28] = 0; st[29] = 2; st[55] = 1; st[56] = 0;
        plan(gw, 1, 0, 0, 0, 0, st, work); m0 = hdr[3]; st[56] = 1; plan(gw, 1, 0, 0, 0, 0, st, work);
        ok = out[1] >= 200 && out[47] == 1;
        printf("guard: gate wall @%5.2f in the lane being left: alive %d stumbles %d, marked steps %d (no frame margin %d)  %s\n", zs[k], out[1], out[47], hdr[3], m0, ok ? "ok" : "FAILED"); if (!ok) bad++; } }
    /* the phase of a lane change (report L1/L2/L3/L5, board audit B/H), v 250, T = 0.27 / (250 / 140) (dL 6.61 a step). From the game's
       LaneStateInfo ([26] elapsed, [27] duration, [28] source x / 20, [29] target lane + 1): a change from lane 1 to lane 0 a third of the way
       goes on by dL; one cancelled after a side hit (Duration = 0.5 s a lane) comes back by 2.0; with x in the lane and the flag still up it
       ends the step after. A train ahead in the target lane: the turn-back press nets dL/3 (one frame on, two back), x -6.61 -> -4.41 */
    { float sv[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 250, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, none[8] = {100, 101, 0, 1, 5000, 5001, 0, 0};
      float tr[8] = {-28.5f, -11.5f, 1.2f, 29.2f, 25, 400, 0, 0}, T = 0.27f / (250.0f / 140.0f);
      struct { const char *n; float el, du, src, tl, tv; int act; float x, lane; } lg[] = {
        {"a change a third of the way", 0.05f, T, 0, 0, 12, 0, -13.22f, 0}, {"a cancelled change", 0, 0.5f * 0.67f, -0.67f, 1, 30, 0, -11.40f, 1},
        {"flag up, already in the lane", 0.2f, T, 0, 0, 40, 0, -20.0f, 0}, {"turn-back from a train", 0.05f, T, 0, 0, 12, 2, -4.41f, 1} };
      int k;
      for (k = 0; k < 4; k++) { int ok; float dx;
        st = padN(sv, 20); st[11] = lg[k].act ? 1 : 0; st[21] = 1.5f; st[22] = lg[k].tv; st[52] = T; st[26] = lg[k].el; st[27] = lg[k].du; st[28] = lg[k].src; st[29] = lg[k].tl;
        plan(lg[k].act ? tr : none, 1, 0, 0, 0, 0, st, work); dx = pr[2] - lg[k].x; if (dx < 0) dx = -dx;
        ok = out[34] == 1 && out[0] == lg[k].act && dx < 0.05f && pr[6] == lg[k].lane && out[1] >= 200;
        printf("guard: lane phase, %-30s act %s x after one step %.2f (want %.2f) lane %.0f  %s\n", lg[k].n, what[out[0]], pr[2], lg[k].x, pr[6], ok ? "ok" : "FAILED"); if (!ok) bad++; } }
    /* board audit G: a ramp during a lane change (v 200, a change from lane 2 to lane 1 just begun, no press now; trains in lanes 0 and 2
       from 30, the ramp in lane 1 rises onto its train at 80). Coming down onto the ramp from above its rails (y 26) it holds the runner: the ramp's
       collider is there whatever the lane state (StickToGround is what a lane change turns off, 0x1f4b08c). Under its surface as the axis
       enters its width (y 10) it crashed under it (cause 32); with the ramp's side rails modelled (planner.c RAILC) RightSide, from 20, stops
       the change first (a side hit, cancelled) and the runner, back in lane 2, meets that lane's train (cause 1): this scene no longer reaches
       the ramp's side, rails() 13. does. From y 18, over the surface but under the rails' top (23.5), it meets RightSide: a stumble or worse. Then f151071's other half: falling at x 10.4
       off the ramp's edge towards an open lane is not under the ramp (the sideways sweep plus 3 used to count: DK_RAMP) */
    { float sr[20] = {2, 0, 0, 18, 0, 1, 0, 0, 200, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, T = 0.27f / (200.0f / 140.0f);
      float tb[3 * 8] = {-28.5f, -11.5f, 1.2f, 29.2f, 30, 400, 0, 0, 11.5f, 28.5f, 1.2f, 29.2f, 30, 400, 0, 0, -8.5f, 8.5f, 1.2f, 29.2f, 80, 400, 0, 0}, rp[4] = {1, 18, 80, 0};
      float so[20] = {2, 0, 0, 13.5f, -170, 1, 0, 0, 250, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, To = 0.27f / (250.0f / 140.0f);
      float ob[8] = {-8.5f, 8.5f, 1.2f, 29.2f, 72, 400, 0, 0}, orp[4] = {1, -23.2f, 74.6f, 0};
      int k, ok;
      for (k = 0; k < 3; k++) {
        st = padN(sr, 20); st[3] = k == 1 ? 10 : k ? 18 : 26; st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = 0.01f; st[27] = T; st[28] = 1; st[29] = 1;
        plan(tb, 3, rp, 1, 0, 0, st, work);
        ok = k == 1 ? out[1] < 10 : k ? out[1] < 10 || out[47] >= 1 : out[1] >= 200 && out[47] == 0;
        printf("guard: lane change onto a ramp from the side, y %.0f: alive %d cause %d/%d stum %d  %s\n", st[3], out[1], out[44], out[46], out[47], ok ? "ok" : "FAILED"); if (!ok) bad++; }
      st = padN(so, 20); st[21] = 1.5f; st[22] = 40; st[52] = To; st[26] = 0.52f * To; st[27] = To; st[28] = 0; st[29] = 2;
      plan(ob, 1, orp, 1, 0, 0, st, work); ok = out[1] >= 200 && out[44] == 0;
      printf("guard: falling off a ramp's edge sideways at x 10.4: alive %d cause %d  %s\n", out[1], out[44], ok ? "ok" : "FAILED"); if (!ok) bad++; }
    /* ramp lead-in (live1 f20790..f20793, lane 1, 250, three frames a step): below ~12 the floor is the ramp's capsule, not the slope's line. On the ground
       5.5 into the span and at 18 (y 2.1) one step on is 18 and 30.5 in: on the capsule 2.16 and 8.57 (the game logged 2.1 at f20790, 8.506 at f20793);
       the line alone gave 3.10 and 8.95 */
    { float sl[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 250, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, d0[2] = {5.5f, 18}, y0[2] = {0.2f, 2.1f}, cap[2] = {2.16f, 8.57f}, gm[2] = {2.1f, 8.506f}, y[2];
      int k, ok = 1;
      for (k = 0; k < 2; k++) { float rp[4] = {1, -d0[k], 97.8f - d0[k], 0};
        st = padN(sl, 20); st[3] = y0[k]; memset(work, 0, 2 << 20); plan(0, 0, rp, 1, 0, 0, st, work); y[k] = out[34] == 1 ? pr[0] : -1;
        if (!(out[34] == 1 && pr[3] == 0 && y[k] > cap[k] - 0.03f && y[k] < cap[k] + 0.03f && y[k] > gm[k] - 0.1f && y[k] < gm[k] + 0.1f)) ok = 0; }
      printf("guard: ramp lead-in capsule, y one step on at 18 / 30.5 in: %.2f / %.2f (capsule %.2f / %.2f, game %.1f / %.3f)  %s\n", y[0], y[1], cap[0], cap[1], gm[0], gm[1], ok ? "ok" : "FAILED"); if (!ok) bad++;
      memset(work, 0, 2 << 20); }
    /* board audit D (f193365): rising on the game's curve past a tunnel roof's front, under its top (92) as the step begins. What counts is the
       height as the front meets the capsule (yF): late in the step the feet are over the top already, no hit (89 -> 99, front at 0.9 of the step);
       early they are under it, LowerFrontal (front at 0.08: 89.8). f193365 itself carries no curve (an old snap, cin empty): the model flies the
       pogo by gravity there, 78.9 at the step the game logged 90.1 (f193380), and the bot sends the curve now (bot.ts CustomJumping) */
    { float sc[20] = {1, 0, 0, 84, 100, 1, 0, 0, 250, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, yy[6] = {89, 99, 107, 113, 117, 119}, fz[2] = {25.75f, 15.5f}, *cin = (float *)(work + (1 << 20));
      int k, j, ok;
      for (k = 0; k < 2; k++) { float roof[8] = {-30, 30, 70, 92, fz[k], fz[k] + 180, 0, 0};
        st = padN(sc, 20); memset(work, 0, 2 << 20); cin[0] = 6; for (j = 0; j < 6; j++) { cin[1 + j] = yy[j]; cin[65 + j] = (yy[j] - (j ? yy[j - 1] : 84)) / 0.05f; }
        plan(roof, 1, 0, 0, 0, 0, st, work); ok = out[1] >= 200 && out[47] == (k ? 1 : 0);
        printf("guard: rising past a roof's front on a curve, front at %.2f: alive %d stumbles %d  %s\n", fz[k], out[1], out[47], ok ? "ok" : "FAILED"); if (!ok) bad++; }
      memset(work, 0, 2 << 20); }
    /* report D5: a planned jump under a JumpCurveOverride follows the table the bot builds from the game's curve (cin[130..]), not the fitted one. A wall over all
       lanes, 11.6 high: a table that peaks at 5 cannot clear it, one that peaks at 40 can */
    { float wall[8] = {-30, 30, -0.4f, 11.6f, 300, 302, 0, 0}, hi[13] = {8.9f, 21.6f, 26.4f, 30.4f, 33.7f, 35.9f, 37.7f, 38.8f, 39.5f, 39.9f, 40, 40, 39.9f}, *cin = (float *)(work + (1 << 20));
      int k, j, ok;
      for (k = 0; k < 2; k++) { st = padN(s, 20); st[35] = 2; memset(work, 0, 2 << 20); cin[130] = 13;
        for (j = 0; j < 13; j++) { float y = k ? hi[j] : hi[j] / 8, yp = j ? (k ? hi[j - 1] : hi[j - 1] / 8) : 0; cin[131 + j] = y; cin[195 + j] = (y - yp) / 0.05f; }
        plan(wall, 1, 0, 0, 0, 0, st, work); ok = k ? out[1] >= 200 && out[47] == 0 : out[1] < 200;
        printf("guard: planned curve jump over a wall, table peak %4.1f: alive %d stumbles %d  %s\n", k ? 40.0f : 5.0f, out[1], out[47], ok ? "ok" : "FAILED"); if (!ok) bad++; }
      /* report D10: on the ground with the curve of a jump still running (a touchdown before JumpT 1 does not end it), the curve lifts the runner where it is higher */
      { float yy[6] = {12, 22, 27, 31, 34, 36};
        st = padN(s, 20); st[11] = 0; memset(work, 0, 2 << 20); cin[0] = 6; for (j = 0; j < 6; j++) { cin[1 + j] = yy[j]; cin[65 + j] = (yy[j] - (j ? yy[j - 1] : 0.2f)) / 0.05f; }
        plan(0, 0, 0, 0, 0, 0, st, work); ok = out[34] == 1 && pr[0] > 11.9f && pr[0] < 12.1f && pr[3] == 1;
        printf("guard: grounded on a running curve, lifted to it: y after one step %.1f air %.0f  %s\n", pr[0], pr[3], ok ? "ok" : "FAILED"); if (!ok) bad++; }
      memset(work, 0, 2 << 20); }
    /* report G1/G2/G5: StickToGround. On a train roof, a 4.0 hole to the next train: a hole the second ray (4 ahead) covers from the first frame that needs it
       keeps the runner grounded; a longer hole, StickToGround off, or a lane change under way (not begun on a ramp) and it falls. Ray 1: ground within
       h / 2 + 1 under the feet (5.5) is sunk to, grounded */
    { float tr[16] = {-8.5f, 8.5f, 1.2f, 29.2f, -50, 6.5f, 0, 0, -8.5f, 8.5f, 1.2f, 29.2f, 10.5f, 400, 0, 0}; float a[5], y[5]; int k, ok;
      for (k = 0; k < 5; k++) { st = padN(s, 20); st[0] = 1; st[1] = 0; st[3] = k == 4 ? 5.0f : 29.4f; st[5] = 0; st[11] = 0; memset(work, 0, 2 << 20);
        tr[12] = k == 1 ? 15.0f : 10.5f; if (k == 2) { st[68] = 4; st[69] = 1; } if (k == 3) { st[1] = 1; st[2] = 1; st[16] = 9; st[17] = 1; }
        plan(tr, k == 4 ? 0 : 2, 0, 0, 0, 0, st, work); a[k] = pr[3]; y[k] = pr[0]; }
      ok = a[0] == 0 && y[0] > 29.2f && y[0] <= 29.4f && a[1] == 1 && a[2] == 1 && a[3] == 1 && a[4] == 0 && y[4] > 4.8f && y[4] < 5.0f;
      printf("guard: StickToGround, roof hole 4.0: air %.0f y %.2f; hole 8.5: air %.0f; switched off: air %.0f; in a lane change: air %.0f; ground 4.8 under: air %.0f y %.2f  %s\n", a[0], y[0], a[1], a[2], a[3], a[4], y[4], ok ? "ok" : "FAILED"); if (!ok) bad++;
      memset(work, 0, 2 << 20); }
    /* report SPD-1: the speed ramp. No action possible (canAct 0), a wall over all lanes 665 ahead (95 steps of 7 at 140). A ramp of 4 u/s^2 brings it
       0.5 * 4 * t^2 closer, 5.6 steps by the time it is reached at 140 + 4 t: given live ([64] Max, [65] slope) or from the config ([44..47], linear:
       140 -> 250 over 27.5 s), the same. Past the ramp's time no ramp; at Max (250) none either */
    { float sr[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 140, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, wall[8] = {-40, 40, -0.4f, 200, 665, 675, 0, 0}; int al[6], k, ok;
      for (k = 0; k < 6; k++) { st = padN(sr, 20); memset(work, 0, 2 << 20);
        if (k == 1 || k == 3) { st[64] = 250; st[65] = 4; }
        if (k == 2 || k == 4) { st[43] = 140; st[44] = k == 4 ? 27.5f : 0; st[45] = 140; st[46] = 250; st[47] = 27.5f; }
        if (k >= 3 && k != 4) st[8] = 250;
        plan(wall, 1, 0, 0, 0, 0, st, work); al[k] = out[1]; }
      ok = al[0] < 100 && al[1] == al[2] && (al[0] - al[1] == 5 || al[0] - al[1] == 6) && al[4] == al[0] && al[3] == al[5];
      printf("guard: speed ramp, wall 665 ahead at 140: alive %d flat, %d live ramp, %d config ramp, %d past the ramp; at Max %d (flat %d)  %s\n", al[0], al[1], al[2], al[4], al[3], al[5], ok ? "ok" : "FAILED"); if (!ok) bad++;
      memset(work, 0, 2 << 20); }
    /* report abil-3 / W1: the pickup window and items on a moving train, in the no-pickups mode (a pickup ends the plan). An item in every lane, a lane change
       of one step (st[52]) and a jump of peak 9 (v0 60): no way round it. The ray is at y + ColliderHeight / 2 (0.2 + 4.5), an item is met within its
       half-height of it. Coin at 6, 150 ahead at 200: met in step 15; on a train of _speed 1 it comes towards us, met halfway (step 7). A coin at 14.2 (9.5
       over the ray: the old window ended at 12.2) is taken, one at 15.2 is not (standing passes under it). A format-24 coin (4 floats) as the first. A power-up
       of half-height 18 at 22 is taken (the old |y + 7 - pwY| < 12 missed it) */
    { float sp[24] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 200, 200, 60, 0, 0.05f, 90, 0, 0, 99, 0, 0, 60, 1}, c[3 * 7], dum[8] = {-40, 40, -0.4f, 200, 3000, 3010, 0, 0}; int al[6], k, j, ok;
      for (k = 0; k < 6; k++) { int cs = k == 4 ? 4 : 7; st = padN(sp, 24); st[52] = 0.06f; st[66] = k == 4 ? 0 : 7; st[67] = 9; memset(work, 0, 2 << 20);
        for (j = 0; j < 3; j++) { float *q = c + j * cs; q[0] = (float)j + (k == 5 ? 8 : 0); q[1] = k == 2 ? 14.2f : k == 3 ? 15.2f : k == 5 ? 22 : 6; q[2] = 150; q[3] = (j - 1) * 20.0f;
          if (cs > 4) { q[4] = k == 1 ? 1 : 0; q[5] = k == 5 ? 18 : 10; q[6] = 6.5f; } }
        plan(dum, 1, 0, 0, c, 3, st, work); al[k] = out[1]; }
      ok = al[0] >= 13 && al[0] <= 17 && al[1] >= 6 && al[1] <= 9 && al[2] == al[0] && al[3] == 200 && al[4] == al[0] && al[5] == al[0];
      printf("guard: pickups, no-pickups mode: alive %d coin at 6, %d on a moving train, %d at 14.2, %d at 15.2, %d format 24, %d power-up hy 18  %s\n", al[0], al[1], al[2], al[3], al[4], al[5], ok ? "ok" : "FAILED"); if (!ok) bad++;
      memset(work, 0, 2 << 20); }
    { float b[40 * 8]; int k; for (k = 0; k < 40; k++) { float x = (k % 3 - 1) * 20.0f; b[k * 8] = x - 1; b[k * 8 + 1] = x + 1; b[k * 8 + 2] = -0.4f; b[k * 8 + 3] = 1; b[k * 8 + 4] = 500 + k * 0.1f; b[k * 8 + 5] = 501 + k * 0.1f; b[k * 8 + 6] = 0; b[k * 8 + 7] = 0; }
      st = padN(s, 20); plan(b, 40, 0, 0, 0, 0, st, work);
      if (out[30] <= 0) { printf("guard: 40 boxes in one step, LCAP drops not counted FAILED\n"); bad++; } else printf("guard: LCAP drops counted: %d ok\n", out[30]); }
    /* the first step frame by frame (out[35], out[49..56]: y, vy, x, air after frames 1 and 2; frame 3 is out[36..]), for the bot's drift check.
       A press is handled after the motor moved in the frame (ProcessQueueInput follows UpdateMovement): frame 1 stands, a jump has v0 - g dt/3 in
       frame 2 (86.1 logged after every U of live1) and v0 - 2 g dt/3 at the step's end; a lane change stands in frame 1 and goes half its
       step's way in frame 2; a turn-back (the lane phase case above) goes the old way in frame 1 (x -6.61 - dL/3), then back; a fall that
       lands inside the step stands on the floor from that frame on; walking off a roof end 1 past us falls from rest in frame 2 */
    { float *fr = (float *)(out + 49), aw[8] = {-30, 30, -0.4f, 11.6f, 30, 32, 0, 0}, op[8] = {-8.5f, 8.5f, 1.2f, 29.2f, 1500, 1600, 0, 0}, rf[8] = {-8.5f, 8.5f, 1.2f, 29.2f, -100, 1, 0, 0};
      float sv[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99}, tb[8] = {-28.5f, -11.5f, 1.2f, 29.2f, 25, 400, 0, 0}, T = 0.27f / (250.0f / 140.0f), h = 0.05f / 3;
      int ok;
#define NEAR(p, q) ((p) - (q) < 0.01f && (q) - (p) < 0.01f)
      st = padN(s, 20); a = plan(aw, 1, 0, 0, 0, 0, st, work);
      ok = a == 3 && out[35] == 1 && NEAR(fr[0], 0.2f) && fr[3] == 0 && fr[7] == 1 && NEAR(fr[5], 89.44f - 200 * h) && NEAR(fr[4], 0.2f + fr[5] * h) && NEAR(pr[1], 89.44f - 400 * h) && NEAR(pr[0], fr[4] + pr[1] * h);
      printf("guard: frames of a jump: act %s y %.2f/%.2f/%.2f vy %.1f/%.1f/%.1f  %s\n", what[a], fr[0], fr[4], pr[0], fr[1], fr[5], pr[1], ok ? "ok" : "FAILED"); if (!ok) bad++;
      st = padN(s, 20); a = plan(cs[2].b, 1, 0, 0, 0, 0, st, work);
      ok = (a == 1 || a == 2) && out[35] == 1 && fr[2] == 0 && NEAR(fr[6], pr[2] / 2) && pr[2] != 0;
      printf("guard: frames of a lane change: act %s x %.2f/%.2f/%.2f  %s\n", what[a], fr[2], fr[6], pr[2], ok ? "ok" : "FAILED"); if (!ok) bad++;
      st = padN(sv, 20); st[21] = 1.5f; st[22] = 12; st[52] = T; st[26] = 0.05f; st[27] = T; st[28] = 0; st[29] = 0; a = plan(tb, 1, 0, 0, 0, 0, st, work);
      ok = a == 2 && out[35] == 1 && fr[2] < -8.7f && fr[2] > -8.9f && NEAR(fr[6], (fr[2] + pr[2]) / 2) && pr[2] > -4.5f && pr[2] < -4.3f;
      printf("guard: frames of a turn-back: act %s x %.2f/%.2f/%.2f  %s\n", what[a], fr[2], fr[6], pr[2], ok ? "ok" : "FAILED"); if (!ok) bad++;
      st = padN(s, 20); st[3] = 1.5f; st[4] = -60; st[5] = 1; st[11] = 0; plan(op, 1, 0, 0, 0, 0, st, work);
      ok = out[35] == 1 && fr[3] == 1 && NEAR(fr[1], -60 - 200 * h) && NEAR(fr[0], 1.5f + fr[1] * h) && fr[7] == 0 && fr[5] == 0 && NEAR(fr[4], pr[0]) && pr[3] == 0;
      printf("guard: frames of a landing inside the step: y %.2f/%.2f/%.2f vy %.1f/%.1f/%.1f  %s\n", fr[0], fr[4], pr[0], fr[1], fr[5], pr[1], ok ? "ok" : "FAILED"); if (!ok) bad++;
      st = padN(s, 20); st[3] = 29.2f; st[11] = 0; plan(rf, 1, 0, 0, 0, 0, st, work);
      ok = out[35] == 1 && fr[3] == 0 && NEAR(fr[0], 29.2f) && fr[7] == 1 && NEAR(fr[5], -200 * h) && NEAR(pr[1], -400 * h) && pr[3] == 1;
      printf("guard: frames off a roof end: y %.2f/%.2f/%.2f vy %.1f/%.1f/%.1f  %s\n", fr[0], fr[4], pr[0], fr[1], fr[5], pr[1], ok ? "ok" : "FAILED"); if (!ok) bad++;
      /* the edge-fall start (UpdateMovement 0x1f4a0e8..0x1f4a100, ApplyGravity 0x1f4b638, CheckFalling 0x1f4b698): the first frame past a support's end (A)
         keeps Grounded and has no gravity, the fall starts from rest in A + 1. A step is 10 (frames 3.33). Roof end at 4: A = frame 2, one frame falls;
         at 7.5: A = frame 3, none; at -1 (behind the axis at the snap, still grounded: A was the snap frame): all 3 fall. A platform (top 8.3) the same,
         to its very end (it was held 4 short of it and fell a frame late: nf 1 whatever the end). Ray 2 from A + 1 on: roof end at 1, the next roof
         at 10.5 is 4 ahead of the axis from frame 2 (needed from there), not from frame 1: held. A lane change just begun (1 -> 2) off a roof end behind
         the axis at the snap: all 3 too (live1 L722, L873); it was 1 in any lane change */
      { float ez[7] = {4, 7.5f, -1, 1, 12, 1, -1}, ey[7] = {29.2f, 29.2f, 29.2f, 8.5f, 8.5f, 29.2f, 29.2f}, ny[7], nv[7], na[7], f1[7]; int k, nfE[7] = {1, 0, 3, 2, 0, 0, 3}, okA = 1;
        for (k = 0; k < 7; k++) { float eb[16] = {-8.5f, 8.5f, 1.2f, 29.2f, -100, ez[k], 0, 0, -8.5f, 8.5f, 1.2f, 29.2f, 10.5f, 400, 0, 0};
          if (k == 3 || k == 4) { eb[0] = -9; eb[1] = 9; eb[2] = 3.3f; eb[3] = 8.3f; }
          st = padN(s, 20); st[3] = ey[k]; st[11] = 0; if (k == 6) { st[0] = 2; st[1] = 3; st[2] = 1; } memset(work, 0, 2 << 20); plan(eb, k == 5 ? 2 : 1, 0, 0, 0, 0, st, work);
          ny[k] = pr[0]; nv[k] = pr[1]; na[k] = pr[3]; f1[k] = fr[3];
          ok = out[35] == 1 && (nfE[k] ? na[k] == 1 && NEAR(nv[k], -200 * h * nfE[k]) && NEAR(ny[k], ey[k] - 200 * h * h * nfE[k] * (nfE[k] + 1) / 2) && f1[k] == (nfE[k] == 3) : na[k] == 0 && f1[k] == 0);
          okA &= ok; }
        ok = okA; if (!ok) bad++;
        printf("guard: edge-fall start, roof end 4 / 7.5 / behind / platform end 1 / 12 / hole to 10.5 / behind in a lane change: air %.0f %.0f %.0f %.0f %.0f %.0f %.0f vy %.1f %.1f %.1f %.1f %.1f %.1f %.1f  %s\n",
               na[0], na[1], na[2], na[3], na[4], na[5], na[6], nv[0], nv[1], nv[2], nv[3], nv[4], nv[5], nv[6], ok ? "ok" : "FAILED"); }
      memset(work, 0, 2 << 20);
#undef NEAR
    }
    return bad;
}
/* A turn-back of a turn-back (live1 report 2.1, logs/live1-analysis-20261211.md): X starts a lane change, Y turns it back before the
   lane's middle, X comes again while the runner heads back. ChangeLane's reversal branch (0x1f4953c..0x1f49890) sets
   Target = Round(x/20) and adds the direction only if Round(old Source) != Round(x/20), then Source = x/20, Elapsed = 0,
   Duration = T * |Source - Target|: the second X keeps the target, a no-op (all 21 rejects of the live run). The state is the
   game's at the third press of the three logged triples (lcdiff / act lines: x, target; Source = x/20 at the frame Y landed;
   T = LaneChangeDuration 0.27 * MinSpeed 140 / speed, bot.ts stF[52]; RunDistance kept since the fresh change); the world is
   made up: a train in the lane Y heads to, so that X now is the way out. Expected: no X press that lands (3k + 1 frames on,
   the input queue) before the change ends. The last row is the other side of the rule: Y landed past the middle (Source rounds
   to the lane X went to), the game took the second X (f6698, TargetLane 1): there X must still be planned. */
static int zigzags(void) {
    static const float BASE[][2] = { {9, 200}, {10, 89.4427f}, {11, 1}, {12, 0.05f}, {13, 90}, {19, 89.4427f}, {21, 1.5f}, {23, 9.2f}, {24, 0.0167f}, {30, 8.99f},
        {33, 1}, {34, 20}, {35, 1}, {36, 90}, {37, 1}, {39, 9.2f}, {40, 2}, {41, 0.2f}, {42, 4.7f}, {45, 140}, {46, 250}, {47, 179}, {50, 1}, {51, 11}, {55, 1}, {56, 1},
        {57, 5}, {58, 0.66f}, {59, 0.72f}, {60, 5.66f}, {61, 8}, {62, 13}, {63, 0.5f}, {64, 250}, {66, 7}, {67, 9}, {68, 4}, {69, 3} };   /* the live run's snaps (game values) */
    /* f: the third press; x: its action (1 L, 2 R); turn: 1 = the game turns on this press, it must be in the plan; v, run, slope: st[8] / [44] / [65]; y, vy: in the air at f10159; src: x/20 as Y landed; tl: target lane (as st[29]);
       travel: RunDistance since the fresh change (frames * v / 60); wy1: the train's top (f10159 is over a train's roof: a wall there) */
    static const struct { int f, x, knownFail, turn; float v, run, slope, y, vy, src, tl, travel, wy1; const char *why; } ZZ[] = {
        { 6699, 1, 0, 0, 209.0f, 112.3f, 0.6145f, 0.2f, 0, 0.83f, 2, 7.0f, 29.2f, "L f6697, R f6698 lands at x 16.6, L f6699 rejected (f6701)" },
        { 10159, 2, 0, 0, 244.6f, 170.3f, 0.6145f, 37.2f, 69.4f, 0.43f, 1, 20.4f, 90, "R f10154, L f10158 lands at x 8.6 mid-jump, R f10159 rejected (f10161)" },
        { 13886, 2, 0, 0, 250, 232.85f, 0, 0.2f, 0, -0.55f, 0, 33.3f, 29.2f, "R f13884, L f13885 lands at x -11, R f13886 rejected (f13888): the boarddeath chain" },
        { 6698, 2, 0, 1, 209.0f, 112.3f, 0.6145f, 0.2f, 0, 0.92f, 1, 34.8f, 29.2f, "R f6687, L f6697 lands at x 18.4, R f6698 taken (TargetLane 1)" } };
    int c, bad = 0, *out = (int *)work;
    for (c = 0; c < (int)(sizeof ZZ / sizeof ZZ[0]); c++) {
        float st[ST_MAX] = {0}, T, lx = (ZZ[c].tl - 1) * 20, rem, h3; int i, k, early = -1, ok;
        float b[] = {lx - 8.5f, lx + 8.5f, 1.2f, ZZ[c].wy1, 60, 660, 0, 0, -40, 40, -0.4f, 200, 3000, 3010, 0, 0};   /* the train 60 ahead, a far wall: the world is known */
        for (k = 0; k < (int)(sizeof BASE / sizeof BASE[0]); k++) st[(int)BASE[k][0]] = BASE[k][1];
        st[8] = st[43] = ZZ[c].v; st[44] = ZZ[c].run; st[65] = ZZ[c].slope; st[3] = ZZ[c].y; st[4] = ZZ[c].vy; st[5] = st[32] = ZZ[c].y > 1;
        T = 0.27f * 140 / ZZ[c].v; st[52] = T; st[0] = ZZ[c].tl; st[1] = 1; st[2] = ZZ[c].tl - 1 > ZZ[c].src ? 1 : -1; st[16] = 0; st[17] = 3 - ZZ[c].x; st[22] = ZZ[c].travel;
        st[26] = 0; st[28] = ZZ[c].src; st[29] = ZZ[c].tl; st[27] = T * (ZZ[c].tl - 1 > ZZ[c].src ? ZZ[c].tl - 1 - ZZ[c].src : ZZ[c].src - ZZ[c].tl + 1);
        rem = st[27] - st[26]; h3 = st[12] / 3;
        memset(work, 0, 2 << 20); plan(b, 2, 0, 0, 0, 0, st, work);
        for (i = 0; i < out[3] && early < 0; i++) if (out[6 + i * 2] == ZZ[c].x && (out[5 + i * 2] * 3 + 1) * h3 < rem) early = i;
        ok = ZZ[c].turn ? early >= 0 : early < 0;
        printf("zigzag f%-6d %c while turned back %s (%.3f s left) alive=%-3d %-10s %s  plan:", ZZ[c].f, AN[ZZ[c].x], ZZ[c].turn ? "past the middle" : "before the middle", rem, out[1],
               ok ? (ZZ[c].knownFail ? "FIXED" : "ok") : (ZZ[c].knownFail ? "KNOWN-FAIL" : "FAIL"), ZZ[c].why);
        for (i = 0; i < out[3]; i++) printf(" %c@%.2f", AN[out[6 + i * 2]], out[5 + i * 2] * 0.05);
        printf("\n");
        if (!ok && !ZZ[c].knownFail) bad++;
    }
    return bad;
}
/* one case of a corpus file (the format of replay.c) by name: 1 read, else 0 */
static int corpusCase(const char *path, const char *nm, float *st, float *bx, float *rp, float *cn, float *cin, int *nb, int *nr, int *nc, int *ncin) {
    static float sraw[256]; FILE *fp = fopen(path, "r"); char name[256]; int found = 0, logged, nst, cs, i; float x;
    if (!fp) return 0;
    while (fscanf(fp, "%255s", name) == 1) {
        if (name[0] == '#') { int ch; while ((ch = fgetc(fp)) != EOF && ch != '\n') ; continue; }
        if (fscanf(fp, "%d %d %d %d %d %d", &logged, &nst, nb, nr, nc, ncin) != 6 || nst > 256 || *nb > 1024 || *nr > 64 || *nc > 1024 || *ncin > 260) break;
        for (i = 0; i < nst; i++) if (fscanf(fp, "%f", &sraw[i]) != 1) break;
        cs = nst > 66 && sraw[66] > 4.5f && sraw[66] < 16.5f ? (int)sraw[66] : 4;
        if (strcmp(name, nm)) { long k, nv = *nb * 8L + *nr * 4L + (long)*nc * cs + *ncin; for (k = 0; k < nv; k++) if (fscanf(fp, "%f", &x) != 1) break; continue; }
        for (i = 0; i < *nb * 8; i++) found += fscanf(fp, "%f", &bx[i]) != 1;
        for (i = 0; i < *nr * 4; i++) found += fscanf(fp, "%f", &rp[i]) != 1;
        for (i = 0; i < *nc * cs; i++) found += fscanf(fp, "%f", &cn[i]) != 1;
        for (i = 0; i < *ncin; i++) found += fscanf(fp, "%f", &cin[i]) != 1;
        found = found == 0 && st_pad(st, sraw, nst) == 0 ? 1 : -1; break;
    }
    fclose(fp);
    return found == 1;
}
/* one case of the live run of 2026-12-11 (tests/replay_cases_live1.txt) */
static int live1Case(const char *nm, float *st, float *bx, float *rp, float *cn, float *cin, int *nb, int *nr, int *nc, int *ncin) { return corpusCase("tests/replay_cases_live1.txt", nm, st, bx, rp, cn, cin, nb, nr, nc, ncin); }
/* EntityHitThisMove (st[70], format 72): after a side or corner stumble the game ignores that entity's side and corner hits until the next
   accepted lane-change press (CheckSideImpact 0x1f4bd34, CheckFrontalImpact 0x1f4b73c; ChangeLane 0x1f494f0 clears it). Five snaps of the live run
   of 2026-12-11 (tests/replay_cases_live1.txt) were planned right after such a stumble with st[70] not yet logged: the runner still beside the
   train it stumbled on, the plan charged a second stumble in the window and died at once. Given the box of the stumble (the train level with the
   runner within a frame of running, x span within the capsule of the logged stumble x) the plan must live; without it (0) it still dies, as logged */
static int ehits(void) {
    static const struct { const char *name; int box; float xs; const char *why; } EH[] = {
        { "surprise.f13792.now", 2, 8.8f, "corner of Train_Moving_3 at f13791 (x 8.8, FrontalImpactOffset 2)" },
        { "surprise.f16744.now", 3, -4.4f, "corner of Train_Moving_3 at f16743 (x -4.4, offset 1)" },
        { "boardcall.f16746", 3, -4.4f, "the same hit, two frames on: no board needed" },
        { "surprise.f19839.now", 5, 8.8f, "left side of Train_Moving_3 at f19838 (x 8.8)" },
        { "surprise.f23018.now", 7, 11.2f, "right side of Train_Static_3 at f23017 (x 11.2)" } };
    static float st[ST_MAX], bx[1024 * 8], rp[64 * 4], cn[1024 * 16], cin[260];
    int c, bad = 0;
    for (c = 0; c < (int)(sizeof EH / sizeof EH[0]); c++) {
        int nb, nr, nc, ncin, a0, a1, geo, *out = (int *)work; const float *q;
        if (live1Case(EH[c].name, st, bx, rp, cn, cin, &nb, &nr, &nc, &ncin) != 1) { printf("eh  %s: case not read  FAIL\n", EH[c].name); bad++; continue; }
        q = bx + (EH[c].box - 1) * 8;
        geo = EH[c].box <= nb && q[4] <= st[40] + st[8] * st[12] / 3 && q[5] >= -st[40] &&   /* level with the capsule, give or take a frame of running */ EH[c].xs > q[0] - st[40] - 1 && EH[c].xs < q[1] + st[40] + 1;
        st[54] = 0;
        st[70] = 0; memset(work, 0, 2 << 20); if (ncin) memcpy(work + (1 << 20), cin, ncin * sizeof(float)); plan(bx, nb, rp, nr, cn, nc, st, work); a0 = out[1];
        st[70] = (float)EH[c].box; memset(work, 0, 2 << 20); if (ncin) memcpy(work + (1 << 20), cin, ncin * sizeof(float)); plan(bx, nb, rp, nr, cn, nc, st, work); a1 = out[1];
        printf("eh  %-20s box %d (x %.1f..%.1f z %.1f..%.1f%s): alive %3d without, %3d with  %s  %s\n", EH[c].name, EH[c].box, q[0], q[1], q[4], q[5], geo ? "" : " NOT LEVEL",
               a0, a1, geo && a0 < 200 && a1 >= 200 ? "ok" : "FAIL", EH[c].why);
        if (!(geo && a0 < 200 && a1 >= 200)) bad++;
    }
    return bad;
}
/* a ramp's side rails and coming onto a ramp from the side (planner.c RAILC / RAMPLW; the run of 2026-12-11, tests/replay_cases_rails.txt):
   f84690 a side hit on the own ramp's RightSide (stumble, the change cancelled, the runner stays on the ramp), f642371 its front end met head-on
   going outwards (stumble, the change goes on) in the four phases of the step grid, f471451 out of the air onto the lead-in capsule's side
   (stumble, set on the ramp). Planned with the live margins (st[55] 1, st[56] 1) */
static float rlSt[ST_MAX], rlBx[1024 * 8], rlRp[64 * 4], rlCn[1024 * 16], rlCin[260]; static int rlNb, rlNr, rlNc, rlNcin;
static int rlLoad(const char *nm) {
    if (corpusCase("tests/replay_cases_rails.txt", nm, rlSt, rlBx, rlRp, rlCn, rlCin, &rlNb, &rlNr, &rlNc, &rlNcin) != 1) { printf("rail %s: case not read  FAIL\n", nm); return 0; }
    rlSt[54] = 0; rlSt[55] = 1; rlSt[56] = 1; return 1; }
static void rlPlan(void) { memset(work, 0, 2 << 20); if (rlNcin) memcpy(work + (1 << 20), rlCin, rlNcin * sizeof(float)); plan(rlBx, rlNb, rlRp, rlNr, rlCn, rlNc, rlSt, work); }
/* the model's ramp surface with r1 of the span still ahead (planner.c, the ramps' precompute; capR 2, skin 0.2) */
static float rampY(float r1) { float hh = 29.2f - 29.0f * (r1 - 24.0f) / 62.0f, hc = -23.5f + 9.9f + 17.7f / 34.5f * (97.8f - r1 - 9.9f) + (9.9f + 2.0f + 0.2f) * 1.12391f - 2.0f;
    if (hc < hh) hh = hc;
    if (hh > 29.4f) hh = 29.4f;
    return hh < 0.2f ? 0.2f : hh; }
static int rails(void) {
    int bad = 0, ok, k, c, *out = (int *)work; float *pr = (float *)(out + 36); float *st;
    static const char *side[2] = { "f84690_side_y9.2", "f84690_side_y9.2_far" }, *ph[4] = { "f642370_x6.6_norails", "f642369_x4.4_norails", "f642368_x2.2_norails", "f642367_x0_norails" };
    /* 1. f84690: a stumble, the change cancelled at the rail's inner face less the radius (x 5.1, lane 1 again), still on the ramp's surface */
    for (k = 0; k < 2; k++) { if (!rlLoad(side[k])) { bad++; continue; } rlPlan();
        ok = out[1] >= 200 && out[47] == 1 && out[34] == 1 && pr[2] <= 5.2f && pr[6] == 1 && pr[3] == 0 && pr[0] > 12;
        printf("rail %-22s side hit on RightSide: alive %d stum %d, a step on x %.2f lane %.0f air %.0f y %.2f  %s\n", side[k], out[1], out[47], pr[2], pr[6], pr[3], pr[0], ok ? "ok" : "FAIL"); if (!ok) bad++; }
    /* 2. f642371 in the four phases of the step grid: a stumble in each (it used to be clean, clean, cause 32, clean), the change goes on.
       f642367 is the snap taken as the change begins (st[26] 0, the axis on the lane's centre): its first full step goes 6.6 sideways, past
       RAMPLW, and the game still had the runner on the lead-in (f642370 x 6.6 y 5.1): on it a step on, not in the air (it was dropped off
       it, y 1.17 air 1, and a turn-back then died) */
    for (k = 0; k < 4; k++) { if (!rlLoad(ph[k])) { bad++; continue; } rlPlan();
        ok = out[1] >= 200 && out[47] == 1 && (k || (out[34] == 1 && pr[6] == 2 && pr[2] > 12.3f)) && (k != 3 || (out[34] == 1 && pr[3] == 0 && pr[0] > 5));
        printf("rail %-22s RightSide's front end, going out: alive %d stum %d cause %d/%d, a step on x %.2f lane %.0f y %.2f air %.0f  %s\n", ph[k], out[1], out[47], out[44], out[46], pr[2], pr[6], pr[0], pr[3], ok ? "ok" : "FAIL"); if (!ok) bad++; }
    /* 3. the root two frames after that hit (x 11, the axis inside the rail's strip, the stumble window open): no second stumble, whether
       EntityHitThisMove names nothing (st[71] 1: a rail around the capsule as the step begins is no new contact) or something not in bx (7) */
    for (k = 0; k < 2; k++) { int i; if (!rlLoad(ph[0])) { bad++; continue; }
        for (i = 0; i < rlNb; i++) { rlBx[i * 8 + 4] -= 8.33f; rlBx[i * 8 + 5] -= 8.33f; } for (i = 0; i < rlNr; i++) { rlRp[i * 4 + 1] -= 8.33f; rlRp[i * 4 + 2] -= 8.33f; }
        rlSt[26] = 0.0833f; rlSt[3] = 6; rlSt[37] = 2; rlSt[38] = 4.95f; rlSt[71] = k ? 7 : 1; rlPlan();
        ok = out[1] >= 200 && out[47] == 0;
        printf("rail root after the head-on hit, st[71] %.0f: alive %d stum %d cause %d/%d  %s\n", rlSt[71], out[1], out[47], out[44], out[46], ok ? "ok" : "FAIL"); if (!ok) bad++; }
    /* 4. the root right after the side hit, the window open, the rail's front level with the capsule (f84690 0.2 on: z - 2.2, y 10.5) and the
       change not yet turned back in the snap: with EntityHitThisMove set on something not in bx (st[71] 7) that rail is the entity already
       hit, no second stumble; with it clear (3) the side hit is still to come and is charged */
    { int a[2], s[2], act[2];
      for (k = 0; k < 2; k++) { int i; if (!rlLoad(side[0])) { bad++; a[k] = s[k] = act[k] = -1; continue; }
        for (i = 0; i < rlNb; i++) { rlBx[i * 8 + 4] -= 2.2f; rlBx[i * 8 + 5] -= 2.2f; } for (i = 0; i < rlNr; i++) { rlRp[i * 4 + 1] -= 2.2f; rlRp[i * 4 + 2] -= 2.2f; }
        rlSt[3] = 10.5f; rlSt[37] = 2; rlSt[38] = 4.9f; rlSt[71] = k ? 3 : 7; rlPlan(); a[k] = out[1]; s[k] = out[47]; act[k] = out[0]; }
      ok = a[0] >= 200 && s[0] == 0 && (a[1] < 200 || act[1] != 0 || s[1] > 0);
      printf("rail root after the side hit: st[71] 7 alive %d stum %d act %c, st[71] 3 alive %d stum %d act %c  %s\n", a[0], s[0], AN[act[0] < 0 ? 0 : act[0]], a[1], s[1], AN[act[1] < 0 ? 0 : act[1]], ok ? "ok" : "FAIL"); if (!ok) bad++; }
    /* 5. running up the own ramp between its rails: clean; 7. leaving it sideways with the feet over the rails (a wall ahead): clean */
    for (k = 0; k < 2; k++) { const char *nm = k ? "G_wall90" : "own_ramp_run"; if (!rlLoad(nm)) { bad++; continue; } rlPlan();
        ok = out[1] >= 200 && out[47] == 0;
        printf("rail %-22s alive %d stum %d  %s\n", nm, out[1], out[47], ok ? "ok" : "FAIL"); if (!ok) bad++; }
    /* 6. f471451, real snaps: the frame before the stumble the plan was clean (the game stumbled), at it the plan died (cause 32; the game set
       the runner on the ramp). No press (st[11] 0), as the game had none (drift '.' at f471451, f471452): the path the game took, out of the air
       onto the lead-in's side short by 3.5 where the axis crosses (surface 9.8 there, 13.2 / 15.07 at the step's end), lifted onto the ramp with
       a stumble; on the ramp, not in the air, after the first step */
    for (k = 0; k < 2; k++) { const char *nm = k ? "surprise.f471451.now" : "surprise.f471451.prev"; if (!rlLoad(nm)) { bad++; continue; } rlSt[11] = 0; rlPlan();
        ok = out[1] >= 200 && out[47] == 1 && out[34] == 1 && pr[3] == 0;
        printf("rail %-22s no press: alive %d stum %d cause %d/%d, a step on y %.2f air %.0f  %s\n", nm, out[1], out[47], out[44], out[46], pr[0], pr[3], ok ? "ok" : "FAIL"); if (!ok) bad++; }
    /* 8. no false death along the rails: on the own ramp (lane 1, v 250, on the ground, r1 of its span ahead), a change to lane 2 just begun and
       no press possible now. The capsule's edge reaches RightSide's inner face (x 5.1) 0.74 of a step on: under the rails' top less 0.4 radius
       (22.7) a stumble, over it clean, alive either way */
    { float s0[20] = {2, 0, 0, 3.7f, 0, 0, 0, 0, 250, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, T = 0.27f / (250.0f / 140.0f), r1; int n = 0, nok = 0;
      for (r1 = 64; r1 >= 20; r1 -= 4) { float rp[4] = {1, 0, 0, 0}, yc = rampY(r1 - (5.1f - 0.2f) / (20.0f / T * 0.05f) * 12.5f); int want = yc < 22.7f;
        rp[1] = r1 - 97.8f; rp[2] = r1;
        st = padN(s0, 20); st[3] = rampY(r1); st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = 0.01f * T; st[27] = T; st[28] = 0; st[29] = 2; st[11] = 0; st[55] = 1; st[56] = 1; memset(work, 0, 2 << 20);
        plan(0, 0, rp, 1, 0, 0, st, work); ok = out[1] >= 200 && out[47] == want; n++; nok += ok;
        printf("rail sweep: own ramp, %2.0f of it ahead, y %.1f (%.1f at the rail): alive %d stum %d (want %d) cause %d/%d  %s\n", r1, st[3], yc, out[1], out[47], want, out[44], out[46], ok ? "ok" : "FAIL"); }
      if (nok != n) bad += n - nok;
      /* 9. leaving the ramp sideways in the air: over the rails clean (40, 30, 26), through them (20) a stumble */
      { float rc[4] = {1, -40.0f, 57.8f, 0}, ys[4] = {40, 30, 26, 20};
        for (k = 0; k < 4; k++) { st = padN(s0, 20); st[3] = ys[k]; st[4] = 60; st[5] = 1; st[21] = 1.5f; st[52] = T; st[26] = 0.1f * T; st[27] = T; st[28] = 0; st[29] = 2; memset(work, 0, 2 << 20);
          plan(0, 0, rc, 1, 0, 0, st, work); ok = k < 3 ? out[1] >= 200 && out[47] == 0 : out[47] >= 1;
          printf("rail off the ramp sideways in the air, y %.0f: alive %d stum %d cause %d/%d  %s\n", ys[k], out[1], out[47], out[44], out[46], ok ? "ok" : "FAIL"); if (!ok) bad++; } }
      /* 10. from the ground onto the very start of the next lane's lead-in (2 into its span, the surface still at the ground): no hit (RAMPSD) */
      { float rg[4] = {1, -2.0f, 95.8f, 0};
        for (c = 0; c < 2; c++) { st = padN(s0, 20); st[3] = 0.2f; st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = (c ? 0.3f : 0.01f) * T; st[27] = T; st[28] = 1; st[29] = 1; st[11] = 0; memset(work, 0, 2 << 20);
          plan(0, 0, rg, 1, 0, 0, st, work); ok = out[1] >= 200 && out[47] == 0;
          printf("rail from the ground onto the start of the next lane's ramp (phase %.2f): alive %d stum %d cause %d/%d  %s\n", c ? 0.3 : 0.01, out[1], out[47], out[44], out[46], ok ? "ok" : "FAIL"); if (!ok) bad++; } }
      /* 11. two ramps in neighbouring lanes, the other one 30 earlier, so that their rails stand side by side in z (a pattern of about one snap
         in five of the corpora): a change from the own ramp (lane 1, on its surface; 0.15 of it done, no press now: both rails within the first step) towards the other meets the own rail first, one side hit
         with the change cancelled, as f84690; the other ramp's rail stands behind it (x 9.7..12.9 against 7.1..10.3) and is not met. Charging
         both made two stumbles of it: cause 128 */
      /* fw: a wall far past the horizon, so that the plan runs its whole length past the ramps' ends (the replay scenes carry one) */
      { const float fw[8] = {-40, 40, -0.4f, 200, 3000, 3010, 0, 0};
      for (c = 0; c < 2; c++) for (r1 = 64; r1 >= 56; r1 -= 4) { int tl = c ? 0 : 2; float rp2[8] = {1, r1 - 97.8f, r1, 0, (float)tl, r1 - 30 - 97.8f, r1 - 30, 0};
        st = padN(s0, 20); st[0] = tl; st[3] = rampY(r1); st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = 0.15f * T; st[27] = T; st[28] = 0; st[29] = tl; st[11] = 0; st[55] = 1; st[56] = 1; memset(work, 0, 2 << 20);
        plan(fw, 1, rp2, 2, 0, 0, st, work); ok = out[1] >= 200 && out[47] == 1;
        printf("rail two ramps side by side, from lane 1 to %d, %2.0f of the own one ahead, y %.1f: alive %d stum %d cause %d/%d  %s\n", tl, r1, st[3], out[1], out[47], out[44], out[46], ok ? "ok" : "FAIL"); if (!ok) bad++; }
      /* 12. falling sideways onto a ramp's rail (lane 1 to 0, a third of it done, no press now, vy -60, the lane-0 ramp at its top beside the
         runner, rails z -20..40): the feet go under the top less 0.4 radius in the first step while the capsule is over the rail's strip, a
         contact whatever the height they reached its side at. It was skipped when they were over the top right then and the rail, around the
         capsule in the next step, was no new contact: from 24 the runner fell through it to die under the ramp (cause 32), from 25 and 26 it
         passed clean. A stumble (onto the rail's top, then the side of the ramp's body: the change cancelled). The passive run with the change
         just begun (scene_air_over_rail, every step without a press) gave from y 27 cause 32 where 26 stumbled; it stumbles now from 24 to 29 */
      { float rc[4] = {0, -57.8f, 40, 0};
        for (k = 24; k <= 26; k++) { st = padN(s0, 20); st[0] = 0; st[3] = (float)k; st[4] = -60; st[5] = 1; st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = 0.33f * T; st[27] = T; st[28] = 0; st[29] = 0; st[11] = 0; st[55] = 1; st[56] = 1; memset(work, 0, 2 << 20);
          plan(fw, 1, rc, 1, 0, 0, st, work); ok = out[1] >= 200 && out[47] == 1;
          printf("rail falling sideways onto RightSide, y %d: alive %d stum %d cause %d/%d  %s\n", k, out[1], out[47], out[44], out[46], ok ? "ok" : "FAIL"); if (!ok) bad++; } }
      /* 13. into a ramp's side under its surface on the ground (a change from lane 2 to lane 1 half done, no press now; the lane-1 ramp's
         lead-in capsule beside the runner, its rails not yet): the axis crosses into RAMPLW in the first step with the surface there at 8.1,
         short by more than 4: no support (the crossing check), and the check under a ramp finds the crash at the step's end (cause 32; board
         audit G, f151071). Without either the runner runs on through it. On the ground the lift is out of reach here (short by 6.68 against
         LowerImpactHeight 6.48 of the collider) and not taken at all (15.); out of the air short by up to that it is the lift of f471451 (6.) */
      { float rq[4] = {1, -23.0f, 74.8f, 0};
        st = padN(s0, 20); st[0] = 2; st[3] = 0.2f; st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = 0.5f * T; st[27] = T; st[28] = 1; st[29] = 1; st[11] = 0; st[55] = 1; st[56] = 1; memset(work, 0, 2 << 20);
        plan(fw, 1, rq, 1, 0, 0, st, work); ok = out[1] < 1 && (out[46] & 32);
        printf("rail into the lead-in's side under its surface on the ground: alive %d stum %d cause %d/%d  %s\n", out[1], out[47], out[44], out[46], ok ? "ok" : "FAIL"); if (!ok) bad++; }
      /* 14. into the side of a ramp's body over its rails' top (kind 4, planner.c RAMPTE): from lane 2 towards the ramp's lane 1 in the air at
         y 25 / 26 (a change just begun, no press now), the ramp's end 28..40 ahead: the feet pass over RightSide (23.5) and meet the body's side
         at x 8.5 under its surface (29.4), a side impact in the game (|normal.x| > 0.5, as Top's side in the near dumps). Unchecked, the runner ran
         through the body clean (the check under a ramp keeps to RAMPHW there and the crossing check reads the surface at the step's end, gone
         where the ramp ends inside the step); before the rails it was cause 32. The change 0.4 done (x 12), so that the edge reaches the face in
         the first step, before any turn-back. Over 13 (cD at 250) before Top's end a cancel, back to lane 2 at x 10.5; nearer, the back zone: a
         stumble only, the change goes on (x 5.4, lane 1), not set on the body's top (it was 29.4, landed through its side) */
      { int x;
        for (x = 66; x <= 86; x += 4) for (c = 25; c <= 26; c++) { float rb[4] = {1, 0, 0, 0}; int back = x >= 78; rb[1] = -(float)x; rb[2] = 97.8f - x;
          st = padN(s0, 20); st[0] = 2; st[3] = (float)c; st[4] = 0; st[5] = 1; st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = 0.4f * T; st[27] = T; st[28] = 1; st[29] = 1; st[11] = 0; st[55] = 1; st[56] = 1; memset(work, 0, 2 << 20);
          plan(fw, 1, rb, 1, 0, 0, st, work); ok = out[1] >= 200 && out[47] == 1 && out[34] == 1 && (back ? pr[6] == 1 && pr[3] == 1 : pr[6] == 2 && pr[2] > 10.4f);
          printf("rail into the body's side over the rails, its end %4.1f ahead, y %d: alive %d stum %d cause %d/%d, a step on x %.2f lane %.0f y %.2f air %.0f (%s)  %s\n", 97.8f - x, c, out[1], out[47], out[44], out[46], pr[2], pr[6], pr[0], pr[3], back ? "back zone" : "cancel", ok ? "ok" : "FAIL"); if (!ok) bad++; } } } }
    /* 15. the check under a ramp in a lane with no ramp (rw -1000) is the fall through the world, out to RAMPHW + the radius: with RAMPLW
       there a runner left between two lanes by a change turned back every step fell on alive (y -1031 and lower), and such plans won the
       beam (real snaps of the run of 2026-12-11: L / R on every step from 3.1..3.9 s on). No run of 4 or more alternating L / R presses on
       consecutive steps */
    { static const char *vd[3] = { "stumplan.f664377", "stumplan.f664383", "stumplan.f875475" };
      for (k = 0; k < 3; k++) { int i, run = 1, mx = 0; if (!rlLoad(vd[k])) { bad++; continue; } rlPlan();
        for (i = 0; i < out[3]; i++) { int a = out[6 + i * 2], alt = i > 0 && out[5 + i * 2] == out[3 + i * 2] + 1 && (a == 1 || a == 2) && out[4 + i * 2] == 3 - a;
            run = alt ? run + 1 : (a == 1 || a == 2); if (run > mx) mx = run; }
        ok = mx < 4;
        printf("rail %-22s between two lanes, no ramp: act %c alive %d, longest L/R zigzag %d  %s  plan:", vd[k], AN[out[0]], out[1], mx, ok ? "ok" : "FAIL");
        for (i = 0; i < out[3] && i < 16; i++) printf(" %c@%.2f", AN[out[6 + i * 2]], out[5 + i * 2] * 0.05);
        printf("\n"); if (!ok) bad++; } }
    /* 16. no lift from the ground (planner.c, the crossing check: the lift of f471451 is out of the air only, one observation): surprise.f13893
       of the live run (tests/replay_cases_live1.txt), a change from the ground into the next lane's lead-in under its surface, stays dead as
       logged and with the live margins (taken from the ground it lived with a stumble, BETTER in replay, which the game never showed: the bot
       did not press there and died on Train_Static_3) */
    { static const char *gl[2] = { "surprise.f13893.now", "surprise.f13893.prev" };
      for (k = 0; k < 4; k++) { if (live1Case(gl[k & 1], rlSt, rlBx, rlRp, rlCn, rlCin, &rlNb, &rlNr, &rlNc, &rlNcin) != 1) { printf("rail %s: case not read  FAIL\n", gl[k & 1]); bad++; continue; }
        rlSt[54] = 0; if (k >= 2) { rlSt[55] = 1; rlSt[56] = 1; } rlPlan(); ok = out[1] < 200;
        printf("rail %-22s %-6s no lift from the ground: alive %d stum %d cause %d/%d  %s\n", gl[k & 1], k >= 2 ? "live" : "logged", out[1], out[47], out[44], out[46], ok ? "ok" : "FAIL"); if (!ok) bad++; } }
    /* 17. into the lead-in's side under its surface on the ground as its rails' front comes up (13. a step later): a change from lane 2 to
       lane 1 0.4..0.6 done, no press now, the rails' front 5..14 ahead. Each dies in the first step, cause 32 (where the front arrives with the
       capsule over RightSide's strip moving inwards it is the rail's front, PROVISIONAL; else the check under the ramp). Any rail contact used
       to turn that check off until the next press (eh): the front corner met by a capsule already within the rail's inner face, moving away
       from it, left the runner at y 0.2 inside the ramp, alive (0.4: 14 ahead, 0.5: 10, 11, 0.6: 6, 7; dz 29/30 against
       28/31); only a back-zone hit into the ramp from outside does (planner.c EHSLIDE). And the lead-in's side under RAILT is behind the rail,
       not the body's face over it (kind 4, h4 > RAILT): taken as that, 0.4 at 5..14 ahead cancelled at 10.5 alive */
    { float s0[20] = {2, 0, 0, 3.7f, 0, 0, 0, 0, 250, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, T = 0.27f / (250.0f / 140.0f), p; int d, n = 0, nok = 0; const float fw[8] = {-40, 40, -0.4f, 200, 3000, 3010, 0, 0};
      for (p = 0.4f; p < 0.65f; p += 0.1f) for (d = 5; d <= 14; d++) { float rq[4] = {1, 0, 0, 0}; rq[1] = d - 37.9f; rq[2] = d + 59.9f;
        st = padN(s0, 20); st[0] = 2; st[3] = 0.2f; st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = p * T; st[27] = T; st[28] = 1; st[29] = 1; st[11] = 0; st[55] = 1; st[56] = 1; memset(work, 0, 2 << 20);
        plan(fw, 1, rq, 1, 0, 0, st, work); ok = out[1] < 1 && (out[46] & 32); n++; nok += ok;
        if (!ok) printf("rail into the lead-in's side as the rails' front comes up, %.1f done, the front %d ahead: alive %d stum %d cause %d/%d  FAIL\n", p, d, out[1], out[47], out[44], out[46]); }
      printf("rail into the lead-in's side as the rails' front comes up (0.4..0.6 done, the front 5..14 ahead): %d of %d die in the first step, cause 32  %s\n", nok, n, nok == n ? "ok" : "FAIL");
      if (nok != n) bad += n - nok; }
    /* 18. the gates of kind 4 (the body's side over the rails' top), test 14's scene: (a) the feet over the body's surface (y 31..35, 29.4 there)
       land on its top, no hit (hitKind's round-bottom rule; without the gate a side stumble and, 24..32 before the end, a cancel back to lane 2);
       (b) the contact past Top's end (the end 1..4 ahead, the feet over the rails): nothing there to hit (without RAMPTE a stumble);
       (c) from further out (0.3 done, x 14) at y 18..22, under the rails' top: the capsule stops at the rail's outer face first, cancelled back
       to x 12.3, not at the body's face behind it (10.5; without the earliest-contact rule the body took the hit) */
    { float s0[20] = {2, 0, 0, 3.7f, 0, 0, 0, 0, 250, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, T = 0.27f / (250.0f / 140.0f); int x, n = 0, nok = 0; const float fw[8] = {-40, 40, -0.4f, 200, 3000, 3010, 0, 0};
      for (k = 0; k < 3; k++) for (x = 0; x < 6; x++) for (c = 0; c < 3; c++) { float rb[4] = {1, 0, 0, 0}, end, y, p; const char *what;
        if (k == 0) { end = 31.8f - 4 * x; y = 31.0f + 2 * c; p = 0.4f; what = "feet over the body's surface: lands"; }
        else if (k == 1) { if (x >= 4 || c >= 2) continue; end = 0.8f + x; y = 25.0f + c; p = 0.4f; what = "past Top's end: no hit"; }
        else { end = 36.8f - 4 * x; y = 18.0f + 2 * c; p = 0.3f; what = "the rail before the body: cancelled at the rail"; }
        rb[1] = end - 97.8f; rb[2] = end;
        st = padN(s0, 20); st[0] = 2; st[3] = y; st[4] = 0; st[5] = 1; st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = p * T; st[27] = T; st[28] = 1; st[29] = 1; st[11] = 0; st[55] = 1; st[56] = 1; memset(work, 0, 2 << 20);
        plan(fw, 1, rb, 1, 0, 0, st, work);
        ok = out[1] >= 200 && out[34] == 1 && (k < 2 ? out[47] == 0 && pr[6] == 1 : out[47] == 1 && pr[6] == 2 && pr[2] > 12.2f); n++; nok += ok;
        printf("rail kind-4 gate, %s: end %4.1f ahead, y %.0f: alive %d stum %d cause %d/%d, a step on x %.2f lane %.0f y %.2f air %.0f  %s\n", what, end, y, out[1], out[47], out[44], out[46], pr[2], pr[6], pr[0], pr[3], ok ? "ok" : "FAIL"); }
      if (nok != n) bad += n - nok; }
    /* 19. the root right after a back-zone side hit on RightSide from outside, on the ground: x 12.3 (the rail's outer face + the radius), the
       change into the ramp's lane going on, the stumble window open (st[37] 2, st[38] 4.9), the end 20..52 ahead (the surface over the axis
       10..23). With the game's EntityHitThisMove on no box (st[71] & 4) the rail is taken as hit with EHSLIDE (planner.c, the root's eh): the
       capsule held at the face, the check under the ramp off as after that hit inside a plan: alive, no second stumble (without EHSLIDE at the
       root cause 32). With no hit read (st[71] 3) the rail is a new side hit in the open window: cause 128 */
    { float s0[20] = {2, 0, 0, 3.7f, 0, 0, 0, 0, 250, 200, 89.44f, 0, 0.05f, 90, 0, 0, 99}, T = 0.27f / (250.0f / 140.0f); int e, f; const float fw[8] = {-40, 40, -0.4f, 200, 3000, 3010, 0, 0};
      for (e = 20; e <= 52; e += 16) for (f = 0; f < 2; f++) { float rb[4] = {1, 0, 0, 0}; rb[1] = e - 97.8f; rb[2] = (float)e;
        st = padN(s0, 20); st[0] = 2; st[3] = 0.2f; st[21] = 1.5f; st[22] = 0; st[52] = T; st[26] = 0.385f * T; st[27] = T; st[28] = 1; st[29] = 1; st[11] = 0; st[55] = 1; st[56] = 1;
        st[37] = 2; st[38] = 4.9f; st[71] = f ? 7 : 3; memset(work, 0, 2 << 20);
        plan(fw, 1, rb, 1, 0, 0, st, work); ok = f ? out[1] >= 200 && out[47] == 0 : out[1] < 1 && (out[46] & 128);
        printf("rail root after a back-zone side hit on the ground, the end %d ahead, st[71] %d: alive %d stum %d cause %d/%d  %s\n", e, f ? 7 : 3, out[1], out[47], out[44], out[46], ok ? "ok" : "FAIL"); if (!ok) bad++; } }
    memset(work, 0, 2 << 20);
    return bad;
}
/* roof-end forks (report R7): of two paths to the same state the dedup keeps the fork-clear one (planner.c, the merge). forkplan.f9650 lost its
   clear route (D@0.50 D@1.10 U@1.30 U@2.30 U@4.50) to a caught branch's roof bonus 0.5 higher and planned through a dead-branch fork (out[48] 1):
   as logged and with the live margins it must live without a dead-branch fork or a stumble */
static int forks(void) {
    static float st[ST_MAX], bx[1024 * 8], rp[64 * 4], cn[1024 * 16], cin[260];
    static const char *nm = "forkplan.f9650";
    int c, i, bad = 0, nb, nr, nc, ncin, *out = (int *)work;
    for (c = 0; c < 2; c++) {
        if (live1Case(nm, st, bx, rp, cn, cin, &nb, &nr, &nc, &ncin) != 1) { printf("fork %s: case not read  FAIL\n", nm); bad++; continue; }
        if (c) { st[55] = 1; st[56] = 1; }
        st[54] = 0; memset(work, 0, 2 << 20); if (ncin) memcpy(work + (1 << 20), cin, ncin * sizeof(float)); plan(bx, nb, rp, nr, cn, nc, st, work);
        printf("fork %s %-6s alive=%-3d fork=%d stum=%d  %s  plan:", nm, c ? "live" : "logged", out[1], out[48], out[47], out[1] >= 200 && !out[48] && !out[47] ? "ok" : "FAIL");
        for (i = 0; i < out[3]; i++) printf(" %c@%.2f", AN[out[6 + i * 2]], out[5 + i * 2] * 0.05);
        printf("\n");
        if (!(out[1] >= 200 && !out[48] && !out[47])) bad++;
    }
    return bad;
}
int main() {
    work = calloc(1, 2 << 20);
    { /* no-pickups mode: a row of coins in our lane, a far wall so the world is known */
      float sa[24] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99}; float cn[20 * 4]; int i;
      float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 900, 1000, 0, 0};
      for (i = 0; i < 20; i++) { cn[i * 4] = 1; cn[i * 4 + 1] = 3; cn[i * 4 + 2] = 100 + i * 15; cn[i * 4 + 3] = 0; }
      runc("coins in own lane, normal mode", b, 1, cn, 20, sa);
      sa[20] = 1; runc("coins in own lane, NO PICKUPS", b, 1, cn, 20, sa);
      for (i = 0; i < 20; i++) { cn[i * 4] = i % 3; cn[i * 4 + 3] = (i % 3 - 1) * 20.0f; cn[i * 4 + 2] = 150 + (i / 3) * 3; }
      runc("coins across all lanes, NO PICKUPS", b, 1, cn, 20, sa);
      sa[20] = 2; runc("same, pickups as a cost (fallback)", b, 1, cn, 20, sa);
      /* coins along all three lanes at running height (too long to jump), open track: only the line between two lanes is free */
      { float c2[60 * 4]; int n2 = 0, l; for (l = 0; l < 3; l++) for (i = 0; i < 20; i++) { c2[n2 * 4] = l; c2[n2 * 4 + 1] = 3; c2[n2 * 4 + 2] = 150 + i * 15; c2[n2 * 4 + 3] = (l - 1) * 20.0f; n2++; }
        sa[20] = 1; sa[8] = 150; runc("coin rows in all lanes, NO PICKUPS (between lanes)", b, 1, c2, 60, sa); sa[21] = -1; runc("same, turning back not allowed", b, 1, c2, 60, sa); } }
    { /* Magnet (st[72], format 73): plain coins leave the plan. With a line of coins in the next lane and a power-up in ours, the
         plan must be the one with no plain coins at all (same first action, score and presses) */
      float sm[24] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99}; float cn[21 * 4]; int i, a[64], n, ok;
      float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 900, 1000, 0, 0}, *p;
      for (i = 0; i < 20; i++) { cn[i * 4] = 2; cn[i * 4 + 1] = 3; cn[i * 4 + 2] = 100 + i * 15; cn[i * 4 + 3] = 20; }
      cn[80] = 1 + 8; cn[81] = 7; cn[82] = 200; cn[83] = 0;
      int *out = (int *)work;
      p = padN(sm, 24); p[72] = 1; memset(work, 0, 2 << 20); plan(b, 1, 0, 0, cn, 21, p, work); n = 5 + 2 * out[3]; for (i = 0; i < n && i < 64; i++) a[i] = out[i];
      p = padN(sm, 24); memset(work, 0, 2 << 20); plan(b, 1, 0, 0, cn + 80, 1, p, work); ok = 1; for (i = 0; i < n && i < 64; i++) if (a[i] != out[i]) ok = 0;
      printf("magnet: coins worth nothing        act=%c score=%.1f  %s\n", AN[a[0]], a[4] / 10.0, ok ? "ok" : "FAIL");
      p = padN(sm, 24); memset(work, 0, 2 << 20); plan(b, 1, 0, 0, cn, 21, p, work);
      printf("magnet off: same coins             act=%c score=%.1f  %s\n", AN[out[0]], out[4] / 10.0, out[4] > a[4] ? "ok" : "FAIL");
      if (!ok || !(out[4] > a[4])) { printf("magnet check FAILED\n"); return 1; }
      /* bare (st[73], format 74): no goals. The same coins and power-up on an open track: nothing is pressed and the passive run answers (out[32] 0);
         with the train in our lane a beam runs (out[2] > 1) and its plan is the one with no cn at all */
      { int ok2;
        p = padN(sm, 24); p[73] = 1; memset(work, 0, 2 << 20); plan(b, 0, 0, 0, cn, 21, p, work); ok = out[0] == 0 && out[3] == 0 && out[32] == 0 && out[1] >= 200;
        printf("bare: nothing to do, coins around   act=%c presses=%d passes=%d  %s\n", AN[out[0]], out[3], out[32], ok ? "ok" : "FAIL");
        p = padN(sm, 24); p[73] = 1; memset(work, 0, 2 << 20); plan(b, 1, 0, 0, cn, 21, p, work); n = 5 + 2 * out[3]; for (i = 0; i < n && i < 64; i++) a[i] = out[i];
        ok2 = out[2] > 1 && out[3] >= 1 && out[1] >= 200;
        p = padN(sm, 24); p[73] = 1; memset(work, 0, 2 << 20); plan(b, 1, 0, 0, 0, 0, p, work); for (i = 0; i < n && i < 64; i++) if (a[i] != out[i]) ok2 = 0;
        printf("bare: a train ahead, coins around   act=%c presses=%d passes=%d score=%.1f  %s\n", AN[a[0]], a[3], out[32], a[4] / 10.0, ok2 ? "ok" : "FAIL");
        if (!ok || !ok2) { printf("bare check FAILED\n"); return 1; } } }
    /* lane lc ldir y vy air dive roll speed grav v0 canAct dt */
    float st[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99};
    { float b[] = {-9.4f, 9.4f, -0.4f, 11.6f, 300, 302, 0, 0}; run("jump blocker @300", b, 1, 0, 0, st); }
    { float b[] = {-9.4f, 9.4f, -0.4f, 11.6f, 30, 32, 0, 0}; run("jump blocker @30 (now: too late to jump, corner stumble)", b, 1, 0, 0, st); }
    { float b[] = {-9.7f, 9.7f, 10.4f, 29.2f, 200, 202, 0, 0}; run("roll bar @200", b, 1, 0, 0, st); }
    { float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 250, 600, 0, 0}; run("train lane0 @250", b, 1, 0, 0, st); }
    { float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 250, 600, 0, 0, 11.5f, 28.5f, 1.2f, 29.2f, -50, 100, 0, 0, -28.5f, -11.5f, 1.2f, 29.2f, 100, 700, 0, 0}; run("train ahead, R clears at 100", b, 3, 0, 0, st); }
    { float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 250, 600, 0, 0, 11.5f, 28.5f, 1.2f, 29.2f, -50, 2000, 0, 0, -28.5f, -11.5f, 1.2f, 29.2f, -50, 2000, 0, 0}; run("boxed in (must die @~1.2s)", b, 3, 0, 0, st); }
    { float b[] = {11.5f, 28.5f, 1.2f, 29.2f, 300, 900, 0, 0}; float r[] = {2, 200, 300, 0}; run("ramp in lane 1 (should go R)", b, 1, r, 1, st); }
    { float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 150, 500, 0, 0}; float r[] = {1, 50, 150, 0}; run("ramp own lane -> roof", b, 1, r, 1, st); }
    { float s2[20] = {1, 0, 0, 29.2f, 0, 0, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99};
      float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, -100, 120, 0, 0, 11.5f, 28.5f, 1.2f, 29.2f, 200, 700, 0, 0}; run("roof ends, roof in lane 1 ahead", b, 2, 0, 0, s2);
      float b2[] = {-8.5f, 8.5f, 1.2f, 29.2f, -100, 120, 0, 0, -8.5f, 8.5f, 1.2f, 29.2f, 190, 700, 0, 0}; run("roof gap 70 same lane", b2, 2, 0, 0, s2);
      float b3[] = {-8.5f, 8.5f, 1.2f, 29.2f, -100, 120, 0, 0, 11.5f, 28.5f, 1.2f, 29.2f, 400, 900, 150, 0}; run("roof ends, MOVING roof lane 1", b3, 2, 0, 0, s2);
      float b4[] = {-8.5f, 8.5f, 1.2f, 29.2f, -100, 120, 0, 0, -9.7f, 9.7f, -0.4f, 11.6f, 225, 227, 0, 0}; run("roof ends, blocker at landing", b4, 2, 0, 0, s2); }
    { float b[200 * 8]; int n = 0, i; srand(3);
      for (i = 0; i < 150; i++) { int l = rand() % 3 - 1; float z = 100 + (rand() % 1900); int k = rand() % 3; float len = k == 0 ? 2 : 60 + rand() % 200;
        b[n * 8] = l * 20 - 8.5f; b[n * 8 + 1] = l * 20 + 8.5f; b[n * 8 + 2] = k == 0 ? (rand() % 2 ? -0.4f : 10.4f) : 1.2f; b[n * 8 + 3] = k == 0 ? (b[n * 8 + 2] < 0 ? 11.6f : 29.2f) : 29.2f; b[n * 8 + 4] = z; b[n * 8 + 5] = z + len; b[n * 8 + 6] = 0; b[n * 8 + 7] = 0; n++; }
      run("random dense world (timing)", b, n, 0, 0, st); }
    { float s3[20] = {1, 0, 0, 28.3f, -18, 1, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 2, 0, 99};
      float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 60, 400, 0, 0, 11.5f, 28.5f, 1.2f, 29.2f, -50, 400, 0, 0, -28.5f, -11.5f, 1.2f, 29.2f, -50, 400, 0, 0}; run("just off roof edge, forgiving jump", b, 3, 0, 0, s3); }
    { float s4[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 200, 200, 122.47f, 1, 0.05f, 90, 0, 0, 99};
      float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 150, 600, 0, 0, 11.5f, 28.5f, 1.2f, 29.2f, 150, 600, 0, 0, -28.5f, -11.5f, 1.2f, 29.2f, 150, 600, 0, 0}; run("sneakers: trains in all lanes", b, 3, 0, 0, s4); }
    { float s5[20] = {1, 0, 0, 8.5f, -80, 1, 0, 0, 164, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99};
      float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, 64, 400, 0, 0}; float r[] = {1, -29.2f, 68.6f, 0}; run("falling onto a ramp (logged f2307)", b, 1, r, 1, s5); }
    { float s6[20] = {1, 0, 0, 29.2f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99};
      float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, -100, 600, 0, 0, -30, 30, 38.9f, 53.9f, 300, 425, 0, 0, 11.1f, 63, -2, 48, 300, 425, 0, 0, -63, -10.8f, -2, 48, 300, 425, 0, 0}; run("roof runs into gate (roll under lintel)", b, 4, 0, 0, s6);
      float s7[20] = {2, 0, 0, 29.2f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99};
      float b2[] = {11.5f, 28.5f, 1.2f, 29.2f, -100, 200, 0, 0, -8.5f, 8.5f, 1.2f, 29.2f, -100, 600, 0, 0, -30, 30, 38.9f, 53.9f, 300, 425, 0, 0, 11.1f, 63, -2, 48, 300, 425, 0, 0, -63, -10.8f, -2, 48, 300, 425, 0, 0}; run("side roof, gate open in lane 0 w/ train", b2, 5, 0, 0, s7); }
    { float s8[20] = {0, 0, 0, 33.6f, -107, 1, 1, 10, 198, 200, 89.44f, 1, 0.05f, 100, 0, 0, 99};
      float b[] = {-28.5f, -11.5f, 1.2f, 29.2f, 19, 200, 150, 0}; run("dive onto moving train front (LowerFrontal stumble since C3)", b, 1, 0, 0, s8);
      float b2[] = {-28.5f, -11.5f, 1.2f, 29.2f, 4, 200, 150, 0}; run("same, front arrives early (lands)", b2, 1, 0, 0, s8); }
    { float s9[20] = {1, 0, 0, 29.2f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99};
      /* roofs A (lane 0) and B (lane 1) run into a wall above roof level 6.4 s ahead. Lane -1 ground is free, but a side
         wall separates it from lane 0 from z 400 on: the only survivors left the roof within 1.6 s and then ran low for 5 s. */
      float b[] = {-8.5f, 8.5f, 1.2f, 29.2f, -100, 2100, 0, 0, 11.5f, 28.5f, 1.2f, 29.2f, 100, 2100, 0, 0, -30, 30, 31, 60, 1600, 1620, 0, 0, -11.5f, -8.5f, 0, 60, 400, 1620, 0, 0}; run("roof route is a dead end (must leave early)", b, 4, 0, 0, s9); }
    { float sa[20] = {2, 0, 0, 0.2f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 87, 0, 0, 99};
      float b[] = {11, 29, 3.3f, 8.3f, 300, 480, 0, 0, -29, -11, 3.3f, 8.3f, 300, 480, 0, 0, -8.5f, 8.5f, 1.2f, 29.2f, 100, 700, 0, 0}; run("platform ahead, train in mid lane", b, 3, 0, 0, sa);
      float sb[20] = {2, 0, 0, 8.3f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 87, 0, 0, 99};
      float b2[] = {11, 29, 3.3f, 8.3f, -50, 130, 0, 0, -29, -11, 3.3f, 8.3f, -50, 130, 0, 0}; run("running on a platform", b2, 2, 0, 0, sb);
      float sc[20] = {2, 0, 0, 39.5f, -130, 1, 1, 10, 250, 200, 122.47f, 1, 0.05f, 87, 0, 0, 99};
      float b3[] = {11, 29, 3.3f, 8.3f, 96, 276, 0, 0, -29, -11, 3.3f, 8.3f, 96, 276, 0, 0}; run("diving, platform 96 ahead (died f22275)", b3, 2, 0, 0, sc);
      float sd[20] = {2, 0, 0, 0.2f, 0, 0, 0, 12, 250, 200, 122.47f, 1, 0.05f, 87, 0, 0, 99};
      float b4[] = {11, 29, 3.3f, 8.3f, 17, 197, 0, 0, -29, -11, 3.3f, 8.3f, 17, 197, 0, 0}; run("landed 17 before platform (jumps onto it since C3)", b4, 2, 0, 0, sd);
      float se[20] = {2, 0, 0, 29.2f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 87, 0, 0, 99};
      float b5[] = {11.5f, 28.5f, 1.2f, 29.2f, -100, 120, 0, 0, 11, 29, 3.3f, 8.3f, 220, 400, 0, 0, -29, -11, 3.3f, 8.3f, 220, 400, 0, 0}; run("roof ends, platform after it", b5, 3, 0, 0, se); }
    { int bad = guards(); if (bad) { printf("%d guard check(s) FAILED\n", bad); return 1; } }
    { int bad = boardCalls(); if (bad) { printf("%d board call scenario(s) FAILED\n", bad); return 1; } }
    { int bad = zigzags(); if (bad) { printf("%d zigzag scenario(s) FAILED\n", bad); return 1; } }
    { int bad = ehits(); if (bad) { printf("%d EntityHitThisMove scenario(s) FAILED\n", bad); return 1; } }
    { int bad = rails(); if (bad) { printf("%d ramp rail scenario(s) FAILED\n", bad); return 1; } }
    { int bad = forks(); if (bad) { printf("%d roof-end fork scenario(s) FAILED\n", bad); return 1; } }
#ifdef PLANNER_CHECK
    { extern int planner_check_fail; if (planner_check_fail) { printf("PLANNER_CHECK: %d moves the prefilter would refuse reached the hash FAILED\n", planner_check_fail); return 1; } printf("prefilter in step with the filters: ok\n"); }
#endif
    return 0;
}