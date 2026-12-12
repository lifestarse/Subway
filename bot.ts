import "frida-il2cpp-bridge";

// Subway Surfers bot. Runs inside the game (Frida + IL2CPP): every frame it asks the physics engine for all
// obstacle colliders ahead (one OverlapBox query, world-space bounds), decides per lane what is a wall, what
// can be jumped or rolled, and feeds swipes into the game's own input controller.
// World scale: lanes at x = -20/0/20, run speed ~140 u/s, jump height 20, train roofs at y = 29.2.
function findClass(full: string): Il2Cpp.Class {
    for (const a of Il2Cpp.domain.assemblies) { const k = a.image.tryClass(full); if (k) return k; }
    throw new Error("class not found " + full);
}
const r1 = (n: number) => Math.round(n * 10) / 10;
// Math.Round of the game's lane code: a half goes to the even lane (Math.round takes it up)
const rne = (x: number) => { const n = Math.floor(x), f = x - n; return f > 0.5 ? n + 1 : f < 0.5 ? n : n + (n & 1); };
// TargetLane after a press against a lane change under way (ChangeLane's reversal branch 0x1f4953c..0x1f49890): Round(x / 20), plus the press's
// direction when Round(old SourceLanePosition) differs from it. src: +0x120 before the press, s: x / 20 as it is taken. A change turned back before
// the middle has Round(src) = its target, and so has every x on the way: the press is taken (the queue slot cleared) and the target stays
const revTarget = (src: number, s: number, d: number) => { const t = rne(s); return rne(src) !== t ? t + d : t; };
// a press in direction d against a change under way would give its own target again (bot.ts, holdK "noop"): chg, tl, src from LaneStateInfo, x the runner's
const lnNoopAt = (chg: number, tl: number, src: number, x: number, d: number) => chg !== 0 && tl >= -1 && tl <= 1 && (tl - src) * d < 0 && Math.abs(x - tl * 20) >= 0.01 && revTarget(src, x / 20, d) === tl;
// layer 10 = solid obstacles; layer 13 = trigger volumes, of which only bushes matter (they trip the runner)
// layer 21 = tunnel roofs (only a problem when a power-up throws us high into the air)
const OBST_MASK = (1 << 10) | (1 << 13) | (1 << 21);
import { PLANNER_SO, PLANNER_C, SENSE_SO } from "./planner_bin";

// Decisions come from planner.c: a physics simulation of the runner that searches the action sequences
// (left / right / jump / roll-dive) over the next 10 seconds and returns the one that survives, prefers train
// roofs and collects coins. It runs natively inside the game (Frida CModule), a few times every 0.05 s.
function b64(s: string): ArrayBuffer {
    const T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", n = Math.floor(s.length * 3 / 4) - (s.endsWith("==") ? 2 : s.endsWith("=") ? 1 : 0);
    const out = new Uint8Array(n); let o = 0;
    for (let i = 0; i < s.length; i += 4) {
        const a = T.indexOf(s[i]), b = T.indexOf(s[i + 1]), c = T.indexOf(s[i + 2]), d = T.indexOf(s[i + 3]);
        const v = (a << 18) | (b << 12) | ((c & 63) << 6) | (d & 63);
        if (o < n) out[o++] = (v >> 16) & 255; if (o < n) out[o++] = (v >> 8) & 255; if (o < n) out[o++] = v & 255;
    }
    return out.buffer as ArrayBuffer;
}

Il2Cpp.perform(() => {
    const Ctl = findClass("SYBO.RunnerCore.Character.CharacterAbstractInputController");
    const Physics = findClass("UnityEngine.Physics");
    const Vector3 = findClass("UnityEngine.Vector3");
    const InputAction = findClass("SYBO.Common.Input.InputAction");
    const ColliderK = findClass("UnityEngine.Collider");
    const ACT: any = { L: InputAction.field("Left").value, R: InputAction.field("Right").value, U: InputAction.field("Up").value, D: InputAction.field("Down").value };
    // The 6-argument overload with QueryTriggerInteraction.Collide (report W8): the 5-argument one hands on UseGlobal, i.e. the project's
    // Physics.queriesHitTriggers, and the layer-13 triggers would vanish with that setting. Falls back to it when the overload or the enum is missing
    let OverlapBox = Physics.method("OverlapBoxNonAlloc", 5), qti: any = null, qtiErr = "";
    try { const m6 = Physics.method("OverlapBoxNonAlloc", 6), v = findClass("UnityEngine.QueryTriggerInteraction").field("Collide").value; OverlapBox = m6; qti = v; } catch (e) { qtiErr = ("" + e).slice(0, 140); }
    const cMem = Memory.alloc(16), eMem = Memory.alloc(16), qMem = Memory.alloc(16);
    const cV: any = new (Il2Cpp as any).ValueType(cMem, Vector3.type), eV: any = new (Il2Cpp as any).ValueType(eMem, Vector3.type);
    const qV: any = new (Il2Cpp as any).ValueType(qMem, findClass("UnityEngine.Quaternion").type);
    qMem.writeFloat(0); qMem.add(4).writeFloat(0); qMem.add(8).writeFloat(0); qMem.add(12).writeFloat(1);

    // ---- native planner
    let cm: any = null, how = "";
    const SIG: any = ["pointer", "int", "pointer", "int", "pointer", "int", "pointer", "pointer"];
    let planFn: any = null;
    const ST_N = 74;   // floats in st: tests/st_format.h ST_MAX (the layout and its version are there)
    const selfTest = (fn: any) => {   // one blocker 300 ahead: must survive the full 10 s
        const b = Memory.alloc(64), s = Memory.alloc(ST_N * 4), w = Memory.alloc(2 << 20), sv = new Float32Array(ST_N);   // st in full length: the planner reads every field of the format
        b.writeByteArray(new Float32Array([-9.4, 9.4, -0.4, 11.6, 300, 302, 0, 0]).buffer as ArrayBuffer);
        sv.set([1, 0, 0, 0.2, 0, 0, 0, 0, 200, 200, 89.44, 1, 0.05, 90, 0]); s.writeByteArray(sv.buffer as ArrayBuffer);
        fn(b, 1, b, 0, b, 0, s, w);
        return w.add(4).readS32() === 200;
    };
    try {   // optimised build first, the in-process TinyCC build of the same source as fallback
        cm = new CModule(b64(PLANNER_SO)); planFn = new NativeFunction(cm.plan, "int", SIG);
        if (!selfTest(planFn)) throw new Error("self test"); how = "gcc -O2";
    } catch (e) { cm = new CModule(PLANNER_C); planFn = new NativeFunction(cm.plan, "int", SIG); how = "tcc (" + ("" + e).slice(0, 60) + "), selftest " + selfTest(planFn); }
    (globalThis as any).__plannerModule = cm;   // must stay referenced: a collected CModule unmaps its code
    const MAXB = 700, MAXC = 500, MAXR = 24, CNS = 7;   // CNS: floats per item in cn (st[66]): lane y z x, train _speed, collider half-height, half-width
    const snaps: any[] = []; let foN = 0, foAt = -999;
    // the planner input of the plan made on frame f or last before it (reject: the plan that pressed); none older than the 14 kept
    const snapAt = (f: number) => { for (let k = snaps.length - 1; k >= 0; k--) if (snaps[k].f <= f) return snaps[k]; return undefined; };
    const cinF = new Float32Array(260), curveCache: { [k: string]: Float32Array } = {}; let cjPend: any = null, cjChkN = 0, cjBadN = 0, ceilN = 0;
    // an AnimationCurve sampled once (65 Evaluate calls) and kept by its pointer; evC: linear between the samples
    const curveS = (p: NativePointer): Float32Array => { const key = p.toString(); let C = curveCache[key]; if (!C) { C = new Float32Array(65); const ev = new Il2Cpp.Object(p).method("Evaluate"); for (let k = 0; k <= 64; k++) C[k] = ev.invoke(k / 64) as number; curveCache[key] = C; } return C; };
    const evC = (C: Float32Array, p: number) => { if (p <= 0) return C[0]; if (p >= 1) return C[64]; const x = p * 64, k = Math.floor(x); return C[k] + (C[k + 1] - C[k]) * (x - k); };
    // a curve jump at the ends of the planner's steps (three frames each), frame by frame as CustomJumpingState.OnBeforeMovement 0x2028ef8 runs it: t += dt; while
    // t / T < 1, y = min(y0 + curve(t / T) * H, cap) and Velocity.y = (that - y) / dt (0x2029010); from the frame t / T >= 1 on only gravity (0x2028f84 -> ApplyGravity:
    // speed, then position). skip: frames before the jump starts. Ends with the step the curve ends in; out[oY + i] height, out[oV + i] speed, returns the steps
    const curveSteps = (C: Float32Array, H: number, T: number, y0: number, cap: number, t: number, y: number, vy: number, g: number, dF: number, skip: number, out: Float32Array, oY: number, oV: number): number => {
        let K = 0; for (let i = 0; i < 60; i++) { let over = false;
            for (let f = 0; f < 3; f++) { if (skip > 0) { skip--; continue; } t += dF; if (t < T) { const yn = Math.min(y0 + evC(C, t / T) * H, cap); vy = (yn - y) / dF; y = yn; } else { vy -= g * dF; y += vy * dF; over = true; } }
            out[oY + i] = y; out[oV + i] = vy; K = i + 1; if (over) break; }
        return K; };
    const bxMem = Memory.alloc(MAXB * 32), rpMem = Memory.alloc(MAXR * 16), cnMem = Memory.alloc(MAXC * CNS * 4), stMem = Memory.alloc(ST_N * 4), work = Memory.alloc(2 << 20), outMem = work, cinMem = work.add(1 << 20);   // cinMem: the jump curve for the planner (see planner.c, cin)
    const NOPICK = ["NOPICK=0"].join("").charCodeAt(7) === 49; let noPickFall = 0, minTravel = -2;   // play.py --no-pickups swaps this literal (same length: the bundle records each file's size)
    const BARE = ["BARE=0"].join("").charCodeAt(5) === 49;   // play.py --bare swaps this literal: survival only. The planner gets st[73] = 1 and no cn, coins and power-ups are not read at all (no coinstat / cmiss / flyover / pw), a flight keeps its lane
    const SENSE_MODE = ["SENSE_MODE=1"].join("").charCodeAt(11) - 48;   // the world-reading layer: 0 JS, 1 sense.so, 2 sense.so with the JS layer as a checked shadow (play.py --sense-mode=N swaps the literal)
    const bxF = new Float32Array(MAXB * 8), rpF = new Float32Array(MAXR * 4), cnF = new Float32Array(MAXC * CNS), stF = new Float32Array(ST_N);   // st: the layout and its version are in tests/st_format.h (ST_MAX)
    send({ kind: "planner", how, bare: BARE || undefined });

    // ---- world model: colliders ahead, cached by handle (static ones are re-read only now and then)
    type Ent = { n: string, L: number, ramp: boolean, skip: boolean, f: number, x0: number, x1: number, y0: number, y1: number, z0: number, z1: number, zero: boolean, go: Il2Cpp.Object };
    let frame = 0, nb = 0, nr = 0, nc = 0, maxAhead = 0;
    const bxGo: string[][] = [];   // per box in bxF: the GameObjects of its colliders (a merged platform has several), to find the box of EntityHitThisMove (st[70])
    const ARRN = 1500, arr = Il2Cpp.array<Il2Cpp.Object>(ColliderK, ARRN);
    // overflow guards (report 4.9): a full query array, MAXB boxes, the planner's full step lists (LCAP), MAXC coins. Each is logged
    // with a running count, at most every 300 frames per kind
    const ovfS: any = {};
    const ovfG = (what: string, info: any) => { const s = ovfS[what] || (ovfS[what] = { n: 0, at: -9999 }); s.n++; if (frame - s.at >= 300 || frame < s.at) { s.at = frame; info.kind = "ovf"; info.what = what; info.f = frame; info.n = s.n; send(info); } };
    // The array lives on the game's managed heap but is referenced only from this script, which the game's garbage
    // collector cannot see: unpinned, it is freed after a while and every OverlapBox then writes collider pointers into
    // whatever object took its place (game crashes minutes later, in unrelated game code). A pinned GC handle keeps it alive.
    const arrPin: number = Il2Cpp.exports.gcHandleNew(arr as any, 1) as number;
    function overlap(pz: number, zA: number, zB: number, mask: number): number {
        cMem.writeFloat(0); cMem.add(4).writeFloat(95); cMem.add(8).writeFloat(pz + (zA + zB) / 2);
        eMem.writeFloat(32); eMem.add(4).writeFloat(105); eMem.add(8).writeFloat((zB - zA) / 2);
        if (qti !== null) { try { return OverlapBox.invoke(cV, eV, arr, qV, mask, qti) as number; } catch (e) { qtiErr = ("" + e).slice(0, 140); qti = null; OverlapBox = Physics.method("OverlapBoxNonAlloc", 5);
            if (snHas6 && snF) { snHas6 = 0; try { snF.has6(snS, 0); } catch (e2) { snFail("sn_set_has6", e2); } } } }   // the C layer takes the 5-argument one too
        if (qtiErr) { lerr("OverlapBox6", qtiErr); qtiErr = ""; }
        return OverlapBox.invoke(cV, eV, arr, qV, mask) as number;
    }
    type Mt = { p: NativePointer, s: number, d: number, f: number, sh: number, ci?: number, gone?: boolean };   // sh: _showingGraphics (+0xd0) as of frame f; ci: a train of sense.so (sn_mt), gone: freed there
    type CoinIt = { l: number, y: number, z: number, x: number, m?: Mt | null, dr?: number, ds?: boolean, hy: number, hx: number, k?: string };   // k: the collider (sensecmp)
    type PwIt = { n: string, l: number, y: number, z: number, x: number, m?: Mt | null, dr?: number, ds?: boolean, hy: number, hx: number };
    const rampOf = (pn: string, name: string) => pn === "Rigidbody" || /Ramp/i.test(name), skipOf = (L: number, n: string) => L === 13 && !/bush|powerbox/i.test(n);
    const sendG = send, lerrG = (k: string, e: any) => lerr(k, e);
    // The JS world layer as a context: the main one (SENSE_MODE 0, nearDump, the fallback from sense.so) and in SENSE_MODE 2 a shadow that reads
    // the same world to check sense.so against (sensecmp). The shadow sends nothing, spends none of the main limits and writes no planner buffer
    function mkSJ(shadow: boolean, bxF: Float32Array, rpF: Float32Array, bxGo: string[][]) {
        const send = shadow ? (_m: any) => { } : sendG;
        const ovf = (what: string, info: any) => { if (!shadow) ovfG(what, info); };
        const lerr = (k: string, e: any) => { if (!shadow) lerrG(k, e); };
        const cache: { [k: string]: Ent } = {};
        const seen13: any = {};
        let nb = 0, nr = 0, maxAhead = 0, dropB = 0;
        // Near zone: every plan. Far zone: a few times a second, kept in a list (boxes stand in world space, moving trains' too).
        let farList: Ent[] = [], farAt = -999, tSense = 0;
        let bbadN = 0, bmoveN = 0; const rampSeen: any = {}, tagSeen: any = {};
        // items on a moving train (report W1): MovingTrain.Update 0x1f57c64 sets _pickups.localPosition = _pickupOffset (+0xc0) + forward * _distance (+0xcc) while
        // _showingGraphics (+0xd0) is set, _distance = _speed (+0xa8) * (train z - body z) (or it falls by ForwardSpeedTarget * dt * _speed): the item comes towards
        // us at _speed * v. Its z: the z read plus how far _distance moved since (memory reads, once a frame per train); the planner gets _speed (cn [4])
        const mtOf: { [k: string]: Mt } = {}; let mtType: any = null, mtChkN = 0;
        const mtDist = (m: Mt): number => { if (m.ci !== undefined) return pxDist(m); if (m.f !== frame) { m.f = frame; try { m.sh = m.p.add(0xd0).readU8(); if (m.sh) m.d = m.p.add(0xcc).readFloat(); } catch (e) { lerr("movingTrain", e); } } return m.d; };
        const mtOn = (m: Mt): boolean => { mtDist(m); return m.sh !== 0; };
        // MovingTrain.Update 0x1f57c64 moves the pickups (and _distance means anything for them) only while _showingGraphics is set: an item read while it
        // was off stands where it is (ds false), and its place once the train shows is not known (the bounds are read again then: senseCoins)
        const zNow = (c: { z: number, m?: Mt | null, dr?: number, ds?: boolean }): number => c.m && c.ds !== false ? c.z + mtDist(c.m) - (c.dr as number) : c.z;
        let gcipM: any = null;   // GameObject.GetComponentInParent(System.Type), looked up once
        // the train an item rides, asked once per item placed (a pooled item moves to another chunk only through a fresh entry)
        const mtFor = (ent: Ent): Mt | null => { try { if (!mtType) mtType = findClass("SYBO.Subway.MovingTrain").type.object;
                if (!gcipM) gcipM = ent.go.class.method("GetComponentInParent").overload("System.Type"); const mo = gcipM.bind(ent.go).invoke(mtType) as Il2Cpp.Object; if (!mo || mo.isNull()) return null;
                const k = mo.handle.toString(); let m = mtOf[k]; if (!m) { const p = mo.handle as NativePointer, s = p.add(0xa8).readFloat(); if (!(s >= 0 && s < 5)) { lerr("MovingTrain._speed", "read " + s); return null; } m = mtOf[k] = { p, s, d: 0, f: -1, sh: 0 }; send({ kind: "mtrain", n: ent.n, speed: f4(s), wagons: f4(p.add(0xac).readFloat()), dist: r1(p.add(0xcc).readFloat()), show: p.add(0xd0).readU8() }); }
                return m; } catch (e) { lerr("movingTrain", e); return null; } };
        // collider extents of an item by its name: a read from a pooled item is often not set yet (logged hy 0), the last good one of its kind stands in (0 = none yet)
        const extOf: { [k: string]: number[] } = {};
        type Coin = { x: number, y: number, z: number, w: number, n?: string, f?: number, m?: Mt | null, dr?: number, ds?: boolean, hy: number, hx: number };
        const coinCache: { [k: string]: Coin } = {};
        let staleN = 0, cposN = 0, cposBad = 0, offLaneN = 0, cextN = 0, coinHalfW = 0, ftN = 0, mtN = 0;
        const pwTrack: { [k: string]: PwIt } = {};
        const seenNm: any = {}; let probeTick = 0, c0Since = 0;
        let coinZ: CoinIt[] = [];
        function readBounds(c: Il2Cpp.Object, e: Ent) {
            const bd: any = c.method("get_bounds").invoke();
            const ce: any = bd.field("m_Center").value, ex: any = bd.field("m_Extents").value;
            const x = ce.field("x").value as number, y = ce.field("y").value as number, z = ce.field("z").value as number;
            const hx = ex.field("x").value as number, hy = ex.field("y").value as number, hz = ex.field("z").value as number;
            e.x0 = x - hx; e.x1 = x + hx; e.y0 = y - hy; e.y1 = y + hy; e.z0 = z - hz; e.z1 = z + hz; e.zero = hx === 0 && hz === 0; e.f = frame;
        }
        function entOf(c: Il2Cpp.Object): Ent {
            const key = c.handle.toString();
            let e = cache[key];
            if (!e) {
                const go = c.method("get_gameObject").invoke() as Il2Cpp.Object;
                const name = (go.method("get_name").invoke() as Il2Cpp.String).content || "";
                const par = (go.method("get_transform").invoke() as Il2Cpp.Object).method("get_parent").invoke() as Il2Cpp.Object;
                const pn = par.isNull() ? "" : ((par.method("get_name").invoke() as Il2Cpp.String).content || "");
                const L = go.method("get_layer").invoke() as number;
                e = cache[key] = { n: pn + "/" + name, L, ramp: rampOf(pn, name), /* no box is carried forward: 32 "Train_Moving" colliders tracked from 880 ahead until behind us never changed bounds or transform in world space (report W6). One that does move between two reads is logged (bmove) */ skip: skipOf(L, pn + "/" + name), f: -1, x0: 0, x1: 0, y0: 0, y1: 0, z0: 0, z1: 0, zero: false, go };
                nameEv(e.n, L, e.skip, e.ramp, go); objEv(e.n, go);
            }
            return e;
        }
        // events of a new name (layer 13 trigger, tag) and of a new object (falling / moving train), main context only; sense.so's name_cb / obj_cb call them too
        const nameEv = (n: string, L: number, skip: boolean, ramp: boolean, go: Il2Cpp.Object) => {
            if (shadow) return;
            // layer 13: what trips the runner is a StumbleTrigger on the object or above it (Trigger_OnCharacterEnter 0x1f5b394), the name is the
            // bot's stand-in (report W4). Whether the two agree is not known from the dump (no bush or powerbox met in the audited run), so the
            // component is looked up once per name and logged next to the name's verdict; the name still decides
            if (L === 13 && !seen13[n]) { seen13[n] = 1; let trig = -1;
                try { trig = (go.method("GetComponentInParent").overload("System.Type").invoke(findClass("SYBO.Subway.StumbleTrigger").type.object) as Il2Cpp.Object).isNull() ? 0 : 1; } catch (e2) { lerr("StumbleTrigger", e2); }
                send({ kind: "l13", n: n, skip: skip, trig, differs: trig >= 0 && (trig === 1) === skip }); }
            // the game knows a ramp by its tag (UpdateMovement 0x1f4a2a0: CompareTag on what the ramp rays hit), the bot by its name (report G8).
            // The tag's literal is not in the dump: once per name, the tag of every ramp and of anything else that carries one
            if (L !== 13 && !tagSeen[n]) { tagSeen[n] = 1; try { const tag = (go.method("get_tag").invoke() as Il2Cpp.String).content || ""; if (ramp || (tag && tag !== "Untagged")) send({ kind: "tag", n: n, L, tag, ramp: ramp }); } catch (e2) { lerr("tag", e2); } }
        };
        const objEv = (n: string, go: Il2Cpp.Object) => {
            if (shadow) return;
            // report W5: FallingTrain (+0xcc _fallHeight, +0xd0 _distanceFallen) is not modelled; the first few are logged with the game's own numbers
            if (ftN < 6 && /Falling/i.test(n)) { ftN++; try { const ft = go.method("GetComponentInParent").overload("System.Type").invoke(findClass("SYBO.Subway.FallingTrain").type.object) as Il2Cpp.Object;
                if (ft.isNull()) send({ kind: "ftrain", n: n, found: false }); else { const h = ft.handle as NativePointer; send({ kind: "ftrain", n: n, found: true, fallH: r1(h.add(0xcc).readFloat()), fallen: r1(h.add(0xd0).readFloat()) }); } } catch (e2) { send({ kind: "ftrain", n: n, err: ("" + e2).slice(0, 160) }); } }
            // moving trains: the game's own numbers for the first few (MovingTrain +0xa8 _speed, +0xac _wagons, +0xcc _distance), logged only
            if (mtN < 6 && /Train_Moving/i.test(n)) { mtN++; try { const mt = go.method("GetComponentInParent").overload("System.Type").invoke(findClass("SYBO.Subway.MovingTrain").type.object) as Il2Cpp.Object;
                if (mt.isNull()) send({ kind: "mtrain", n: n, found: false }); else { const h = mt.handle as NativePointer; send({ kind: "mtrain", n: n, found: true, speed: f4(h.add(0xa8).readFloat()), wagons: f4(h.add(0xac).readFloat()), dist: r1(h.add(0xcc).readFloat()) }); } } catch (e2) { send({ kind: "mtrain", n: n, err: ("" + e2).slice(0, 160) }); } }
        };
        // OverlapBoxNonAlloc returns at most the array's ARRN colliders: a full array means some were left out. The query is then split in
        // halves, down to an eighth of the range; a collider on a seam comes twice and the callers keep the first
        function overlapEach(pz: number, zA: number, zB: number, mask: number, what: string, fn: (c: Il2Cpp.Object) => void, depth = 0) {
            const n = overlap(pz, zA, zB, mask);
            if (n >= ARRN) { ovf("query", { q: what, z: [r1(zA), r1(zB)], depth, lost: depth >= 3 });
                if (depth < 3) { const zm = (zA + zB) / 2; overlapEach(pz, zA, zm, mask, what, fn, depth + 1); overlapEach(pz, zm, zB, mask, what, fn, depth + 1); return; } }
            for (let i = 0; i < n; i++) fn(arr.get(i));
        }
        function take(c: Il2Cpp.Object, pz: number): Ent | null {
            const e = entOf(c);
            if (e.skip) return null;
            if (e.f < 0 || e.z1 < pz - 45 || frame - e.f > (e.z0 - pz < 400 ? 45 : 150)) {
                const zc = (e.z0 + e.z1) / 2, yt = e.y1, had = e.f > 0;
                readBounds(c, e);
                // the same read gave garbage for most coins (zeros, 1e28): an obstacle read like that would be invisible until
                // its next read. The box query has just returned this collider, so its bounds must touch the queried space.
                let tries = 0;
                const inQ = () => e.x1 >= -34 && e.x0 <= 34 && e.y1 >= -12 && e.y0 <= 202 && e.z1 >= pz - 60 && e.z0 <= pz + 2700;
                while (!inQ() && tries < 2) { tries++; readBounds(c, e); }
                if (tries) {
                    if (bbadN++ < 60) send({ kind: "bbad", f: frame, n: e.n, tries, ok: inQ(), x: [r1(e.x0), r1(e.x1)], y: [r1(e.y0), r1(e.y1)], dz: [r1(e.z0 - pz), r1(e.z1 - pz)] });
                    if (!inQ()) { e.f = -1; return null; }
                }
                // boxes are taken as standing between reads. One that moved (report W5: FallingTrain drops at 45 * SpeedModifier, distance-reacting
                // blockers) is only logged so far: how often, and how far, is not known from the dump
                if (had && (Math.abs((e.z0 + e.z1) / 2 - zc) > 1 || Math.abs(e.y1 - yt) > 1) && bmoveN++ < 80) send({ kind: "bmove", f: frame, n: e.n, L: e.L, dzc: r1((e.z0 + e.z1) / 2 - zc), dy: r1(e.y1 - yt), y: [r1(e.y0), r1(e.y1)], dz: [r1(e.z0 - pz), r1(e.z1 - pz)] });
                if (e.ramp && !rampSeen[e.n]) { rampSeen[e.n] = 1; send({ kind: "rampb", n: e.n, x: [r1(e.x0), r1(e.x1)], y: [r1(e.y0), r1(e.y1)], len: r1(e.z1 - e.z0) }); }   // report G7: the ramp's own geometry, against the planner's 29.2 / 29 / 24 / 62 profile
            }
            return e.zero ? null : e;
        }
        function sense(pz: number, range: number) {
            const now = Date.now();
            const list: Ent[] = [];
            overlapEach(pz, -40, 360, OBST_MASK, "near", (c: Il2Cpp.Object) => { const e = take(c, pz); if (e && (e as any).seen !== frame) { (e as any).seen = frame; list.push(e); } });
            if (frame - farAt >= 24) {
                farAt = frame; farList = [];
                const inFar: any = {};
                overlapEach(pz, 340, range, OBST_MASK, "far", (c: Il2Cpp.Object) => { const e = take(c, pz), k = c.handle.toString(); if (e && !inFar[k]) { inFar[k] = 1; farList.push(e); } });
            }
            for (const e of farList) if ((e as any).seen !== frame) list.push(e);
            nb = 0; nr = 0; maxAhead = 0; dropB = 0;
            const rampParts: { l: number, z0: number, z1: number }[] = [];
            const plats: { x0: number, x1: number, y0: number, y1: number, z0: number, z1: number, go: string[] }[] = [];
            for (const e of list) {
                const z0 = e.z0 - pz, z1 = e.z1 - pz;
                if (z1 < -8 || e.x1 < -32 || e.x0 > 32) continue;
                if (e.ramp) { rampParts.push({ l: Math.max(-1, Math.min(1, Math.round((e.x0 + e.x1) / 40))), z0, z1 }); continue; }
                if (nb >= MAXB) { dropB++; continue; }
                // station platforms come as several boxes end to end: one box for the planner (the join looked like a wall and a gap)
                if (e.y1 > 5 && e.y1 < 20 && e.y0 < 5 && z1 - z0 > 60) { plats.push({ x0: e.x0, x1: e.x1, y0: e.y0, y1: e.y1, z0, z1, go: [e.go.handle.toString()] }); continue; }
                const o = nb * 8;
                bxF[o] = e.x0; bxF[o + 1] = e.x1; bxF[o + 2] = e.y0; bxF[o + 3] = e.y1; bxF[o + 4] = z0; bxF[o + 5] = z1; bxF[o + 6] = 0; bxF[o + 7] = 0; bxGo[nb] = [e.go.handle.toString()];
                nb++; if (z0 > maxAhead) maxAhead = z0;
            }
            plats.sort((a, b) => a.x0 - b.x0 || a.z0 - b.z0);
            for (let k = 0; k < plats.length; k++) {
                const p = plats[k];
                while (k + 1 < plats.length && Math.abs(plats[k + 1].x0 - p.x0) < 1 && Math.abs(plats[k + 1].y1 - p.y1) < 0.5 && plats[k + 1].z0 <= p.z1 + 2) { if (plats[k + 1].z1 > p.z1) p.z1 = plats[k + 1].z1; p.go.push(...plats[k + 1].go); k++; }
                if (nb >= MAXB) { dropB += plats.length - k; break; }
                const o = nb * 8;
                bxF[o] = p.x0; bxF[o + 1] = p.x1; bxF[o + 2] = p.y0; bxF[o + 3] = p.y1; bxF[o + 4] = p.z0; bxF[o + 5] = p.z1; bxF[o + 6] = 0; bxF[o + 7] = 0; bxGo[nb] = p.go;
                nb++; if (p.z0 > maxAhead) maxAhead = p.z0;
            }
            // ramps: the parts of one ramp (slope, side rails) merged into a span per lane. The span's z1 is the end of its side rails (LeftSide /
            // RightSide, the last 60 of it): the planner builds the rails as [z1 - 60, z1] (planner.c RAILLEN), so a ramp's span must not be split
            rampParts.sort((a, b) => a.z0 - b.z0);
            const open: any = {}, spans: { l: number, z0: number, z1: number }[] = [];
            for (const e of rampParts) {
                const cur = open[e.l];
                /* parts of one ramp overlap; two ramps in a row in one lane stand ~22 apart and must stay two spans
                   (merged into one, the first ramp vanished for the planner: "no way out" in front of a free ramp, died) */
                if (cur && e.z0 <= cur.z1 + 5) { if (e.z1 > cur.z1) cur.z1 = e.z1; }
                else if (spans.length < MAXR) { open[e.l] = { l: e.l, z0: e.z0, z1: e.z1 }; spans.push(open[e.l]); }
            }
            nr = spans.length;
            for (let k = 0; k < nr; k++) { rpF[k * 4] = spans[k].l + 1; rpF[k * 4 + 1] = spans[k].z0; rpF[k * 4 + 2] = spans[k].z1; rpF[k * 4 + 3] = 0; }
            if (!shadow) { bxMem.writeByteArray(bxF.buffer.slice(0, Math.max(1, nb) * 32) as ArrayBuffer);
                rpMem.writeByteArray(rpF.buffer.slice(0, Math.max(1, nr) * 16) as ArrayBuffer); }
            if (dropB) ovf("MAXB", { drop: dropB, kept: nb, far: r1(maxAhead) });
            tSense = Date.now() - now;
        }
        function senseCoins(pz: number, range: number) {
            coinZ = []; const seenK: any = {};
            overlapEach(pz, 0, range, 1 << 22, "coins", (c: Il2Cpp.Object) => {
                const key = c.handle.toString();
                if (seenK[key]) return; seenK[key] = 1;
                if (coinZ.length >= MAXC) { ovf("MAXC", { range: r1(range) }); return; }
                let e = coinCache[key];
                // coins are pooled objects: a cached position is only good while it lies inside the box that just returned the
                // collider, and not for long (seen: whole minutes with no coins at all until the cache was cleared by an origin reset)
                const zc0 = e ? zNow(e) : 0, stale = !!e && (zc0 > pz + range + 10 || Math.abs(e.x) > 33 || e.y < -12 || e.y > 202);
                if (stale && staleN++ < 30) send({ kind: "cstale", f: frame, n: e!.n, x: r1(e!.x), y: r1(e!.y), dz: r1(zc0 - pz), mt: e!.m ? f4(e!.m.s) : 0 });
                const fresh = !e || zc0 < pz - 5 || stale;
                if (fresh || frame - (e!.f || 0) > 120 || (e!.m && e!.ds === false && mtOn(e!.m))) {
                    const bnd: any = c.method("get_bounds").invoke(); const ce: any = bnd.field("m_Center").value;
                    if (cextN < 40) { try { const ex: any = bnd.field("m_Extents").value; const hx = ex.field("x").value as number, hy = ex.field("y").value as number, hz = ex.field("z").value as number; if (hx > 0.2 && hx < 8) { cextN++; if (hx > coinHalfW) coinHalfW = hx; if (cextN <= 6 || cextN === 40) send({ kind: "cext", f: frame, h: [r1(hx), r1(hy), r1(hz)], max: r1(coinHalfW) }); } } catch (e) { cextN = 99; send({ kind: "cext", err: ("" + e).slice(0, 120) }); } }
                    const ent = entOf(c);
                    // the bounds of a coin fresh from the pool are often not set yet (seen: x 0 y 0, x -1001233, 7e28): then the
                    // transform is asked, and a coin whose place is still unknown is left for the next look instead of being remembered wrong
                    let cx = ce.field("x").value as number, cy = ce.field("y").value as number, cz = ce.field("z").value as number;
                    const okPos = (x: number, y: number, z: number) => z > pz - 6 && z < pz + range + 10 && Math.abs(x) < 33 && y > 2 && y < 202;
                    if (!okPos(cx, cy, cz) || cposN < 25) {
                        const tp: any = (c.method("get_transform").invoke() as Il2Cpp.Object).method("get_position").invoke();
                        const tx = tp.field("x").value as number, ty = tp.field("y").value as number, tz = tp.field("z").value as number;
                        const bad = !okPos(cx, cy, cz);
                        if (cposN++ < 60 || (bad && cposBad++ < 40)) send({ kind: "cpos", f: frame, n: ent.n, bad, b: [r1(cx), r1(cy), r1(cz - pz)], t: [r1(tx), r1(ty), r1(tz - pz)] });
                        if (bad) { if (!okPos(tx, ty, tz)) { delete coinCache[key]; return; } cx = tx; cy = ty; cz = tz; }
                    }
                    if (Math.abs(cx - 20 * Math.round(cx / 20)) > 2.5 && offLaneN++ < 60) send({ kind: "coff", f: frame, n: ent.n, x: r1(cx), y: r1(cy), dz: r1(cz - pz) });
                    const nm = ent.n.split("/")[1] || ""; let hy = 0, hx = 0;
                    try { const ex: any = bnd.field("m_Extents").value; hy = ex.field("y").value as number; hx = ex.field("x").value as number; } catch (e2) { }
                    if (hy > 0.5 && hy < 40 && hx > 0.5 && hx < 15 && okPos(ce.field("x").value as number, ce.field("y").value as number, ce.field("z").value as number)) extOf[nm] = [hy, hx]; else if (extOf[nm]) [hy, hx] = extOf[nm]; else hy = hx = 0;
                    const m = fresh ? mtFor(ent) : e!.m || null;
                    if (m && !fresh && mtChkN < 40) { mtChkN++; send({ kind: "mtcoin", f: frame, s: f4(m.s), pred: r1(zc0 - pz), read: r1(cz - pz), d: r1(mtDist(m)) }); }   // the prediction against a fresh read (a mirrored chunk would move it the other way)
                    e = coinCache[key] = { f: frame, x: cx, y: cy, z: cz, w: /coin/i.test(ent.n) ? 0 : /Token/i.test(ent.n) ? 2 : 1, n: nm, m, dr: m ? mtDist(m) : 0, ds: m ? m.sh !== 0 : true, hy, hx };
                    const k2 = "22 " + ent.n;
                    if (!seenNm[k2]) { seenNm[k2] = 1; const ex: any = (c.method("get_bounds").invoke() as any).field("m_Extents").value; send({ kind: "nm", L: 22, n: ent.n, x: r1(e.x), y: r1(e.y), dz: r1(e.z - pz), hy: r1(ex.field("y").value as number) }); }
                }
                const zc = zNow(e), it = { l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)) + 8 * e.w, y: e.y, z: e.z, x: e.x, m: e.m, dr: e.dr, ds: e.ds, hy: e.hy, hx: e.hx, k: key };
                if (e.w && zc > pz + 5 && Math.abs(e.x) < 30 && Math.abs(e.y) < 200) { coinZ.unshift(it); if (zc - pz < 600) pwTrack[key] = { n: e.n || "", l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)), y: e.y, z: e.z, x: e.x, m: e.m, dr: e.dr, ds: e.ds, hy: e.hy, hx: e.hx }; }
                else if (zc > pz + 5 && Math.abs(e.x) < 30 && Math.abs(e.y) < 200 && coinZ.length < MAXC - 8) coinZ.push(it);
            });
        }
        // cn for the planner from coinZ (CNS floats an item), as the plan has always built it
        const cnFill = (pz: number, out: Float32Array): number => { let n = 0; for (const c of coinZ) { const dz = zNow(c) - pz; if (dz < 3) continue; const o = n * CNS; out[o] = c.l; out[o + 1] = c.y; out[o + 2] = dz; out[o + 3] = c.x; out[o + 4] = c.m && c.ds !== false && mtOn(c.m) ? c.m.s : 0; out[o + 5] = c.hy; out[o + 6] = c.hx; n++; } return n; };
        function probeNames(pz: number) {
            const n = overlap(pz, 0, 500, -1);
            for (let i = 0; i < n; i++) {
                const c = arr.get(i), e = entOf(c);
                if (e.L === 22) continue;
                const k2 = e.L + " " + e.n;
                if (seenNm[k2]) continue;
                seenNm[k2] = 1; readBounds(c, e);
                send({ kind: "nm", L: e.L, n: e.n, x: r1((e.x0 + e.x1) / 2), y: r1(e.y0) + ".." + r1(e.y1), dz: r1(e.z0 - pz) }); e.f = -1;
            }
        }
        function nearDump(pz: number): string[] {
            try {
                const n = overlap(pz, -40, 70, -1), out: string[] = [];
                for (let i = 0; i < n; i++) {
                    const c = arr.get(i), e = entOf(c);
                    if (e.L === 22) continue;
                    readBounds(c, e);
                    if (e.x1 - e.x0 < 100) out.push("L" + e.L + " " + e.n + " x" + r1(e.x0) + ".." + r1(e.x1) + " y" + r1(e.y0) + ".." + r1(e.y1) + " z" + r1(e.z0 - pz) + ".." + r1(e.z1 - pz));
                }
                return out;
            } catch (e) { return ["" + e]; }
        }
        // death (the run's frame count starts again) and the floating-origin shift (sh NaN: a jump the hook did not explain, everything dropped)
        const reset = () => { for (const k in cache) cache[k].f = -1; for (const k in coinCache) delete coinCache[k]; farList = []; farAt = -999; coinZ = []; mtN = 0; };
        const shift = (sh: number) => {
            if (sh === sh) { for (const k in cache) { cache[k].z0 += sh; cache[k].z1 += sh; } for (const k in coinCache) coinCache[k].z += sh; for (const k in pwTrack) pwTrack[k].z += sh; for (const c of coinZ) c.z += sh; }
            else { for (const k in cache) cache[k].f = -1; for (const k in coinCache) delete coinCache[k]; farList = []; farAt = -999; coinZ = []; } };
        return { sense, senseCoins, cnFill, nearDump, reset, shift, nameEv, objEv, zNow, mtOn, rampSeen, seenNm, pwTrack, bxF, rpF, bxGo,
            get nb() { return nb; }, get nr() { return nr; }, get maxAhead() { return maxAhead; }, get dropB() { return dropB; }, get tSense() { return tSense; },
            get farAt() { return farAt; }, set farAt(v: number) { farAt = v; },
            get coinZ() { return coinZ; }, set coinZ(v: CoinIt[]) { coinZ = v; },
            get cextN() { return cextN; }, set cextN(v: number) { cextN = v; },
            get coinHalfW() { return coinHalfW; }, set coinHalfW(v: number) { coinHalfW = v; } };
    }
    const SJmain = mkSJ(false, bxF, rpF, bxGo), zNow = SJmain.zNow;
    let SJshadow: ReturnType<typeof mkSJ> | null = null;   // SENSE_MODE 2 only
    let csSeen = 0, csGot = 0, csX = 0, csY = 0, csAt = 0, csMissN = 0;   // coinstat
    let csO = 0, csOGot = 0, csOX = 0, csOY = 0;   // the same for the coins in our own lane as we pass them (coinstat seenOwn, gotOwn, missXOwn, missYOwn; seen counts all three lanes)

    const AN = ".LRUD";
    let prevAlive = 200, prevNb = 0, prevLine = "", cutRun = 0; const prevBx = new Float32Array(MAXB * 8);
    const fmtBoxes = (f: Float32Array, n: number) => { const o: string[] = []; for (let i = 0; i < n && o.length < 40; i++) { const k = i * 8; if (f[k + 4] < 450) o.push("x" + r1(f[k]) + ".." + r1(f[k + 1]) + " y" + r1(f[k + 2]) + ".." + r1(f[k + 3]) + " z" + r1(f[k + 4]) + ".." + r1(f[k + 5]) + (f[k + 6] ? " w" + r1(f[k + 6]) : "")); } return o; };
    let stage = "", msS = 0, msC = 0, msP = 0, cfgLogged = false, diveV = 100, prevGrounded = true, sneakers = false, sneakJump = false, sneakOffAt = -99, sneakOnAt = -9999, lastTickF = -9, offEdgeAt = -99;
    let gfxH: NativePointer | null = null, gfxTried = false, rollFlag = false, flagRise = -999, rollEnd = -999, rollOddN = 0, rollClean = false, rollStuck = false, layersLogged = false, tsLogF = -9999, dtDevN = 0, gByN = 0, reviveF = -9999, revHooked = false; const rollClipS: number[] = []; let qStaleN = 0, prevStumP = 0, stumPlanN = 0; let lastDiveF = -999, fjDiffN = 0; let fastDiveLog = -9999, flyLcLen = -1, flyLcAt = -1, flyMode = 0, hsLandF = -1, hsLandAir = false, lowV = false; let flyHold = -99; let prevSt: number[] = [], prevRp: number[] = [], prevPz = 0; let lastLane = -999, lastDirA = 0, flyInfo = ""; let lastAct = -99, dead = false, line = "", msAcc = 0, msMax = 0, plans = 0, lastPz = 0, lastPx = 0, lastPy = 0, tgt = 0, rollStart = -99, prevState = "", planStr = "", alive = 0, coinTick = 0;
    const hist: string[] = [];
    // hoverboard as a last resort: the game's own double-tap handler, called when the planner sees no way out
    let lastKill = -9999, boardOn = false, boardAt = -9999, boardTry = -9999, boardDeaths = 0, pec: any = null, pecTried = -9999;
    // the board as the game has it (report 4.6): availability is read before a call, the result checked after it
    let boardOffF = -9999, boardFails = 0, boardsUsed = 0, boardSkipF = -9999, boardSkipWhy = "", walletN = -1, walletTried = -9999, walletF: any = null, walletP: NativePointer = NULL, psP: NativePointer = NULL, psOk = false;
    let lossF = -9999, dtfLast = 1 / 60, slackWas = 1, slackWhyWas = "";
    let dtSP = 0, dtFN = 0, prevForkP = 0, forkPlanN = 0;   // dtSP: the game's time since the last plan (report D1); dtFN: plans redone for it; prevForkP: out[48] of the last plan   // lossF: the last frame that ran well over the usual frame time (a lost frame)
    // ownF/ownMs: the last frame whose hook did heavy work (a plan, a heap scan) and how long the hook took. The game's next frame time includes it:
    // a long frame our own work explains is not an outside loss (no observe-only plan, no slack), it is only logged (slowplan.dtNext, guard.dtAfter);
    // the dt check (D1) still counts it: the runner moved that far whoever lost the time
    // lastFB: the last frame's own time by part (fb below), sent as slowframe on the next frame with that frame's dt; planFc: why the last plan was forced
    let lastFB: any = null, sfN = 0, planFc = "", usAcc = 0, usN = 0, usMax = 0, cjLaunchF = -99, flyPw = "", flyPwGot = "";
    let ownF = -9, ownMs = 0, ownLongN = 0, rejA = 0, rejF = -9999, rejWhy = "", rejStuck = false, holdN = 0, holdK: any = null, boardRetryOk = false;
    // Two of the checks HandleDoubleTap (0x1f53ea8) makes before it gives a board, read the way it reads them: _powerSystem (+0x48) CanDoubleTap
    // (MainPowerSystem +0x50, 0x22ba638) and the wallet (_walletModel +0x70, a lazy holder with its value at +0x20 per its getter 0x3586b5c)
    // GetCurrency(3) (0x3df96c0; HasCurrency 0x3df9d28 is "> 0"). With none left the game opens its not-enough-currency screen instead.
    // -1 = not read. Not read at all: the scene's flags +0xAE (boards allowed) / +0xAF (boards free), their object is not identified
    const boardPre = (): { canDT: number, boards: number } => {
        const r = { canDT: -1, boards: -1 }; if (!pec) return r;
        try { const h = pec.handle as NativePointer, ps = h.add(0x48).readPointer();
            if (!ps.isNull()) { if (!ps.equals(psP)) { psP = ps; psOk = new Il2Cpp.Object(ps).class.name === "MainPowerSystem"; if (!psOk) lerr("canDoubleTap", "pec+0x48 is " + new Il2Cpp.Object(ps).class.name); } if (psOk) r.canDT = ps.add(0x50).readU8() ? 1 : 0; }
            const lz = h.add(0x70).readPointer(), wm = lz.isNull() ? NULL : lz.add(0x20).readPointer();
            if (!wm.isNull()) { if (!wm.equals(walletP)) { walletP = wm; walletF = null; const o = new Il2Cpp.Object(wm);
                    if (o.class.name === "WalletModel") walletF = new NativeFunction(o.class.method("GetCurrency").virtualAddress, "int", ["pointer", "int", "pointer"]); else lerr("wallet", "pec+0x70 -> +0x20 is " + o.class.name); }
                if (walletF) r.boards = walletF(wm, 3, NULL) as number; } else lerr("wallet", "pec+0x70 -> +0x20 is null");
        } catch (e) { lerr("boardPre", e); }
        return r; };
    // ---- fault guards (logs/model-vs-game-20261210.md, section 4): halts, the check of every press, model drift, plans that only look
    let halt = false, haltN = 0, prevFz = NaN, zStill = 0, obsWhy = "", obsLast = "", forcePlan = "", lastCls = "g", pend: any = null, pred: any = null, predOld: any = null, slowPend: any = null, planF = -9, lastUF = -99;
    let confN = 0, rejN = 0, driftN = 0, driftFr = 0, driftQN = 0, zDriftN = 0, forcedN = 0, dtAfterMax = 0, uState = "", uStateF = 0, uStateZ = 0, mCJ: any = null, mCJp: NativePointer = NULL;
    const KNOWN_ST = /^(Running|Jumping|Falling|Rolling|Diving|CustomJumping|Flying)$/;   // the motor states the model has physics for
    // on the ground as the bot counts it, for the plan and the drift check alike: the game's Grounded, or on the track in Running with no vertical
    // speed (the motor now and then reports "not grounded" during a lane change, y 0.2: StickToGround is off then, 0x1f4b08c, and a frame without
    // a bottom contact drops the flag; the planner then took us for airborne, could not start a roll and kept putting it off until the bar: died)
    const onGround = (gr: boolean, st: string, y: number, vy: number) => gr || (st === "Running" && y < 0.6 && Math.abs(vy) < 2);
    // a press as it was sent: what to check it against and what to put back if the game did not take it
    const mkPend = (a: number, why: string, st0: string): any => ({ a, why, f: frame, st0, tgt0: tgt, rollEnd0: rollEnd, lastAct0: lastAct, lastLane0: lastLane, lastUF0: lastUF, lastDir0: lastDirA, flyHold0: flyHold, jc0: -1, dd0: -1, canJ: -1, tl: 0, q: 0, ln0: undefined as any, rv: 0 });
    const findPec = () => { const t0 = Date.now(); try { const arr = Il2Cpp.gc.choose(findClass("SYBO.Subway.PowerupEventController")); pec = arr.length ? arr[0] : null; send({ kind: "pec", f: frame, found: arr.length, ms: Date.now() - t0 }); } catch (e) { send({ kind: "err", e: "pec " + ("" + e).slice(0, 200) }); } return Date.now() - t0; };

    // ---- values the game itself uses (logs/model-vs-game-20261210.md, 5a). They are read from the game's objects; the number the
    // model had before stays only as the fallback of a read that failed, and every failed read is reported in the cfg event (errs).
    // Field offsets are those of the dump (logs/gamedump/classes.cs), getters are called only at a run's start and on a change.
    const live: any = { capAt: {}, errs: {}, dirty: false, cfgF: -9999, cfgJs: "", key: "", allowIn: true, noJump: false, stumSt: -1, boardCd: -1 };
    // the roll clip in frames, one value for the bot and the planner (report R1): RollDuration where the config ends rolls by it, else the
    // RollFinished clip as measured (live.rollClip, s); before the first measurement the logged fallback of 34 frames at 60 fps
    const rollLen = (d: number): number => live.rollDur > 0 ? live.rollDur / d : (live.rollClip > 0 ? live.rollClip : 34 / 60) / d;
    const lerr = (k: string, e: any) => { if (!live.errs[k]) { live.errs[k] = ("" + e).slice(0, 140); live.dirty = true; } };
    const f4 = (n: number) => Math.round(n * 10000) / 10000;
    // CharacterMotor._abilities (+0xb0; get_Abilities returns just this field): min/max over the active abilities, what the motor's physics asks
    let abilH: NativePointer = NULL, abilO: Il2Cpp.Object | null = null, mJH: any = null, mDS: any = null;
    const abilOf = (mh: NativePointer): Il2Cpp.Object | null => {
        const p = mh.add(0xb0).readPointer();
        if (!p.equals(abilH)) { abilH = p; abilO = null; mJH = mDS = null; live.dirty = true; if (!p.isNull()) { abilO = new Il2Cpp.Object(p); mJH = abilO.method("get_JumpHeight"); mDS = abilO.method("get_DiveSpeed"); } }
        return abilO; };
    // SubwayTime (static: +0x04 DeltaTime, +0x14 time scale, +0x18 frame count; from SubwayTime.Update): the frame time the motor integrates with
    let timeSF: NativePointer | null = null, timeDead = false, dtI = 0, dtCnt = 0; const dtRing = new Float32Array(32);
    // CharacterInfo of our runner (+0x28 motor, +0x30 CharacterStumble, +0x98 CharacterPower): one heap scan, repeated only while not found
    let ciH: NativePointer | null = null, ciTried = -9999, ciTries = 0; const pwName: { [k: string]: string } = {};
    const findCi = (mh: NativePointer) => { ciTried = frame; ciTries++; const t0 = Date.now(); ciH = null;
        try { for (const o of Il2Cpp.gc.choose(findClass("SYBO.Subway.CharacterInfo"))) if ((o.handle as NativePointer).add(0x28).readPointer().equals(mh)) { ciH = o.handle as NativePointer; break; } if (!ciH) lerr("CharacterInfo", "none holds our motor"); } catch (e) { lerr("CharacterInfo", e); }
        send({ kind: "ci", f: frame, ok: !!ciH, ms: Date.now() - t0 }); };
    // every Power of the runner (CharacterInfo +0x98 -> +0x30, the list): its config's class name and its status (+0x80). False: no list to read
    const eachPower = (cb: (nm: string, p: NativePointer, c: NativePointer, s: number) => void): boolean => {
        const cpw = ciH ? ciH.add(0x98).readPointer() : NULL, lst = cpw.isNull() ? NULL : cpw.add(0x30).readPointer(); if (lst.isNull()) return false;
        const items = lst.add(0x10).readPointer(), n = lst.add(0x18).readS32();
        for (let i = 0; i < n && i < 16; i++) { const p = items.add(0x20 + 8 * i).readPointer(); if (p.isNull()) continue;
            const c = p.add(0x78).readPointer(), ck = c.toString(); let nm = pwName[ck]; if (nm === undefined) nm = pwName[ck] = c.isNull() ? "" : new Il2Cpp.Object(c).class.name;
            cb(nm, p, c, p.add(0x80).readS32()); }
        return true; };
    // the magnet pulls coins in only while active (status 1)
    const setMagnet = (on: boolean) => { if (on !== !!live.magOn) { live.magOn = on; send({ kind: "magnet", f: frame, on }); } };
    let ehP: NativePointer = NULL, ehGo = "", ehNm = "", ehGoP: NativePointer = NULL;   // EntityHitThisMove as last read, its GameObject and name (looked up only when it changes)
    let reposAmt = 0, curMotor: NativePointer = NULL, cjSeenF = -99, mCH: any = null, mCHp: NativePointer = NULL;
    // everything the model takes from the game's configuration, for the cfg event; what the plan path needs is kept in live
    // the float of an AArch64 "fmov s<n>, #imm" at p + off, checked against the fabd that follows it: throws when the code is not the dumped one
    const fmovAt = (p: NativePointer, off: number): number => { const w = p.add(off).readU32() >>> 0, w2 = p.add(off + 4).readU32() >>> 0;
        if (((w & 0xffe01fe0) >>> 0) !== 0x1e201000 || ((w2 & 0xffe0fc00) >>> 0) !== 0x7ea0d400) throw new Error("code at +0x" + off.toString(16) + ": " + w.toString(16) + " " + w2.toString(16));
        const i = (w >>> 13) & 0xff, b = (i >> 6) & 1, e = ((b ^ 1) << 7) | (b ? 0x7c : 0) | ((i >> 4) & 3);   // VFPExpandImm: NOT(b) b b b b b c d, 1.efgh
        return ((i & 0x80) ? -1 : 1) * Math.pow(2, e - 127) * (1 + (i & 15) / 16); };
    function readCfg(motor: Il2Cpp.Object): { info: any, now: any, bad: any } {
        const mh = motor.handle as NativePointer, info: any = {}, now: any = {}, bad: any = {};
        const tryv = (o: any, k: string, fn: () => any): any => { try { const v = fn(); o[k] = typeof v === "number" ? f4(v) : v; return v; } catch (e) { bad[k] = ("" + e).slice(0, 100); return undefined; } };
        // a value outside what the model can take is a failed read too (the plan then keeps its own number): reported, not dropped
        const num = (k: string, v: any, lo: number, hi: number): number => { if (typeof v !== "number") return 0; if (v >= lo && v <= hi) return v; lerr("range " + k, "read " + v + ", kept the model's own"); return 0; };
        const ab = tryv({}, "abil", () => abilOf(mh)) as Il2Cpp.Object | null | undefined, A: any = {};
        if (ab) { for (const m of ["Gravity", "JumpHeight", "AirJumpHeight", "JumpLimit", "ColliderHeight", "LaneChangeDuration", "DiveSpeed", "RollDuration", "MinSpeed", "MaxSpeed", "SpeedMultiplier"]) A[m] = tryv(info, "abil." + m, () => ab.method("get_" + m).invoke());
            A.curve = tryv(info, "abil.JumpCurveOverride", () => { const c = ab.method("get_JumpCurveOverride").invoke() as Il2Cpp.Object; const has = !!c && !c.isNull(); A.curveP = has ? c.handle : null; return has; }); }
        else if (!bad.abil) bad.abil = "motor+0xb0 is null";
        for (const m of ["GetLaneChangeDuration", "get_CanJump", "get_CanAccelerate", "get_SpeedModifier"]) tryv(now, "motor." + m.replace("get_", ""), () => motor.method(m).invoke());
        const C: any = {};
        tryv({}, "cfg", () => { const c = mh.add(0xa8).readPointer(); if (c.isNull()) throw new Error("motor+0xa8 is null");
            C.endRollAuto = tryv(info, "cfg._endRollAutomatically", () => c.add(0x60).readU8() !== 0);
            C.stick = tryv(info, "cfg.StickToGround", () => c.add(0x1c).readU8() !== 0); C.skipZ = tryv(info, "cfg.SkipHolesLookaheadDistance", () => c.add(0x20).readFloat());
            // the lane change moves x along LaneChangeXCurve (config +0x38); the planner takes it as a straight line (report L8): checked here
            tryv(info, "cfg.LaneChangeXCurveDev", () => { const cv = c.add(0x38).readPointer(); if (cv.isNull()) throw new Error("no curve"); const co = new Il2Cpp.Object(cv); let m = 0;
                for (const p of [0.25, 0.5, 0.75, 1]) m = Math.max(m, Math.abs((co.method("Evaluate").invoke(p) as number) - p)); C.xCurveDev = m; return m; });
            for (const [k, off] of [["Gravity", 0x18], ["LaneChangeDuration", 0x30], ["MinimumTravelBeforeAllowingLaneChange", 0x44], ["JumpHeight", 0x4c], ["AirJumpHeight", 0x50], ["GroundedTimeExtensionForForgivingJumps", 0x54], ["JumpDiveVelocityY", 0x58], ["RollDuration", 0x5c], ["ColliderHeight", 0x64], ["LowerImpactMaxHeight", 0x68], ["UpperImpactMinHeight", 0x6c], ["LowerImpactHeightRatioThreshold", 0x70], ["CornerImpactRegionDepthMin", 0x74], ["CornerImpactRegionDepthMax", 0x78], ["CornerImpactRegionWidth", 0x7c], ["SurfaceMaxUpwardsSpeed", 0x80]] as [string, number][]) C[k] = tryv(info, "cfg." + k, () => c.add(off).readFloat()); });
        const K: any = {};
        tryv({}, "capsule", () => { const p = mh.add(0xc0).readPointer(); if (p.isNull()) throw new Error("motor+0xc0 is null"); const cc = new Il2Cpp.Object(p);   // UnityEngine.CharacterController
            for (const m of ["height", "radius", "skinWidth", "stepOffset"]) K[m] = tryv(now, "capsule." + m, () => cc.method("get_" + m).invoke());
            tryv(now, "capsule.centerY", () => (cc.method("get_center").invoke() as any).field("y").value); });
        tryv(now, "lossyScale", () => { const s: any = (motor.method("get_transform").invoke() as Il2Cpp.Object).method("get_lossyScale").invoke(); return [s.field("x").value, s.field("y").value, s.field("z").value].map((n: number) => f4(n)).join("/"); });   // report 4.7: a scaled runner scales every size the model takes
        const Sp: any = {};
        tryv({}, "speedConfig", () => { const p = mh.add(0x1c8).readPointer(); if (p.isNull()) throw new Error("motor+0x1c8 is null"); Sp.a = tryv(info, "speed.start", () => p.add(0x18).readFloat()); Sp.b = tryv(info, "speed.end", () => p.add(0x1c).readFloat()); Sp.t = tryv(info, "speed.increaseTime", () => p.add(0x20).readFloat()); });
        tryv(now, "motor.ForwardSpeedTarget", () => mh.add(0xe0).readFloat()); tryv(now, "motor.ElapsedRunTime", () => mh.add(0xf0).readFloat());
        tryv(now, "motor.canAccelerate", () => mh.add(0x1ea).readU8()); tryv(now, "motor.AllowInput", () => mh.add(0x1d0).readU8()); tryv(info, "motor.surfaceLayerMask", () => mh.add(0x1b0).readS32());
        if (timeSF) { const t = timeSF; tryv(now, "time.dt", () => t.add(4).readFloat()); tryv(now, "time.scale", () => t.add(0x14).readFloat()); tryv(now, "time.frameCount", () => t.add(0x18).readS32()); } else bad.time = "SubwayTime not read";
        now["ci"] = !!ciH;
        // the stumble windows (report 4.7; the outcome model C3 needs them): CharacterInfo +0x30 CharacterStumble, +0x20 StumbleConfig[]; each entry
        // Group +0x18, Duration +0x1c, DeathDelay +0x20 (classes.cs). Logged as group:duration/deathDelay. The Default group's (0, the enum's first)
        // Duration is the window the planner keeps after a planned stumble (st[57]); the live window left comes from the group timer (st[38])
        let stDur: number | undefined; const cih = ciH; if (cih) tryv(info, "stumble", () => { const cs = cih.add(0x30).readPointer(); if (cs.isNull()) throw new Error("ci+0x30 is null"); const arr = cs.add(0x20).readPointer(); if (arr.isNull()) throw new Error("CharacterStumble+0x20 is null");
            const n = arr.add(0x18).readS32(), o: string[] = []; for (let i = 0; i < n && i < 16; i++) { const p = arr.add(0x20 + 8 * i).readPointer(); if (!p.isNull()) { const gr = p.add(0x18).readS32(), du = p.add(0x1c).readFloat(); if (gr === 0 && stDur === undefined) stDur = du; o.push(gr + ":" + f4(du) + "/" + f4(p.add(0x20).readFloat())); } } return o.join(" "); });
        // StumbleBehaviour looks a group up in _overrideStumbleConfigDict (+0x60) before the base one (AddOverrideStumbleConfig 0x1f86cf0): an entry
        // there may carry another Duration than the one read above. Only reported (Dictionary: _count +0x20, _freeCount +0x28); the live window (st[38]) is the timer's own
        if (cih) tryv(info, "stumble.overrides", () => { const cs = cih.add(0x30).readPointer(), sb = cs.isNull() ? NULL : cs.add(0x60).readPointer(), od = sb.isNull() ? NULL : sb.add(0x60).readPointer();
            const n = od.isNull() ? 0 : od.add(0x20).readS32() - od.add(0x28).readS32(); if (n > 0) lerr("stumble.override", n + " override stumble config(s): the planned window (st[57]) may differ"); return n; });
        live.stumDur = num("stumble.Duration(Default)", stDur, 0.1, 60); if (cih && stDur === undefined) lerr("stumble.Duration", "no Default group entry, the planner keeps 5 s");
        live.fjW = num("forgivingWindow", C.GroundedTimeExtensionForForgivingJumps, 0.01, 1);
        // RollDuration ends a roll only when the config says so (_endRollAutomatically, RollingState.OnAfterMovement 0x202a8bc); otherwise the clip's RollFinished does
        // StickToGround 0x1f4b02c: its second ray starts SkipHolesLookaheadDistance ahead (st[68], st[69]: planner.c skipZ). Not read: the planner's 4 and "on"
        if (C.stick !== undefined && typeof C.skipZ === "number" && C.skipZ >= 0 && C.skipZ < 50) { live.skipZ = C.skipZ; live.stk = 1 + (C.stick ? 2 : 0); } else { live.skipZ = 0; live.stk = 0; lerr("cfg.StickToGround", "read " + C.stick + " " + C.skipZ + ", kept 4 / on"); }
        live.endRollAuto = C.endRollAuto === true; live.rollDur = live.endRollAuto ? (num("RollDuration", A.RollDuration, 0.1, 3) || num("cfg.RollDuration", C.RollDuration, 0.1, 3)) : 0;
        live.diveCfg = num("JumpDiveVelocityY", C.JumpDiveVelocityY === undefined ? undefined : Math.abs(C.JumpDiveVelocityY), 20, 1000); live.jhCfg = num("cfg.JumpHeight", C.JumpHeight, 3, 200);
        live.jumpLimit = num("JumpLimit", A.JumpLimit, 1, 10); live.airJumpH = num("AirJumpHeight", A.AirJumpHeight, 1, 200); if (A.curve !== undefined) { live.curve = A.curve === true ? 2 : 1; live.curveP = A.curveP || null; } live.gravCfg = num("cfg.Gravity", C.Gravity === undefined ? undefined : Math.abs(C.Gravity), 20, 2000); live.collH = num("ColliderHeight", A.ColliderHeight, 1, 50);
        live.capH = num("capsule.height", K.height, 1, 50); live.capR = num("capsule.radius", K.radius, 0.1, 20); live.capSkin = num("capsule.skinWidth", K.skinWidth, 0, 5);
        live.spStart = num("speed.start", Sp.a, 10, 2000); live.spEnd = num("speed.end", Sp.b, 10, 2000); live.spTime = num("speed.increaseTime", Sp.t, 1, 10000);
        live.lcDur = num("LaneChangeDuration", A.LaneChangeDuration, 0.05, 2) || num("cfg.LaneChangeDuration", C.LaneChangeDuration, 0.05, 2);
        // a cancelled lane change (CancelLaneChanging 0x1f4ad74, after a side hit) goes back at 0.5 s a lane whatever the speed: a literal of the code,
        // in no config (fmov s1, #0.5 at +0xf4, then fabd; report L3). Decoded from the instruction itself; 0 = not found (the planner takes 0.5)
        live.lcCancel = num("code.CancelLaneChanging", tryv(info, "code.CancelLaneChanging", () => fmovAt(motor.method("CancelLaneChanging").virtualAddress, 0xf4)), 0.05, 5);
        // the outcome of a hit (planner.c hitKind, report C1/C5/C9): CharacterMotorConfig +0x6c UpperImpactMinHeight, +0x70 LowerImpactHeightRatioThreshold,
        // +0x7c CornerImpactRegionWidth, +0x74 / +0x78 CornerImpactRegionDepthMin / Max (read above with the config). 0 = not read: the planner keeps the dumped config's
        live.upR = num("cfg.UpperImpactMinHeight", C.UpperImpactMinHeight, 0.1, 0.99); live.lowR = num("cfg.LowerImpactHeightRatioThreshold", C.LowerImpactHeightRatioThreshold, 0.1, 1.49);
        live.cW = num("cfg.CornerImpactRegionWidth", C.CornerImpactRegionWidth, 0.51, 19.9); live.cD0 = num("cfg.CornerImpactRegionDepthMin", C.CornerImpactRegionDepthMin, 0.51, 59);
        live.cD1 = num("cfg.CornerImpactRegionDepthMax", C.CornerImpactRegionDepthMax, 0.51, 59);
        // what the model was built on (logs/model-vs-game-20261210.md): a value the game now gives otherwise is worth a look in the log
        const dev: any = {}, was: [string, any, number][] = [["abil.Gravity", A.Gravity, -200], ["abil.JumpHeight", A.JumpHeight, 20], ["abil.LaneChangeDuration", A.LaneChangeDuration, 0.27], ["abil.RollDuration", A.RollDuration, 0.6],
            ["cfg.GroundedTimeExtensionForForgivingJumps", C.GroundedTimeExtensionForForgivingJumps, 0.15], ["cfg.JumpDiveVelocityY", C.JumpDiveVelocityY, -90], ["cfg.MinimumTravelBeforeAllowingLaneChange", C.MinimumTravelBeforeAllowingLaneChange, 1.5],
            ["cfg.ColliderHeight", C.ColliderHeight, 9], ["cfg.SkipHolesLookaheadDistance", C.skipZ, 4], ["cfg.StickToGround", C.stick === undefined ? undefined : C.stick ? 1 : 0, 1], ["cfg._endRollAutomatically", C.endRollAuto === undefined ? undefined : C.endRollAuto ? 1 : 0, 0], ["cfg.LaneChangeXCurveDev", C.xCurveDev, 0]];
        for (const [k, v, m] of was) if (typeof v === "number" && Math.abs(v - m) > 0.02 * Math.max(1, Math.abs(m))) dev[k] = f4(v);
        if (Object.keys(dev).length) info.dev = dev;
        live.cfgDev = Object.keys(dev).filter(k => k.startsWith("cfg.")).join(",");   // the config (not the abilities, which power-ups change): wider margins while it differs
        return { info, now, bad };
    }
    // ---- sense.so (sense.c): the world-reading layer above, in C. SENSE_MODE 0: the JS layer as before; 1: sense.so feeds the planner;
    // 2: sense.so feeds the planner and the JS layer runs beside it as a shadow, compared (sensecmp). A failure to load or initialise it, a
    // start-up probe that disagrees with the JS reads, or an exception in any sn_* call drops the session to 0 (senseinit). The buffers it
    // hands over are laid out in sense.h (pinned there by _Static_assert); the offsets below are those, SN_VER must match its SN_VER
    const SN_VER = 1, SNI_SIZE = 200, SN_EV = 120, SN_COIN = 64, SN_PROBE_OUT = 16976, SN_POBJ = 2120, SN_PCOIN = 48;
    let senseMode = SENSE_MODE >= 0 && SENSE_MODE <= 2 ? SENSE_MODE : 0, snReady = 0;   // snReady: 0 probing, 1 boxes from C (probe steps 1-3), 2 coins too (step 4)
    let snF: any = null, snS: NativePointer = NULL, snOut: NativePointer = NULL, snPOut: NativePointer = NULL, snMtOut: NativePointer = NULL, snNP: NativePointer = NULL;
    let snStP: NativePointer = NULL, snPubP: NativePointer = NULL, snClP: NativePointer = NULL, snMtT: any = null, snHas6 = 0, qtiNum = -1;
    let snProbeN = 0, snCoinProbeN = 0, snUsedF = -1, boxesC = false, farAtMain = -999, tSense = 0, snFarN = 0, snCmpN = 0, snExtN = 0;
    const snNames: string[] = [], snJid: { [n: string]: number } = {}, snExt: { [nm: string]: number } = {};   // name_cb: full names by jid, extOf slots by short name
    const mts: { [id: number]: Mt } = {};   // proxies of sense.so's trains (sn_mt), one per train for every reader
    const snCause = { death: 0, mtfree: 0, trains: 0, scrO: 0, scrC: 0 }, snSeenB: any = {}, snSeenC: any = {};   // what explains a sensecmp difference (counts; last seen per kind)
    const bxF2 = new Float32Array(MAXB * 8), rpF2 = new Float32Array(MAXR * 4), cnF2 = new Float32Array(MAXC * CNS);   // the shadow's
    const hexD = (d: number) => "0x" + d.toString(16);   // a pointer carried as a double (below 2^53)
    const nmOf = (jid: number) => (snNames[jid] ?? "?").split("/")[1] || "";
    if (senseMode > 0) {
        try { qtiNum = qti === null ? -1 : typeof qti === "number" ? qti : (qti.field("value__").value as number); } catch (e) { qtiNum = -1; }   // QueryTriggerInteraction as a number
        try {
            const sm = new CModule(b64(SENSE_SO));
            (globalThis as any).__senseModule = sm;   // must stay referenced: a collected CModule unmaps its code
            const nf = (k: string, r: NativeFunctionReturnType, a: NativeFunctionArgumentType[]) => new NativeFunction(sm[k], r, a);
            snF = { size: nf("sn_state_size", "int", []), init: nf("sn_init", "int", ["pointer", "pointer"]), has6: nf("sn_set_has6", "void", ["pointer", "int"]),
                probe: nf("sn_probe", "int", ["pointer", "double", "double", "int", "pointer"]), sense: nf("sn_sense", "int", ["pointer", "double", "double", "int", "int", "pointer"]),
                coins: nf("sn_coins", "int", ["pointer", "double", "double", "int"]), cn: nf("sn_cn", "int", ["pointer", "double", "int"]), mt: nf("sn_mt", "int", ["pointer", "int", "int", "pointer"]),
                boxOfGo: nf("sn_box_of_go", "int", ["pointer", "pointer"]), shift: nf("sn_shift", "void", ["pointer", "double"]), reset: nf("sn_reset", "void", ["pointer"]),
                events: nf("sn_events", "pointer", ["pointer", "pointer"]), coinlist: nf("sn_coinlist", "pointer", ["pointer"]), stats: nf("sn_stats", "pointer", ["pointer"]), state: nf("sn_state", "pointer", ["pointer"]) };
            const size = snF.size() as number;
            if (!(size > 0 && size < (64 << 20))) throw new Error("sn_state_size " + size);
            snS = Memory.alloc(size); snOut = Memory.alloc(32); snPOut = Memory.alloc(SN_PROBE_OUT); snMtOut = Memory.alloc(16); snNP = Memory.alloc(8);
            // name_cb: once per new name (or per object when sense.so's name table is full): what entOf makes of the name, as flags
            const nameCb = new NativeCallback((par: NativePointer, parLen: number, name: NativePointer, nameLen: number, L: number, _c: NativePointer, go: NativePointer, _id: number): number => {
                try {
                    const pn = parLen > 0 ? par.readUtf16String(parLen) || "" : "", nm0 = nameLen > 0 ? name.readUtf16String(nameLen) || "" : "";
                    const n = pn + "/" + nm0, ramp = rampOf(pn, nm0), skip = skipOf(L, n), nm = n.split("/")[1] || "";
                    let jid = snJid[n]; if (jid === undefined) { if (snNames.length < 8191) { jid = snNames.length; snNames.push(n); snJid[n] = jid; } else { jid = 8191; lerr("senseJid", "more than 8191 names"); } }
                    let ext = snExt[nm]; if (ext === undefined) ext = snExt[nm] = snExtN < 1023 ? ++snExtN : 0;
                    const w = /coin/i.test(n) ? 0 : /Token/i.test(n) ? 2 : 1, notify = /Falling/i.test(n) || /Train_Moving/i.test(n);
                    try { SJmain.nameEv(n, L, skip, ramp, new Il2Cpp.Object(go)); } catch (e) { lerr("senseNameCb", e); }
                    return (ramp ? 1 : 0) | (skip ? 2 : 0) | (notify ? 4 : 0) | (w << 3) | (ext << 8) | (jid << 18);
                } catch (e) { lerr("senseNameCb", e); return -1; }
            }, "int", ["pointer", "int", "pointer", "int", "int", "pointer", "pointer", "int"]);
            // obj_cb: a new object of a name flagged notify (falling / moving trains: their first few logged)
            const objCb = new NativeCallback((_c: NativePointer, go: NativePointer, jid: number): void => {
                try { SJmain.objEv(snNames[jid] ?? "?", new Il2Cpp.Object(go)); } catch (e) { lerr("senseObjCb", e); }
            }, "void", ["pointer", "pointer", "int"]);
            snMtT = findClass("SYBO.Subway.MovingTrain").type.object; Il2Cpp.exports.gcHandleNew(snMtT, 1);   // pinned for good, like arr
            const Comp = findClass("UnityEngine.Component"), Tr = findClass("UnityEngine.Transform"), Go = findClass("UnityEngine.GameObject");
            let o6: NativePointer = NULL; try { o6 = Physics.method("OverlapBoxNonAlloc", 6).virtualAddress; } catch (e) { }
            let clk: NativePointer = NULL; try { clk = Module.getGlobalExportByName("clock_gettime"); } catch (e) { }
            snHas6 = qti !== null && qtiNum === 2 && !o6.isNull() ? 1 : 0;   // QueryTriggerInteraction.Collide; else the 5-argument query
            const ini = Memory.alloc(SNI_SIZE);   // SnInit (sense.h), copied by sn_init
            const P: [number, NativePointer][] = [[0, o6], [8, Physics.method("OverlapBoxNonAlloc", 5).virtualAddress], [16, ColliderK.method("get_bounds_Injected").virtualAddress],
                [24, Comp.method("get_gameObject").virtualAddress], [32, Comp.method("get_transform").virtualAddress], [40, Tr.method("get_position_Injected").virtualAddress],
                [48, Tr.method("get_parent").virtualAddress], [56, findClass("UnityEngine.Object").method("get_name").virtualAddress], [64, Go.method("get_layer").virtualAddress],
                [72, Go.method("GetComponentInParent").overload("System.Type").virtualAddress], [80, Il2Cpp.module.getExportByName("il2cpp_gchandle_new")],
                [88, Il2Cpp.module.getExportByName("il2cpp_gchandle_free")], [96, clk], [104, nameCb], [112, objCb], [120, arr.handle], [128, snMtT.handle as NativePointer],
                [136, bxMem], [144, rpMem], [152, cnMem]];
            for (const [o, p] of P) ini.add(o).writePointer(p);
            const I: [number, number][] = [[160, ARRN], [164, snHas6], [168, qtiNum], [172, OBST_MASK], [176, MAXB], [180, MAXR], [184, MAXC], [188, CNS], [192, size], [196, SN_VER]];
            for (const [o, v] of I) ini.add(o).writeS32(v);
            (globalThis as any).__senseKeep = [nameCb, objCb, snS, snOut, snPOut, snMtOut, snNP, ini];   // sense.so keeps the bare addresses for the session
            const rc = snF.init(snS, ini) as number;
            if (rc !== 0) throw new Error("sn_init " + rc);
            snStP = snF.stats(snS); snPubP = snF.state(snS); snClP = snF.coinlist(snS);
            if (senseMode === 2) SJshadow = mkSJ(true, bxF2, rpF2, []);
            send({ kind: "senseinit", ok: true, why: "init", mode: senseMode, has6: snHas6, qti: qtiNum, size });
            if (!snHas6) send({ kind: "senseinit", ok: true, why: "qti", qti: qtiNum });
        } catch (e) { senseMode = 0; SJshadow = null; send({ kind: "senseinit", ok: false, why: "init", err: ("" + e).slice(0, 200) }); }
    }
    // back to the JS layer for the rest of the session: its caches were kept (shifted, reset) all along; the far zone and the coins are read
    // again in this very frame, and they rewrite bxMem / rpMem / cnMem. sense.so is not called again (its train handles stay: a small leak)
    function snDown(why: string, info: any) {
        if (senseMode === 0) return;
        senseMode = 0; snReady = 0; SJshadow = null; SJmain.farAt = -999; coinTick = 0;
        send(Object.assign({ kind: "senseinit", ok: false, why, f: frame }, info));
    }
    function snFail(fn: string, e: any) { snDown("runtime", { fn, err: ("" + e).slice(0, 200) }); }
    function snDeath() { farAtMain = -999; snUsedF = -1; if (senseMode === 0) return; snCause.death++; try { snF.reset(snS); } catch (e) { snFail("sn_reset", e); } }
    function snShift(sh: number) { if (sh !== sh) farAtMain = -999; if (senseMode === 0) return; try { snF.shift(snS, sh); } catch (e) { snFail("sn_shift", e); } }
    // a proxy's mtDist: sense.so reads the train once a frame, on first use (as mtDist); after a drop to 0 the last distance stays, not showing
    function pxDist(m: Mt): number {
        if (m.f !== frame) { m.f = frame;
            if (senseMode > 0 && !m.gone) { try { if ((snF.mt(snS, m.ci, frame, snMtOut) as number) === 0) { m.d = snMtOut.readDouble(); m.sh = snMtOut.add(8).readS32(); } else m.gone = true; } catch (e) { snFail("sn_mt", e); m.sh = 0; } }
            else m.sh = 0; }
        return m.d;
    }
    const pxOf = (id: number, s?: number): Mt => { let m = mts[id];
        if (!m) { if (s === undefined) { s = 0; if ((snF.mt(snS, id, frame, snMtOut) as number) === 0) s = snMtOut.add(12).readFloat(); } m = mts[id] = { p: NULL, s, d: 0, f: -1, sh: 0, ci: id }; }
        return m; };
    // every event sense.so wrote in the last call, sent in the JS layer's own format (names from name_cb's jid)
    const SN_OVF = ["", "query", "MAXC", "SNOBJ", "SNCOIN", "SNLIST"], SN_Q = ["near", "far", "coins"], SN_LERR = ["", "senseName", "senseNames", "senseTrains", "MovingTrain._speed"];
    function snEvents(fn: string) {
        let p: NativePointer = NULL, n = 0;
        try { p = snF.events(snS, snNP) as NativePointer; n = snNP.readS32(); } catch (e) { snFail("sn_events", e); return; }
        try {
            const dv = n > 0 ? new DataView(p.readByteArray(n * SN_EV)!) : null;
            for (let k = 0; k < n; k++) {
                const o = k * SN_EV, kind = dv!.getInt32(o, true), jid = dv!.getInt32(o + 4, true), f = dv!.getInt32(o + 8, true);
                const I = (j: number) => dv!.getInt32(o + 12 + 4 * j, true), D = (j: number) => dv!.getFloat64(o + 40 + 8 * j, true), nm = snNames[jid] ?? "?";
                switch (kind) {
                    case 1: send({ kind: "bbad", f, n: nm, tries: I(0), ok: I(1) !== 0, x: [r1(D(0)), r1(D(1))], y: [r1(D(2)), r1(D(3))], dz: [r1(D(4)), r1(D(5))] }); break;
                    case 2: send({ kind: "bmove", f, n: nm, L: I(0), dzc: r1(D(0)), dy: r1(D(1)), y: [r1(D(2)), r1(D(3))], dz: [r1(D(4)), r1(D(5))] }); break;
                    case 3: if (!SJmain.rampSeen[nm]) { SJmain.rampSeen[nm] = 1; send({ kind: "rampb", n: nm, x: [r1(D(0)), r1(D(1))], y: [r1(D(2)), r1(D(3))], len: r1(D(4)) }); } break;
                    case 4: send({ kind: "cstale", f, n: nmOf(jid), x: r1(D(0)), y: r1(D(1)), dz: r1(D(2)), mt: f4(D(3)) }); break;
                    case 5: send({ kind: "cpos", f, n: nm, bad: I(0) !== 0, b: [r1(D(0)), r1(D(1)), r1(D(2))], t: [r1(D(3)), r1(D(4)), r1(D(5))] }); break;
                    case 6: send({ kind: "coff", f, n: nm, x: r1(D(0)), y: r1(D(1)), dz: r1(D(2)) }); break;
                    case 7: send({ kind: "cext", f, h: [r1(D(0)), r1(D(1)), r1(D(2))], max: r1(D(3)) }); break;
                    case 8: pxOf(I(0), D(0)); send({ kind: "mtrain", n: nm, speed: f4(D(0)), wagons: f4(D(1)), dist: r1(D(2)), show: I(1) }); break;
                    case 9: send({ kind: "mtcoin", f, s: f4(D(0)), pred: r1(D(1)), read: r1(D(2)), d: r1(D(3)) }); break;
                    case 10: { const k2 = "22 " + nm; if (!SJmain.seenNm[k2]) { SJmain.seenNm[k2] = 1; send({ kind: "nm", L: 22, n: nm, x: r1(D(0)), y: r1(D(1)), dz: r1(D(2)), hy: r1(D(3)) }); } break; }
                    case 11: { const w = I(0), what = SN_OVF[w] || "sn" + w, s = ovfS[what] || (ovfS[what] = { n: 0, at: -9999 });   // repeats in one call come as one record with their count
                        if (w === 3) snCause.scrO++; if (w === 4) snCause.scrC++;
                        ovfG(what, w === 1 ? { q: SN_Q[I(4)], z: [r1(D(0)), r1(D(1))], depth: I(2), lost: I(3) !== 0 } : w === 2 ? { range: r1(D(2)) } : { q: SN_Q[I(4)], lost: I(3) });
                        s.n += Math.max(1, I(1)) - 1; break; }   // after the send: its n is the first one's, as in the JS layer
                    case 12: { const w = I(0); if (w === 3) snCause.trains++;
                        lerr(SN_LERR[w] || "sense" + w, w === 4 ? "read " + D(0) : w === 1 ? "string length " + I(1) : w === 2 ? "name table full at " + I(1) + " names" : "train table full (" + I(1) + ")"); break; }
                    case 13: send({ kind: "alias", f, coin: I(0), n: nm, key: hexD(D(0)), was: hexD(D(1)), now: hexD(D(2)) }); break;
                    case 14: { snCause.mtfree++; const m = mts[I(0)]; if (m) m.gone = true; delete mts[I(0)]; send({ kind: "mtfree", f, id: I(0), p: hexD(D(0)), lastUse: D(1) }); break; }
                    default: lerr("senseEvent", "kind " + kind);
                }
            }
            const lost = snStP.add(48).readS32();   // SnStats.evLost
            if (lost > 0) send({ kind: "senselost", f: frame, n: lost, fn });
        } catch (e) { lerr("senseEvents", e); }
    }
    // the slowframe fields of sense.so's work in this frame (SnStats)
    function snStatsInto(fb: any) {
        fb.sm = senseMode;
        if (snUsedF !== frame || snStP.isNull()) return;
        try { const p = snStP; if (p.readS32() !== frame) return;
            Object.assign(fb, { sq: p.add(4).readS32(), sr: p.add(8).readS32(), sb: p.add(12).readS32(), so: p.add(16).readS32(), sn: p.add(20).readS32(), sp: p.add(24).readS32(), sg: p.add(28).readS32(), sd: p.add(32).readS32(), sus: p.add(36).readS32(), cus: p.add(40).readS32(), qus: p.add(44).readS32() });
        } catch (e) { lerr("senseStats", e); }
    }
    // ---- start-up probe (in plan frames, until it passes; at most 600 tries): the same queries from JS and from sense.so, compared
    const eqN = (a: number, b: number) => a === b || Math.abs(a - b) < 1e-3 || (a !== a && b !== b);
    const bndOf = (c: Il2Cpp.Object): number[] => { const bd: any = c.method("get_bounds").invoke(), ce: any = bd.field("m_Center").value, ex: any = bd.field("m_Extents").value;
        const x = ce.field("x").value as number, y = ce.field("y").value as number, z = ce.field("z").value as number, hx = ex.field("x").value as number, hy = ex.field("y").value as number, hz = ex.field("z").value as number;
        return [x - hx, x + hx, y - hy, y + hy, z - hz, z + hz]; };
    function snProbe(pz: number, range: number) {
        if (++snProbeN > 600) { snDown("probe-timeout", { step: 1 }); return; }
        let step = 1;
        try {
            // 1: the near-zone query; pointers, bounds, names and layer of the first 8
            const n = overlap(pz, -40, 360, OBST_MASK), m = Math.min(n, 8), js: any[] = []; let par = false;
            for (let i = 0; i < m; i++) { const c = arr.get(i), go = c.method("get_gameObject").invoke() as Il2Cpp.Object;
                const name = (go.method("get_name").invoke() as Il2Cpp.String).content || "", pr = (go.method("get_transform").invoke() as Il2Cpp.Object).method("get_parent").invoke() as Il2Cpp.Object;
                const pn = pr.isNull() ? "" : ((pr.method("get_name").invoke() as Il2Cpp.String).content || "");
                if (pn) par = true;
                js.push({ p: c.handle as NativePointer, b: bndOf(c), L: go.method("get_layer").invoke() as number, pn, name }); }
            if (n < 1 || !par) return;   // nothing to check yet: the next plan frame
            let rc = snF.probe(snS, pz, range, 1, snPOut) as number;
            if (rc !== 0) { snDown("probe", { step, rc }); return; }
            if (snPOut.readS32() !== n || snPOut.add(4).readS32() !== m) { snDown("probe", { step, n: [snPOut.readS32(), n] }); return; }
            for (let i = 0; i < m; i++) { const o = snPOut.add(16 + i * SN_POBJ), J = js[i];   // SnProbeObj
                const b = [0, 1, 2, 3, 4, 5].map(k => o.add(8 + 8 * k).readDouble()), L = o.add(56).readS32(), pl = o.add(60).readS32(), nl = o.add(64).readS32(), al = o.add(68).readS32();
                const pc = pl > 0 ? o.add(72).readUtf16String(pl) || "" : "", nc0 = nl > 0 ? o.add(1096).readUtf16String(nl) || "" : "";
                if (!o.readPointer().equals(J.p) || al !== 1 || !b.every((v, k) => eqN(v, J.b[k])) || L !== J.L || pc !== J.pn || nc0 !== J.name) {
                    snDown("probe", { step, i, c: [o.readPointer().toString(), al, b.map(r1), L, pc + "/" + nc0], js: [J.p.toString(), 1, J.b.map(r1), J.L, J.pn + "/" + J.name] }); return; } }
            // 2: the layer-13 triggers (the query's QueryTriggerInteraction): count and pointers
            step = 2;
            const n2 = overlap(pz, 0, range, 1 << 13), p2: string[] = []; for (let i = 0; i < Math.min(n2, 8); i++) p2.push(arr.get(i).handle.toString());
            rc = snF.probe(snS, pz, range, 2, snPOut) as number;
            const c2: string[] = []; for (let i = 0; i < Math.min(snPOut.add(4).readS32(), 8); i++) c2.push(snPOut.add(16 + 8 * i).readPointer().toString());
            if (rc !== 0 || snPOut.readS32() !== n2 || c2.join() !== p2.join()) { snDown("probe", { step, rc, n: [snPOut.readS32(), n2], c: c2.slice(0, 3), js: p2.slice(0, 3) }); return; }
            snReady = 1; send({ kind: "senseinit", ok: true, why: "probe", step: 3, f: frame, tries: snProbeN, n, n13: n2, has6: snHas6 });
        } catch (e) { snDown("probe", { step, err: ("" + e).slice(0, 200) }); }
    }
    // probe step 4 (coin frames, until there are coins): transform position and the train above the first 4 coins
    function snProbeCoins(pz: number, range: number) {
        if (++snCoinProbeN > 600) { snDown("probe-timeout", { step: 4 }); return; }
        try {
            const n = overlap(pz, 0, range, 1 << 22), m = Math.min(n, 4), js: any[] = [];
            if (n < 1) return;
            for (let i = 0; i < m; i++) { const c = arr.get(i), tp: any = (c.method("get_transform").invoke() as Il2Cpp.Object).method("get_position").invoke();
                const go = c.method("get_gameObject").invoke() as Il2Cpp.Object, mo = go.method("GetComponentInParent").overload("System.Type").invoke(snMtT) as Il2Cpp.Object;
                js.push({ p: c.handle as NativePointer, pos: [tp.field("x").value as number, tp.field("y").value as number, tp.field("z").value as number], t: !mo || mo.isNull() ? NULL : mo.handle as NativePointer }); }
            const rc = snF.probe(snS, pz, range, 3, snPOut) as number;
            if (rc !== 0 || snPOut.readS32() !== n || snPOut.add(4).readS32() !== m) { snDown("probe", { step: 4, rc, n: [snPOut.readS32(), n] }); return; }
            for (let i = 0; i < m; i++) { const o = snPOut.add(16 + i * SN_PCOIN), J = js[i];   // SnProbeCoin
                const pos = [0, 1, 2].map(k => o.add(16 + 8 * k).readDouble()), t = o.add(8).readPointer(), al = o.add(40).readS32();
                if (!o.readPointer().equals(J.p) || al !== 1 || !pos.every((v, k) => eqN(v, J.pos[k])) || !t.equals(J.t)) {
                    snDown("probe", { step: 4, i, c: [o.readPointer().toString(), al, pos.map(r1), t.toString()], js: [J.p.toString(), 1, J.pos.map(r1), J.t.toString()] }); return; } }
            snReady = 2; send({ kind: "senseinit", ok: true, why: "probe", step: 4, f: frame, tries: snCoinProbeN, n });
        } catch (e) { snDown("probe", { step: 4, err: ("" + e).slice(0, 200) }); }
    }
    // ---- the calls in the frame: boxes (plan frames), coins (every 6th plan, every 4th flight frame), cn (plan frames)
    function senseNow(pz: number, range: number) {
        if (senseMode > 0 && snReady === 0) snProbe(pz, range);
        if (senseMode > 0 && snReady >= 1) {
            const t0 = Date.now(); let far = 0, dropB = 0, ok = true;
            try { snF.sense(snS, pz, range, frame, 0, snOut); snUsedF = frame;   // SnSenseOut: nb, nr, far, dropB, maxAhead
                nb = snOut.readS32(); nr = snOut.add(4).readS32(); far = snOut.add(8).readS32(); dropB = snOut.add(12).readS32(); maxAhead = snOut.add(16).readFloat();
                bxF.set(new Float32Array(bxMem.readByteArray(Math.max(1, nb) * 32)!)); rpF.set(new Float32Array(rpMem.readByteArray(Math.max(1, nr) * 16)!));
            } catch (e) { ok = false; snFail("sn_sense", e); }
            if (ok) {
                snEvents("sn_sense");
                if (dropB) ovfG("MAXB", { drop: dropB, kept: nb, far: r1(maxAhead) });
                if (far) farAtMain = frame;
                tSense = Date.now() - t0; boxesC = true;
                if (SJshadow && far && ++snFarN % 2 === 0) snCmpBoxes(pz, range, dropB);
                if (senseMode > 0) return;
            }
        }
        SJmain.sense(pz, range); nb = SJmain.nb; nr = SJmain.nr; maxAhead = SJmain.maxAhead; tSense = SJmain.tSense; farAtMain = SJmain.farAt; boxesC = false;
    }
    function coinsNow(pz: number, range: number) {
        if (senseMode > 0 && snReady === 1) snProbeCoins(pz, range);
        if (senseMode > 0 && snReady >= 2) {
            const t0 = Date.now(); let n = -1;
            try { n = snF.coins(snS, pz, range, frame) as number; snUsedF = frame; } catch (e) { snFail("sn_coins", e); }
            if (n >= 0) {
                snEvents("sn_coins");
                try { snCoinZ(pz, n); SJmain.cextN = snPubP.readS32(); SJmain.coinHalfW = snPubP.add(4).readFloat(); } catch (e) { snFail("sn_coinlist", e); }   // SnPub: cextN, coinHalfW
                if (SJshadow && senseMode === 2) snCmpCoins(pz, range, Date.now() - t0);
                if (senseMode > 0) return;
            }
        }
        SJmain.senseCoins(pz, range);
    }
    // coinZ and pwTrack of the main context from sense.so's coin list (SnCoinOut), as senseCoins builds them
    function snCoinZ(pz: number, n: number) {
        const cz: CoinIt[] = [], pw = SJmain.pwTrack, dv = n > 0 ? new DataView(snClP.readByteArray(n * SN_COIN)!) : null;
        for (let i = 0; i < n; i++) { const o = i * SN_COIN, l = dv!.getInt32(o + 40, true), mt = dv!.getInt32(o + 44, true), ds = dv!.getInt32(o + 48, true), jid = dv!.getInt32(o + 52, true);
            const k = hexD(dv!.getUint32(o + 36, true) * 4294967296 + dv!.getUint32(o + 32, true));
            const it: CoinIt = { l, y: dv!.getFloat64(o + 16, true), z: dv!.getFloat64(o, true), x: dv!.getFloat64(o + 8, true), m: mt >= 0 ? pxOf(mt) : null, dr: dv!.getFloat64(o + 24, true),
                ds: ds === 1 ? true : ds === 0 ? false : undefined, hy: dv!.getFloat32(o + 56, true), hx: dv!.getFloat32(o + 60, true), k };
            cz.push(it);
            if (l >= 8 && zNow(it) - pz < 600) pw[k] = { n: nmOf(jid), l: l & 7, y: it.y, z: it.z, x: it.x, m: it.m, dr: it.dr, ds: it.ds, hy: it.hy, hx: it.hx };
        }
        SJmain.coinZ = cz;
    }
    function cnNow(pz: number): number {
        if (senseMode > 0 && snReady >= 2) {
            try { const n = snF.cn(snS, pz, frame) as number; cnF.set(new Float32Array(cnMem.readByteArray(Math.max(1, n) * CNS * 4)!)); return n; } catch (e) { snFail("sn_cn", e); }
        }
        const n = SJmain.cnFill(pz, cnF);
        cnMem.writeByteArray(cnF.buffer.slice(0, Math.max(1, n) * CNS * 4) as ArrayBuffer);
        return n;
    }
    // ---- SENSE_MODE 2: the shadow against sense.so. Records of w floats as sets: each of A paired with an unused one of B whose fields fl all lie
    // within tol (sorted by fl[0], searched in its window). ex: A's unpaired, ms: B's unpaired, dmax: the largest field difference of a pair
    function snMatch(A: Float32Array, na: number, B: Float32Array, nB: number, w: number, fl: number[], tol: (o: number, f: number) => number) {
        const srt = (X: Float32Array, n: number) => { const ix: number[] = []; for (let i = 0; i < n; i++) ix.push(i);
            return ix.sort((p, q) => { for (const f of fl.slice(0, 3)) { const d = X[p * w + f] - X[q * w + f]; if (d) return d; } return 0; }); };
        const ia = srt(A, na), ib = srt(B, nB), used = new Uint8Array(nB), k0 = fl[0], ex: number[] = [], ms: number[] = []; let dmax = 0;
        for (const i of ia) { const oa = i * w, t0 = tol(oa, k0), key = A[oa + k0]; let best = -1, bd = Infinity, lo = 0, hi = ib.length;
            while (lo < hi) { const mid = (lo + hi) >> 1; if (B[ib[mid] * w + k0] < key - t0) lo = mid + 1; else hi = mid; }
            for (let s = lo; s < ib.length; s++) { const j = ib[s], ob = j * w; if (B[ob + k0] > key + t0) break; if (used[j]) continue;
                let d = 0, ok = true; for (const f of fl) { const df = Math.abs(A[oa + f] - B[ob + f]); if (!(df <= tol(oa, f))) { ok = false; break; } if (df > d) d = df; }
                if (ok && d < bd) { bd = d; best = j; } }
            if (best >= 0) { used[best] = 1; if (bd > dmax) dmax = bd; } else ex.push(i); }
        for (let j = 0; j < nB; j++) if (!used[j]) ms.push(j);
        return { ex, ms, dmax };
    }
    const fmtRec = (X: Float32Array, i: number, w: number) => Array.from(X.subarray(i * w, i * w + w)).map(v => r1(v)).join(" ");
    // causes of expected differences since the last compare of this kind (sensecmp exp): the counts of differences then go to exp_<name>
    function snCauses(seen: any, keys: [string, number][]): string[] {
        const out: string[] = []; for (const [k, v] of keys) { if (seen[k] !== undefined && seen[k] !== v) out.push(k); seen[k] = v; } return out; }
    function snCmpSend(o: any, diff: boolean, exp: string[]) {
        if (exp.length) { o.exp = exp; for (const k of ["miss", "extra", "bad", "cnMiss", "cnExtra"]) if (o[k]) { o["exp_" + k] = o[k]; o[k] = 0; } }
        snCmpN++; if (snCmpN <= 200 || diff || snCmpN % 10 === 0) send(o);
    }
    // boxes: in a frame sense.so updated its far zone by itself, every second such frame; the shadow reads both zones afresh
    function snCmpBoxes(pz: number, range: number, dropC: number) {
        const J = SJshadow!; J.farAt = -999; const t1 = Date.now(); J.sense(pz, range); const msJs = Date.now() - t1;
        const usC = snStP.add(36).readS32();   // SnStats.sus
        const b = snMatch(bxF, nb, bxF2, J.nb, 8, [4, 0, 2, 1, 3, 5], () => 0.05), r = snMatch(rpF, nr, rpF2, J.nr, 4, [1, 0, 2], () => 0.05);
        const first: string[] = [];
        for (const i of b.ex) if (first.length < 3) first.push("extra box " + fmtRec(bxF, i, 8));
        for (const j of b.ms) if (first.length < 3) first.push("miss box " + fmtRec(bxF2, j, 8));
        for (const i of r.ex) if (first.length < 3) first.push("extra ramp " + fmtRec(rpF, i, 4));
        for (const j of r.ms) if (first.length < 3) first.push("miss ramp " + fmtRec(rpF2, j, 4));
        // the box of each GameObject (EntityHitThisMove): sense.so's against the shadow's nearest ones
        const near: { [g: string]: { d: number, k: number[] } } = {};
        for (let k = 0; k < J.nb; k++) { const d = Math.max(0, bxF2[k * 8 + 4], -bxF2[k * 8 + 5]); for (const g of J.bxGo[k] || []) { const q = near[g];
            if (!q || d < q.d) near[g] = { d, k: [k] }; else if (d === q.d) q.k.push(k); } }
        let goN = 0, goBad = 0;
        for (const g in near) { goN++; let kc = -1; try { kc = snF.boxOfGo(snS, ptr(g)) as number; } catch (e) { snFail("sn_box_of_go", e); return; }
            if (!(kc >= 0 && near[g].k.some(k => [0, 1, 2, 3, 4, 5].every(f => Math.abs(bxF[kc * 8 + f] - bxF2[k * 8 + f]) <= 0.05)))) { goBad++; if (first.length < 3) first.push("go " + g + " box " + kc); } }
        const aheadBad = !(Math.abs(maxAhead - J.maxAhead) <= 0.05);
        if (aheadBad && first.length < 3) first.push("maxAhead " + r1(maxAhead) + " " + r1(J.maxAhead));
        const miss = b.ms.length + r.ms.length, extra = b.ex.length + r.ex.length, diff = miss + extra + goBad > 0 || dropC !== J.dropB || aheadBad;
        const exp = snCauses(snSeenB, [["death", snCause.death], ["scr", snCause.scrO], ["alias", snStP.add(76).readS32()], ["rebuild", snStP.add(80).readS32()]]);
        snCmpSend({ kind: "sensecmp", f: frame, what: "box", nb: [nb, J.nb], nr: [nr, J.nr], drop: [dropC, J.dropB], far: [r1(maxAhead), r1(J.maxAhead)], miss, extra, go: goBad + "/" + goN,
            dmax: f4(Math.max(b.dmax, r.dmax)), first, msJs, usC }, diff, exp);
    }
    // coins: in every coin frame of sense.so, right after it (the shadow keeps its own fresh / stale history only so); the lists by collider, then cn
    function snCmpCoins(pz: number, range: number, msC: number) {
        const J = SJshadow!; const t1 = Date.now(); J.senseCoins(pz, range); const msJs = Date.now() - t1;
        for (const k in J.pwTrack) delete J.pwTrack[k];   // nothing reads the shadow's
        const usC = snStP.add(40).readS32(), cz = SJmain.coinZ, jz = J.coinZ, jm: { [k: string]: CoinIt } = {}, inC: any = {}, first: string[] = [];
        const desc = (c: CoinIt) => c.k + " l" + c.l + " x" + r1(c.x) + " y" + r1(c.y) + " dz" + r1(c.z - pz) + (c.m ? " mt" : "");
        for (const c of jz) if (c.k) jm[c.k] = c;
        let miss = 0, extra = 0, bad = 0, dmax = 0;
        for (const c of cz) { const j = jm[c.k!]; inC[c.k!] = 1;
            if (!j) { extra++; if (first.length < 3) first.push("extra " + desc(c)); continue; }
            const d = Math.max(Math.abs(c.x - j.x), Math.abs(c.y - j.y), Math.abs(c.z - j.z), Math.abs((c.dr || 0) - (j.dr || 0)), Math.abs(c.hy - j.hy), Math.abs(c.hx - j.hx));
            if (d > dmax || d !== d) dmax = d;
            if (!(d <= 0.05) || c.l !== j.l || !c.m !== !j.m || c.ds !== j.ds) { bad++; if (first.length < 3) first.push("diff " + desc(c) + " | " + desc(j)); } }
        for (const j of jz) if (!inC[j.k!]) { miss++; if (first.length < 3) first.push("miss " + desc(j)); }
        let ncC = 0; try { ncC = snF.cn(snS, pz, frame) as number; } catch (e) { snFail("sn_cn", e); return; }
        const cC = ncC > 0 ? new Float32Array(cnMem.readByteArray(ncC * CNS * 4)!) : new Float32Array(0), ncJ = J.cnFill(pz, cnF2);
        const m = snMatch(cC, ncC, cnF2, ncJ, CNS, [2, 3, 1, 0, 4, 5, 6], (o, f) => f === 2 && cC[o + 4] ? 1.0 : 0.05);   // dz of an item on a train: 1.0
        for (const i of m.ex) if (first.length < 3) first.push("extra cn " + fmtRec(cC, i, CNS));
        for (const j of m.ms) if (first.length < 3) first.push("miss cn " + fmtRec(cnF2, j, CNS));
        const cextC = snPubP.readS32(), hwC = snPubP.add(4).readFloat(), extBad = cextC !== J.cextN || !(Math.abs(hwC - J.coinHalfW) <= 1e-4);
        const diff = miss + extra + bad + m.ex.length + m.ms.length > 0 || extBad;
        const exp = snCauses(snSeenC, [["death", snCause.death], ["scr", snCause.scrC], ["mtfree", snCause.mtfree], ["trains", snCause.trains], ["alias", snStP.add(76).readS32()], ["rebuild", snStP.add(84).readS32()]]);
        snCmpSend({ kind: "sensecmp", f: frame, what: "coin", nl: [cz.length, jz.length], nc: [ncC, ncJ], miss, extra, bad, cnMiss: m.ms.length, cnExtra: m.ex.length,
            dmax: f4(Math.max(dmax, m.dmax)), cext: [cextC, J.cextN], chw: [f4(hwC), f4(J.coinHalfW)], first, msJs, msC, usC }, diff, exp);
    }
    // Hooks. The replacement callbacks are kept alive by this script until it is destroyed: if only the Interceptor owned
    // them, reverting a hook freed its callback while the game's main thread could already be entering it (Update runs
    // 60 times a second) and the game crashed inside frida-agent at the end of a run (seen twice).
    const KEEP: any[] = ((globalThis as any).__hookCallbacks = []); const hookedAll: Il2Cpp.Method[] = []; let stopping = false;
    function hook(m: Il2Cpp.Method, fn: any) { const cb = (m as any).wrap(fn); KEEP.push(cb); Interceptor.replace(m.virtualAddress, cb); hookedAll.push(m); }
    hook(Ctl.method("Update"), function (this: any) {
        if (stopping) return this.method("Update").invoke();
        const ret = this.method("Update").invoke();
        const hT0 = Date.now();   // our own share of this frame starts here
        let fb: any = null;   // this frame's own time by part (slowframe): path, then ms of each part; ms and post are filled in by finally below
        try {
            const motor = this.field("_motor").value as Il2Cpp.Object;
            // a press the game refuses is not dropped: it stays armed for 0.5 s (controller +0x30 action, +0x34 timer) and fires on the first
            // frame it becomes legal, an action no plan contains. Whatever is still waiting two frames after we sent it is taken back.
            try { const qh = (this.handle as NativePointer).add(0x30), q = qh.readS32(); if (q >= 1 && q <= 4 && frame - lastAct >= 2 && !pend) { qh.writeS32(0); if (qStaleN++ < 200) send({ kind: "qstale", f: frame, q, age: frame - lastAct }); } } catch (e) { }
            if (motor.isNull()) return ret;
            const stObj = motor.method("get_CurrentState").invoke() as Il2Cpp.Object;
            const state = stObj.isNull() ? "none" : stObj.class.name.replace("State", "");
            const active = motor.method("get_IsActive").invoke() as boolean;
            if (!active || state === "Death") {
                if (!dead) {
                    dead = true;
                    if (frame > 0) send({ kind: "death", f: frame, state, active, hist: hist.slice(-26), near: SJmain.nearDump(lastPz) });
                    frame = 0; lastAct = -99; hist.length = 0; pend = null; pred = null; predOld = null; lastUF = -99; slowPend = null; halt = false; forcePlan = "";
                    // the clocks below count frames and frame starts again from 0: a value left from the last run would hold for most of the next one
                    lossF = boardOffF = boardTry = walletTried = boardSkipF = lastKill = rejF = reviveF = -9999; rejStuck = false; holdK = null; lastLane = -999; lastDirA = 0; boardFails = 0; walletN = -1; boardRetryOk = false; ownF = planF = -9; planFc = ""; lastFB = null; zStill = 0; prevFz = NaN;
                    sfN = 0; cjLaunchF = -99; live.magOn = false; flyPw = flyPwGot = ""; if (!sneakers) sneakOnAt = -9999;   // pw.ev and the slowframe cap are per run too
                    SJmain.reset(); if (SJshadow) SJshadow.reset(); snDeath();   // the world caches (moving trains stay known)
                    prevAlive = 200; cutRun = 0; tgt = 0;
                    cfgLogged = false; live.cfgF = -9999; ciTries = 0; ciTried = pecTried = -9999;   // the next run logs its own cfg; the heap scans space each other by these
                    live.errs = {};   // read errors are per run: a run's cfg shows only its own
                }
                return ret;
            }
            if (dead) obsWhy = "revive";   // a revive or a new run: the first plan only looks
            frame++; dead = false; curMotor = motor.handle as NativePointer;
            // the game's frame time, every frame: the mean of the last 32 is the planner's step, the last three the time since the last plan
            if (!timeSF && !timeDead) { try { const p = (findClass("SYBO.Subway.SubwayTime") as any).staticFieldsData as NativePointer; if (!p || p.isNull()) throw new Error("no static data"); timeSF = p; } catch (e) { timeDead = true; lerr("SubwayTime", e); } }
            if (timeSF) { const d = timeSF.add(4).readFloat(); if (d > 0.001 && d < 0.2) { dtRing[dtI] = d; dtI = (dtI + 1) & 31; if (dtCnt < 32) dtCnt++; } }
            const pv: any = motor.method("get_WorldPlacerPosition").invoke();
            const px = pv.field("x").value as number, py = pv.field("y").value as number, pz = pv.field("z").value as number;

            // ---- halts (report 4.3): the run paused (_runPaused), a frame of no game time, time scale 0, or z standing still at forward speed for two
            // frames. Nothing is sent and nothing of the plan's state moves; the frame count stands too (it is the bot's clock of game time). The tick
            // heartbeat stops as well, so play.py still sees a stuck game. The first plan after it only looks (obsWhy)
            // NaN = not read: a failed read never counts as a halt (it would stop the bot for the rest of the run)
            let hRp = false, hAl = true, hRd = 0, dtNow = NaN, tsNow = NaN, vzNow = 0;   // hAl, hRd: AllowInput and "read", for the plan below
            try { const gb = (this.handle as NativePointer).add(0x28).readPointer(), mh0 = motor.handle as NativePointer; if (!gb.isNull()) hRp = gb.add(0x20).readU8() === 1;
                hAl = mh0.add(0x1d0).readU8() !== 0; hRd = 1; vzNow = mh0.add(0x1dc).readFloat(); } catch (e) { lerr("halt", e); }
            if (timeSF) { try { dtNow = timeSF.add(4).readFloat(); tsNow = timeSF.add(0x14).readFloat(); } catch (e) { lerr("haltTime", e); } }
            // z standing still counts only in the states the model knows: in the others (Treadmilling, Idle, ...) the ustate path below watches
            zStill = KNOWN_ST.test(state) && vzNow > 1 && Math.abs(pz - prevFz) < 1e-4 ? zStill + 1 : 0; prevFz = pz;
            const hw: string[] = []; if (hRp) hw.push("runPaused"); if (dtNow <= 0) hw.push("dt0"); if (tsNow <= 0) hw.push("timeScale0"); if (zStill >= 2) hw.push("zStill");
            if (hw.length) { if (!halt) { halt = true; haltN = 0; send({ kind: "paused", on: true, f: frame, why: hw.join(","), dt: f4(dtNow), ts: f4(tsNow), runPaused: hRp, allow: hAl, vz: r1(vzNow), z: r1(pz), st: state, pend: pend ? AN[pend.a] : "" }); } haltN++; frame--; lastFB = null; return ret; }
            if (halt) { halt = false; send({ kind: "paused", on: false, f: frame, frames: haltN, dt: f4(dtNow), ts: f4(tsNow), st: state }); obsWhy = "pause"; }
            fb = { f: frame, path: "gate" };
            // a long frame took the runner further than any plan assumed: the next plan only looks. Long is over two vsync periods, 2.5 of the median
            // (live1 read a frame of two periods as 0.0333 or 0.0334, so over 2/60 fired on float noise): one lost period is left to the slack (lossF)
            // and the dt check (D1) below, which then act. Not twice in a row for this reason: a slow plan makes the next frame long, and a chain of
            // looking-only plans would never act. ownLong counts the long frames our own work explains
            // A frame right after our own heavy work counts only for what that work does not explain (the planner runs inside the game's Update)
            // The game's dt comes in whole vsync periods (live1: 1/60, 2/60, nothing between): our own time explains ceil(own / dtf) - 1 of them (work
            // that fits in one period costs none). An assumption, not read from the game: live1 lost no frame after most plans of 17-33 ms, so this
            // overstates our share there and is a lower bound on the time lost outside. The same model for obsWhy, lossF and slowframe.ext (not D1)
            const ownS = ownF === frame - 1 ? ownMs / 1000 : 0, ownK = ownS > 0 ? Math.max(0, Math.ceil(ownS / dtfLast) - 1) : 0, dtOut = dtNow - ownK * dtfLast;
            if (dtNow > 2.5 * dtfLast && obsLast !== "dt" && !obsWhy) { if (dtOut > 2.5 * dtfLast) obsWhy = "dt" + Math.round(dtNow * 1000); else ownLongN++; }
            // a lost frame: a missed vsync doubles the frame time, 1.5 of the median is the midpoint between one frame and two. The plans of the next
            // 30 frames want two steps of slack (report 4.4)
            if (dtNow > 1.5 * dtfLast && dtOut > 1.5 * dtfLast) lossF = frame;
            if (slowPend) { slowPend.dtNext = f4(dtNow); send(slowPend); slowPend = null; }   // the frame after a slow plan: how long the game's frame got
            // Every lost frame, and every frame of ours over 3/4 of a period, is sent with where that time went (report 2.9): k periods this frame,
            // ext the periods lost that our own time does not explain (ownK above, from the hook's whole time). A lost frame is always sent; heavy
            // frames that lost none, 400 a run and then every 10th
            if (lastFB) { const lf = lastFB; lastFB = null;
                if (lf.f === frame - 1 && (dtNow > 1.5 * dtfLast || lf.ms >= 750 * dtfLast && (sfN++ < 400 || sfN % 10 === 0))) {
                    const k = Math.max(1, Math.round(dtNow / dtfLast)), x = Math.max(0, Math.ceil(lf.ms / (1000 * dtfLast)) - 1);
                    send(Object.assign({ kind: "slowframe" }, lf, { dtNext: f4(dtNow), k, ext: Math.max(0, k - 1 - x) })); } }
            if (planF === frame - 1 && dtNow > dtAfterMax) dtAfterMax = dtNow;
            // report D1: the game's time since the last plan against the frames the plan assumed: a quarter of a step off before the next plan is due,
            // and the plan is redone now. The step itself stays three median frames (dtDev counts at the plan). The game's whole time, whoever lost
            // it: the runner moves dt * v either way. Subtracting our own time made a frame of 1/60 after a 15 ms plan look 1.7 ms long, a quarter step
            // off on the very next frame (live1: 1014 of 1309 redone plans with no frame lost); taking off the whole periods it explains (ownK) missed
            // the frames lost after plans of 17-33 ms (live1 f13786). And never twice for one loss: a plan redone for it can lose a frame of its own,
            // so none is redone again before the next plan on the cadence
            if (planF >= 0 && frame > planF) { if (frame - planF === 1) dtSP = 0;
                dtSP += dtNow;
                if (frame % 3 !== 0 && !forcePlan && planFc !== "dt" && Math.abs(dtSP - (frame - planF) * dtfLast) > 0.75 * dtfLast) { forcePlan = "dt"; dtFN++; } }
            // the game shifts the whole world back to z = 0 now and then (floating origin): everything cached is stale then
            // (the shift itself is the game's WorldReposition, hooked below; the jump in z stays as the check for a shift the hook did not see)
            if (reposAmt !== 0 || pz < lastPz - 200 || pz > lastPz + 2000) {
                // the game moves the world by the amount along z (WorldReposition 0x1f48320: position + a static direction * amount; report W2: -amount)
                // and the cached bounds move with it. The sign is the one the runner's own jump shows; a jump that fits neither, or one the hook did
                // not see (a teleport), drops the caches as before
                const moved = pz - lastPz, sh = reposAmt === 0 ? NaN : Math.abs(moved + reposAmt) < 60 ? -reposAmt : Math.abs(moved - reposAmt) < 60 ? reposAmt : NaN;
                SJmain.shift(sh); if (SJshadow) SJshadow.shift(sh); snShift(sh);
                send({ kind: "origin", f: frame, from: r1(lastPz), to: r1(pz), by: reposAmt !== 0 ? "event" : "jump", amount: r1(reposAmt), kept: sh === sh ? r1(sh) : false }); reposAmt = 0; obsWhy = "origin"; pred = null; predOld = null;
            }
            const dzTick = pz - lastPz;   // forward travel since the last pass, taken before lastPz moves (the flight branch read pz - lastPz after it: always 0)
            lastPx = px; lastPy = py; lastPz = pz;
            // ---- every press is checked against what the game did with it (report 4.2). OnInputAction only queues it (+0x30); the next frame's
            // Update hands it to the motor state (ProcessQueueInput 0x1f4409c). By the second frame: L/R -> IsChangingLane (+0x108) towards the
            // expected TargetLane (+0x11c); U -> JumpCount (+0xec) up or a jump state (Jump eats a press while RunStateInfo.CanAccelerateForward,
            // +0xdd, is off: 0x1f4841c); D -> Rolling or Diving. A press not taken is undone: tgt, rollEnd and lastAct as before it, the queue slot
            // emptied (a press left armed fires later, one no plan holds), and a plan right away
            if (pend) {
                const mh0 = motor.handle as NativePointer, age = frame - pend.f; let q = -1, chg = -1, tl = -9, jc = -1, dd = -1, src = NaN, ok = false;
                try { q = (this.handle as NativePointer).add(0x30).readS32(); chg = mh0.add(0x108).readU8(); tl = mh0.add(0x11c).readS32(); jc = mh0.add(0xec).readS32(); dd = mh0.add(0xdd).readU8(); if (pend.a <= 2) src = mh0.add(0x120).readFloat();
                    if (pend.q !== 0 && q !== pend.q) ok = pend.a <= 2 ? chg !== 0 && tl === pend.tl : pend.a === 3 ? jc > pend.jc0 || (state !== pend.st0 && /Jumping|Flying/.test(state)) : state === "Rolling" || state === "Diving";
                } catch (e) { ok = true; lerr("confirm", e); }
                // a U sent while +0xdd was 0 is eaten for sure (Jump 0x1f48404: jumps only when get_CanJump and +0xdd, sets +0xdd = 1 either way and
                // returns get_CanJump, so the queue slot is cleared as handled): once the slot is cleared and JumpCount stands, it is final at age 1
                const eaten = !ok && pend.a === 3 && pend.dd0 === 0 && pend.q !== 0 && q !== pend.q && jc === pend.jc0;
                if (ok) {   // an L/R taken against a change under way (turn-back or no-op by the game's rule): logged with the lane state the game made of it
                    if (pend.a <= 2 && pend.ln0 && pend.ln0[0] !== 0 && chg >= 0) send({ kind: "conf", f: frame, a: AN[pend.a], age, from: pend.why, rv: pend.rv, ln0: pend.ln0, lane: [chg, tl, f4(src)], exp: pend.tl, x: r1(px) });
                    pend = null; confN++; }
                else if (age >= 2 || eaten) {
                    const why = eaten ? "eaten" : pend.q === 0 ? "dropped" : q === pend.q ? "armed" : "no effect";
                    if (why === "armed") { try { (this.handle as NativePointer).add(0x30).writeS32(0); } catch (e) { lerr("unqueue", e); } }
                    tgt = pend.tgt0; rollEnd = pend.rollEnd0; lastAct = pend.lastAct0; lastLane = pend.lastLane0; lastUF = pend.lastUF0; lastDirA = pend.lastDir0; flyHold = pend.flyHold0;
                    rejN++; send({ kind: "reject", f: frame, a: AN[pend.a], why, age, from: pend.why, st0: pend.st0, st: state, jc0: pend.jc0, jc, dd0: pend.dd0, dd, canJ: pend.canJ, chg, tl, src: pend.a <= 2 ? f4(src) : undefined, ln0: pend.ln0, exp: pend.tl, x: r1(px), y: r1(py), snap: snapAt(pend.f) });
                    rejA = pend.a; rejF = frame; rejWhy = why; rejStuck = pend.a <= 2; pend = null; pred = null; predOld = null; forcePlan = "reject";
                }
            }
            // a change between ground and air, or into or out of a dive, that the last plan did not expect (walked off an edge, landed early, thrown
            // up): plan now, not at the next third frame (report 4.1). RunStateInfo.Grounded (+0xd0, get_Grounded 0x1f47654) and Velocity.y (+0x1d8) by
            // offset: this runs every frame. Ground is the bot's own rule (onGround), the one the plan is given: the raw flag blinks during a lane change
            const mhD = motor.handle as NativePointer; let grRaw = true, vyG = 0, tlG = -9, chgG = 0, srcG = 0;
            try { grRaw = mhD.add(0xd0).readU8() !== 0; vyG = mhD.add(0x1d8).readFloat(); tlG = mhD.add(0x11c).readS32(); chgG = mhD.add(0x108).readU8(); srcG = mhD.add(0x120).readFloat(); } catch (e) { chgG = 0; tlG = -9; lerr("drift", e); }
            // LaneStateInfo (+0x108 IsChangingLane, +0x11c TargetLane, +0x120 SourceLanePosition in lanes) with Round(source) = target: a change turned
            // back before the middle (a "no effect" press, or CancelLaneChanging 0x1f4ad74). No L/R press moves the target then: against the change the
            // reversal gives Round(x / 20) = the same lane (ChangeLane 0x1f49820), along it CanChangeLane 0x1f49060 refuses (armed). It ends when
            // ApplyLaneChangeVelocity 0x1f4af54 drops the flag, which it does before the press is taken once x stands in the target lane (live1 report 2.3)
            const lnStuck = chgG !== 0 && tlG >= -1 && tlG <= 1 && rne(srcG) === tlG && Math.abs(px - tlG * 20) >= 0.01;
            if (!lnStuck) rejStuck = false;
            // a held L/R ends with the lane state that held it (rejT: with its 3 frames): plan now, not at the next third frame (once per chain of
            // held plans: a plan forced here that holds again waits for the cadence)
            if (holdK && !(holdK.why === "noop" ? lnNoopAt(chgG, tlG, srcG, px, holdK.d) : holdK.why === "rejT" ? frame - rejF < 3 : lnStuck)) {
                send({ kind: "holdend", f: frame, a: AN[holdK.a], why: holdK.why, after: frame - holdK.f, lane: [chgG, tlG, f4(srcG)], x: r1(px) });
                if (frame % 3 !== 0 && !forcePlan && !holdK.ff) forcePlan = "hold"; holdK = null; }
            const grNow = onGround(grRaw, state, py, vyG);
            { const cls = (grNow ? "g" : "a") + (state === "Diving" ? "d" : "");
              if (cls !== lastCls) { if (frame % 3 !== 0 && pred && cls !== pred.cls1 && !forcePlan) forcePlan = "state " + lastCls + ">" + cls; lastCls = cls; } }
            // ---- the last plan against what the game did, every frame (report 4.1; live1 report 2.2, 2.6). Its first step frame by frame
            // (planner.c out[49..56] after frames 1 and 2, out[36..43] after 3), at the frame the game's own time has reached since the plan (kf: the
            // frames of the last k by dtRing, a lost frame counts two). Thresholds: x 1.5, and not before the third frame after a press of ours (the
            // game takes it a frame late and its curve is not the step's line); vy one frame of gravity (only in Jumping / Falling: ballistic,
            // Velocity.y exact; a curve jump has its own speed); y one frame at the largest vertical speed in play (where the plan began, the
            // frames expected, the game's now: on a ramp StickToGround's slope speed is in it) plus gravity and 0.2, and on the ground a frame of the
            // step's rise (a ramp met inside the step lifts a frame late); z one frame of running (below); the target lane (+0x11c, from k 2 on: the
            // press is handled a frame after it is sent); at the step's end air / dive / roll as planned. Every breach is counted, the first two of a plan
            // are logged (n: its number on this plan); the first off the plan cadence plans at once. The plan that made did not press: the old one is checked on to its end
            // (predOld, logged with old 1, plans nothing)
            let driftS = "";
            { const airN = grNow ? 0 : 1, diveN = state === "Diving" ? 1 : 0;
              const chk = (P: any, old: boolean) => {
                const k = frame - P.f; if (k < 1 || k > 3) return;
                let dtK = 0; if (dtCnt >= k) for (let j = 1; j <= k; j++) dtK += dtRing[(dtI + 32 - j) & 31];
                const kf = dtK > 0 ? Math.max(1, Math.round(dtK / dtfLast)) : k, bad: string[] = [];
                const e: number[] = kf >= 3 ? [P.x, P.y, P.vy, P.air] : P.fr ? P.fr[kf - 1] : [P.x0 + (P.x - P.x0) * kf / 3, P.y0 + (P.y - P.y0) * kf / 3, P.vy0 + (P.vy - P.vy0) * kf / 3, P.air];
                const vyMax = Math.max(Math.abs(P.vy0), Math.abs(P.vy), Math.abs(vyG), P.fr ? Math.abs(P.fr[0][2]) : 0, P.fr ? Math.abs(P.fr[1][2]) : 0);
                const thr = vyMax * dtfLast + P.g * dtfLast * dtfLast + 0.2 + (P.vy0 === 0 && !P.air ? Math.abs(P.y - P.y0) / 3 : 0);
                if (kf <= 3) {
                    if (frame - lastLane >= 3 && Math.abs(px - e[0]) > 1.5) bad.push("x");
                    if (e[3] && airN && (state === "Jumping" || state === "Falling") && Math.abs(vyG - e[2]) > P.g * dtfLast) bad.push("vy");
                    if (Math.abs(py - e[1]) > thr) bad.push("y"); }
                if (k >= 2 && !pend && tlG !== -9 && tlG !== P.lane - 1) bad.push("lane");
                if (kf === 3 && (airN !== P.air || diveN !== P.dive)) bad.push("state");
                if (kf === 3 && P.roll > 0 && !P.air && !P.dive && airN === 0 && state !== "Rolling") bad.push("roll");
                // z two ways: against the game's own time since the plan (the runner's speed or position differs from the model: a breach) and against
                // the plan's three median frames (the frames ran long: only counted, zdrift; kf has the lost frame and the dt guard above replans for it)
                const dz = pz - P.z - P.dz * k / 3, dzG = dtK > 0 ? pz - P.z - P.v * dtK : 0;
                if (Math.abs(dzG) > P.v * dtfLast) bad.push("z");
                else if (Math.abs(dz) > P.v * dtfLast && !old) zDriftN++;
                if (!bad.length) return;
                driftFr++; P.n++; if (P.n === 1 && !old) driftN++;
                let fc = 0; if (!old && !P.forced) { P.forced = true; if (frame % 3 !== 0 && !forcePlan) { forcePlan = "drift"; fc = 1; } }
                if (!old && !driftS) driftS = " DRIFT:" + bad.join(",");
                /* pf: the plan's frame, kf: frames by the game's time, n: the breach's number on that plan, lr: frames since our last L/R, thr: the y threshold, fc: this breach forced a plan, old: a plan already redone */
                if (P.n > 2) { driftQN++; return; }   // two events a plan at most (its old checks included); the rest only counted (tick guard.driftQ)
                send({ kind: bad.length === 1 && bad[0] === "x" && (P.lc > 0 || chgG) ? "lcdiff" : "drift", f: frame, k, kf, pf: P.f, n: P.n, lr: Math.min(999, frame - lastLane), thr: r1(thr), fc, old: old ? 1 : undefined, what: bad.join(","), a: P.a,
                    pred: [r1(e[0]), r1(e[1]), r1(e[2]), e[3], P.dive, P.roll, P.lane - 1, P.lc], now: [r1(px), r1(py), r1(vyG), airN, diveN, state, tlG], dz: r1(dz), dzG: r1(dzG) });
              };
              if (pred) chk(pred, false);
              if (predOld) { chk(predOld, true); if (frame - predOld.f >= 3) predOld = null; } }
            // the roll clock is the game's own flag (graphics controller +0x1f0, IsRolling): set when the roll clip is triggered, cleared by its
            // RollFinished event a clip later (rollLen; 33-34 frames seen). A jump moves the event to 9-12 frames after the jump (sneakers 12-15), a lane
            // change on the ground to 2-5 after it; while the flag is set a new Down starts no clip, so that roll dies with the pending event.
            // The clip is measured on rolls nothing cut short: no press after the rise, Rolling or Diving all along (median of the last 9)
            if (!gfxTried) { gfxTried = true; try { for (const o of Il2Cpp.gc.choose(findClass("SYBO.Subway.CharacterGraphicsController"))) { if ((o.handle as NativePointer).add(0xb8).readPointer().equals(motor.handle as NativePointer)) { gfxH = o.handle as NativePointer; break; } } } catch (e) { } send({ kind: "gfx", f: frame, ok: !!gfxH }); }
            // report W3: the bot's layer numbers (OBST_MASK: 10, 13, 21) are literals; the game's own table (Layers: static Layer objects, get_Value) is
            // logged once so a changed numbering shows
            if (!layersLogged) { layersLogged = true; try { const o: any = {}; for (const fd of findClass("Layers").fields) { if (!fd.isStatic) continue; try { const v: any = fd.value; if (v && v.method) o[fd.name] = v.method("get_Value").invoke(); } catch (e) { o[fd.name] = "?"; } } send({ kind: "layers", mask: OBST_MASK, layers: o }); } catch (e) { lerr("Layers", e); } }
            if (gfxH) { const fl = gfxH.add(0x1f0).readU8() !== 0;
                if (fl && !rollFlag) { flagRise = frame; rollEnd = frame + Math.round(rollLen(dtfLast)); rollClean = true; }
                if (fl && rollFlag && (lastAct >= flagRise || (state !== "Rolling" && state !== "Diving"))) rollClean = false;
                if (!fl && rollFlag) { const age = frame - flagRise; if (Math.abs(frame - rollEnd) > 2) send({ kind: "rollend", f: frame, n: ++rollOddN, exp: rollEnd, age, st: state, clean: rollClean });
                    if (rollClean && age >= 20 && age <= 60) { rollClipS.push(age * dtfLast); if (rollClipS.length > 9) rollClipS.shift(); const m = rollClipS.slice().sort((p, q) => p - q)[rollClipS.length >> 1];
                        if (!(Math.abs(m - (live.rollClip || 0)) < 0.5 * dtfLast)) { send({ kind: "rollclip", f: frame, s: Math.round(m * 1e4) / 1e4, fr: Math.round(m / dtfLast * 10) / 10, was: live.rollClip || "fallback 34 frames", n: rollClipS.length }); live.rollClip = m; } } }
                // the flag is cleared only by the clip's RollFinished event (HandleRollingEnded 0x1f6f3bc). Should the event never come (report R9), the flag
                // would stand for good and no Down would ever be planned: up well past any clip (the clip and 45 frames more), it counts as down
                if (fl && !rollStuck && frame - flagRise > rollLen(dtfLast) + 45) { rollStuck = true; send({ kind: "rollstuck", f: frame, age: frame - flagRise, st: state }); }
                if (!fl) rollStuck = false;
                rollFlag = fl; }
            if ((state === "Rolling" || state === "Diving") && prevState !== "Rolling" && prevState !== "Diving") rollStart = frame;
            // which curve jump this is, from the jump's own settings in the state object (motor+0x1a8): IsUserTriggeredJump, +0x3b, is set for a jump
            // of the abilities' JumpCurveOverride (super sneakers; ForceCustomJump 0x1f48c58) and clear for a forced launch (pogo stick). Report D11
            if (state !== "CustomJumping") sneakJump = false; else { try { sneakJump = (motor.handle as NativePointer).add(0x1a8).readPointer().add(0x3b).readU8() !== 0; } catch (e) { lerr("cjFlags", e); sneakJump = sneakers; } }
            // a pogo-stick launch and a jetpack flight: the pickups that start them, as the pw event's ev. A flight's pickup is the jetpack nearest
            // the runner as the flight starts (within the same 10 frames, in z); it counts if the flight was a jetpack's (flyMode, LastFlightMode
            // +0xf4: 1), not a headstart's. Items passed in a flight are flushed only after it, together
            if (state === "CustomJumping" && !sneakJump && prevState !== "CustomJumping") cjLaunchF = frame;
            if (state === "Flying" && prevState !== "Flying") { flyPw = ""; let best = 10 * dtfLast * Math.max(vzNow, 1); for (const k in SJmain.pwTrack) { const p = SJmain.pwTrack[k], d = Math.abs(zNow(p) - pz); if (p.n === "Jetpack" && d <= best) { best = d; flyPw = k; } } }
            if (prevState === "Flying" && state !== "Flying") { flyPwGot = flyMode === 1 ? flyPw : ""; flyPw = ""; }
            prevState = state;
            // CharacterInfo (power-ups, stumble) is found by a heap scan of ~40 ms: never on a plan frame nor on findPec's, at most 3 tries a run
            if (!ciH && frame % 3 === 1 && !forcePlan && frame > 10 && ciTries < 3 && frame - ciTried > 600 && frame - pecTried > 30) { const tq = Date.now(); findCi(motor.handle as NativePointer); fb.path = "ci"; fb.ci = Date.now() - tq; fb.own = 1; }
            // PowerupEventController (board calls): the same kind of heap scan (44 ms at f3 in live1), ahead of time, on a frame with no plan either
            if (!pec && frame % 3 === 2 && !forcePlan && frame > 10 && frame - pecTried > 600 && frame - ciTried > 30) { pecTried = frame; fb.path = "pec"; fb.pec = findPec(); fb.own = 1; }
            if (frame % 3 !== 0 && !forcePlan) return ret;
            // input: a paused run drops every press (OnInputAction checks _runPaused: controller +0x28 -> +0x20; the halt block above returns on it),
            // and the motor's states take none while AllowInput (+0x1d0) is off (MotorState.ProcessInput 0x2029640). Both read once, in the halt block
            const allowIn = hAl, inRead = hRd;
            if (allowIn !== live.allowIn) { live.allowIn = allowIn; send({ kind: "input", f: frame, allow: allowIn }); }
            const inOK = allowIn;   // a press now would be dropped: none is sent, and tgt does not move
            // a motor state the model has no physics for (DeterministicJumping, Treadmilling, Idle, ...): a plan on Running physics would act on a
            // world that is not there, so the bot only watches (report 4.10). The tick heartbeat goes on while the run moves
            if (!KNOWN_ST.test(state)) {
                if (uState !== state) { if (!uState) uStateF = frame; uState = state; send({ kind: "ustate", on: true, f: frame, st: state, x: r1(px), y: r1(py), z: r1(pz) }); }
                if (frame % 30 === 0 && pz !== uStateZ) { uStateZ = pz; send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: 0, ms: 0, msMax: 0, part: "watch", s: state }); }
                prevAlive = 200; cutRun = 0; pred = null; predOld = null; forcePlan = ""; planF = -9; dtSP = 0; fb.path = "watch"; return ret;   // no plan: the dt check (D1) waits for the next one
            }
            if (uState) { send({ kind: "ustate", on: false, f: frame, st: uState, frames: frame - uStateF, now: state }); uState = ""; obsWhy = obsWhy || "state"; }
            const forced = forcePlan; forcePlan = ""; if (forced) forcedN++;
            const obs = obsWhy; obsWhy = ""; obsLast = obs.replace(/[0-9]+$/, "");   // this plan only looks (no press, no board): after a halt, a long frame, an origin shift, a revive
            // jetpack / flight: the motor holds the height and the game handles the run, nothing to plan. Keep the tick
            // heartbeat (play.py taps the screen after 7 s without one; flights last longer).
            // the same goes for a run on the station / tunnel roof (y 92, where the pogo stick drops us): the planner knows no floor there
            // falling back down from a pogo stick is planned like any other fall: the landing lane has to be chosen up there
            // (steering started at y 70, the fall was too fast by then: landed in a lane closed in by trains, died)
            // ...and so is the dive such a plan begins with: taken for a flight, it lost the rest of its plan down to y 70 (f7356 of the run of 2026-12-12:
            // D, then R 0.05 s later; the R was never pressed, the next plan came 21 frames on at vy -317 with no way out, and a train took the board)
            if (state === "Flying" || (py > 70 && state !== "Falling" && state !== "Diving")) {
                planF = -9; dtSP = 0; fb.path = "fly";   // no plan up here: the dt check (D1) would count the whole flight against the last plan
                // LaneStateInfo (+0x108 IsChangingLane, +0x10c elapsed, +0x110 duration, +0x11c TargetLane, +0x120 SourceLanePosition in lanes) and, in a
                // flight, RunStateInfo.LastFlightMode (+0xf4: 1 jetpack, 2 headstart) and LandingPoint (+0xfc: _startZ + _flightDistance, where
                // FlyingState.OnBeforeMovement 0x202a374 calls FinishFlight; ExtendFlight moves it, FinishFlight zeroes both)
                const mhF = motor.handle as NativePointer; let chgF = 0, elF = 0, durF = 0, tlF = -9, srcF = 0, mode = 0, land = 0;
                try { chgF = mhF.add(0x108).readU8(); if (chgF) { elF = mhF.add(0x10c).readFloat(); durF = mhF.add(0x110).readFloat(); tlF = mhF.add(0x11c).readS32(); srcF = mhF.add(0x120).readFloat(); }
                    if (state === "Flying") { mode = mhF.add(0xf4).readS32(); land = mhF.add(0xfc).readFloat(); } } catch (e) { lerr("flyLane", e); }
                prevAlive = 200; cutRun = 0; if (frame > flyHold) tgt = chgF && tlF >= -1 && tlF <= 1 ? tlF : Math.max(-1, Math.min(1, Math.round(px / 20)));
                prevGrounded = false; lastTickF = -9;   // nothing of the planning state carries over a flight (a stale "was grounded" opened a fake forgiving-jump window: three jump presses in mid-air)
                // nothing can be hit up here; steer to the lane with the most coins at flight height just ahead
                if (!BARE && coinTick++ % 4 === 0) coinsNow(pz, 700);   // bare: no coins read, the search below finds nothing to turn for
                // the magnet, read up here too: the powers below are not reached in a flight, and one that ran out during it went on making the flight's
                // coins worth nothing until the landing (live7: on at f4428, flight f4869..f5475, off only at f5475; a magnet lasts 600 frames)
                if (!BARE) try { let mg = false; if (ciH && ciH.add(0x28).readPointer().equals(mhF) && eachPower((nm, p, c, s) => { if (nm === "PowerConfigMagnet" && s === 1) mg = true; })) setMagnet(mg); } catch (e) { lerr("flyMagnet", e); }
                // forward speed: the flight speed in a flight (jetpack 2 x ForwardSpeedTarget, headstart 400/550/700), the run speed on the roof
                const vzF = vzNow > 1 ? vzNow : dzTick / dtfLast;
                // a lane change up here is as long as GetLaneChangeDuration (0x1f4922c: abilities' LaneChangeDuration / max(1, Velocity.z / MinSpeed))
                // x Velocity.z: the jetpack's own LaneChangeAbility in a jetpack flight, the plain 0.27 x 140 = 37.8 in a headstart and on the roof.
                // Read once a flight / roof stretch (and again when the flight mode changes), then from the game's own duration of our first change
                if (mode !== flyMode) { if (flyMode === 2) { hsLandF = frame; hsLandAir = false; } if (mode) send({ kind: "flymode", f: frame, mode, was: flyMode, land: r1(land - pz), vz: r1(vzF) }); flyMode = mode; flyLcLen = -1; }
                if (flyLcLen < 0) { let d = NaN; try { d = motor.method("GetLaneChangeDuration").invoke() as number; } catch (e) { lerr("flyLaneDuration", e); }
                    if (d > 0.01 && d < 5) flyLcLen = d * vzF; else { flyLcLen = state === "Flying" ? 100 : 40; lerr("flyLaneDuration", "read " + d + ", fallback " + flyLcLen); }
                    send({ kind: "flylc", f: frame, st: state, mode, by: "GetLaneChangeDuration", dur: f4(d), vz: r1(vzF), use: r1(flyLcLen) }); }
                if (chgF && flyLcAt >= 0 && durF > 0.01 && durF < 5) { const m = durF * vzF; if (Math.abs(m - flyLcLen) > 0.5) send({ kind: "flylc", f: frame, st: state, mode, by: "LaneStateInfo", dur: f4(durF), vz: r1(vzF), use: r1(m), was: r1(flyLcLen) }); flyLcLen = m; flyLcAt = -1; }
                // the path that passes through the most coins, by their real x: stay, or one lane change after some distance, then maybe one more.
                // (it was a vote by lane over the next 520: it turned at once, away from the coins right ahead, late for a line that had
                // already begun, and coins between two lanes belonged to no path at all)
                const cnt = [0, 0, 0];
                const D = flyLcLen, x0 = px, xt = tgt * 20;
                const a0 = chgF && durF > elF ? (durF - elF) * vzF : Math.abs(xt - x0) / 20 * D;   // a change already under way ends a0 ahead (the game's remaining time when it is one)
                // the flight ends at the landing point (the jetpack's coins end there too: JetpackCoinSpawner MoveNext 0x1fc2ae0): no coin past it counts, and
                // no change is begun that would still be under way when the fall starts (at most half a pass late: the press waits for the pass nearest to d1)
                const passZ = 3 * vzF * dtfLast, remain = state === "Flying" && land > pz ? land - pz : 1e9, dEnd = remain - D - passZ / 2;
                const fc: number[] = []; for (const c of SJmain.coinZ) { const dz = zNow(c) - pz; if (dz > 4 && dz < 420 && dz < remain && Math.abs(c.y - py) < 30 && (c.l >= 8 || !live.magOn)) { fc.push(dz, c.x, c.l >= 8 ? 30 : 1); cnt[c.l & 7] += c.l >= 8 ? 30 : 1; } }
                const xAt = (dz: number, d1: number, l1: number, d2: number, l2: number) => {
                    if (dz < a0) return x0 + (xt - x0) * (dz / Math.max(1, a0));
                    if (dz < d1) return xt;
                    if (dz < d1 + D) return xt + (l1 * 20 - xt) * ((dz - d1) / D);
                    if (dz < d2) return l1 * 20;
                    if (dz < d2 + D) return l1 * 20 + (l2 - l1) * 20 * ((dz - d2) / D);
                    return l2 * 20; };
                const sc = (d1: number, l1: number, d2: number, l2: number) => { let s = 0; for (let j = 0; j < fc.length; j += 3) if (Math.abs(fc[j + 1] - xAt(fc[j], d1, l1, d2, l2)) < 6) s += fc[j + 2]; return s; };
                let best = sc(1e9, tgt, 1e9, tgt), bD = 1e9, bL = tgt; const stay = best;
                if (fc.length) for (let d1 = a0; d1 < 240 && d1 <= dEnd; d1 += 5) for (const dl of [-1, 1]) { const l1 = tgt + dl; if (l1 < -1 || l1 > 1) continue;
                    let s = sc(d1, l1, 1e9, l1);
                    for (let d2 = d1 + D; d2 < 360 && d2 <= dEnd; d2 += 30) for (const dl2 of [-1, 1]) { const l2 = l1 + dl2; if (l2 < -1 || l2 > 1) continue; const s2 = sc(d1, l1, d2, l2) - 0.2; if (s2 > s) s = s2; }
                    s -= 0.3 + d1 * 0.0005;   // a move has to pay for itself; of equal ones the earlier
                    if (s > best + 0.01) { best = s; bD = d1; bL = l1; } }
                flyInfo = "coins " + cnt.map(r1).join("/") + " stay" + r1(stay) + " best" + r1(best) + (bD < 1e8 ? " " + (bL > tgt ? "R" : "L") + "@" + Math.round(bD) : "") + " lc" + r1(D) + (remain < 1e8 ? " land" + r1(remain) : "");
                // steering only in level flight / on the high roof / at the top of a pogo-stick jump: a lane change begun while dropping out of a flight was still under way when planning resumed.
                // Pogo: its coin arc ends in a power-up at y ~162 (the apex). Planning resumes only at Falling (the apex), too late to change lanes
                // for it (live2 f5850, f9516, f13608: seen here as best L@0 / R@30 / L@25, missed), so the change is pressed from up here.
                // Pressed on the pass nearest to d1 (the next one is passZ further). While a change is under way ChangeLane 0x1f49468 refuses a press
                // (CanChangeLane 0x1f49060): the same way ((TargetLane - SourceLanePosition) x dir >= 0), and the other way until RunDistanceWhileLaneChanging
                // (+0x118) reaches config.MinimumTravelBeforeAllowingLaneChange (cfg +0x44, minTravel). A refused press is not dropped: the input controller keeps
                // it queued (+0x30) and tries it each frame for up to 0.5 s (ProcessQueueInput 0x1f4409c), and the bot's qstale clear loses it. None is sent then
                const sameDir = chgF !== 0 && (tlF - srcF) * (bL > tgt ? 1 : -1) >= 0;
                const noopF = chgF !== 0 && !sameDir && Math.abs(px - tlF * 20) >= 0.01 && revTarget(srcF, px / 20, bL > tgt ? 1 : -1) === tlF;   // a turn-back that would change nothing (revTarget)
                let revEarly = false; if (chgF !== 0 && !sameDir && minTravel >= 0) { try { revEarly = mhF.add(0x118).readFloat() < minTravel; } catch (e) { lerr("flyTravel", e); } }
                if ((state === "Flying" || state === "Running" || (state === "CustomJumping" && !sneakJump)) && bD < passZ / 2 && Math.abs(px - tgt * 20) < 2 && !sameDir && !noopF && !revEarly && frame - lastAct >= 4 && inOK && !obs) {
                    const dirA = bL > tgt ? "R" : "L";
                    const pq = mkPend(dirA === "L" ? 1 : 2, "fly", state);
                    this.method("OnInputAction").invoke(ACT[dirA]); lastAct = frame; lastLane = frame; lastDirA = dirA === "L" ? 1 : 2;
                    tgt = bL; flyHold = frame + 24; flyLcAt = frame;   // the lane we are heading for, as in the planned branch (it was left at the old lane: the planner then saw a lane change the other way)
                    pq.tl = bL; pq.ln0 = [chgF, tlF, f4(srcF)]; pq.rv = chgF ? 1 : 0; try { pq.q = (this.handle as NativePointer).add(0x30).readS32(); } catch (e) { } pend = pq;
                    send({ kind: "act", f: frame, a: dirA, why: "fly", s: flyInfo, lane: pq.ln0, tl: bL, rv: pq.rv });
                }
                if (frame % 30 === 0) send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: 0, ms: 0, msMax: 0, part: "fly", s: "lane" + tgt + " y" + r1(py) + " " + state + " " + flyInfo + (state === "Flying" ? " mode" + mode : "") });
                return ret;
            }
            // out of a flight / off the roof: the next one reads its lane change length afresh. A headstart's landing moves the run speed on
            // (HeadStartPowerEffect.HandleFlightFinished 0x1f507a4 -> AdjustSpeedTarget 0x1f4a7d0: ElapsedRunTime += _landSpeedOffset x SpeedIncreaseTime)
            if (flyLcLen >= 0 || flyMode) { if (flyMode === 2) { hsLandF = frame; hsLandAir = false; } flyMode = 0; flyLcLen = -1; flyLcAt = -1; }
            const t0 = Date.now(); stage = "state"; fb.path = "plan"; fb.own = 1;   // set here: a plan that throws still counts its own time
            const mh = motor.handle as NativePointer;
            // gravity and jump height as the motor's physics takes them: Abilities.Gravity (backing field +0x7c, what ApplyGravity loads) and Abilities.JumpHeight
            let grav = 200, jumpH = 20, jhRaw = 0;
            try { const ab = abilOf(mh); if (!ab) throw new Error("motor has no abilities object");
                const g = Math.abs(abilH.add(0x7c).readFloat()), h = mJH.invoke() as number;
                if (g > 20 && g < 2000) grav = g; else lerr("Gravity", "read " + g);
                if (h > 3 && h < 200) jumpH = jhRaw = h; else lerr("JumpHeight", "read " + h);
            } catch (e) { lerr("abilities", e); }
            // the plain jump, for when the sneakers run out: taken only with no jump ability on (the sneakers' ability can outlive their flag by a
            // few frames, and its height then made a plain jump look like a sneakers jump to the planner)
            const plainNow = !sneakers && frame - sneakOffAt > 30 && live.curve !== 2 && state !== "CustomJumping";
            if (plainNow) live.jhN = jumpH; else if (!sneakers && live.jhN > 0) jumpH = live.jhN;
            // super sneakers with no height read: 37.5, the peak fitted before the game's own value (40) was read. Logged; a height the game did give is taken as it is
            if (sneakers && !(jhRaw > 0)) { lerr("JumpHeight(sneakers)", "not read with the sneakers on, fallback 37.5"); jumpH = 37.5; }
            { const lk = grav + "/" + jhRaw + "/" + (sneakers ? 1 : 0); if (lk !== live.key || (sneakers && live.curve !== 2 && frame % 30 === 0)) { if (lk !== live.key) live.dirty = true; live.key = lk;   // with the sneakers on and no curve seen yet: again twice a second (the ability may come a few frames after the flag)
                try { const c = abilO ? abilO.method("get_JumpCurveOverride").invoke() as Il2Cpp.Object : null; if (c) { live.curve = c.isNull() ? 1 : 2; live.curveP = c.isNull() ? null : c.handle; } } catch (e) { lerr("JumpCurveOverride", e); } } }   // the curve comes with a jump ability, which changes the height or the sneakers: read on that change only
            // the frame time the plan assumes: the median of the last 32 frames (a dropped frame now and then does not make the next ones longer, a mean
            // would have run the whole 10 s ahead fast after each). The planner's step is three of them, to 0.5 ms: at a steady 60 fps exactly 0.05
            let dtMed = 0, tScale = 0; if (dtCnt >= 16) { const a = Array.from(dtRing.subarray(0, dtCnt)).sort((p, q) => p - q); dtMed = a[dtCnt >> 1]; }
            const stepDt = dtMed > 0 ? Math.max(0.04, Math.min(0.07, Math.round(3 * dtMed * 2000) / 2000)) : 0.05, dtf = dtMed > 0 ? dtMed : 1 / 60; dtfLast = dtf;
            const dt3 = dtCnt >= 3 ? dtRing[(dtI + 31) & 31] + dtRing[(dtI + 30) & 31] + dtRing[(dtI + 29) & 31] : 0;
            if (timeSF) { try { tScale = timeSF.add(0x14).readFloat(); } catch (e) { lerr("timeScale", e); } }
            // report D9: a time scale other than 1 (slow motion). The step itself follows the game's own frame time (+0x04), this only says so
            if (tScale > 0 && Math.abs(tScale - 1) > 0.01 && frame - tsLogF >= 300) { tsLogF = frame; send({ kind: "timescale", f: frame, ts: f4(tScale), dt: f4(dtMed), step: stepDt }); }
            // report D1: the three frames since the last plan against the step the plan assumes (counted in the tick's guard block)
            if (dt3 > 0 && Math.abs(dt3 - stepDt) > 0.25 * stepDt) dtDevN++;
            // power-ups and the stumble window, from the runner's CharacterInfo. Power: +0x38 elapsed, +0x3c duration, +0x40 cooldown timer, +0x44 time ratio,
            // +0x78 config, +0x80 status (1 = active); GetRealTimeLeft = (duration - elapsed) / ratio. StumbleBehaviour (CharacterStumble +0x60): +0x3c state,
            // +0x70 group timer -> +0x20 entries (each: +0x10 active, +0x18 time left). The board's Power: status 1 active, 2 on cooldown (Deactivate
            // 0x1f34f70, for PowerConfig._cooldown +0x18 seconds), 3 paused (jetpack, random board); in all three HandleDoubleTap gives no board
            // (IsPowerActive 0x1f7518c for types 1 and 204), and only 1 takes a crash (HandleRevive 0x25c4954)
            let snkLeft = -1, boardSt = -1, boardCd = 0, stumSt = -1, stumLeft = 0, rbSt = -1, pwRead = false, magOn = false;
            try {
                if (ciH && !ciH.add(0x28).readPointer().equals(mh)) ciH = null;
                if (ciH) {
                    pwRead = eachPower((nm, p, c, s) => {
                        if (/SuperSneaker/.test(nm)) { const r = p.add(0x44).readFloat(), tl = (p.add(0x3c).readFloat() - p.add(0x38).readFloat()) / r; if ((s === 1 || s === 3) && r > 0 && tl >= 0 && tl < 600) snkLeft = tl; }   // 3: paused under a flight power-up (IsActiveOrPaused 0x1f33ba8: status & ~2 == 1), the time left holds
                        else if (nm === "PowerConfigDefaultBoard") { boardSt = s; boardCd = p.add(0x40).readFloat(); const cc = c.add(0x18).readFloat(); if (cc >= 0 && cc < 120) live.boardCd = cc; else lerr("boardCooldown", "read " + cc); }
                        else if (nm === "PowerConfigMysteryRandomBoard") rbSt = s;
                        else if (nm === "PowerConfigMagnet" && s === 1) magOn = true; });
                    if (pwRead) setMagnet(magOn);
                    const cs = ciH.add(0x30).readPointer(), sb = cs.isNull() ? NULL : cs.add(0x60).readPointer();
                    if (!sb.isNull()) { stumSt = sb.add(0x3c).readS32(); const gt = sb.add(0x70).readPointer(), en = gt.isNull() ? NULL : gt.add(0x20).readPointer();
                        if (!en.isNull()) { const n = en.add(0x18).readS32(); for (let i = 0; i < n && i < 8; i++) { const g = en.add(0x20 + 8 * i).readPointer(); if (!g.isNull() && g.add(0x10).readU8() !== 0) { const t = g.add(0x18).readFloat(); if (t > stumLeft && t < 60) stumLeft = t; } } } }
                    if (stumSt !== live.stumSt) { live.stumSt = stumSt; send({ kind: "stumst", f: frame, st: stumSt, left: f4(stumLeft) }); }
                }
            } catch (e) { lerr("powers/stumble", e); }
            const vel: any = motor.field("Velocity").value;
            const vzR = vel.field("z").value as number;
            // forward speed: Velocity.z as it is, no floor (report SPD-2). StartMotor (0x1f478fc: run start, revive) sets it to 0 until the first grounded
            // frame, and a stopped motor (IsActive +0x1e8 off) does not move: no plan below half of MinSpeed (abilities +0x70) or with the motor stopped
            { let minS = 0, act = 1; try { minS = abilH.add(0x70).readFloat(); act = mh.add(0x1e8).readU8(); } catch (e) { lerr("lowSpeed", e); }
              if (!(minS > 1 && minS < 5000)) { lerr("MinSpeed(lowSpeed)", "read " + minS + ", fallback " + (live.spStart || 140)); minS = live.spStart || 140; }
              if (vzR < 0.5 * minS || !act) { if (!lowV) send({ kind: "lowspeed", f: frame, vz: r1(vzR), min: r1(minS), active: act, st: state }); lowV = true; prevGrounded = false; lastTickF = -9;
                  if (frame % 30 === 0) send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: r1(vzR), ms: 0, msMax: 0, part: "lowspeed", s: state });   // the heartbeat: play.py taps the menu after 7 s without one
                  planF = -9; dtSP = 0; fb.path = "low"; return ret; }
              if (lowV) { lowV = false; send({ kind: "lowspeed", f: frame, end: true, vz: r1(vzR), st: state }); } }
            const speed = vzR;
            // vertical speed: the motor's Velocity.y in every state. A curve jump writes its exact per-frame speed there too (CustomJumpingState.OnBeforeMovement 0x2029010; report D7/D8)
            const vyM = vel.field("y").value as number, vy = vyM;
            // cfg: everything read from the game, at the start of a run, when a value the plan uses changes, and on a new read error
            if (!cfgLogged || ((live.dirty || frame - live.cfgF >= 600) && frame - live.cfgF >= 30)) {
                const why = !cfgLogged ? "run start" : live.dirty ? "changed" : "check";
                cfgLogged = true; live.dirty = false; live.cfgF = frame;
                const c = readCfg(motor), js = JSON.stringify(c.info) + JSON.stringify(c.bad) + JSON.stringify(live.errs);
                diveV = live.diveCfg > 0 ? live.diveCfg : 100;
                if (why === "run start" || js !== live.cfgJs) { live.cfgJs = js; send({ kind: "cfg", f: frame, why, info: JSON.stringify(c.info), now: c.now, bad: c.bad, errs: live.errs,
                    use: { grav, jumpH, stepDt, dtMed: f4(dtMed), sneakers, fjW: live.fjW || "fallback 0.15", rollN: live.rollDur > 0 ? live.rollDur : "clip, measured (fallback 34 frames)", diveV: live.diveCfg || "fallback 90", lcDur: live.lcDur || "fallback 0.5*v", lcCancel: live.lcCancel || "fallback 0.5", curve: live.curve || "not read", ramp: live.ramp || "not yet", jhN: live.jhN, gravCfg: live.gravCfg || "not read", head: [live.hRun || "fallback 9.2", live.hRoll || "fallback 4.7"], pickH: live.collH || "fallback 9 (config)", stick: live.stk ? [live.skipZ, (live.stk & 2) ? "on" : "off"] : "fallback 4, on (config as dumped)", ci: !!ciH,
                         hit: { stumDur: live.stumDur || "fallback 5", upR: live.upR || "fallback 0.66", lowR: live.lowR || "fallback 0.72", cW: live.cW || "fallback 5.66", cD: [live.cD0 || "fallback 8", live.cD1 || "fallback 13"] } } }); }
            }
            const grG = motor.method("get_Grounded").invoke() as boolean, grounded = onGround(grG, state, py, vyM);   // the bot's rule (onGround), as the drift check has it
            if (!grG && grounded) gByN++;   // report G9: how often the bot's own "on the track" rule overrules the game's Grounded (tick guard: gBy)
            // after a headstart: ForwardSpeedTarget (+0xe0) takes the raised ElapsedRunTime from the next frame on (SpeedController.UpdateSpeedTarget 0x1f9c160),
            // while Velocity.z keeps the speed FinishFlight (0x202a1c0) gave it before the raise until the runner is grounded. The plan from the fall runs at
            // Velocity.z: right for the fall, low after the landing (st[43] carries the new target). Logged once in the air and at the landing
            if (hsLandF >= 0) { try { const fst = mh.add(0xe0).readFloat(), et = mh.add(0xf0).readFloat();
                    if (!hsLandAir || grounded) send({ kind: "hsland", f: frame, at: grounded ? "ground" : "air", frames: frame - hsLandF, vz: r1(speed), fst: r1(fst), E: r1(et), st: state }); hsLandAir = true; } catch (e) { lerr("hsland", e); }
                if (grounded || frame - hsLandF > 300) hsLandF = -1; }
            const changing = motor.method("get_IsChangingLane").invoke() as boolean;
            if (prevGrounded && !grounded && state === "Falling") offEdgeAt = frame;
            lastTickF = frame;
            prevGrounded = grounded;
            const cur = Math.max(-1, Math.min(1, Math.round(px / 20)));
            const range = Math.min(2600, speed * stepDt * 200 + 60);   // the planner's horizon (200 steps) and some
            stage = "sense"; senseNow(pz, range); stage = "coins";
            const tA = Date.now();
            if (!BARE && coinTick++ % 6 === 0) coinsNow(pz, Math.min(range, 1200));
            const tB = Date.now();
            nc = 0;
            // every coin we pass: was the runner where the coin was? Summed up twice a minute, with a sample of the misses
            // the game's pickup ray (planner.c, PICK): from half the abilities' ColliderHeight over the feet, the item's own half-height and half-width around it
            const rayY = py + (live.collH > 0 ? live.collH : 9) / 2;
            for (const c of SJmain.coinZ) {
                if (c.l >= 8 || (c as any).done || zNow(c) - pz > 6) continue;
                (c as any).done = 1; csSeen++;
                const okX = Math.abs(px - c.x) < (c.hx || 6.5), okY = Math.abs(c.y - rayY) < (c.hy || 10);
                if (Math.round(c.x / 20) === Math.round(px / 20)) { csO++; if (okX && okY) csOGot++; else if (!okX) csOX++; else csOY++; }
                if (okX && okY) csGot++; else { if (!okX) csX++; else csY++; if (okX && py - c.y > 8 && foN < 14 && frame - foAt > 90 && snaps.length >= 13) { foN++; foAt = frame; send({ kind: "flyover", f: frame, c: [r1(c.x), r1(c.y)], p: [r1(px), r1(py)], s: prevLine.slice(0, 200), snaps: [snaps[snaps.length - 13], snaps[snaps.length - 7], snaps[snaps.length - 3]] }); }   /* flew over a coin in our own lane: the planner inputs of 0.65, 0.35 and 0.15 s earlier, to replay offline why it did not come down */ if (csMissN++ < 60 || csMissN % 25 === 0) send({ kind: "cmiss", f: frame, c: [r1(c.x), r1(c.y)], p: [r1(px), r1(py)], s: prevLine.slice(0, 150) }); }
            }
            if (frame - csAt >= 1800) { send({ kind: "coinstat", f: frame, seen: csSeen, got: csGot, missX: csX, missY: csY, seenOwn: csO, gotOwn: csOGot, missXOwn: csOX, missYOwn: csOY }); csAt = frame; csSeen = csGot = csX = csY = csO = csOGot = csOX = csOY = 0; }
            // a power-up we pass: geo, the runner inside the pickup ray as it passes; ev, the game started what the pickup starts (a pogo stick or super
            // sneakers within the 10 frames before, a tolerance: the stick is taken a few frames before it is passed and the launch has lifted the
            // runner over it by then; a jetpack: the one that started the last jetpack flight, above). own: it was in our lane
            for (const k in SJmain.pwTrack) { const p = SJmain.pwTrack[k]; if (zNow(p) <= pz) { const pl = Math.max(0, Math.min(2, Math.round(px / 20) + 1)), geo = Math.abs(px - p.x) < (p.hx || 6.5) && Math.abs(p.y - rayY) < (p.hy || 10);
                const ev = p.n === "Pogostick" ? frame >= cjLaunchF && frame - cjLaunchF <= 10 : p.n === "SuperSneakers" ? frame >= sneakOnAt && frame - sneakOnAt <= 10 : p.n === "Jetpack" ? k === flyPwGot : false;
                if (k === flyPwGot) flyPwGot = "";
                send({ kind: "pw", f: frame, n: p.n, l: p.l, y: r1(p.y), pl, py: r1(py), hy: r1(p.hy), mt: p.m ? f4(p.m.s) : 0, own: p.l === pl, geo, ev, got: geo || ev }); delete SJmain.pwTrack[k]; } }
            nc = BARE ? 0 : cnNow(pz);   // cn for the planner (cnF, cnMem)
            // runner state for the simulation
            if (!changing || Math.abs(px - tgt * 20) > 21) tgt = cur;
            // the game's own target lane (LaneStateInfo: int at motor+0x11c, lane units): after a side or corner hit the game turns the
            // change back to the lane it started from while IsChangingLane stays set, and our own guess kept the old target (died)
            if (changing) { try { const gl = (motor.handle as NativePointer).add(0x11c).readS32(); if (gl >= -1 && gl <= 1 && gl !== tgt) { send({ kind: "lcfix", f: frame, px: r1(px), was: tgt, now: gl }); tgt = gl; } } catch (e) { } }
            let lc = 0, ldir = 0;
            if (changing && Math.abs(px - tgt * 20) > 1) { const off = Math.abs(px - tgt * 20); /* the planner's own table (sideways speed = half the forward speed, the press step counts two thirds): the entry nearest to where we are. Only a fallback: the planner takes the exact phase from LaneStateInfo (stF[26..29]) when it was read */
                const dL = Math.max(3, 0.5 * speed * stepDt), tab = [20]; let o = 20 - 0.66 * 0.5 * speed * stepDt; while (tab.length < 6 && o > 0.5) { tab.push(o); o -= dL; } tab.push(0);
                const nL = tab.length; let bi = 1; for (let j = 1; j < nL - 1; j++) if (Math.abs(tab[j] - off) < Math.abs(tab[bi] - off)) bi = j;
                lc = off > (tab[0] + tab[1]) / 2 ? nL : nL - bi; ldir = tgt * 20 > px ? 1 : -1; }
            // the game takes a press whenever its one-slot queue is empty (OnInputAction 0x1f4407c; report D5): no three-frame rule. A press of ours
            // still waiting for its check (pend) holds the next one back, so two presses never share the slot
            let qFree = frame - lastAct >= 3; try { qFree = frame - lastAct >= 1 && !pend && (this.handle as NativePointer).add(0x30).readS32() === 0; } catch (e) { lerr("queue", e); }
            const canAct = qFree && inOK && !obs;   // paused / input off: the game would drop the press; a plan that only looks presses nothing
            stF[0] = tgt + 1; stF[1] = lc; stF[2] = ldir; stF[3] = py; stF[4] = grounded ? 0 : vy; stF[5] = grounded ? 0 : 1; stF[6] = state === "Diving" ? 1 : 0;
            if (gfxH) { const left = rollEnd - frame;
                stF[7] = !rollFlag || rollStuck ? (state === "Rolling" ? 1 : 0) : state === "Rolling" ? Math.max(1, Math.floor(left / 3)) : state === "Diving" ? Math.max(1, Math.floor(left / 3)) : -Math.max(1, Math.ceil((left + 1) / 3)); }
            else { const rf = rollLen(dtf);   // the roll's frames, the same value as with the flag
                stF[7] = state === "Rolling" ? Math.max(1, Math.floor((rf - (frame - rollStart)) / 3)) : state === "Diving" ? Math.max(0, Math.floor((rf - (frame - rollStart)) / 3)) : 0; }
            stF[8] = speed; stF[9] = grav; stF[10] = Math.sqrt(2 * grav * jumpH); stF[11] = canAct ? 1 : 0; stF[12] = stepDt; stF[13] = live.diveCfg > 0 ? live.diveCfg : 90; try { const ds = Math.abs(mDS.invoke() as number); if (ds > 50 && ds < 1000) stF[13] = ds; if (ds > 100 && ds < 1000) { if (frame - fastDiveLog > 600) { fastDiveLog = frame; send({ kind: "fastdive", f: frame, v: r1(ds) }); } } } catch (e) { lerr("DiveSpeed", e); }   // after a jetpack or pogo the game arms a fast dive (DiveSpeed from the ability, not the config's -90)   // measured: vy right after the dive step is about -97
            // just walked off an edge: the game still accepts a jump for 0.15 s
            // (the game's own IsInForgivingJumpTimebox is also true at the top of a normal jump, so it is tracked here:
            // grounded -> Falling without a jump of ours, at most 6 frames ago)
            // the game's own forgiving window: ungrounded time (motor+0xd4) under 0.15 s and no jump made yet (JumpCount, +0xec). Our own
            // "was grounded last tick" missed a touchdown between two ticks (dive ended on a roof edge, walked off, no jump offered: died)
            // the window is the game's (config GroundedTimeExtensionForForgivingJumps, +0x54: 0.15 s), counted in the game's own frame time. The ungrounded
            // time grows after the move (UpdateGroundedInfo 0x1f4b41c, from StickToGround / FallingState.OnAfterMovement) and a press runs one frame after
            // it is sent (controller Update -> ProcessQueueInput -> Jump -> get_CanJump), so its last frame is not offered (report J2). DisallowJump
            // (+0x100): get_CanJump is false whatever else holds
            const fjWin = (live.fjW > 0 ? live.fjW : 0.15) / dtf, fjFr = Math.round((fjWin - 1) * 100) / 100;
            let fjLeft = !grounded && state === "Falling" && frame - offEdgeAt < fjFr ? Math.ceil((fjFr - (frame - offEdgeAt)) / 3) : 0, fjUt = fjLeft, jcNow = 0, disJ = false;
            try { const ut = mh.add(0xd4).readFloat(), jc = mh.add(0xec).readS32(); disJ = mh.add(0x100).readU8() !== 0; jcNow = jc;
                if (disJ !== live.noJump) { live.noJump = disJ; send({ kind: "nojump", f: frame, on: disJ, st: state }); }
                // in any airborne state (get_CanJump 0x1f484c8 reads no state; Diving and Jumping hold the time, an airborne roll counts it:
                // UpdateGroundedInfo only from FallingState.OnAfterMovement and StickToGround). fjUt: the window by the time alone (the planner
                // holds it through a jump or a dive and offers it while JumpCount, st[32], is 0), fjLeft: a jump now
                if (!grounded && ut >= 0 && ut < 50 && jc >= 0 && jc < 5) { fjUt = !disJ && ut / dtf < fjFr ? Math.ceil((fjFr - ut / dtf) / 3) : 0; const g = jc === 0 ? fjUt : 0; if (state === "Falling" && g !== fjLeft && fjDiffN++ < 80) send({ kind: "fjdiff", f: frame, ut: Math.round(ut * 1000) / 1000, jc, ours: fjLeft, game: g }); fjLeft = g; } } catch (e) { lerr("forgiving", e); }
            const fj = fjLeft > 0;
            // super sneakers: what is left of them in planner steps, with half a second kept back. From the power itself (GetRealTimeLeft); counted from
            // the pick-up (10 s, measured 584..601 frames) only when the power was not found
            if (sneakers && snkLeft < 0 && ciH) lerr("sneakersTime", "no active SuperSneaker power among the runner's powers");
            stF[18] = sneakers ? Math.max(1, snkLeft >= 0 ? Math.floor((snkLeft - 0.5) / stepDt) : Math.floor((570 * (1 / 60) / dtf - (frame - sneakOnAt)) / 3)) : 0;
            stF[19] = Math.sqrt(2 * grav * (live.jhN > 0 ? live.jhN : live.jhCfg > 0 ? live.jhCfg : 20));   // the plain jump: the height the game gave without sneakers, else the config's
            stF[14] = fjUt; stF[16] = Math.min(99, Math.floor((frame - lastLane) / 3)); stF[17] = lastDirA;
            stF[15] = 0;   // was: the phase in the fitted sneakers table; a jump in progress is the game's curve (cin) or plain physics now
            // the jump in progress as the game itself runs it (CustomJumpingState.OnBeforeMovement 0x2028ef8): CustomJumping (super-sneakers jump, pogo stick) moves
            // along an AnimationCurve, y = min(startY + curve(elapsed / duration) * height, cappedY); from the frame elapsed / duration reaches 1 on it is gravity only.
            // Read from the state object (motor+0x1a8) and handed to the planner as heights per step. Also on the ground: a touchdown before the curve
            // ends does not end the jump (OnAfterMovement 0x202914c returns while JumpT < 1), the curve lifts the runner again where it rises over the floor
            if (cjPend && state !== "CustomJumping") cjPend = null;   // a dive or a landing ended that jump: nothing to compare the prediction with (report D12)
            cinF[0] = 0; cinF[130] = 0; stF[49] = 0;
            if (state === "CustomJumping") {
                try {
                    const so = (motor.handle as NativePointer).add(0x1a8).readPointer();
                    // the jump's own settings (CustomJumpSettings at +0x20: +0x28 speed, +0x38 no double tap, +0x39 fast dive, +0x3a no jump, +0x3b started by the user)
                    { const b0 = so.add(0x38).readU8(), b1 = so.add(0x39).readU8(), b2 = so.add(0x3a).readU8(), b3 = so.add(0x3b).readU8(); stF[49] = 16 + (b0 ? 1 : 0) + (b1 ? 2 : 0) + (b2 ? 4 : 0) + (b3 ? 8 : 0);
                      if (frame - cjSeenF > 3) send({ kind: "cj", f: frame, speed: r1(so.add(0x28).readFloat()), H: r1(so.add(0x2c).readFloat()), T: f4(so.add(0x44).readFloat()), noDoubleTap: !!b0, fastDive: !!b1, noJump: !!b2, user: !!b3, falling: so.add(0x54).readU8() !== 0, sneak: sneakJump }); cjSeenF = frame; }
                    const cvP = so.add(0x20).readPointer(), H = so.add(0x2c).readFloat(), el = so.add(0x40).readFloat(), T = so.add(0x44).readFloat(), y0 = so.add(0x48).readFloat(), yMax = so.add(0x50).readFloat();
                    if (!cvP.isNull() && T > 0.05 && T < 10 && el >= 0 && Math.abs(H) < 1000) {
                        const isNew = !curveCache[cvP.toString()], C = curveS(cvP);
                        if (isNew) send({ kind: "curve", f: frame, st: state, sneak: sneakJump, T: Math.round(T * 1000) / 1000, H: r1(H), y0: r1(y0), yMax: r1(yMax), el: Math.round(el * 1000) / 1000, py: r1(py), c: Array.from(C).filter((_, k) => k % 8 === 0).map(x => Math.round(x * 1000) / 1000) });
                        // cappedY (+0x50) holds always: startY + Height from SetupJump 0x2028d6c, lowered to where a ceiling stopped the rise (OnCollision 0x20291a4). Report D9
                        const yAt = (tt: number) => Math.min(y0 + evC(C, tt / T) * H, yMax), dF = dtf, res = el < T ? py - yAt(el) : 0;
                        if (el < T) send({ kind: "cjres", f: frame, el: Math.round(el * 1000) / 1000, err: r1(res), g: grounded ? 1 : 0 });   // every tick: the runner against the curve as read
                        if (el >= T) { /* past the curve: gravity from Velocity.y, which is what the planner does with no curve */ }
                        else if (Math.abs(res) < 4 || (grounded && res > 0)) {   // on the ground the floor holds the runner over the curve
                            const K = curveSteps(C, H, T, y0, yMax, el, py, vyM, grav, dF, 0, cinF, 1, 65);
                            /* a ceiling over the jump (tunnel roof, bridge): the game stops the rise there and keeps maxY under it for the rest of the curve
                               (peaked at 60.8 under a roof at 70: the planner flew on to 69.4, hit the roof and called the board for nothing). Only when the
                               head comes up to it from below; a roof met at the front is a real crash and stays one */
                            let ceilHit = 0; const hd = live.hRun > 3 ? live.hRun : 9.2;   // the capsule's top standing (height + skin), 9.2 measured when not read
                            { let capR = 1e9, yP = py; for (let i = 0; i < K; i++) { const zi = speed * dF * 3 * (i + 1); let c = 1e9;
                                for (let k = 0; k < nb; k++) { const o = k * 8; if (bxF[o + 2] > py + 3 && bxF[o] < px + 2 && bxF[o + 1] > px - 2 && bxF[o + 4] <= zi && bxF[o + 5] >= zi && bxF[o + 2] < c) c = bxF[o + 2]; }
                                if (capR > 1e8 && c < 1e8 && yP + hd <= c + 0.5 && cinF[1 + i] + hd >= c - 0.5) {   /* >=: once the game has clamped, its maxY already holds the runner at the ceiling (60.8 + 9.2 = 70): that is still the ceiling case (missed it, board called for nothing) */ capR = c - hd; ceilHit = c; }
                                if (cinF[1 + i] > capR) { cinF[1 + i] = capR; cinF[65 + i] = 0; }
                                yP = cinF[1 + i]; } }
                            /* the planner takes a roof already over the head as a ceiling, in any air state (planner.c, report C2-ceil): the boxes are passed as
                               they are (they used to be lifted by the head margin here, in CustomJumping only, and fell back after it: board group E) */
                            if (ceilHit && ceilN++ < 20) send({ kind: "ceil", f: frame, y: r1(ceilHit), py: r1(py) });
                            cinF[0] = K;
                            if (cjPend && frame >= cjPend.f) { if (el > cjPend.el) { cjChkN++; send({ kind: "cjchk", f: frame, pred: r1(cjPend.y), act: r1(py), err: r1(py - cjPend.y) }); } cjPend = null; }   // el not past the one it was made at: another jump
                            if (K >= 3 && !cjPend && !grounded) cjPend = { f: frame + 9, y: cinF[3], el };
                        } else if (cjBadN++ < 30) send({ kind: "cjbad", f: frame, py: r1(py), model: r1(yAt(el)), el: Math.round(el * 1000) / 1000, T, H: r1(H), y0: r1(y0) });
                    }
                } catch (e) { if (cjBadN++ < 30) send({ kind: "err", e: "curve " + ("" + e).slice(0, 200) }); }
            }
            // the jump a press would start, for the jumps the planner plans (report D5): with a JumpCurveOverride on the abilities, Jump 0x1f48404 calls ForceCustomJump
            // 0x1f48bc8 with that curve, H = JumpHeight and T = JumpApexTime(H, config.Gravity) = sqrt(2 H / |g|) (0x1f24658; the config's gravity, motor+0xa8 -> +0x18,
            // not the abilities'). cin[130] steps, [131+k] height over the take-off, [195+k] speed; the press is taken a frame into its step
            if (live.curve === 2) { try { if (!live.curveP) throw new Error("no curve object"); const H = jhRaw > 0 ? jhRaw : jumpH, gC = live.gravCfg > 0 ? live.gravCfg : grav;
                    if (!(live.gravCfg > 0)) lerr("cfg.Gravity", "not read: the abilities' " + grav + " sets the jump curve's time");
                    const isNew = !curveCache[live.curveP.toString()], C = curveS(live.curveP), T = Math.sqrt(2 * H / gC);
                    if (isNew) send({ kind: "curve", f: frame, st: "abilities", T: Math.round(T * 1000) / 1000, H: r1(H), c: Array.from(C).filter((_, k) => k % 8 === 0).map(x => Math.round(x * 1000) / 1000) });
                    cinF[130] = curveSteps(C, H, T, 0, H, 0, 0, 0, grav, dtf, 1, cinF, 131, 195);
                } catch (e) { lerr("jumpCurve", "no table of the curve jump, the planner's fitted one is used: " + e); } }
            cinMem.writeByteArray(cinF.buffer as ArrayBuffer);
            stF[20] = NOPICK && !BARE ? 1 : 0;
            // turning a lane change back: allowed by the game after config.MinimumTravelBeforeAllowingLaneChange of forward travel (motor+0x118 counts it)
            if (minTravel === -2) { minTravel = -1; try { const v = motor.handle.add(0xa8).readPointer().add(0x44).readFloat(); if (v >= 0 && v < 500) minTravel = v; } catch (e) { } send({ kind: "mintravel", v: minTravel }); }
            stF[23] = SJmain.coinHalfW > 0 ? SJmain.coinHalfW + (live.capR > 0 ? live.capR : 2.0) + 0.7 : 0;   // coin collider half-width + runner radius (the capsule's, 2.0 if not read) + margin
            stF[21] = minTravel; stF[22] = 0; if (changing) { try { const tv = motor.handle.add(0x118).readFloat(); if (tv >= 0 && tv < 5000) stF[22] = tv; } catch (e) { } }
            // read from the game, for the planner and for the offline replay (layout: tests/st_format.h; 0 = not read). [49] is set with the jump curve above
            stF[24] = dtMed; stF[25] = tScale; stF[26] = stF[27] = stF[28] = stF[29] = 0;
            if (changing) { try { const d = mh.add(0x110).readFloat(), tl = mh.add(0x11c).readS32(); if (d > 0 && d < 5 && tl >= -1 && tl <= 1) { stF[26] = mh.add(0x10c).readFloat(); stF[27] = d; stF[28] = mh.add(0x120).readFloat(); stF[29] = tl + 1; } } catch (e) { lerr("lane", e); } }   // LaneStateInfo (+0x108): elapsed, duration, source x, target lane
            stF[30] = live.fjW > 0 ? fjWin : 0; stF[31] = disJ ? 1 : 0; stF[32] = jcNow; stF[33] = live.jumpLimit || 0; stF[34] = live.airJumpH || 0; stF[35] = live.curve || 0; stF[36] = live.diveCfg > 0 ? live.diveCfg : 90;   // the dive speed a touchdown leaves (the planner's diveB; config unread: the logged fallback 90)
            stF[37] = stumSt >= 0 ? stumSt + 1 : 0; stF[38] = stumLeft;
            stF[57] = live.stumDur || 0; stF[58] = live.upR || 0; stF[59] = live.lowR || 0; stF[60] = live.cW || 0; stF[61] = live.cD0 || 0; stF[62] = live.cD1 || 0;   // the hit outcome model (tests/st_format.h)
            stF[63] = live.lcCancel || 0;   // a cancelled lane change: s a lane
            // the capsule's top over the feet, standing and rolling (height + skin width, report R8): read once the state has settled, again now and then
            if ((state === "Running" || state === "Rolling") && state === live.capSt && frame - (live.capAt[state] || -9999) > 300) { live.capAt[state] = frame;
                try { const p = mh.add(0xc0).readPointer(); if (p.isNull()) throw new Error("motor+0xc0 is null"); if (!mCH || !p.equals(mCHp)) { mCH = new Il2Cpp.Object(p).method("get_height"); mCHp = p; }
                    const hh = (mCH as any).invoke() as number, top = hh + (live.capSkin || 0); if (hh > 1 && hh < 40) { if (state === "Running") live.hRun = top; else live.hRoll = top; } else lerr("capsule.height", "read " + hh + " " + state); } catch (e) { mCH = null; lerr("capsule.height", e); } }
            live.capSt = state;
            stF[39] = live.hRun || 0; stF[40] = live.capR || 0; stF[41] = live.capSkin || 0; stF[42] = live.hRoll || 0;
            try { stF[43] = mh.add(0xe0).readFloat(); stF[44] = mh.add(0xf0).readFloat(); } catch (e) { stF[43] = stF[44] = 0; lerr("speed", e); }   // RunStateInfo.ForwardSpeedTarget, ElapsedRunTime
            stF[45] = live.spStart || 0; stF[46] = live.spEnd || 0; stF[47] = live.spTime || 0;
            // the speed ramp over the plan's horizon (planner.c exS, report SPD-1). SpeedController.UpdateSpeedTarget 0x1f9c160: ForwardSpeedTarget = Min +
            // clamp(curve(E / T), 0, 1) * (Max - Min), Min/Max abilities +0x70/+0x74 (DefaultSpeedController 0x1f9b19c/0x1f9b1b8), curve and T the speed config
            // instance's +0x10/+0x20 (CurveAtTime 0x2028ce8), while get_CanAccelerate 0x1f477f0 (IsActive +0x1e8, T > 0, _canAccelerate +0x1ea). [64] where the
            // ramp ends: Min + clamp(curve(1), 0, 1) * (Max - Min) (CurveAtTime clamps E / T to 1; Max when not accelerating), [65] the slope now, from the
            // curve sampled once per curve object. Not read: [64] 0, the planner takes a linear ramp from [44..47]
            stF[64] = stF[65] = 0;
            try { const sc = mh.add(0x1c8).readPointer(), mn = abilH.add(0x70).readFloat(), mx = abilH.add(0x74).readFloat();
                if (sc.isNull() || !(mx > 1 && mx < 5000 && mn > 0 && mn <= mx)) lerr("speedRamp", "config " + sc + " min " + mn + " max " + mx);
                else { const T = sc.add(0x20).readFloat(), E = stF[44]; stF[64] = mx;
                    if (T > 0 && E < T && mh.add(0x1e8).readU8() && mh.add(0x1ea).readU8()) { const cp = sc.add(0x10).readPointer();
                        if (cp.isNull()) { stF[64] = 0; lerr("speedCurve", "null"); }
                        else { const C = curveS(cp), k = Math.min(63, Math.floor(Math.max(0, E / T) * 64)), c0 = Math.max(0, Math.min(1, C[k])), c1 = Math.max(0, Math.min(1, C[k + 1])); stF[65] = (mx - mn) * (c1 - c0) * 64 / T; stF[64] = mn + Math.max(0, Math.min(1, C[64])) * (mx - mn); } } } }
            catch (e) { stF[64] = stF[65] = 0; lerr("speedRamp", e); }
            { const rs = stF[64] > 0 ? "live" : "fallback: linear from the speed config"; if (rs !== live.ramp) { live.ramp = rs; live.dirty = true; } }
            stF[48] = sneakers && snkLeft > 0 ? snkLeft : 0; stF[50] = inRead ? 1 + (allowIn ? 0 : 4) : 0;   // 2 (run paused) is never set: a paused run halts above
            stF[51] = Math.floor((rollLen(dtf) - 1) / 3 + 0.001);   // low for the frames press+1 .. press+clip-1
            // a lane change begun now lasts LaneChangeDuration / max(1, speed / MinSpeed) (GetLaneChangeDuration 0x1f4922c: Velocity.z at motor+0x1dc, MinSpeed at abilities +0x70)
            stF[52] = 0; if (live.lcDur > 0 && !abilH.isNull()) { try { const ms = abilH.add(0x70).readFloat(), vz = mh.add(0x1dc).readFloat(); if (ms > 1 && ms < 2000) stF[52] = live.lcDur / Math.max(1, vz / ms); else lerr("MinSpeed", "read " + ms); } catch (e) { lerr("laneDuration", e); } }
            stF[53] = dt3;   // the last three frames, for the log: the plan assumes three of the median
            // StickToGround: the config's two fields and, in a lane change, LaneStateInfo.StartedOnRamp (motor+0x130: the game keeps it on through such a change)
            stF[68] = live.skipZ || 0; stF[69] = live.stk || 0; if (changing && live.stk) { try { if (mh.add(0x130).readU8() !== 0) stF[69] += 4; } catch (e) { lerr("StartedOnRamp", e); } }
            // EntityHitThisMove (LaneStateInfo, motor+0x128): the entity whose side or corner the runner hit since the last accepted lane-change press, a
            // component on the hit collider's own GameObject (OnControllerColliderHit 0x1f45004). The game ignores its side and corner hits (CheckSideImpact
            // 0x1f4bd34, CheckFrontalImpact 0x1f4b73c) until ChangeLane clears it (0x1f494f0, a turn-back too). The planner gets the box on that GameObject
            stF[70] = 0; stF[71] = 0;
            try { const p = mh.add(0x128).readPointer(); stF[71] = 1;
                if (p.isNull()) ehP = NULL;
                else { stF[71] += 2; let fresh = false;
                    if (!p.equals(ehP)) { ehP = p; ehGo = ""; ehNm = ""; fresh = true;
                        try { const c = new Il2Cpp.Object(p), go = c.method("get_gameObject").invoke() as Il2Cpp.Object; ehGo = go.handle.toString(); ehGoP = go.handle as NativePointer; ehNm = c.class.name + ":" + ((go.method("get_name").invoke() as Il2Cpp.String).content || ""); } catch (e) { lerr("EntityHitThisMove", e); } }
                    let k = -1, bd = 1e9;   // several boxes of one GameObject: the one nearest to the runner in z
                    if (ehGo && boxesC) { try { k = snF.boxOfGo(snS, ehGoP) as number; } catch (e) { snFail("sn_box_of_go", e); k = -1; } }   // the boxes came from sense.so
                    else if (ehGo) for (let i = 0; i < nb; i++) if (bxGo[i] && bxGo[i].indexOf(ehGo) >= 0) { const d = Math.max(0, bxF[i * 8 + 4], -bxF[i * 8 + 5]); if (d < bd) { bd = d; k = i; } }
                    if (k >= 0) stF[70] = k + 1; else stF[71] += 4;
                    if (fresh) send({ kind: "ehit", f: frame, p: p.toString(), ent: ehNm, box: k, bx: k >= 0 ? Array.from(bxF.subarray(k * 8, k * 8 + 6)).map(r1) : null, x: r1(px), lane: [chgG, tlG, f4(srcG)] }); } }
            catch (e) { stF[70] = stF[71] = 0; lerr("EntityHitThisMove", e); }
            stF[73] = BARE ? 1 : 0;   // format 74: the plan has no goals
            stF[72] = live.magOn ? 1 : 0;   // the magnet collects the coins anyway: the planner gives them no worth (power-ups and tokens keep theirs)
            stF[66] = CNS; stF[67] = live.collH || 0;   // the pickup ray: half the abilities' ColliderHeight (PickupDetector.GetRaycastOutOffset 0x25c41e8; 0 = not read: the config's 9)
            // ---- the board as a way out (report 4.6): "" = the game would give one now. From the game's Power objects; when those are not
            // found, from the bot's own hooks plus the cooldown last read from the config (5 s if never read: logged)
            let bAvail = "", bSrc = "game";
            if (pwRead) { if (boardSt >= 1 && boardSt <= 3) bAvail = boardSt === 1 ? "on" : boardSt === 2 ? "cooldown" : "paused"; else if (rbSt >= 1 && rbSt <= 3) bAvail = "randomBoard"; }
            else { bSrc = "hooks"; lerr("boardPower", "powers not read: board state from the hooks, cooldown " + (live.boardCd >= 0 ? live.boardCd : "5 (fallback)") + " s");
                if (boardOn) bAvail = "on"; else if ((frame - boardOffF) * dtf < (live.boardCd >= 0 ? live.boardCd : 5)) bAvail = "cooldown"; }
            // read once a run, and again every 600 frames while it shows none (boards can come from rewards and mystery boxes). With none the call
            // is not made: HandleDoubleTap then opens the not-enough-currency screen (_notEnoughCurrencySystem +0x58 Show(3, ..), 0x1f54164). The scene
            // flags it checks first (+0xAE boards allowed, +0xAF boards free: SceneManager +0x30 through the generic 0x2a99440, not readable by offset)
            // are not read, so in a free-board mode with an empty wallet the board is skipped
            if (pec && walletN <= 0 && frame - walletTried > 600) { walletTried = frame; const wn = boardPre().boards; if (wn !== walletN) send({ kind: "boards", f: frame, n: wn, was: walletN }); walletN = wn; }
            if (!bAvail && walletN === 0) bAvail = "noBoards";
            // the margins the plan keeps (planner.c, st[55..56]): one frame of travel and of vertical motion always; two steps of slack before an
            // obstacle instead of one for 30 frames after a lost frame and while no board can be called (cooldown, paused, none left)
            // and while the game's config differs from what the model was built on (report 4.7: cfg.* in the cfg event's dev)
            { const sw = frame - lossF <= 30 ? "loss" : bAvail && bAvail !== "on" ? bAvail : live.cfgDev ? "cfg" : ""; stF[55] = sw ? 2 : 1; stF[56] = 1;
              if (stF[55] !== slackWas || sw !== slackWhyWas) send({ kind: "slack", f: frame, n: stF[55], why: sw }); slackWas = stF[55]; slackWhyWas = sw; }
            stF[54] = Math.max(5, Math.min(20, 20 - (Date.now() - t0)));   // the search's time budget, ms: what is left of ~20 ms for this frame (report 4.8; planner.c, plan)
            stMem.writeByteArray(stF.buffer as ArrayBuffer);
            // (the drift check of the last plan runs every frame, above the plan cadence gate: driftS)
            stage = "plan"; const tS = Date.now();
            const rpR = Array.from(rpF.subarray(0, nr * 4)).map(r1);   // this plan's ramps, rounded: the snap's rp, the surprise's rp and the next one's rpPrev (read only)
            { const sn: any = { f: frame, st: Array.from(stF), bx: Array.from(bxF.subarray(0, nb * 8)).map(r1), rp: rpR, cn: Array.from(cnF.subarray(0, nc * CNS)).map((x, k) => k % CNS === 4 ? f4(x) : r1(x)) }; if (cinF[0] > 0 || cinF[130] > 0) sn.cin = Array.from(cinF.subarray(0, cinF[130] > 0 ? 260 : 130)); snaps.push(sn); if (snaps.length > 14) snaps.shift(); }   /* cin: the jump curves the planner got (the one in progress, [130..] the one a press would start); without it an offline replay (replay.sh) of a curve jump plans a plain one */
            let a = planFn(bxMem, nb, rpMem, nr, cnMem, nc, stMem, work) as number;
            // no-pickups mode: a pickup counts as a crash only while a route without one exists. When every such route ends, plan again with pickups as a heavy cost instead: a real crash is worse than a coin, but the fewest pickups still win
            if (NOPICK && !BARE && outMem.add(4).readS32() < 60) {   /* under 3 s: a pickup that only becomes unavoidable further out is left for later plans */ const a1 = outMem.add(4).readS32(); stF[20] = 2; stMem.writeByteArray(stF.buffer as ArrayBuffer); a = planFn(bxMem, nb, rpMem, nr, cnMem, nc, stMem, work) as number; noPickFall++; if (noPickFall % 20 === 1) { const cs: string[] = []; for (let k = 0; k < nc && cs.length < 12; k++) { const o = k * CNS; if (cnF[o + 2] < stepDt * speed * (a1 + 3)) cs.push(cnF[o] + ":" + r1(cnF[o + 3]) + "/" + r1(cnF[o + 1]) + "/" + r1(cnF[o + 2]) + (cnF[o + 4] ? "~" + f4(cnF[o + 4]) : "")); } send({ kind: "nopickfall", f: frame, n: noPickFall, strictAlive: a1, x: r1(px), y: r1(py), st: state, coins: cs }); } }
            // steps of the chosen plan that have no safety step before an obstacle (0 = the plan keeps its slack everywhere)
            const tight = outMem.add(268).readS32(); let mode = tight > 0 ? " T" + tight : "";
            const tC = Date.now(); msS += tSense; msC += tB - tA; msP += tC - tB;
            // the search's own report (planner.c, out[30..33]): boxes a full step list left out, the step the time budget stopped it at, the passes run
            const lcapD = outMem.add(120).readS32(), cut = outMem.add(124).readS32(), passes = outMem.add(128).readS32(), usP = outMem.add(132).readS32();
            if (usP >= 0) { usAcc += usP; usN++; if (usP > usMax) usMax = usP; }
            Object.assign(fb, { pre: t0 - hT0, rd: tA - t0, sense: tSense, far: farAtMain === frame ? 1 : 0, coins: tB - tA, state: tS - tB, plan: tC - tS, us: usP, F: forced || undefined, tc: tC - hT0 });   // rd: the reads up to the coins, sense among them; post: tC to the end
            // stopped by the budget: "alive" is as far as the search got (quick pass cut: the steps searched; full pass cut past the quick pass's dead end).
            // Not a dead end: no board, no surprise / doom, prevAlive kept. A quick pass that ran to its end and found a dead end the cut full pass
            // never got past (passes 3) is one: it counts. And at most 3 plans in a row: a budget that keeps cutting must not hold the board back to the crash
            cutRun = cut > 0 && passes !== 3 ? cutRun + 1 : 0;
            const lowerBound = cutRun > 0 && cutRun <= 3;
            if (lcapD > 0) ovfG("LCAP", { drop: lcapD, nb });
            planF = frame; planFc = forced; if (passes >= 2 || tC - tB >= 12) slowPend = { kind: "slowplan", f: frame, ms: tC - tB, us: usP, passes, cut, alive: outMem.add(4).readS32(), budget: r1(stF[54]), nb };   // logged next frame with that frame's time
            mode += (cut ? " CUT@" + cut + (passes === 3 ? "q" : "") : passes >= 2 ? " FULL" + (passes === 4 ? "q" : "") : passes === 0 ? " P0" : "") + (obs ? " OBS:" + obs : "") + (forced ? " F:" + forced : "") + driftS;
            stage = "after";
            alive = outMem.add(4).readS32();
            const np = outMem.add(12).readS32();
            planStr = "";
            for (let i = 0; i < np; i++) planStr += " " + AN[outMem.add(24 + i * 8).readS32()] + "@" + (outMem.add(20 + i * 8).readS32() * stepDt).toFixed(2);
            const stumP = outMem.add(188).readS32();   // planner.c out[47]: stumbles on the chosen plan (a hit the game survives outside the stumble window)
            const forkP = outMem.add(192).readS32();   // planner.c out[48]: roof-end forks on the plan whose other branch died (report R7: no plan keeps both alive)
            line = "lane" + cur + (lc ? ">" + tgt : "") + " y" + r1(py) + " " + state + " g" + (grounded ? 1 : 0) + (jumpH !== 20 ? " J" + r1(jumpH) : "") + (fj ? " fj" : "") + (grounded ? "" : " vy" + Math.round(vy) + "/" + Math.round(vyM)) + mode + " h" + (outMem.add(264).readS32() * stepDt).toFixed(1) + " | " + (alive >= 200 ? "ok" : "DIES " + (alive * stepDt).toFixed(2) + "s") + (stumP > 0 ? " STUM" + stumP : "") + (forkP > 0 ? " FORK" + forkP : "") + (stF[38] > 0 ? " win" + stF[38].toFixed(1) : "") + " sc" + (outMem.add(16).readS32() / 10) + " st" + outMem.add(8).readS32() + " b" + nb + "/r" + nr + "/c" + nc + " far" + Math.round(maxAhead) + " |" + planStr;
            // a plan that lives only through a stumble (planner.c outcome model, report C1/C2): logged with its input when it first appears, so the
            // live run can hold the predicted stumble against what the game did (stumble / kill hooks below)
            if (stumP > 0 && prevStumP === 0 && stumPlanN++ < 300) send({ kind: "stumplan", f: frame, z: r1(pz), n: stumP, alive, win: f4(stF[38]), stSt: stF[37] - 1, s: line, snap: snaps[snaps.length - 1] });
            prevStumP = stumP;
            if (forkP > 0 && prevForkP === 0 && forkPlanN++ < 300) send({ kind: "forkplan", f: frame, z: r1(pz), n: forkP, alive, s: line, snap: snaps[snaps.length - 1] });
            prevForkP = forkP;
            hist.push("f" + frame + " z" + r1(pz) + " x" + r1(px) + " " + line); if (hist.length > 60) hist.shift();
            // the plan was fine a moment ago and now there is no way out: the world or the physics differ from the model
            if (prevAlive >= 200 && alive < 60 && !lowerBound) { const rs: string[] = []; for (let k = 0; k < nr; k++) rs.push("ramp lane" + (rpF[k * 4] - 1) + " z" + r1(rpF[k * 4 + 1]) + ".." + r1(rpF[k * 4 + 2])); send({ kind: "surprise", f: frame, z: r1(pz), dz: r1(pz - prevPz), was: prevLine, now: line, before: fmtBoxes(prevBx, prevNb), after: fmtBoxes(bxF, nb), ramps: rs, st: Array.from(stF), stPrev: prevSt.slice(), bx: Array.from(bxF.subarray(0, nb * 8)).map(r1), bxPrev: Array.from(prevBx.subarray(0, prevNb * 8)).map(r1), rp: rpR, rpPrev: prevRp }); }   /* rpPrev: the earlier plan's own ramps (tests/snaps.py, surprise.*.prev); dz: how far we ran since it (an origin shift between the two shows in it too) */
            if (prevAlive >= 200 && alive >= 60 && alive < 200 && !lowerBound) { const dzD = alive * stepDt * speed, tmp = new Float32Array(40 * 8); let nt = 0; for (let k = 0; k < nb && nt < 40; k++) { const z0 = bxF[k * 8 + 4] - bxF[k * 8 + 6] * alive * stepDt, z1 = bxF[k * 8 + 5] - bxF[k * 8 + 6] * alive * stepDt; if (z1 > dzD - 250 && z0 < dzD + 150) { tmp.set(bxF.subarray(k * 8, k * 8 + 8), nt * 8); nt++; } } send({ kind: "doom", f: frame, z: r1(pz), dz: r1(dzD), was: prevLine, now: line, boxes: fmtBoxes(tmp, nt) }); }
            /* no way out within 0.5 s: call the hoverboard (as a double tap would). The board takes the crash and the run goes on; the crash is logged as a death (boarddeath) */
            // What the game does with the double tap is kept: it never reaches the handler in Flying, in a CustomJumping jump whose settings
            // disable it (state +0x38, stF[49] bit 1) or in a paused run (ProcessQueueInput 0x1f44134, report D8). The handler is still called
            // directly and not through the input queue: the queue has one slot (it would cost a move) and runs a frame later, while the direct
            // call shows in the same frame whether the board came on (OnActivated runs inside it).
            const dCause = outMem.add(176).readS32(), dBest = outMem.add(184).readS32();   // planner.c out[44], out[46]: what killed the last states alive (DK_*)
            if (boardFails && frame - boardTry > 300) boardFails = 0;
            // a second stumble inside the window (StumbleBehaviour state 2) is a death DeathDelay later: UpdateStumbleState (0x1f879b0) then calls Kill
            // (0x1f893dc), which an active board turns into a revive (IsAutoReviveEnabled). So the board is called at once, whatever the plan says
            const dying = stumSt === 2;
            if ((dying || (alive < 10 && prevAlive < 60 && !obs && !lowerBound && !(state === "CustomJumping" && !sneakJump && !(cinF[0] > 0)) && (grounded || Math.abs(vy - vyM) < 30))) && state !== "Flying") {   /* vy: what the model assumes, vyM: what the game shows. Far apart, the model is lost and its "dies" means nothing (a jump on a roof turned into a super-sneakers jump on the frame the sneakers were picked up, 101 against 325: board called for nothing) */   /* two plans in a row see no way out, and the state is one the model knows: on a pogo-stick launch it reads "dies" for flight it cannot model (board called for nothing) */
                let skip = bAvail, pre = { canDT: -1, boards: walletN };
                // nothing but a ceiling over the head (DK_HEAD = 8: the body itself stays under it, only the planner's head margin reaches it): the game holds the runner under a roof, it does not kill (f57522: falling under a tunnel roof, board called for nothing)
                if (!skip && !dying && dCause === 8) skip = "ceiling";   // not when the game has already chosen death (state 2): the planner's cause says nothing about that
                if (!skip && (stF[49] & 17) === 17) skip = "cjNoDoubleTap";
                // a refused call is tried again with the next plan, up to 3 times, when the wallet is known to hold boards (so the refusal cannot have opened
                // the shop screen) and the refused call took none (HandleDoubleTap pays, RemoveCurrency 0x1f540dc, before TriggerDoubleTap); otherwise after 90 frames as before
                if (!skip && frame - boardTry <= (boardFails > 0 && boardFails < 3 && walletN > 0 && boardRetryOk ? 2 : 90)) skip = "wait";
                if (!skip) { if (!pec) fb.pec = findPec(); pre = boardPre(); if (pre.boards >= 0) walletN = pre.boards; if (pre.canDT === 0) skip = "canDoubleTap0"; else if (pre.boards === 0) skip = "noBoards"; }
                if (skip) { if (skip !== "wait" && skip !== "on" && (skip !== boardSkipWhy || frame - boardSkipF > 90)) { boardSkipWhy = skip; boardSkipF = frame; send({ kind: "boardskip", f: frame, z: r1(pz), alive, why: skip, cause: dCause, causeBest: dBest, bp: [boardSt, r1(boardCd), live.boardCd, rbSt], src: bSrc, boards: walletN, s: line, snap: skip === "ceiling" ? snaps[snaps.length - 1] : undefined }); } }
                else {
                    boardTry = frame; let ok = "no instance", post = pre;
                    try { if (pec) { pec.method("HandleDoubleTap").invoke(); ok = boardOn ? "on" : "refused"; post = boardPre(); if (post.boards >= 0) walletN = post.boards; } } catch (e) { ok = "err " + ("" + e).slice(0, 150); pec = null; }
                    // charged and no board: a retry would pay again
                    const charged = !boardOn && pre.boards >= 0 && post.boards >= 0 && post.boards < pre.boards; boardRetryOk = !boardOn && pre.boards > 0 && post.boards === pre.boards;
                    if (boardOn) { boardFails = 0; boardsUsed++; } else boardFails++;
                    /* bp: the board power (PowerConfigDefaultBoard) as the game had it before the call: status (-1 none), cooldown timer, the config's cooldown, the random board's status. boards: the wallet before and after (a board given costs one) */
                    send({ kind: "boardcall", f: frame, z: r1(pz), alive, ok, s: line, cause: dCause, causeBest: dBest, bp: [boardSt, r1(boardCd), live.boardCd, rbSt], src: bSrc, canDT: pre.canDT, boards: [pre.boards, post.boards], used: boardsUsed, fails: boardFails, dying, snap: snaps[snaps.length - 1] });
                    // the handler returns silently when it gives no board (f48114: "called" during the cooldown, no board): said out loud, and tried again (above)
                    if (!boardOn) { send({ kind: "boardfail", f: frame, z: r1(pz), ok, n: boardFails, charged, retry: boardRetryOk && boardFails < 3, bp: [boardSt, r1(boardCd), live.boardCd, rbSt], src: bSrc, canDT: pre.canDT, boards: [pre.boards, post.boards], st: state }); }
                }
            }
            prevSt = Array.from(stF); prevRp = rpR; prevPz = pz; if (!lowerBound) prevAlive = forkP > 0 ? Math.min(alive, 59) : alive;   /* living only through a dead-branch fork is tight: if the roof does not catch, the next dead end calls the board at once */ prevNb = nb; prevLine = line; prevBx.set(bxF.subarray(0, nb * 8));
            // jetpack / pogo flight: the game steers height itself, nothing to plan
            // a launch that is not the sneaker jump (pogo stick: up to y 130+) follows physics the model does not know:
            // only sideways moves there, no roll-dive into whatever is below
            // (report D7) The game itself takes Up and Down there: CustomJumpingState.ProcessInput 0x2029624 swallows only the double tap. Up is
            // ruled by DisallowJump (st[31], get_CanJump below); Down is held back only while the jump's curve was not read (the model is blind then)
            // a held L/R the plan no longer asks for: dropped here, so that its lane state does not force a plan later
            if (holdK && a !== holdK.a) { send({ kind: "holdend", f: frame, a: AN[holdK.a], why: holdK.why, after: frame - holdK.f, lane: [chgG, tlG, f4(srcG)], x: r1(px), drop: AN[a] }); holdK = null; }
            const launch = state === "CustomJumping" && !sneakJump && !(cinF[0] > 0); let sentA = false;
            if (a > 0 && canAct && state !== "Flying" && !(launch && a >= 3)) {
                const pq = mkPend(a, "plan", state);
                if (a === 3) { try { pq.jc0 = mh.add(0xec).readS32(); pq.dd0 = mh.add(0xdd).readU8(); if (!grounded) pq.air = [Math.round(mh.add(0xd4).readFloat() * 1000) / 1000, mh.add(0x100).readU8(), mh.add(0xd0).readU8(), state];   // an Up in the air (report G6): TimeSinceGroundedLast, DisallowJump, Grounded, state
                    if (!mCJ || !mh.equals(mCJp)) { mCJ = motor.method("get_CanJump"); mCJp = mh; } pq.canJ = (mCJ.invoke() as boolean) ? 1 : 0; } catch (e) { mCJ = null; lerr("preJump", e); } }   // before the press (report 4.2): a jump the game is going to eat shows here
                // Held back (report 4.2): a U while get_CanJump is off can only be refused, and a refused press stays armed for 0.5 s and fires when it becomes
                // legal, a jump no plan holds; the same press after its reject (see below; not after an eaten U: that one is final and
                // the second press is the real jump). Nothing is sent, so nothing of the plan's state moves and no prediction is kept
                // A press against a lane change under way (LaneStateInfo as read for stF[26..29]; the flag is still up when the press is taken unless x
                // stands in the target lane already, ApplyLaneChangeVelocity 0x1f4af54): the target it gives by the game's rule. The same target: held back,
                // the game would take the press and do nothing (live1: 21 rejects "no effect")
                const revD = a <= 2 && stF[27] > 0 && (stF[29] - 1 - stF[28]) * (a === 1 ? -1 : 1) < 0 && Math.abs(px - (stF[29] - 1) * 20) >= 0.01 ? (a === 1 ? -1 : 1) : 0;
                const revT = revD ? revTarget(stF[28], px / 20, revD) : 0;
                // The same L/R after its reject while the lane state of the reject lasts (lnStuck: the repeat would be taken and change nothing, or be
                // refused again), however long; an L/R after any other reject (armed, dropped) and U / D: within 3 frames of the reject, as before p3
                // (rejT). Every hold is logged, with the lane state (chg, target, source)
                const rejH = a !== rejA || rejWhy === "eaten" ? 0 : a <= 2 && rejStuck && lnStuck ? 1 : (a > 2 || rejWhy !== "no effect") && frame - rejF < 3 ? 2 : 0;
                const hold = a === 3 && pq.canJ === 0 ? "canJump0" : rejH ? "reject " + rejWhy : revD && revT === stF[29] - 1 ? "noop" : "";
                if (hold) { holdN++; if (a <= 2) holdK = { a, d: a === 1 ? -1 : 1, why: hold === "noop" ? "noop" : rejH === 2 ? "rejT" : "reject", f: frame, ff: forced === "hold" };
                    send({ kind: "hold", f: frame, a: AN[a], why: hold, n: holdN, st: state, x: r1(px), lane: a <= 2 ? [chgG, tlG, f4(srcG)] : undefined, rf: hold.startsWith("reject") ? frame - rejF : undefined, pre: a === 3 ? [pq.jc0, pq.dd0, pq.canJ] : undefined, air: pq.air, fc: forced || undefined }); }
                else {
                if (a === 3 && pq.dd0 === 0 && pq.canJ === 1) pq.why = "plan eat";   // +0xdd off: this press only sets it, the reject at age 1 sends the real one
                this.method("OnInputAction").invoke(ACT[AN[a]]); lastAct = frame; if (a <= 2) { lastLane = frame; lastDirA = a; } if (a === 3) lastUF = frame;
                if (rollFlag) { if (AN[a] === "U") { const e = frame + (sneakers ? 16 : 13); rollEnd = Math.min(rollEnd, e); /* never after the clip's own end (report R5: the flag fell 12-14 frames after the jump at any age) */ } else if (a <= 2 && grounded && state === "Rolling" && !changing) rollEnd = frame + 6; }
                if (revD) tgt = Math.max(-1, Math.min(1, revT)); else if (a === 1) tgt = Math.max(-1, tgt - 1); else if (a === 2) tgt = Math.min(1, tgt + 1);
                pq.tl = tgt; if (a <= 2) { pq.ln0 = [chgG, tlG, f4(srcG)]; pq.rv = revD ? 1 : 0; } try { pq.q = (this.handle as NativePointer).add(0x30).readS32(); } catch (e) { } pend = pq; sentA = true; holdK = null;
                send({ kind: "act", f: frame, a: AN[a], why: "plan" + planStr, z: r1(pz), s: line, pre: a === 3 ? [pq.jc0, pq.dd0, pq.canJ] : undefined, air: pq.air, lane: pq.ln0, tl: a <= 2 ? tgt : undefined, rv: a <= 2 ? pq.rv : undefined, cj: a >= 3 && state === "CustomJumping" && !sneakJump ? [stF[49], cinF[0], r1(stF[13]), r1(py), r1(vyM)] : undefined });   /* cj: an Up / Down inside a forced launch (pogo): settings flags, curve steps sent, dive speed, y, vy. L/R: lane = [chg, target, source] when sent, tl = the target by the game's rule, rv = 1 a turn-back of a change under way, 0 a fresh change */
                }
            }
            // what this plan expects one step on, for the drift check of the next tick: only when the game got what the plan's first step holds.
            // fr: its frames 1 and 2 (out[35] = 1: given; [x, y, vy, air] as the check reads them). A plan on the frame after our own U keeps the U's
            // plan as the one checked: the game handles the press after the motor moved, so this plan saw the runner still grounded (Jumping, raw
            // Grounded 1; live1: F:state g>a and drift y on the frame after, f18683, f18719, f19445, f20807). One that pressed nothing after a forced
            // replan leaves the old one checked on (predOld)
            if (!(lastUF === frame - 1 && pred && pred.f === lastUF && !sentA)) {
                predOld = pred && pred.forced && !sentA && frame - pred.f < 3 ? pred : null;
                pred = outMem.add(136).readS32() === 1 && (a === 0 || sentA) ? { f: frame, a: AN[a], y: outMem.add(144).readFloat(), vy: outMem.add(148).readFloat(), x: outMem.add(152).readFloat(), air: outMem.add(156).readFloat(), dive: outMem.add(160).readFloat(),
                    roll: outMem.add(164).readFloat(), lane: outMem.add(168).readFloat(), lc: outMem.add(172).readFloat(), z: pz, dz: speed * stepDt, cls1: "",
                    x0: px, y0: py, vy0: grounded ? 0 : stF[4], g: grav, v: speed, forced: false, n: 0, fr: null as any } : null;   // x0..vy0: where the plan started
                if (pred) { pred.cls1 = (pred.air ? "a" : "g") + (pred.dive ? "d" : "");
                    if (outMem.add(140).readS32() === 1) { const o = outMem.add(196); pred.fr = [0, 1].map(j => [o.add(16 * j + 8).readFloat(), o.add(16 * j).readFloat(), o.add(16 * j + 4).readFloat(), o.add(16 * j + 12).readFloat()]); } } }
            if (frame - reviveF <= 90) send({ kind: "revtrace", f: frame, k: frame - reviveF, st: state, x: r1(px), y: r1(py), vy: r1(vyM), v: r1(speed), gr: grounded, board: boardSt, stum: stumSt, nb, alive, s: line });
            const ms = Date.now() - t0; msAcc += ms; plans++; if (ms > msMax) msMax = ms;
            if (frame % 30 === 0) { send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: r1(speed), acc: stF[64] > 0 ? f4(stF[65]) : -1, ms: r1(msAcc / Math.max(1, plans)), msMax, part: r1(msS / Math.max(1, plans)) + "/" + r1(msC / Math.max(1, plans)) + "/" + r1(msP / Math.max(1, plans)), us: usN ? Math.round(usAcc / usN) : -1, usMax, s: line, guard: { conf: confN, rej: rejN, drift: driftN, driftFr, driftQ: driftQN, zdrift: zDriftN, forced: forcedN, dtAfter: f4(dtAfterMax), dtDev: dtDevN, dtF: dtFN, gBy: gByN, ownLong: ownLongN, hold: holdN, slack: stF[55], board: bAvail || "ready", boards: walletN } }); msAcc = 0; plans = 0; msMax = 0; msS = 0; msC = 0; msP = 0; usAcc = usN = usMax = 0; confN = rejN = driftN = driftFr = driftQN = zDriftN = forcedN = ownLongN = holdN = dtDevN = dtFN = gByN = 0; dtAfterMax = 0; }
        } catch (e) { send({ kind: "err", e: stage + ": " + ("" + e).slice(0, 300) }); }
        finally {   // every way out of a frame that counted: its own time (ownF/ownMs for a plan or a heap scan) and the parts for slowframe
            if (fb) { snStatsInto(fb); fb.ms = Date.now() - hT0; if (fb.own) { ownF = frame; ownMs = fb.ms; } if (fb.tc !== undefined) { fb.post = fb.ms - fb.tc; delete fb.tc; } delete fb.own; lastFB = fb; } }
        return ret;
    });
    // Hits that do not end the run (bush, barrier clipped, train side, kerb) go through CharacterStumble.Stumble;
    // lethal ones through Kill. Log both with what was hit and the bot's view of the lanes at that moment.
    const hooked: Il2Cpp.Method[] = [];
    try {
        const HB = findClass("SYBO.Subway.HoverboardPowerEffect");
        const mOn = HB.method("OnActivated"), mOff = HB.method("OnDeactivated");
        // powers: the selected board's own extras (CharacterInfo +0xa0 CharacterBoard -> +0x30 _selectedMainBoard -> +0x18 Powers, a List of
        // HoverboardPowerType; report board-physics): a board with any changes jump, speed or glide while it is on. -1 = not read
        hook(mOn, function (this: any, ...a: any[]) { if (!stopping) { boardOn = true; boardAt = frame; let powers: any = -1;
            try { if (ciH) { const cb = ciH.add(0xa0).readPointer(), hb = cb.isNull() ? NULL : cb.add(0x30).readPointer(), ls = hb.isNull() ? NULL : hb.add(0x18).readPointer();
                if (!ls.isNull()) { const it = ls.add(0x10).readPointer(), n = ls.add(0x18).readS32(); powers = []; for (let i = 0; i < n && i < 8; i++) powers.push(it.add(0x20 + 4 * i).readS32()); } } } catch (e) { lerr("boardPowers", e); }
            send({ kind: "board", on: true, f: frame, called: frame - boardTry < 30, powers }); } return (mOn as any).bind(this).invoke(...a); });
        hook(mOff, function (this: any, ...a: any[]) { if (!stopping) { const dur = frame - boardAt; boardOn = false; boardOffF = frame;
            /* a crash broke it: that is the death the board saved us from. Known from the game's own revive (HandleRevive, hooked below; report
               board-duration-const); only when that hook is missing, the old guess: off before 1700 frames, right after a Kill */
            if (revHooked ? frame - reviveF < 15 : dur < 1700 && frame - lastKill < 15) { boardDeaths++; send({ kind: "boarddeath", f: frame, z: r1(lastPz), dur, n: boardDeaths, hist: hist.slice(-26), near: SJmain.nearDump(lastPz) }); } else send({ kind: "board", on: false, f: frame, dur, crash: frame - lastKill < 15 }); }
            return (mOff as any).bind(this).invoke(...a); });
    } catch (e) { send({ kind: "err", e: "board hook " + ("" + e).slice(0, 200) }); }
    // AutoRevivePowerEffect.HandleRevive(owning) 0x25c4954: every auto-revive effect hears the event, the one that takes the crash is the owning
    // one, with its power active (Owner +0x20 -> Status +0x80 == 1) and not yet finished (+0x68). It then removes the obstacles around, ends the
    // power (cooldown) and jumps at the end of the frame (WaitAndJump 0x25c4dac). The planner models none of that (report board-revive): the
    // 30 plans after it are logged (revtrace) to see what the game does
    try {
        const hr = findClass("SYBO.Subway.AutoRevivePowerEffect").method("HandleRevive", 1);
        hook(hr, function (this: any, ...a: any[]) { if (!stopping) { try { const h = this.handle as NativePointer, ow = a[0] as Il2Cpp.Object, pw = h.add(0x20).readPointer();
            if (ow && !ow.isNull() && (ow.handle as NativePointer).equals(h) && !pw.isNull() && pw.add(0x80).readS32() === 1 && h.add(0x68).readU8() === 0) { reviveF = frame; send({ kind: "revive", f: frame, z: r1(lastPz), by: (this as Il2Cpp.Object).class.name, boardOn, sinceKill: frame - lastKill }); } } catch (e) { lerr("HandleRevive", e); } }
            return (hr as any).bind(this).invoke(...a); });
        revHooked = true;
    } catch (e) { send({ kind: "err", e: "revive hook " + ("" + e).slice(0, 200) }); }
    // the floating-origin shift as the game does it (CharacterMotor.WorldReposition(amount)): the Update hook drops its caches on the next frame
    try {
        const wr = findClass("SYBO.RunnerCore.Character.CharacterMotor").method("WorldReposition", 1);
        hook(wr, function (this: any, ...a: any[]) { if (!stopping) { try { if ((this.handle as NativePointer).equals(curMotor)) reposAmt += (a[0] as number) || 0.001; } catch (e) { lerr("WorldReposition", e); } } return (wr as any).bind(this).invoke(...a); });
    } catch (e) { send({ kind: "err", e: "reposition hook " + ("" + e).slice(0, 200) }); }
    // super sneakers on/off: known before the first power-up jump, so that it is planned with the right height
    try {
        const sm = findClass("SYBO.Subway.CharacterGraphicsController").method("SetSuperSneakersState", 1);
        hook(sm, function (this: any, ...a: any[]) { if (!stopping) { if (sneakers && !a[0]) sneakOffAt = frame; if (a[0]) sneakOnAt = frame; sneakers = !!a[0]; send({ kind: "sneakers", on: !!a[0], f: frame }); } return (sm as any).bind(this).invoke(...a); });
    } catch (e) { send({ kind: "err", e: "sneakers hook " + ("" + e).slice(0, 200) }); }
    try {
        const Stumble = findClass("SYBO.Subway.CharacterStumble");
        const describe = (v: any, depth = 0): string => {
            try {
                if (v === null || v === undefined) return "null";
                if (v instanceof Il2Cpp.Object) {
                    if (v.isNull()) return "null";
                    let s = v.class.name;
                    const gn = v.class.tryMethod("get_name", 0) ?? findClass("UnityEngine.Object").tryMethod("get_name", 0);
                    if (gn && v.class.isSubclassOf(findClass("UnityEngine.Object"), false)) s += ":" + (((gn as any).bind(v).invoke() as Il2Cpp.String).content || "");
                    if (depth < 2 && !v.class.isSubclassOf(findClass("UnityEngine.Object"), false)) {
                        let k = 0;
                        for (const fl of v.class.fields) { if (fl.isStatic || k++ >= 10) continue; s += " " + fl.name.replace(/<|>k__BackingField/g, "") + "=" + describe(v.field(fl.name).value, depth + 1); }
                    }
                    return s;
                }
                if (v instanceof (Il2Cpp as any).ValueType) {   // a struct argument (CollisionEventData): its fields
                    const k = (v as any).type.class as Il2Cpp.Class; let s = k.name;
                    if (depth < 2) for (const fl of k.fields) { if (fl.isStatic) continue; s += " " + fl.name.replace(/<|>k__BackingField/g, "") + "=" + describe((v as any).field(fl.name).value, depth + 1); }
                    return s;
                }
                return "" + v;
            } catch (e) { return "?" + e; }
        };
        // the motor's ImpactFrameState (+0x138), read in the hook: the game clears it every frame (ClearImpactFrame 0x1f44d5c), a plan tick would see
        // one hit in three (report 4.11). Offsets: the struct's fields in classes.cs less the 0x10 object header
        // EntityHitThisMove at the stumble (CheckSideImpact sets it before NotifySideImpact): matches the "ehit" event of the next plan by p
        const ehOf = (mh: NativePointer): string => { try { return mh.isNull() ? "" : mh.add(0x128).readPointer().toString(); } catch (e) { return "err"; } };
        const impactOf = (mh: NativePointer): any => {
            try { if (mh.isNull()) return null; const b = mh.add(0x138), ent = (o: number) => { const p = b.add(o).readPointer(); return p.isNull() ? "" : describe(new Il2Cpp.Object(p), 2).slice(0, 120); };
                return { vel: [r1(b.readFloat()), r1(b.add(4).readFloat()), r1(b.add(8).readFloat())], frontal: b.add(0x0c).readU8(), fEnt: ent(0x10), fType: b.add(0x18).readS32(), fOff: b.add(0x20).readS32(),
                    lowerFrontal: b.add(0x24).readU8(), lfRootY: r1(b.add(0x28).readFloat()), lfType: b.add(0x30).readS32(), upper: b.add(0x38).readU8(), lowerSide: b.add(0x39).readU8(), left: b.add(0x3a).readU8(), right: b.add(0x3b).readU8(),
                    sideY: r1(b.add(0x3c).readFloat()), sEnt: ent(0x40), sType: b.add(0x48).readS32(), sDepth: b.add(0x50).readS32(), bottom: b.add(0x54).readU8(), bType: b.add(0x58).readS32(), surface: b.add(0x60).readU8(), surfEnt: ent(0x68) };
            } catch (e) { return "err " + ("" + e).slice(0, 100); } };
        for (const m of Stumble.methods) {
            if (m.name !== "Stumble" && m.name !== "Kill") continue;
            hook(m, function (this: any, ...args: any[]) {
                if (stopping) return (m as any).bind(this).invoke(...args);
                try {
                    let near: string[] = [];
                    near = SJmain.nearDump(lastPz);
                    if (m.name === "Kill") lastKill = frame;
                    send({ kind: m.name === "Kill" ? "kill" : "stumble", f: frame, z: r1(lastPz), pos: "x" + r1(lastPx) + " y" + r1(lastPy), args: args.map(a => describe(a).slice(0, 400)), imp: impactOf(curMotor), eh: ehOf(curMotor), s: line, near });
                } catch (e) { }
                return (m as any).bind(this).invoke(...args);
            });
        }
    } catch (e) { send({ kind: "err", e: "stumble hook " + ("" + e).slice(0, 200) }); }
    // Clean shutdown: restore the original methods before the script is unloaded, otherwise the game can crash.
    recv("stop", () => { stopping = true; try { for (const m of hookedAll) Interceptor.revert(m.virtualAddress); Interceptor.flush(); } catch (e) { send({ kind: "err", e: "revert " + ("" + e).slice(0, 200) }); } send({ kind: "stopped" }); });   // the array pin is left in place: a hook call still in progress may use the array
    send({ kind: "ready" });
}, "free");   // "main" made the bridge keep a managed delegate that it patches at unload, long after the game has freed it
