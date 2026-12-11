/* Layout of the planner's state vector st (see planner.c, "st:") and what a recorded snap lacks.
   The length of a logged st is its format version: snaps logged before st grew carry fewer fields. Replaying them, the
   missing fields get the values below, which must mean "not known" to the planner (it then keeps its old behaviour).
   When st grows: raise ST_MAX, add the new fields' "not known" values here, and raise ST_N in bot.ts to match. */
#ifndef ST_FORMAT_H
#define ST_FORMAT_H
#define ST_MAX 74   /* 0 lane 1 lc 2 ldir 3 y 4 vy 5 air 6 dive 7 roll 8 speed 9 grav 10 v0 11 canAct 12 dt 13 diveV 14 forgiving steps left (any airborne state)
                     15 phase in the fitted sneakers table (old snaps; 0 since the curve tables, cin) 16 steps since lane change 17 its dir 18 sneakers steps 19 normal v0 20 no-pickups
                     21 min travel before a turn-back 22 travel so far 23 coin pickup half-width (logged; the planner takes cn's own sizes, format 68)
                     -- format 52: read from the game's objects, 0 = not read (the planner keeps its own number) --
                     24 frame time, median of the last 32 (SubwayTime.DeltaTime) 25 time scale
                     26 lane change: elapsed s 27 its duration s (0 = none) 28 source, lane units 29 target lane (as [0])
                     30 forgiving-jump window, frames 31 jump disallowed now 32 jump count 33 jump limit 34 air jump height
                     35 jump curve override: 2 set, 1 none 36 dive speed of the config 37 stumble state + 1 38 stumble window left, s
                     39 capsule top over the feet standing (height + skin) 40 capsule radius 41 capsule skin width 42 the same as [39], rolling
                     43 forward speed target 44 elapsed run time 45 speed curve: start 46 end 47 time to reach it
                     48 super sneakers left, s 49 custom jump flags (1 no double tap, 2 fast dive, 4 no jump, 8 user jump, 16 = read)
                     50 input (1 = read, 2 run paused, 4 AllowInput off) 51 roll, whole steps low (RollDuration if the config ends rolls by it, else the measured clip)
                     -- format 54 --
                     52 duration of a lane change begun now, s 53 the last three frames, s (logged only)
                     -- format 55 --
                     54 the search's time budget, ms (0 = none; replays and tests run without one)
                     -- format 57: the margins (0 = as before: one step, no frame margin) --
                     55 steps of slack wanted before an obstacle (2 after a lost frame and while no board can be called)
                     56 1 = one frame of margin in z and y on top (marks only)
                     -- format 63: the outcome of a hit (planner.c hitKind; 0 = not read: the dumped config's values) --
                     57 stumble window of the Default group, s (StumbleConfig.Duration) 58 UpperImpactMinHeight 59 LowerImpactHeightRatioThreshold
                     60 CornerImpactRegionWidth 61 CornerImpactRegionDepthMin 62 CornerImpactRegionDepthMax (CharacterMotorConfig +0x6c..+0x7c)
                     -- format 64 --
                     63 a cancelled lane change, s a lane (CancelLaneChanging's literal 0.5, read from the code; 0 = not read: 0.5)
                     -- format 66: the speed ramp (planner.c, exS) --
                     64 where the ramp ends, Min + clamp(curve(1), 0, 1) * (Max - Min) (MaxSpeed abilities +0x74 when not accelerating, and in snaps before this pass; 0 = not read: the planner takes the linear ramp of [44..47]) 65 the slope of the forward speed target now, u/s^2 (0 = not accelerating)
                     -- format 68: pickups (planner.c, PICK) --
                     66 floats per item in cn (7: lane y z x, train _speed, collider half-height, half-width; 0 = 4, the older items)
                     67 abilities ColliderHeight (the pickup ray starts at half of it; 0 = not read: the config's 9)
                     -- format 70: StickToGround (planner.c, skipZ) --
                     68 config.SkipHolesLookaheadDistance (+0x20) 69 flags: 1 = read (else the planner takes 4 and "on"), 2 config.StickToGround (+0x1c),
                        4 the lane change in progress began on a ramp (LaneStateInfo.StartedOnRamp, motor+0x130)
                     -- format 72: EntityHitThisMove (LaneStateInfo, motor+0x128; planner.c, eh) --
                     70 the box (index in bx + 1) on whose collider's GameObject sits the entity the game ignores side and corner hits of until the
                        next accepted lane-change press (0 = none, not read, or no such box in bx) 71 flags: 1 = read, 2 the field is set, 4 set but no box in bx (logged only)
                     -- format 73 --
                     72 1 = the Magnet power is active (status 1): plain coins are left out of the plan, power-ups and tokens stay (0 = not active or not read)
                     -- format 74 --
                     73 1 = bare: survival only, the plan has no goals (cn is not read: no coins, power-ups, tokens, no no-pickups mode; the roof bonus stays: BARE_ROOF in planner.c, it keeps plans off dead-branch roof-end forks). 0 = the normal mode */
static const float ST_DEF[ST_MAX] = { 0 };   /* defaults for fields at index >= the logged length (only ever used from ST_V0 on): all 0, which every field from 24 on reads as "not read" */
#define ST_V0 24  /* the oldest format replayed: snaps of the run of 2026-12-09 */
/* copies a logged st into a full-length one, padding what an older format lacks */
static inline int st_pad(float *dst, const float *src, int n) {
    int i; if (n < ST_V0 || n > ST_MAX) return -1;
    for (i = 0; i < ST_MAX; i++) dst[i] = i < n ? src[i] : ST_DEF[i];
    return 0;
}
#endif
