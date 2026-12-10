
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include "tests/st_format.h"
#include "tests/boardcall_snaps.h"
int plan(const float *bx, int nb, const float *rp, int nr, const float *cn, int nc, const float *st, char *work);
static char *work; static const char *AN = ".LRUD";
/* the scenarios below give the first 20 (run) or 24 (runc) fields of st (the layout of tests/st_format.h); the planner reads all ST_N: the rest is "not known" */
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
   today; printed, but does not fail the run until fixed (then it prints FIXED: drop it from the list). */
enum { FALSE_CALL, REAL_HIT };
static const struct { int f, expect, knownFail; const char *why; } BC_EXPECT[] = {
    { 43572, FALSE_CALL, 1, "D: low barrier mid-jump, height not interpolated (13.50 vs 13.6)" },
    { 46059, FALSE_CALL, 1, "F: sideways pass checked over the whole step during a lane change" },
    { 48114, FALSE_CALL, 1, "C/F: side hit judged by x over the whole step, turn-back lagged in the game" },
    { 57522, FALSE_CALL, 1, "E: ceiling raise only in CustomJumping (bot.ts); the snap carries the unraised ceiling" },
    { 73587, REAL_HIT, 0, "B: turn-back modelled too fast (the bot's error was earlier)" },
    { 76284, FALSE_CALL, 1, "D: dive onto a train nose too strict (short by about 1.3)" },
    { 105657, REAL_HIT, 0, "C: stands on the old lane's roof to the end of the step" },
    { 124782, FALSE_CALL, 1, "B/F/H: zig-zag past a standing train, a close pass" },
    { 133182, REAL_HIT, 0, "C: phantom landing of a dive on a roof end" },
    { 134952, REAL_HIT, 0, "A: cpf() does not copy cv" },
    { 151071, REAL_HIT, 0, "G: ramp not support during a lane change" },
    { 185931, REAL_HIT, 0, "C: dive moves y before yPrev is taken" },
    { 186336, FALSE_CALL, 1, "B/F/H: feint before a train, a close pass" },
    { 193365, FALSE_CALL, 1, "D: pogo take-off, roof with fE < mg taken as an obstacle" },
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
        ok = BC_EXPECT[e].expect == FALSE_CALL ? out[1] >= 60 : out[1] < 10;   /* a real hit has to read "no way out" as the board call does (alive < 10, bot.ts) */
        printf("board call f%-6d %-10s alive=%-3d (logged %d) cause=%-3d/%-3d %-10s %s  plan:", c->f, BC_EXPECT[e].expect == FALSE_CALL ? "false" : "real hit", out[1], c->logged, out[44], out[46],
               ok ? (BC_EXPECT[e].knownFail ? "FIXED" : "ok") : (BC_EXPECT[e].knownFail ? "KNOWN-FAIL" : "FAIL"), BC_EXPECT[e].why);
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
    /* no budget: never stopped; a budget of 1 us stops at the first step check (only where the planner has a clock: arm64) */
    st = padN(s, 20); plan(cs[2].b, 1, 0, 0, 0, 0, st, work);
    if (out[31] || out[32] < 1 || out[32] > 2) { printf("guard: no budget, yet out[31]=%d out[32]=%d FAILED\n", out[31], out[32]); bad++; }
    stFull[54] = 0.001f; plan(cs[2].b, 1, 0, 0, 0, 0, stFull, work); stFull[54] = 0;
    if (out[33] >= 0) { int ok = out[31] == 1 && out[32] == 1 && out[1] >= 1; printf("guard: budget 1us: cut at step %d, passes %d, alive %d, %d us  %s\n", out[31], out[32], out[1], out[33], ok ? "ok" : "FAILED"); if (!ok) bad++; }
    else printf("guard: no clock on this target, budget not tested\n");
    /* the cause of a dead end (out[44..46]): falling under a tunnel roof that only the head margin reaches is DK_HEAD (8) and nothing else
       (the bot calls no board for it); a wall across all lanes is not */
    { float sc[20] = {1, 0, 0, 60.7f, -20, 1, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99}, roof[8] = {-30, 30, 70, 92, -50, 600, 0, 0}, wall[8] = {-30, 30, 1.2f, 29.2f, 12, 300, 0, 0}; int ok;
      st = padN(sc, 20); plan(roof, 1, 0, 0, 0, 0, st, work); ok = out[1] < 10 && out[44] == 8 && out[45] > 0 && out[46] == 8;
      printf("guard: cause under a ceiling: alive %d cause %d n %d best %d  %s\n", out[1], out[44], out[45], out[46], ok ? "ok" : "FAILED"); if (!ok) bad++;
      st = padN(s, 20); plan(wall, 1, 0, 0, 0, 0, st, work); ok = out[1] < 10 && (out[44] & 1) && !(out[44] & 8) && out[46];
      printf("guard: cause at a wall: alive %d cause %d n %d best %d  %s\n", out[1], out[44], out[45], out[46], ok ? "ok" : "FAILED"); if (!ok) bad++;
      /* an overhead bar across all lanes still ahead, no press possible: its front arrives, a frontal hit and not a ceiling (no board skip) */
      { float zs[3] = {2, 6, 10}; int k; for (k = 0; k < 3; k++) { float bar[8] = {-30, 30, 10.4f, 29.2f, zs[k], zs[k] + 2, 0, 0};
          st = padN(s, 20); st[11] = 0; plan(bar, 1, 0, 0, 0, 0, st, work); ok = out[1] < 10 && out[44] && !(out[44] & 8) && !(out[46] & 8);
          printf("guard: cause at an overhead bar @%.0f, no press: alive %d cause %d best %d  %s\n", zs[k], out[1], out[44], out[46], ok ? "ok" : "FAILED"); if (!ok) bad++; } }
      st = padN(s, 20); plan(cs[3].b, 1, 0, 0, 0, 0, st, work); ok = out[1] >= 200 && out[44] == 0 && out[45] == 0;
      printf("guard: no cause on a way that does not end: cause %d  %s\n", out[44], ok ? "ok" : "FAILED"); if (!ok) bad++; }
    /* the margins (st[55], st[56]) only mark steps: the same scenarios live as long with two steps of slack and the frame margin, and the
       plan that has to pass a train's front close (a press at the last step) counts at least as many marked steps */
    for (i = 0; i < 3; i++) { int a1, t1, a2, t2, ok, *hdr = (int *)(work + 256);
      st = padN(s, 20); plan(cs[i].b, 1, 0, 0, 0, 0, st, work); a1 = out[1]; t1 = hdr[3];
      st = padN(s, 20); st[55] = 2; st[56] = 1; plan(cs[i].b, 1, 0, 0, 0, 0, st, work); a2 = out[1]; t2 = hdr[3]; ok = a1 == a2 && t2 >= t1;
      printf("guard: margins on %-18s alive %d -> %d, marked steps %d -> %d  %s\n", cs[i].n, a1, a2, t1, t2, ok ? "ok" : "FAILED"); if (!ok) bad++; }
    { float b[40 * 8]; int k; for (k = 0; k < 40; k++) { float x = (k % 3 - 1) * 20.0f; b[k * 8] = x - 1; b[k * 8 + 1] = x + 1; b[k * 8 + 2] = -0.4f; b[k * 8 + 3] = 1; b[k * 8 + 4] = 500 + k * 0.1f; b[k * 8 + 5] = 501 + k * 0.1f; b[k * 8 + 6] = 0; b[k * 8 + 7] = 0; }
      st = padN(s, 20); plan(b, 40, 0, 0, 0, 0, st, work);
      if (out[30] <= 0) { printf("guard: 40 boxes in one step, LCAP drops not counted FAILED\n"); bad++; } else printf("guard: LCAP drops counted: %d ok\n", out[30]); }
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
    /* lane lc ldir y vy air dive roll speed grav v0 canAct dt */
    float st[20] = {1, 0, 0, 0.2f, 0, 0, 0, 0, 200, 200, 89.44f, 1, 0.05f, 90, 0, 0, 99};
    { float b[] = {-9.4f, 9.4f, -0.4f, 11.6f, 300, 302, 0, 0}; run("jump blocker @300", b, 1, 0, 0, st); }
    { float b[] = {-9.4f, 9.4f, -0.4f, 11.6f, 30, 32, 0, 0}; run("jump blocker @30 (now)", b, 1, 0, 0, st); }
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
      float b[] = {-28.5f, -11.5f, 1.2f, 29.2f, 19, 200, 150, 0}; run("dive onto moving train front (must die)", b, 1, 0, 0, s8);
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
      float b4[] = {11, 29, 3.3f, 8.3f, 17, 197, 0, 0, -29, -11, 3.3f, 8.3f, 17, 197, 0, 0}; run("landed 17 before platform (too late, dies)", b4, 2, 0, 0, sd);
      float se[20] = {2, 0, 0, 29.2f, 0, 0, 0, 0, 250, 200, 89.44f, 1, 0.05f, 87, 0, 0, 99};
      float b5[] = {11.5f, 28.5f, 1.2f, 29.2f, -100, 120, 0, 0, 11, 29, 3.3f, 8.3f, 220, 400, 0, 0, -29, -11, 3.3f, 8.3f, 220, 400, 0, 0}; run("roof ends, platform after it", b5, 3, 0, 0, se); }
    { int bad = guards(); if (bad) { printf("%d guard check(s) FAILED\n", bad); return 1; } }
    { int bad = boardCalls(); if (bad) { printf("%d board call scenario(s) FAILED\n", bad); return 1; } }
    return 0;
}