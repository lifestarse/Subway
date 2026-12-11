/* Offline replay of recorded planner inputs (tests/replay_cases.txt, made by tests/snaps.py from a bot log).
   Prints, per case, the first action, steps survived and the plan, so that a change to the planner can be checked
   against every state the bot actually met (replay.sh compares it with tests/replay_baseline.txt). No timing in the
   output: it has to be identical from run to run. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tests/st_format.h"
int plan(const float *bx, int nb, const float *rp, int nr, const float *cn, int nc, const float *st, char *work);
#define STEPS 200
static const char *AN = ".LRUD";
static int rd(float *v, int n) { int i; for (i = 0; i < n; i++) if (scanf("%f", &v[i]) != 1) return -1; return 0; }
int main(int argc, char **argv) {   /* optional arguments: st[55] (steps of slack) and st[56] (frame margin) forced on every case, to see what the margins change ("-" = as logged); a third: st[73] (bare) */
    char *work = malloc(2 << 20), name[256], line[256]; int nCase = 0, nDie = 0, nBoard = 0, nKnown = 0, nDiff = 0;
    /* sized to the bot's own limits (bot.ts: MAXB 700 boxes, MAXR 24 ramps, MAXC 500 coins of up to 16 floats) with room to spare */
    enum { NB = 1024, NR = 64, NC = 1024 };
    static float st[ST_MAX], sraw[256], bx[NB * 8], rp[NR * 4], cn[NC * 16], cin[260];
    while (scanf("%255s", name) == 1) {
        int logged, nst, nb, nr, nc, ncin, cs, *out = (int *)work, i;
        if (name[0] == '#') { if (!fgets(line, sizeof line, stdin)) break; while (!strchr(line, '\n') && fgets(line, sizeof line, stdin)) ; continue; }
        if (scanf("%d %d %d %d %d %d", &logged, &nst, &nb, &nr, &nc, &ncin) != 6 || nst < 0 || nb < 0 || nr < 0 || nc < 0 || ncin < 0) { fprintf(stderr, "bad case %s\n", name); return 2; }
        if (nst > 256 || rd(sraw, nst)) { fprintf(stderr, "bad case %s\n", name); return 2; }
        cs = nst > 66 && sraw[66] > 4.5f && sraw[66] < 16.5f ? (int)sraw[66] : 4;   /* floats per coin: st[66] (format 68), 4 before */
        if (nst < ST_V0 || nst > ST_MAX || nb > NB || nr > NR || nc > NC || ncin > 260) {   /* larger than this replay holds, or st of no known format (an empty stPrev): skipped with a warning, the rest still runs */
            float x; long k, nv = nb * 8L + nr * 4L + (long)nc * cs + ncin; for (k = 0; k < nv; k++) if (scanf("%f", &x) != 1) { fprintf(stderr, "bad case %s\n", name); return 2; }
            fprintf(stderr, "skipped %s: st %d boxes %d ramps %d coins %d curve %d outside the limits\n", name, nst, nb, nr, nc, ncin); continue; }
        if (rd(bx, nb * 8) || rd(rp, nr * 4) || rd(cn, nc * cs) || rd(cin, ncin)) { fprintf(stderr, "bad case %s\n", name); return 2; }
        if (st_pad(st, sraw, nst)) { fprintf(stderr, "%s: st has %d fields, format not known\n", name, nst); return 2; }
        if (argc > 1 && argv[1][0] != '-') st[55] = (float)atof(argv[1]);
        if (argc > 2 && argv[2][0] != '-') st[56] = (float)atof(argv[2]);
        if (argc > 3) st[73] = (float)atof(argv[3]);
        if (!getenv("REPLAY_KEEP_BUDGET")) st[54] = 0;   /* the game's time budget (format 55): a replay searches in full, so its result does not depend on the machine;
                                                            REPLAY_KEEP_BUDGET=1 keeps the logged budget (to see what the live cut changed; timing-dependent) */
        /* a fresh work buffer for every case: the planner must not depend on what the call before left in it. The jump
           curve lives at 1 MB (planner.c, cin: [0..129] the jump in progress, [130..259] the jump a press would start); snaps logged before
           either was recorded have none: cin[0] = 0 no curve, cin[130] = 0 the fitted table */
        memset(work, 0, 2 << 20); if (ncin) memcpy(work + (1 << 20), cin, ncin * sizeof(float));
        plan(bx, nb, rp, nr, cn, nc, st, work);
        nCase++; if (out[1] < STEPS) nDie++; if (out[1] < 10) nBoard++;
        if (logged >= 0) { nKnown++; if ((logged >= STEPS) != (out[1] >= STEPS)) nDiff++; }
        printf("%-28s act=%c alive=%-3d logged=%-3d score=%.1f cause=%d/%d stum=%d", name, AN[out[0]], out[1], logged, out[4] / 10.0, out[44], out[46], out[47]);
        if (out[48] > 0) printf(" fork=%d", out[48]);   /* out[48]: roof-end forks on the plan whose other branch died (report R7: no plan keeps both alive) */
        printf(" plan:");   /* cause: planner.c out[44] / out[46], DK_* of a dead end (8 = ceiling only: no board, 128 = a stumble in the window); stum: out[47], stumbles on the plan */
        for (i = 0; i < out[3]; i++) printf(" %c@%.2f", AN[out[6 + i * 2]], out[5 + i * 2] * 0.05);
        printf("\n");
    }
    printf("# cases %d  dies %d (under 10 steps: %d)  logged %d, ok/dies differs from the log in %d\n", nCase, nDie, nBoard, nKnown, nDiff);
#ifdef PLANNER_CHECK
    { extern int planner_check_fail; if (planner_check_fail) { fprintf(stderr, "PLANNER_CHECK: %d moves the prefilter would refuse reached the hash (planner.c prefilter out of step with the filters)\n", planner_check_fail); return 3; } }
#endif
    return 0;
}
