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
// layer 10 = solid obstacles; layer 13 = trigger volumes, of which only bushes matter (they trip the runner)
// layer 21 = tunnel roofs (only a problem when a power-up throws us high into the air)
const OBST_MASK = (1 << 10) | (1 << 13) | (1 << 21);
import { PLANNER_SO, PLANNER_C } from "./planner_bin";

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
    const OverlapBox = Physics.method("OverlapBoxNonAlloc", 5);
    const cMem = Memory.alloc(16), eMem = Memory.alloc(16), qMem = Memory.alloc(16);
    const cV: any = new (Il2Cpp as any).ValueType(cMem, Vector3.type), eV: any = new (Il2Cpp as any).ValueType(eMem, Vector3.type);
    const qV: any = new (Il2Cpp as any).ValueType(qMem, findClass("UnityEngine.Quaternion").type);
    qMem.writeFloat(0); qMem.add(4).writeFloat(0); qMem.add(8).writeFloat(0); qMem.add(12).writeFloat(1);

    // ---- native planner
    let cm: any = null, how = "";
    const SIG: any = ["pointer", "int", "pointer", "int", "pointer", "int", "pointer", "pointer"];
    let planFn: any = null;
    const selfTest = (fn: any) => {   // one blocker 300 ahead: must survive the full 10 s
        const b = Memory.alloc(64), s = Memory.alloc(64), w = Memory.alloc(2 << 20);
        b.writeByteArray(new Float32Array([-9.4, 9.4, -0.4, 11.6, 300, 302, 0, 0]).buffer as ArrayBuffer);
        s.writeByteArray(new Float32Array([1, 0, 0, 0.2, 0, 0, 0, 0, 200, 200, 89.44, 1, 0.05, 90, 0]).buffer as ArrayBuffer);
        fn(b, 1, b, 0, b, 0, s, w);
        return w.add(4).readS32() === 200;
    };
    try {   // optimised build first, the in-process TinyCC build of the same source as fallback
        cm = new CModule(b64(PLANNER_SO)); planFn = new NativeFunction(cm.plan, "int", SIG);
        if (!selfTest(planFn)) throw new Error("self test"); how = "gcc -O2";
    } catch (e) { cm = new CModule(PLANNER_C); planFn = new NativeFunction(cm.plan, "int", SIG); how = "tcc (" + ("" + e).slice(0, 60) + "), selftest " + selfTest(planFn); }
    (globalThis as any).__plannerModule = cm;   // must stay referenced: a collected CModule unmaps its code
    const MAXB = 700, MAXC = 500, MAXR = 24;
    const snaps: any[] = []; let foN = 0, foAt = -999;
    const cinF = new Float32Array(130), curveCache: { [k: string]: Float32Array } = {}; let cjPend: any = null, cjChkN = 0, cjBadN = 0, ceilN = 0;
    const bxMem = Memory.alloc(MAXB * 32), rpMem = Memory.alloc(MAXR * 16), cnMem = Memory.alloc(MAXC * 16), stMem = Memory.alloc(96), work = Memory.alloc(2 << 20), outMem = work, cinMem = work.add(1 << 20);   // cinMem: the jump curve for the planner (see planner.c, cin)
    const NOPICK = ["NOPICK=0"].join("").charCodeAt(7) === 49; let noPickFall = 0, minTravel = -2, cextN = 0, coinHalfW = 0;   // play.py --no-pickups swaps this literal (same length: the bundle records each file's size)
    const bxF = new Float32Array(MAXB * 8), rpF = new Float32Array(MAXR * 4), cnF = new Float32Array(MAXC * 4), stF = new Float32Array(24);
    send({ kind: "planner", how });

    // ---- world model: colliders ahead, cached by handle (static ones are re-read only now and then)
    type Ent = { n: string, L: number, ramp: boolean, mov: boolean, skip: boolean, f: number, x0: number, x1: number, y0: number, y1: number, z0: number, z1: number, w: number, zero: boolean };
    const cache: { [k: string]: Ent } = {};
    const seen13: any = {};
    let frame = 0, nb = 0, nr = 0, nc = 0, maxAhead = 0;
    const arr = Il2Cpp.array<Il2Cpp.Object>(ColliderK, 1500);
    // The array lives on the game's managed heap but is referenced only from this script, which the game's garbage
    // collector cannot see: unpinned, it is freed after a while and every OverlapBox then writes collider pointers into
    // whatever object took its place (game crashes minutes later, in unrelated game code). A pinned GC handle keeps it alive.
    const arrPin: number = Il2Cpp.exports.gcHandleNew(arr as any, 1) as number;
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
            e = cache[key] = { n: pn + "/" + name, L, ramp: pn === "Rigidbody" || /Ramp/i.test(name), mov: false /* measured: 32 "Train_Moving" colliders tracked from 880 ahead until behind us, bounds and transform never changed in world space, so they are read once like everything else */, skip: L === 13 && !/bush|powerbox/i.test(pn + "/" + name), f: -1, x0: 0, x1: 0, y0: 0, y1: 0, z0: 0, z1: 0, w: 0, zero: false };
            if (e.skip && !seen13[e.n]) { seen13[e.n] = 1; send({ kind: "l13", n: e.n }); }
        }
        return e;
    }
    function overlap(pz: number, zA: number, zB: number, mask: number): number {
        cMem.writeFloat(0); cMem.add(4).writeFloat(95); cMem.add(8).writeFloat(pz + (zA + zB) / 2);
        eMem.writeFloat(32); eMem.add(4).writeFloat(105); eMem.add(8).writeFloat((zB - zA) / 2);
        return OverlapBox.invoke(cV, eV, arr, qV, mask) as number;
    }
    // Near zone: every plan. Far zone: a few times a second, kept in a list (static things do not move; moving
    // trains are carried forward with their measured speed).
    let farList: Ent[] = [], farAt = -999, tSense = 0;
    let bbadN = 0;
    function take(c: Il2Cpp.Object, pz: number, now: number): Ent | null {
        const e = entOf(c);
        if (e.skip) return null;
        if (e.f < 0 || e.mov || e.z1 < pz - 45 || frame - e.f > (e.z0 - pz < 400 ? 45 : 150)) {
            const zc = (e.z0 + e.z1) / 2, t = (e as any).t || 0, had = e.f > 0;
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
            if (e.mov && had && now - t > 20 && now - t < 1500) { const w = (zc - (e.z0 + e.z1) / 2) / ((now - t) / 1000); e.w = Math.max(0, Math.min(600, w)); }
            (e as any).t = now;
        }
        return e.zero ? null : e;
    }
    function sense(pz: number, range: number) {
        const now = Date.now();
        const list: Ent[] = [];
        const n = overlap(pz, -40, 360, OBST_MASK);
        for (let i = 0; i < n; i++) { const e = take(arr.get(i), pz, now); if (e) { (e as any).seen = frame; list.push(e); } }
        if (frame - farAt >= 24) {
            farAt = frame; farList = [];
            const m = overlap(pz, 340, range, OBST_MASK);
            for (let i = 0; i < m; i++) { const e = take(arr.get(i), pz, now); if (e) farList.push(e); }
        }
        for (const e of farList) if ((e as any).seen !== frame) list.push(e);
        nb = 0; nr = 0; maxAhead = 0;
        const rampParts: { l: number, z0: number, z1: number }[] = [];
        const plats: { x0: number, x1: number, y0: number, y1: number, z0: number, z1: number }[] = [];
        for (const e of list) {
            // a moving thing seen a while ago has come closer meanwhile
            const sh = e.mov && (e as any).seen !== frame ? e.w * (now - ((e as any).t || now)) / 1000 : 0;
            const z0 = e.z0 - sh - pz, z1 = e.z1 - sh - pz;
            if (z1 < -8 || e.x1 < -32 || e.x0 > 32) continue;
            if (e.ramp) { rampParts.push({ l: Math.max(-1, Math.min(1, Math.round((e.x0 + e.x1) / 40))), z0, z1 }); continue; }
            if (nb >= MAXB) continue;
            // station platforms come as several boxes end to end: one box for the planner (the join looked like a wall and a gap)
            if (e.y1 > 5 && e.y1 < 20 && e.y0 < 5 && z1 - z0 > 60) { plats.push({ x0: e.x0, x1: e.x1, y0: e.y0, y1: e.y1, z0, z1 }); continue; }
            const o = nb * 8;
            bxF[o] = e.x0; bxF[o + 1] = e.x1; bxF[o + 2] = e.y0; bxF[o + 3] = e.y1; bxF[o + 4] = z0; bxF[o + 5] = z1; bxF[o + 6] = e.mov ? e.w : 0; bxF[o + 7] = 0;
            nb++; if (z0 > maxAhead) maxAhead = z0;
        }
        plats.sort((a, b) => a.x0 - b.x0 || a.z0 - b.z0);
        for (let k = 0; k < plats.length; k++) {
            const p = plats[k];
            while (k + 1 < plats.length && Math.abs(plats[k + 1].x0 - p.x0) < 1 && Math.abs(plats[k + 1].y1 - p.y1) < 0.5 && plats[k + 1].z0 <= p.z1 + 2) { if (plats[k + 1].z1 > p.z1) p.z1 = plats[k + 1].z1; k++; }
            if (nb >= MAXB) break;
            const o = nb * 8;
            bxF[o] = p.x0; bxF[o + 1] = p.x1; bxF[o + 2] = p.y0; bxF[o + 3] = p.y1; bxF[o + 4] = p.z0; bxF[o + 5] = p.z1; bxF[o + 6] = 0; bxF[o + 7] = 0;
            nb++; if (p.z0 > maxAhead) maxAhead = p.z0;
        }
        // ramps: the parts of one ramp (slope, side rails) merged into a span per lane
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
        bxMem.writeByteArray(bxF.buffer.slice(0, Math.max(1, nb) * 32) as ArrayBuffer);
        rpMem.writeByteArray(rpF.buffer.slice(0, Math.max(1, nr) * 16) as ArrayBuffer);
        tSense = Date.now() - now;
    }
    const coinCache: { [k: string]: { x: number, y: number, z: number, w: number, n?: string, f?: number } } = {};
    let staleN = 0, cposN = 0, cposBad = 0, offLaneN = 0, csSeen = 0, csGot = 0, csX = 0, csY = 0, csAt = 0, csMissN = 0;
    let pwTrack: { [k: string]: { n: string, l: number, y: number, z: number } } = {};
    const seenNm: any = {}; let probeTick = 0, c0Since = 0;
    let coinZ: { l: number, y: number, z: number, x: number }[] = [];
    function senseCoins(pz: number, range: number) {
        const n = overlap(pz, 0, range, 1 << 22);
        coinZ = [];
        for (let i = 0; i < n && coinZ.length < MAXC; i++) {
            const c = arr.get(i), key = c.handle.toString();
            let e = coinCache[key];
            // coins are pooled objects: a cached position is only good while it lies inside the box that just returned the
            // collider, and not for long (seen: whole minutes with no coins at all until the cache was cleared by an origin reset)
            const stale = !!e && (e.z > pz + range + 10 || Math.abs(e.x) > 33 || e.y < -12 || e.y > 202);
            if (stale && staleN++ < 30) send({ kind: "cstale", f: frame, n: e.n, x: r1(e.x), y: r1(e.y), dz: r1(e.z - pz) });
            if (!e || e.z < pz - 5 || stale || frame - (e.f || 0) > 120) {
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
                    if (bad) { if (!okPos(tx, ty, tz)) { delete coinCache[key]; continue; } cx = tx; cy = ty; cz = tz; }
                }
                if (Math.abs(cx - 20 * Math.round(cx / 20)) > 2.5 && offLaneN++ < 60) send({ kind: "coff", f: frame, n: ent.n, x: r1(cx), y: r1(cy), dz: r1(cz - pz) });
                e = coinCache[key] = { f: frame, x: cx, y: cy, z: cz, w: /coin/i.test(ent.n) ? 0 : /Token/i.test(ent.n) ? 2 : 1, n: ent.n.split("/")[1] };
                const k2 = "22 " + ent.n;
                if (!seenNm[k2]) { seenNm[k2] = 1; const ex: any = (c.method("get_bounds").invoke() as any).field("m_Extents").value; send({ kind: "nm", L: 22, n: ent.n, x: r1(e.x), y: r1(e.y), dz: r1(e.z - pz), hy: r1(ex.field("y").value as number) }); }
            }
            if (e.w && e.z > pz + 5 && Math.abs(e.x) < 30 && Math.abs(e.y) < 200) { coinZ.unshift({ l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)) + 8 * e.w, y: e.y, z: e.z, x: e.x }); if (e.z - pz < 600) pwTrack[key] = { n: e.n || "", l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)), y: e.y, z: e.z }; }
            else if (e.z > pz + 5 && Math.abs(e.x) < 30 && Math.abs(e.y) < 200 && coinZ.length < MAXC - 8) coinZ.push({ l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)) + (e.w ? 8 : 0), y: e.y, z: e.z, x: e.x });
        }
    }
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

    const AN = ".LRUD";
    let prevAlive = 200, prevNb = 0, prevLine = ""; const prevBx = new Float32Array(MAXB * 8);
    const fmtBoxes = (f: Float32Array, n: number) => { const o: string[] = []; for (let i = 0; i < n && o.length < 40; i++) { const k = i * 8; if (f[k + 4] < 450) o.push("x" + r1(f[k]) + ".." + r1(f[k + 1]) + " y" + r1(f[k + 2]) + ".." + r1(f[k + 3]) + " z" + r1(f[k + 4]) + ".." + r1(f[k + 5]) + (f[k + 6] ? " w" + r1(f[k + 6]) : "")); } return o; };
    let stage = "", msS = 0, msC = 0, msP = 0, prevPy = 0, prevT = 0, cfgLogged = false, diveV = 100, prevGrounded = true, sneakers = false, sneakJump = false, sneakOffAt = -99, sneakOnAt = -9999, vyMeasT = 0, lastTickF = -9, offEdgeAt = -99, takeoffY = 0.2, lastPyPlan = 0;
    let gfxH: NativePointer | null = null, gfxTried = false, rollFlag = false, flagRise = -999, rollEnd = -999, rollOddN = 0; let qStaleN = 0; let lastDiveF = -999, fjDiffN = 0, flyLcRoof = 40; let fastDiveLog = -9999, flyLcDist = 100, flyLcAt = -1, flyLcZ = 0; let flyHold = -99, sjF = -99; let prevSt: number[] = []; let lastLane = -999, lastDirA = 0, flyInfo = ""; let lastAct = -99, dead = false, line = "", msAcc = 0, msMax = 0, plans = 0, lastPz = 0, lastPx = 0, lastPy = 0, tgt = 0, rollStart = -99, prevState = "", planStr = "", alive = 0, coinTick = 0;
    const hist: string[] = [];
    // hoverboard as a last resort: the game's own double-tap handler, called when the planner sees no way out
    let lastKill = -9999, boardOn = false, boardAt = -9999, boardTry = -9999, boardDeaths = 0, pec: any = null, pecTried = -9999;
    const findPec = () => { const t0 = Date.now(); try { const arr = Il2Cpp.gc.choose(findClass("SYBO.Subway.PowerupEventController")); pec = arr.length ? arr[0] : null; send({ kind: "pec", f: frame, found: arr.length, ms: Date.now() - t0 }); } catch (e) { send({ kind: "err", e: "pec " + ("" + e).slice(0, 200) }); } };
    // Hooks. The replacement callbacks are kept alive by this script until it is destroyed: if only the Interceptor owned
    // them, reverting a hook freed its callback while the game's main thread could already be entering it (Update runs
    // 60 times a second) and the game crashed inside frida-agent at the end of a run (seen twice).
    const KEEP: any[] = ((globalThis as any).__hookCallbacks = []); const hookedAll: Il2Cpp.Method[] = []; let stopping = false;
    function hook(m: Il2Cpp.Method, fn: any) { const cb = (m as any).wrap(fn); KEEP.push(cb); Interceptor.replace(m.virtualAddress, cb); hookedAll.push(m); }
    hook(Ctl.method("Update"), function (this: any) {
        if (stopping) return this.method("Update").invoke();
        const ret = this.method("Update").invoke();
        try {
            const motor = this.field("_motor").value as Il2Cpp.Object;
            // a press the game refuses is not dropped: it stays armed for 0.5 s (controller +0x30 action, +0x34 timer) and fires on the first
            // frame it becomes legal, an action no plan contains. Whatever is still waiting two frames after we sent it is taken back.
            try { const qh = (this.handle as NativePointer).add(0x30), q = qh.readS32(); if (q >= 1 && q <= 4 && frame - lastAct >= 2) { qh.writeS32(0); if (qStaleN++ < 200) send({ kind: "qstale", f: frame, q, age: frame - lastAct }); } } catch (e) { }
            if (motor.isNull()) return ret;
            const stObj = motor.method("get_CurrentState").invoke() as Il2Cpp.Object;
            const state = stObj.isNull() ? "none" : stObj.class.name.replace("State", "");
            const active = motor.method("get_IsActive").invoke() as boolean;
            if (!active || state === "Death") {
                if (!dead) {
                    dead = true;
                    if (frame > 0) send({ kind: "death", f: frame, state, active, hist: hist.slice(-26), near: nearDump(lastPz) });
                    frame = 0; lastAct = -99; hist.length = 0;
                    for (const k in cache) cache[k].f = -1; for (const k in coinCache) delete coinCache[k];
                    farList = []; farAt = -999; coinZ = []; prevAlive = 200; tgt = 0;
                }
                return ret;
            }
            frame++; dead = false;
            const pv: any = motor.method("get_WorldPlacerPosition").invoke();
            const px = pv.field("x").value as number, py = pv.field("y").value as number, pz = pv.field("z").value as number;
            // the game shifts the whole world back to z = 0 now and then (floating origin): everything cached is stale then
            if (pz < lastPz - 200 || pz > lastPz + 2000) { for (const k in cache) cache[k].f = -1; for (const k in coinCache) delete coinCache[k]; farList = []; farAt = -999; coinZ = []; send({ kind: "origin", f: frame, from: r1(lastPz), to: r1(pz) }); }
            lastPx = px; lastPy = py; lastPz = pz;
            // the roll clock is the game's own flag (graphics controller +0x1f0, IsRolling): set when the roll clip is triggered, cleared by its
            // RollFinished event 33-34 frames later. A jump moves the event to 9-12 frames after the jump (sneakers 12-15), a lane change on
            // the ground to 2-5 after it; while the flag is set a new Down starts no clip, so that roll dies with the pending event.
            if (!gfxTried) { gfxTried = true; try { for (const o of Il2Cpp.gc.choose(findClass("SYBO.Subway.CharacterGraphicsController"))) { if ((o.handle as NativePointer).add(0xb8).readPointer().equals(motor.handle as NativePointer)) { gfxH = o.handle as NativePointer; break; } } } catch (e) { } send({ kind: "gfx", f: frame, ok: !!gfxH }); }
            if (gfxH) { const fl = gfxH.add(0x1f0).readU8() !== 0;
                if (fl && !rollFlag) { flagRise = frame; rollEnd = frame + 34; }
                if (!fl && rollFlag) { if (Math.abs(frame - rollEnd) > 2 && rollOddN++ < 60) send({ kind: "rollend", f: frame, exp: rollEnd, age: frame - flagRise, st: state }); }
                rollFlag = fl; }
            if ((state === "Rolling" || state === "Diving") && prevState !== "Rolling" && prevState !== "Diving") rollStart = frame;
            // a sneakers jump keeps its curve even when the power-up runs out in mid-air or in the two frames between our
            // jump press and the take-off (then it was taken for a pogo launch: no dive allowed, died under a tunnel roof)
            if (state !== "CustomJumping") sneakJump = false; else if (sneakers || (prevState !== "CustomJumping" && frame - sneakOffAt <= 12)) { if (!sneakJump) sjF = frame; sneakJump = true; }
            prevState = state;
            if (frame % 3 !== 0) return ret;
            // jetpack / flight: the motor holds the height and the game handles the run, nothing to plan. Keep the tick
            // heartbeat (play.py taps the screen after 7 s without one; flights last longer).
            // the same goes for a run on the station / tunnel roof (y 92, where the pogo stick drops us): the planner knows no floor there
            // falling back down from a pogo stick is planned like any other fall: the landing lane has to be chosen up there
            // (steering started at y 70, the fall was too fast by then: landed in a lane closed in by trains, died)
            if (state === "Flying" || (py > 70 && state !== "Falling")) {
                prevAlive = 200; prevPy = py; prevT = Date.now(); if (frame > flyHold) tgt = Math.max(-1, Math.min(1, Math.round(px / 20)));
                prevGrounded = false; lastTickF = -9; lastPyPlan = py;   // nothing of the planning state carries over a flight (a stale "was grounded" opened a fake forgiving-jump window: three jump presses in mid-air)
                // nothing can be hit up here; steer to the lane with the most coins at flight height just ahead
                if (coinTick++ % 4 === 0) senseCoins(pz, 700);
                // the path that passes through the most coins, by their real x: stay, or one lane change after some distance, then maybe one more.
                // (it was a vote by lane over the next 520: it turned at once, away from the coins right ahead, late for a line that had
                // already begun, and coins between two lanes belonged to no path at all)
                const cnt = [0, 0, 0];
                const D = state === "Flying" ? flyLcDist : flyLcRoof, x0 = px, xt = tgt * 20, a0 = Math.abs(xt - x0) / 20 * D;   // a change already under way ends a0 ahead
                if (flyLcAt >= 0 && Math.abs(px - xt) < 1) { const m = pz - flyLcZ; if (m > 15 && m < 160) { if (state === "Flying") flyLcDist = 0.7 * flyLcDist + 0.3 * m; else flyLcRoof = 0.7 * flyLcRoof + 0.3 * m; send({ kind: "flylc", f: frame, st: state, dist: r1(m), use: r1(state === "Flying" ? flyLcDist : flyLcRoof) }); } flyLcAt = -1; }
                const fc: number[] = []; for (const c of coinZ) { const dz = c.z - pz; if (dz > 4 && dz < 420 && Math.abs(c.y - py) < 30) { fc.push(dz, c.x, c.l >= 8 ? 30 : 1); cnt[c.l & 7] += c.l >= 8 ? 30 : 1; } }
                const xAt = (dz: number, d1: number, l1: number, d2: number, l2: number) => {
                    if (dz < a0) return x0 + (xt - x0) * (dz / Math.max(1, a0));
                    if (dz < d1) return xt;
                    if (dz < d1 + D) return xt + (l1 * 20 - xt) * ((dz - d1) / D);
                    if (dz < d2) return l1 * 20;
                    if (dz < d2 + D) return l1 * 20 + (l2 - l1) * 20 * ((dz - d2) / D);
                    return l2 * 20; };
                const sc = (d1: number, l1: number, d2: number, l2: number) => { let s = 0; for (let j = 0; j < fc.length; j += 3) if (Math.abs(fc[j + 1] - xAt(fc[j], d1, l1, d2, l2)) < 6) s += fc[j + 2]; return s; };
                let best = sc(1e9, tgt, 1e9, tgt), bD = 1e9, bL = tgt; const stay = best;
                if (fc.length) for (let d1 = a0; d1 < 240; d1 += 5) for (const dl of [-1, 1]) { const l1 = tgt + dl; if (l1 < -1 || l1 > 1) continue;
                    let s = sc(d1, l1, 1e9, l1);
                    for (let d2 = d1 + D; d2 < 360; d2 += 30) for (const dl2 of [-1, 1]) { const l2 = l1 + dl2; if (l2 < -1 || l2 > 1) continue; const s2 = sc(d1, l1, d2, l2) - 0.2; if (s2 > s) s = s2; }
                    s -= 0.3 + d1 * 0.0005;   // a move has to pay for itself; of equal ones the earlier
                    if (s > best + 0.01) { best = s; bD = d1; bL = l1; } }
                flyInfo = "coins " + cnt.map(r1).join("/") + " stay" + r1(stay) + " best" + r1(best) + (bD < 1e8 ? " " + (bL > tgt ? "R" : "L") + "@" + Math.round(bD) : "");
                // steering only in level flight / on the high roof: a lane change begun while dropping out of a flight was still under way when planning resumed
                const stepZ = Math.max(1, Math.min(12, pz - lastPz));
                if ((state === "Flying" || state === "Running") && bD <= stepZ * 1.5 && Math.abs(px - tgt * 20) < 2 && frame - lastAct >= 4) {
                    const dirA = bL > tgt ? "R" : "L";
                    this.method("OnInputAction").invoke(ACT[dirA]); lastAct = frame; lastLane = frame; lastDirA = dirA === "L" ? 1 : 2;
                    tgt = bL; flyHold = frame + 24; flyLcAt = frame; flyLcZ = pz;   // the lane we are heading for, as in the planned branch (it was left at the old lane: the planner then saw a lane change the other way)
                    send({ kind: "act", f: frame, a: dirA, why: "fly", s: flyInfo });
                }
                if (frame % 30 === 0) send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: 0, ms: 0, msMax: 0, part: "fly", s: "lane" + tgt + " y" + r1(py) + " " + state + " " + flyInfo });
                return ret;
            }
            const t0 = Date.now(); stage = "state";
            const vel: any = motor.field("Velocity").value;
            const speed = Math.max(60, vel.field("z").value as number);
            // vertical speed from what the character actually did (power-up jumps follow a curve, not the motor's velocity)
            const vyM = vel.field("y").value as number, dtR = (t0 - prevT) / 1000;
            // normal jumps and falls are ballistic and the motor's velocity is exact; only the power-up jump (a curve) is
            // taken from what the character actually did
            const dtC = Math.max(0.04, Math.min(0.07, dtR));
            let vy = vyM; const vyMeas = (py - prevPy) / dtC - 100 * dtC; vyMeasT = vyMeas;
            if (state === "CustomJumping") vy = prevGrounded ? 115 : (py - prevPy) / dtC - 100 * dtC;
            prevPy = py; prevT = t0;
            if (!cfgLogged) {
                cfgLogged = true;
                const info: any = {};
                for (const m of ["get_LaneChangeDuration", "get_JumpHeight", "get_AirJumpHeight", "get_JumpLimit", "get_Gravity", "get_ColliderHeight"]) { try { info[m] = motor.method(m).invoke(); } catch (e) { info[m] = "?"; } }
                try { for (const f of motor.class.fields) if (!f.isStatic && /Config/.test(f.type.name)) { const c = motor.field(f.name).value as Il2Cpp.Object; for (const k of ["JumpDiveVelocityY", "RollDuration", "LaneChangeDuration", "JumpHeight", "Gravity", "GroundedTimeExtensionForForgivingJumps"]) { try { info[f.name + "." + k] = c.field(k).value; } catch (e) { } } if (typeof info[f.name + ".JumpDiveVelocityY"] === "number") diveV = Math.abs(info[f.name + ".JumpDiveVelocityY"]) || 100; } } catch (e) { info.err = "" + e; }
                send({ kind: "cfg", info: JSON.stringify(info) });
            }
            // on the track the motor now and then reports "not grounded" during a lane change (y 0.2, no vertical speed): the planner then
            // took us for airborne, could not start a roll and kept putting it off until the bar (died)
            const grounded = (motor.method("get_Grounded").invoke() as boolean) || (state === "Running" && py < 0.6 && Math.abs(vyM) < 2);
            const changing = motor.method("get_IsChangingLane").invoke() as boolean;
            if (prevGrounded && !grounded && state === "Falling") offEdgeAt = frame;
            if (grounded) takeoffY = py;
            // in a jump the speed follows from the height gained (energy), which is exact from the first frame on;
            // the motor's value lags right after take-off
            if (!grounded && state === "CustomJumping" && sneakJump) {   // a plain jump takes the motor's own Velocity.y: it is the exact integrator state (the game steps speed, then position, every frame)
                const v0j = Math.sqrt(2 * 200 * (state === "CustomJumping" ? 37.5 : 20)), e2 = v0j * v0j - 400 * (py - takeoffY);
                vy = (py >= lastPyPlan - 0.05 ? 1 : -1) * Math.sqrt(Math.max(0, e2));
                // near the top the height says little about the speed (the real peak is ~0.7 below the nominal one, the
                // formula then still reports +17 at the apex: a plan built on that came down later than the character did
                // and died at a train front). There the speed is taken from the height change since the last tick.
            }
            lastTickF = frame;
            lastPyPlan = py;
            prevGrounded = grounded;
            const cur = Math.max(-1, Math.min(1, Math.round(px / 20)));
            let grav = 200, jumpH = 20;
            try { const g = Math.abs(motor.method("get_Gravity").invoke() as number), h = motor.method("get_JumpHeight").invoke() as number; if (g > 20 && g < 2000) grav = g; if (h > 3 && h < 200) jumpH = h; } catch (e) { }
            // super sneakers: the jump follows an override curve that peaks ~37 above the take-off point
            if (sneakers && jumpH < 30) jumpH = 37.5;
            const range = Math.min(2600, speed * 10 + 60);
            stage = "sense"; sense(pz, range); stage = "coins";
            const tA = Date.now();
            if (coinTick++ % 6 === 0) senseCoins(pz, Math.min(range, 1200));
            const tB = Date.now();
            nc = 0;
            // every coin we pass: was the runner where the coin was? Summed up twice a minute, with a sample of the misses
            for (const c of coinZ) {
                if (c.l >= 8 || (c as any).done || c.z - pz > 6) continue;
                (c as any).done = 1; csSeen++;
                const okX = Math.abs(px - c.x) < 7, okY = c.y - py > -4 && c.y - py < 13;
                if (okX && okY) csGot++; else { if (!okX) csX++; else csY++; if (okX && py - c.y > 8 && foN < 14 && frame - foAt > 90 && snaps.length >= 13) { foN++; foAt = frame; send({ kind: "flyover", f: frame, c: [r1(c.x), r1(c.y)], p: [r1(px), r1(py)], s: prevLine.slice(0, 200), snaps: [snaps[snaps.length - 13], snaps[snaps.length - 7], snaps[snaps.length - 3]] }); }   /* flew over a coin in our own lane: the planner inputs of 0.65, 0.35 and 0.15 s earlier, to replay offline why it did not come down */ if (csMissN++ < 60 || csMissN % 25 === 0) send({ kind: "cmiss", f: frame, c: [r1(c.x), r1(c.y)], p: [r1(px), r1(py)], s: prevLine.slice(0, 150) }); }
            }
            if (frame - csAt >= 1800) { send({ kind: "coinstat", f: frame, seen: csSeen, got: csGot, missX: csX, missY: csY }); csAt = frame; csSeen = csGot = csX = csY = 0; }
            for (const k in pwTrack) { const p = pwTrack[k]; if (p.z <= pz) { const pl = Math.max(0, Math.min(2, Math.round(px / 20) + 1)); send({ kind: "pw", f: frame, n: p.n, l: p.l, y: r1(p.y), pl, py: r1(py), got: pl === p.l && Math.abs(py + 7 - p.y) < 12 }); delete pwTrack[k]; } }
            for (const c of coinZ) { if (c.z - pz < 3) continue; cnF[nc * 4] = c.l; cnF[nc * 4 + 1] = c.y; cnF[nc * 4 + 2] = c.z - pz; cnF[nc * 4 + 3] = c.x; nc++; }
            cnMem.writeByteArray(cnF.buffer.slice(0, Math.max(1, nc) * 16) as ArrayBuffer);
            // runner state for the simulation
            if (!changing || Math.abs(px - tgt * 20) > 21) tgt = cur;
            // the game's own target lane (LaneStateInfo: int at motor+0x11c, lane units): after a side or corner hit the game turns the
            // change back to the lane it started from while IsChangingLane stays set, and our own guess kept the old target (died)
            if (changing) { try { const gl = (motor.handle as NativePointer).add(0x11c).readS32(); if (gl >= -1 && gl <= 1 && gl !== tgt) { send({ kind: "lcfix", f: frame, px: r1(px), was: tgt, now: gl }); tgt = gl; } } catch (e) { } }
            let lc = 0, ldir = 0;
            if (changing && Math.abs(px - tgt * 20) > 1) { const off = Math.abs(px - tgt * 20); /* the planner's own table (sideways speed = half the forward speed, the press step counts two thirds): the entry nearest to where we are */
                const dL = Math.max(3, 0.5 * speed * 0.05), tab = [20]; let o = 20 - 0.66 * 0.5 * speed * 0.05; while (tab.length < 6 && o > 0.5) { tab.push(o); o -= dL; } tab.push(0);
                const nL = tab.length; let bi = 1; for (let j = 1; j < nL - 1; j++) if (Math.abs(tab[j] - off) < Math.abs(tab[bi] - off)) bi = j;
                lc = off > (tab[0] + tab[1]) / 2 ? nL : nL - bi; ldir = tgt * 20 > px ? 1 : -1; }
            const canAct = frame - lastAct >= 3;
            stF[0] = tgt + 1; stF[1] = lc; stF[2] = ldir; stF[3] = py; stF[4] = grounded ? 0 : vy; stF[5] = grounded ? 0 : 1; stF[6] = state === "Diving" ? 1 : 0;
            if (gfxH) { const left = rollEnd - frame;
                stF[7] = !rollFlag ? (state === "Rolling" ? 1 : 0) : state === "Rolling" ? Math.max(1, Math.floor(left / 3)) : state === "Diving" ? Math.max(1, Math.floor(left / 3)) : -Math.max(1, Math.ceil((left + 1) / 3)); }
            else stF[7] = state === "Rolling" ? Math.max(1, Math.floor((36 - (frame - rollStart)) / 3)) : state === "Diving" ? Math.max(0, Math.floor((36 - (frame - rollStart)) / 3)) : 0;
            stF[8] = speed; stF[9] = grav; stF[10] = Math.sqrt(2 * grav * jumpH); stF[11] = canAct ? 1 : 0; stF[12] = 0.05; stF[13] = 90; try { const ds = Math.abs((motor.method("get_Abilities").invoke() as Il2Cpp.Object).method("get_DiveSpeed").invoke() as number); if (ds > 50 && ds < 1000) stF[13] = ds; if (ds > 100 && ds < 1000) { if (frame - fastDiveLog > 600) { fastDiveLog = frame; send({ kind: "fastdive", f: frame, v: r1(ds) }); } } } catch (e) { }   // after a jetpack or pogo the game arms a fast dive (DiveSpeed from the ability, not the config's -90)   // measured: vy right after the dive step is about -97
            // just walked off an edge: the game still accepts a jump for 0.15 s
            // (the game's own IsInForgivingJumpTimebox is also true at the top of a normal jump, so it is tracked here:
            // grounded -> Falling without a jump of ours, at most 6 frames ago)
            // the game's own forgiving window: ungrounded time (motor+0xd4) under 0.15 s and no jump made yet (JumpCount, +0xec). Our own
            // "was grounded last tick" missed a touchdown between two ticks (dive ended on a roof edge, walked off, no jump offered: died)
            let fjLeft = !grounded && state === "Falling" && frame - offEdgeAt < 7 ? Math.ceil((7 - (frame - offEdgeAt)) / 3) : 0;
            try { const mh = motor.handle as NativePointer, ut = mh.add(0xd4).readFloat(), jc = mh.add(0xec).readS32();
                if (!grounded && state === "Falling" && ut >= 0 && ut < 50 && jc >= 0 && jc < 5) { const g = jc === 0 && ut * 60 < 7 ? Math.ceil((7 - ut * 60) / 3) : 0; if (g !== fjLeft && fjDiffN++ < 80) send({ kind: "fjdiff", f: frame, ut: Math.round(ut * 1000) / 1000, jc, ours: fjLeft, game: g }); fjLeft = g; } } catch (e) { }
            const fj = fjLeft > 0;
            // super sneakers last 10 s (measured 584..601 frames): what is left of them, in planner steps, with half a second kept back
            stF[18] = sneakers ? Math.max(1, Math.floor((570 - (frame - sneakOnAt)) / 3)) : 0; stF[19] = Math.sqrt(2 * grav * 20);
            stF[14] = fjLeft; stF[16] = Math.min(99, Math.floor((frame - lastLane) / 3)); stF[17] = lastDirA;
            stF[15] = 0;
            if (!grounded && state === "CustomJumping" && sneakJump) {
                // sneakers jump follows a fixed rise curve: tell the planner how far along it we are
                const T = [0, 11.8, 21.7, 26.7, 30.7, 33.8, 36.1, 37.8, 38.9, 39.6, 39.9, 40], h = py - takeoffY;
                let k = 1; for (let q = 2; q < T.length; q++) if (Math.abs(T[q] - h) < Math.abs(T[k] - h)) k = q;
                // near the top the height no longer tells the phase (it hangs there for two more steps): count ticks from the take-off
                const pT = Math.round((frame - sjF + 1) / 3) + 1;
                if (k <= 9) { stF[15] = k + 1; stF[4] = 0; }
                else if (pT <= 13) { stF[15] = Math.max(k + 1, pT); stF[4] = 0; }
                else { stF[15] = 0; stF[4] = Math.min(0, vyMeasT); }
            }
            // the jump in progress as the game itself runs it: CustomJumping (super-sneakers jump, pogo stick) moves along an AnimationCurve,
            // y = min(startY + curve(elapsed / duration) * height, maxY), and only after the curve ends does gravity take over. Read from the
            // state object (motor+0x1a8) and handed to the planner as heights per step. The fitted sneakers table and plain gravity were wrong
            // whenever the curve did not start from the ground: sneakers picked up in the middle of a jump (model 101, game 325), any pogo launch
            if (cjPend && frame >= cjPend.f) { if (cjChkN++ % 4 === 0) send({ kind: "cjchk", f: frame, pred: r1(cjPend.y), act: r1(py), err: r1(py - cjPend.y) }); cjPend = null; }
            cinF[0] = 0;
            if (!grounded && state === "CustomJumping") {
                try {
                    const so = (motor.handle as NativePointer).add(0x1a8).readPointer();
                    const cvP = so.add(0x20).readPointer(), H = so.add(0x2c).readFloat(), el = so.add(0x40).readFloat(), T = so.add(0x44).readFloat(), y0 = so.add(0x48).readFloat(), yMax = so.add(0x50).readFloat();
                    if (!cvP.isNull() && T > 0.05 && T < 10 && el >= 0 && Math.abs(H) < 1000) {
                        const key = cvP.toString(); let C = curveCache[key];
                        if (!C) { C = new Float32Array(65); const co = new Il2Cpp.Object(cvP); for (let k = 0; k <= 64; k++) C[k] = co.method("Evaluate").invoke(k / 64) as number; curveCache[key] = C; send({ kind: "curve", f: frame, st: state, sneak: sneakJump, T: Math.round(T * 1000) / 1000, H: r1(H), y0: r1(y0), yMax: r1(yMax), el: Math.round(el * 1000) / 1000, py: r1(py), c: Array.from(C).filter((_, k) => k % 8 === 0).map(x => Math.round(x * 1000) / 1000) }); }
                        const ev = (p: number) => { if (p <= 0) return C[0]; if (p >= 1) return C[64]; const x = p * 64, k = Math.floor(x); return C[k] + (C[k + 1] - C[k]) * (x - k); };
                        const cap = yMax > y0 + 1 ? yMax : 1e9, yAt = (tt: number) => Math.min(y0 + ev(tt / T) * H, cap), dF = 1 / 60;
                        if (Math.abs(yAt(el) - py) < 4) {
                            let K = 0; for (let i = 0; i < 60; i++) { const tt = Math.min(el + 3 * (i + 1) * dF, T); cinF[1 + i] = yAt(tt); cinF[65 + i] = (yAt(tt) - yAt(tt - dF)) / dF; K = i + 1; if (tt >= T) break; }
                            /* a ceiling over the jump (tunnel roof, bridge): the game stops the rise there and keeps maxY under it for the rest of the curve
                               (peaked at 60.8 under a roof at 70: the planner flew on to 69.4, hit the roof and called the board for nothing). Only when the
                               head comes up to it from below; a roof met at the front is a real crash and stays one */
                            let ceilHit = 0;
                            { let capR = 1e9, yP = py; for (let i = 0; i < K; i++) { const zi = speed * dF * 3 * (i + 1); let c = 1e9;
                                for (let k = 0; k < nb; k++) { const o = k * 8; if (bxF[o + 2] > py + 3 && bxF[o] < px + 2 && bxF[o + 1] > px - 2 && bxF[o + 4] <= zi && bxF[o + 5] >= zi && bxF[o + 2] < c) c = bxF[o + 2]; }
                                if (capR > 1e8 && c < 1e8 && yP + 9.2 <= c + 0.5 && cinF[1 + i] + 9.2 >= c - 0.5) {   /* >=: once the game has clamped, its maxY already holds the runner at the ceiling (60.8 + 9.2 = 70): that is still the ceiling case (missed it, board called for nothing) */ capR = c - 9.2; ceilHit = c; }
                                if (cinF[1 + i] > capR) { cinF[1 + i] = capR; cinF[65 + i] = 0; }
                                yP = cinF[1 + i]; } }
                            /* the planner keeps 14 over the feet free (the body plus a margin); held at maxY the real body (9.2) just fits: lift that ceiling for it by the difference */
                            if (ceilHit) { let ch = 0; for (let k = 0; k < nb; k++) { const o = k * 8; if (bxF[o + 2] === ceilHit) {   /* every lane under it: a lane change under the roof keeps the clamp (seen) */ bxF[o + 2] = ceilHit + 4.9; ch++; } } if (ch) bxMem.writeByteArray(bxF.buffer.slice(0, Math.max(1, nb) * 32) as ArrayBuffer); if (ceilN++ < 20) send({ kind: "ceil", f: frame, y: r1(ceilHit), boxes: ch, py: r1(py) }); }
                            cinF[0] = K; stF[15] = 0; vy = (yAt(el) - yAt(el - dF)) / dF; stF[4] = vy;
                            if (K >= 3 && !cjPend) cjPend = { f: frame + 9, y: cinF[3] };
                        } else if (cjBadN++ < 30) send({ kind: "cjbad", f: frame, py: r1(py), model: r1(yAt(el)), el: Math.round(el * 1000) / 1000, T, H: r1(H), y0: r1(y0) });
                    }
                } catch (e) { if (cjBadN++ < 30) send({ kind: "err", e: "curve " + ("" + e).slice(0, 200) }); }
            }
            cinMem.writeByteArray(cinF.buffer as ArrayBuffer);
            stF[20] = NOPICK ? 1 : 0;
            // turning a lane change back: allowed by the game after config.MinimumTravelBeforeAllowingLaneChange of forward travel (motor+0x118 counts it)
            if (minTravel === -2) { minTravel = -1; try { const v = motor.handle.add(0xa8).readPointer().add(0x44).readFloat(); if (v >= 0 && v < 500) minTravel = v; } catch (e) { } send({ kind: "mintravel", v: minTravel }); }
            stF[23] = coinHalfW > 0 ? coinHalfW + 2.0 + 0.7 : 0;   // coin collider half-width + runner radius + margin
            stF[21] = minTravel; stF[22] = 0; if (changing) { try { const tv = motor.handle.add(0x118).readFloat(); if (tv >= 0 && tv < 5000) stF[22] = tv; } catch (e) { } }
            stMem.writeByteArray(stF.buffer as ArrayBuffer);
            if (!pec && frame - pecTried > 600) { pecTried = frame; findPec(); }   /* looked up ahead of time: the heap scan is too slow for the moment it is needed */
            stage = "plan";
            snaps.push({ f: frame, st: Array.from(stF), bx: Array.from(bxF.subarray(0, nb * 8)).map(r1), rp: Array.from(rpF.subarray(0, nr * 4)).map(r1), cn: Array.from(cnF.subarray(0, nc * 4)).map(r1) }); if (snaps.length > 14) snaps.shift();
            let a = planFn(bxMem, nb, rpMem, nr, cnMem, nc, stMem, work) as number;
            // no-pickups mode: a pickup counts as a crash only while a route without one exists. When every such route ends, plan again with pickups as a heavy cost instead: a real crash is worse than a coin, but the fewest pickups still win
            if (NOPICK && outMem.add(4).readS32() < 60) {   /* under 3 s: a pickup that only becomes unavoidable further out is left for later plans */ const a1 = outMem.add(4).readS32(); stF[20] = 2; stMem.writeByteArray(stF.buffer as ArrayBuffer); a = planFn(bxMem, nb, rpMem, nr, cnMem, nc, stMem, work) as number; noPickFall++; if (noPickFall % 20 === 1) { const cs: string[] = []; for (let k = 0; k < nc && cs.length < 12; k++) if (cnF[k * 4 + 2] < 0.05 * speed * (a1 + 3)) cs.push(cnF[k * 4] + ":" + r1(cnF[k * 4 + 3]) + "/" + r1(cnF[k * 4 + 1]) + "/" + r1(cnF[k * 4 + 2])); send({ kind: "nopickfall", f: frame, n: noPickFall, strictAlive: a1, x: r1(px), y: r1(py), st: state, coins: cs }); } }
            // steps of the chosen plan that have no safety step before an obstacle (0 = the plan keeps its slack everywhere)
            const tight = outMem.add(268).readS32(); const mode = tight > 0 ? " T" + tight : "";
            const tC = Date.now(); msS += tSense; msC += tB - tA; msP += tC - tB;
            stage = "after";
            alive = outMem.add(4).readS32();
            const np = outMem.add(12).readS32();
            planStr = "";
            for (let i = 0; i < np; i++) planStr += " " + AN[outMem.add(24 + i * 8).readS32()] + "@" + (outMem.add(20 + i * 8).readS32() * 0.05).toFixed(2);
            line = "lane" + cur + (lc ? ">" + tgt : "") + " y" + r1(py) + " " + state + " g" + (grounded ? 1 : 0) + (jumpH !== 20 ? " J" + r1(jumpH) : "") + (fj ? " fj" : "") + (grounded ? "" : " vy" + Math.round(vy) + "/" + Math.round(vyM)) + mode + " h" + (outMem.add(264).readS32() * 0.05).toFixed(1) + " | " + (alive >= 200 ? "ok" : "DIES " + (alive * 0.05).toFixed(2) + "s") + " sc" + (outMem.add(16).readS32() / 10) + " st" + outMem.add(8).readS32() + " b" + nb + "/r" + nr + "/c" + nc + " far" + Math.round(maxAhead) + " |" + planStr;
            hist.push("f" + frame + " z" + r1(pz) + " x" + r1(px) + " " + line); if (hist.length > 60) hist.shift();
            // the plan was fine a moment ago and now there is no way out: the world or the physics differ from the model
            if (prevAlive >= 200 && alive < 60) { const rs: string[] = []; for (let k = 0; k < nr; k++) rs.push("ramp lane" + (rpF[k * 4] - 1) + " z" + r1(rpF[k * 4 + 1]) + ".." + r1(rpF[k * 4 + 2])); send({ kind: "surprise", f: frame, z: r1(pz), dz: 0, was: prevLine, now: line, before: fmtBoxes(prevBx, prevNb), after: fmtBoxes(bxF, nb), ramps: rs, st: Array.from(stF), stPrev: prevSt.slice(), bx: Array.from(bxF.subarray(0, nb * 8)).map(r1), bxPrev: Array.from(prevBx.subarray(0, prevNb * 8)).map(r1), rp: Array.from(rpF.subarray(0, nr * 4)).map(r1) }); }
            if (prevAlive >= 200 && alive >= 60 && alive < 200) { const dzD = alive * 0.05 * speed, tmp = new Float32Array(40 * 8); let nt = 0; for (let k = 0; k < nb && nt < 40; k++) { const z0 = bxF[k * 8 + 4] - bxF[k * 8 + 6] * alive * 0.05, z1 = bxF[k * 8 + 5] - bxF[k * 8 + 6] * alive * 0.05; if (z1 > dzD - 250 && z0 < dzD + 150) { tmp.set(bxF.subarray(k * 8, k * 8 + 8), nt * 8); nt++; } } send({ kind: "doom", f: frame, z: r1(pz), dz: r1(dzD), was: prevLine, now: line, boxes: fmtBoxes(tmp, nt) }); }
            /* no way out within 0.5 s: call the hoverboard (as a double tap would). The board takes the crash and the run goes on; the crash is logged as a death (boarddeath) */
            if (alive < 10 && prevAlive < 60 && !boardOn && frame - boardTry > 90 && !(state === "CustomJumping" && !sneakJump && !(cinF[0] > 0)) && state !== "Flying" && (grounded || Math.abs(vy - vyM) < 30)) {   /* vy: what the model assumes, vyM: what the game shows. Far apart, the model is lost and its "dies" means nothing (a jump on a roof turned into a super-sneakers jump on the frame the sneakers were picked up, 101 against 325: board called for nothing) */   /* two plans in a row see no way out, and the state is one the model knows: on a pogo-stick launch it reads "dies" for flight it cannot model (board called for nothing) */ boardTry = frame; let ok = "no instance"; try { if (!pec) findPec(); if (pec) { pec.method("HandleDoubleTap").invoke(); ok = "called"; } } catch (e) { ok = "err " + ("" + e).slice(0, 150); pec = null; } send({ kind: "boardcall", f: frame, z: r1(pz), alive, ok, s: line, snap: snaps[snaps.length - 1] }); }
            prevSt = Array.from(stF); prevAlive = alive; prevNb = nb; prevLine = line; prevBx.set(bxF.subarray(0, nb * 8));
            // jetpack / pogo flight: the game steers height itself, nothing to plan
            // a launch that is not the sneaker jump (pogo stick: up to y 130+) follows physics the model does not know:
            // only sideways moves there, no roll-dive into whatever is below
            const launch = state === "CustomJumping" && !sneakJump;
            if (a > 0 && canAct && state !== "Flying" && !(launch && a >= 3)) {
                this.method("OnInputAction").invoke(ACT[AN[a]]); lastAct = frame; if (a <= 2) { lastLane = frame; lastDirA = a; }
                if (rollFlag) { if (AN[a] === "U") { const e = frame + (sneakers ? 16 : 13); rollEnd = frame - flagRise < 9 ? Math.max(rollEnd, e) : e; } else if (a <= 2 && grounded && state === "Rolling" && !changing) rollEnd = frame + 6; }
                if (a === 1) tgt = Math.max(-1, tgt - 1); else if (a === 2) tgt = Math.min(1, tgt + 1);
                send({ kind: "act", f: frame, a: AN[a], why: "plan" + planStr, z: r1(pz), s: line });
            }
            const ms = Date.now() - t0; msAcc += ms; plans++; if (ms > msMax) msMax = ms;
            if (frame % 30 === 0) { send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: r1(speed), ms: r1(msAcc / Math.max(1, plans)), msMax, part: r1(msS / Math.max(1, plans)) + "/" + r1(msC / Math.max(1, plans)) + "/" + r1(msP / Math.max(1, plans)), s: line }); msAcc = 0; plans = 0; msMax = 0; msS = 0; msC = 0; msP = 0; }
        } catch (e) { send({ kind: "err", e: stage + ": " + ("" + e).slice(0, 300) }); }
        return ret;
    });
    // Hits that do not end the run (bush, barrier clipped, train side, kerb) go through CharacterStumble.Stumble;
    // lethal ones through Kill. Log both with what was hit and the bot's view of the lanes at that moment.
    const hooked: Il2Cpp.Method[] = [];
    try {
        const HB = findClass("SYBO.Subway.HoverboardPowerEffect");
        const mOn = HB.method("OnActivated"), mOff = HB.method("OnDeactivated");
        hook(mOn, function (this: any, ...a: any[]) { if (!stopping) { boardOn = true; boardAt = frame; send({ kind: "board", on: true, f: frame, called: frame - boardTry < 30 }); } return (mOn as any).bind(this).invoke(...a); });
        hook(mOff, function (this: any, ...a: any[]) { if (!stopping) { const dur = frame - boardAt; boardOn = false;
            /* off long before its time: a crash broke it. That is the death the board saved us from */
            if (dur < 1700 && frame - lastKill < 15) { boardDeaths++; send({ kind: "boarddeath", f: frame, z: r1(lastPz), dur, n: boardDeaths, hist: hist.slice(-26), near: nearDump(lastPz) }); } else send({ kind: "board", on: false, f: frame, dur, crash: frame - lastKill < 15 }); }
            return (mOff as any).bind(this).invoke(...a); });
    } catch (e) { send({ kind: "err", e: "board hook " + ("" + e).slice(0, 200) }); }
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
                return "" + v;
            } catch (e) { return "?" + e; }
        };
        for (const m of Stumble.methods) {
            if (m.name !== "Stumble" && m.name !== "Kill") continue;
            hook(m, function (this: any, ...args: any[]) {
                if (stopping) return (m as any).bind(this).invoke(...args);
                try {
                    let near: string[] = [];
                    near = nearDump(lastPz);
                    if (m.name === "Kill") lastKill = frame;
                    send({ kind: m.name === "Kill" ? "kill" : "stumble", f: frame, z: r1(lastPz), pos: "x" + r1(lastPx) + " y" + r1(lastPy), args: args.map(a => describe(a).slice(0, 400)), s: line, near });
                } catch (e) { }
                return (m as any).bind(this).invoke(...args);
            });
        }
    } catch (e) { send({ kind: "err", e: "stumble hook " + ("" + e).slice(0, 200) }); }
    // Clean shutdown: restore the original methods before the script is unloaded, otherwise the game can crash.
    recv("stop", () => { stopping = true; try { for (const m of hookedAll) Interceptor.revert(m.virtualAddress); Interceptor.flush(); } catch (e) { send({ kind: "err", e: "revert " + ("" + e).slice(0, 200) }); } send({ kind: "stopped" }); });   // the array pin is left in place: a hook call still in progress may use the array
    send({ kind: "ready" });
}, "free");   // "main" made the bridge keep a managed delegate that it patches at unload, long after the game has freed it
