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
        const b = Memory.alloc(64), s = Memory.alloc(64 * 4), w = Memory.alloc(2 << 20), sv = new Float32Array(64);   // st in full length: the planner reads every field of the format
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
    const MAXB = 700, MAXC = 500, MAXR = 24;
    const snaps: any[] = []; let foN = 0, foAt = -999;
    const cinF = new Float32Array(130), curveCache: { [k: string]: Float32Array } = {}; let cjPend: any = null, cjChkN = 0, cjBadN = 0, ceilN = 0;
    const bxMem = Memory.alloc(MAXB * 32), rpMem = Memory.alloc(MAXR * 16), cnMem = Memory.alloc(MAXC * 16), stMem = Memory.alloc(64 * 4), work = Memory.alloc(2 << 20), outMem = work, cinMem = work.add(1 << 20);   // cinMem: the jump curve for the planner (see planner.c, cin)
    const NOPICK = ["NOPICK=0"].join("").charCodeAt(7) === 49; let noPickFall = 0, minTravel = -2, cextN = 0, coinHalfW = 0;   // play.py --no-pickups swaps this literal (same length: the bundle records each file's size)
    const bxF = new Float32Array(MAXB * 8), rpF = new Float32Array(MAXR * 4), cnF = new Float32Array(MAXC * 4), stF = new Float32Array(57);   // st: the layout and its version are in tests/st_format.h (ST_N)
    send({ kind: "planner", how });

    // ---- world model: colliders ahead, cached by handle (static ones are re-read only now and then)
    type Ent = { n: string, L: number, ramp: boolean, mov: boolean, skip: boolean, f: number, x0: number, x1: number, y0: number, y1: number, z0: number, z1: number, w: number, zero: boolean };
    const cache: { [k: string]: Ent } = {};
    const seen13: any = {};
    let frame = 0, nb = 0, nr = 0, nc = 0, maxAhead = 0;
    const ARRN = 1500, arr = Il2Cpp.array<Il2Cpp.Object>(ColliderK, ARRN);
    // overflow guards (report 4.9): a full query array, MAXB boxes, the planner's full step lists (LCAP), MAXC coins. Each is logged
    // with a running count, at most every 300 frames per kind
    const ovfS: any = {};
    const ovf = (what: string, info: any) => { const s = ovfS[what] || (ovfS[what] = { n: 0, at: -9999 }); s.n++; if (frame - s.at >= 300 || frame < s.at) { s.at = frame; info.kind = "ovf"; info.what = what; info.f = frame; info.n = s.n; send(info); } };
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
            // moving trains: the game's own numbers for the first few (MovingTrain +0xa8 _speed, +0xac _wagons, +0xcc _distance), logged only
            if (mtN < 6 && /Train_Moving/i.test(e.n)) { mtN++; try { const mt = go.method("GetComponentInParent").overload("System.Type").invoke(findClass("SYBO.Subway.MovingTrain").type.object) as Il2Cpp.Object;
                if (mt.isNull()) send({ kind: "mtrain", n: e.n, found: false }); else { const h = mt.handle as NativePointer; send({ kind: "mtrain", n: e.n, found: true, speed: f4(h.add(0xa8).readFloat()), wagons: f4(h.add(0xac).readFloat()), dist: r1(h.add(0xcc).readFloat()) }); } } catch (e2) { send({ kind: "mtrain", n: e.n, err: ("" + e2).slice(0, 160) }); } }
        }
        return e;
    }
    // OverlapBoxNonAlloc returns at most the array's ARRN colliders: a full array means some were left out. The query is then split in
    // halves, down to an eighth of the range; a collider on a seam comes twice and the callers keep the first
    function overlapEach(pz: number, zA: number, zB: number, mask: number, what: string, fn: (c: Il2Cpp.Object) => void, depth = 0) {
        const n = overlap(pz, zA, zB, mask);
        if (n >= ARRN) { ovf("query", { q: what, z: [r1(zA), r1(zB)], depth, lost: depth >= 3 });
            if (depth < 3) { const zm = (zA + zB) / 2; overlapEach(pz, zA, zm, mask, what, fn, depth + 1); overlapEach(pz, zm, zB, mask, what, fn, depth + 1); return; } }
        for (let i = 0; i < n; i++) fn(arr.get(i));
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
        overlapEach(pz, -40, 360, OBST_MASK, "near", (c: Il2Cpp.Object) => { const e = take(c, pz, now); if (e && (e as any).seen !== frame) { (e as any).seen = frame; list.push(e); } });
        if (frame - farAt >= 24) {
            farAt = frame; farList = [];
            const inFar: any = {};
            overlapEach(pz, 340, range, OBST_MASK, "far", (c: Il2Cpp.Object) => { const e = take(c, pz, now), k = c.handle.toString(); if (e && !inFar[k]) { inFar[k] = 1; farList.push(e); } });
        }
        for (const e of farList) if ((e as any).seen !== frame) list.push(e);
        nb = 0; nr = 0; maxAhead = 0; let dropB = 0;
        const rampParts: { l: number, z0: number, z1: number }[] = [];
        const plats: { x0: number, x1: number, y0: number, y1: number, z0: number, z1: number }[] = [];
        for (const e of list) {
            // a moving thing seen a while ago has come closer meanwhile
            const sh = e.mov && (e as any).seen !== frame ? e.w * (now - ((e as any).t || now)) / 1000 : 0;
            const z0 = e.z0 - sh - pz, z1 = e.z1 - sh - pz;
            if (z1 < -8 || e.x1 < -32 || e.x0 > 32) continue;
            if (e.ramp) { rampParts.push({ l: Math.max(-1, Math.min(1, Math.round((e.x0 + e.x1) / 40))), z0, z1 }); continue; }
            if (nb >= MAXB) { dropB++; continue; }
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
            if (nb >= MAXB) { dropB += plats.length - k; break; }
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
        if (dropB) ovf("MAXB", { drop: dropB, kept: nb, far: r1(maxAhead) });
        tSense = Date.now() - now;
    }
    const coinCache: { [k: string]: { x: number, y: number, z: number, w: number, n?: string, f?: number } } = {};
    let staleN = 0, cposN = 0, cposBad = 0, offLaneN = 0, csSeen = 0, csGot = 0, csX = 0, csY = 0, csAt = 0, csMissN = 0;
    let pwTrack: { [k: string]: { n: string, l: number, y: number, z: number } } = {};
    const seenNm: any = {}; let probeTick = 0, c0Since = 0;
    let coinZ: { l: number, y: number, z: number, x: number }[] = [];
    function senseCoins(pz: number, range: number) {
        coinZ = []; const seenK: any = {};
        overlapEach(pz, 0, range, 1 << 22, "coins", (c: Il2Cpp.Object) => {
            const key = c.handle.toString();
            if (seenK[key]) return; seenK[key] = 1;
            if (coinZ.length >= MAXC) { ovf("MAXC", { range: r1(range) }); return; }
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
                    if (bad) { if (!okPos(tx, ty, tz)) { delete coinCache[key]; return; } cx = tx; cy = ty; cz = tz; }
                }
                if (Math.abs(cx - 20 * Math.round(cx / 20)) > 2.5 && offLaneN++ < 60) send({ kind: "coff", f: frame, n: ent.n, x: r1(cx), y: r1(cy), dz: r1(cz - pz) });
                e = coinCache[key] = { f: frame, x: cx, y: cy, z: cz, w: /coin/i.test(ent.n) ? 0 : /Token/i.test(ent.n) ? 2 : 1, n: ent.n.split("/")[1] };
                const k2 = "22 " + ent.n;
                if (!seenNm[k2]) { seenNm[k2] = 1; const ex: any = (c.method("get_bounds").invoke() as any).field("m_Extents").value; send({ kind: "nm", L: 22, n: ent.n, x: r1(e.x), y: r1(e.y), dz: r1(e.z - pz), hy: r1(ex.field("y").value as number) }); }
            }
            if (e.w && e.z > pz + 5 && Math.abs(e.x) < 30 && Math.abs(e.y) < 200) { coinZ.unshift({ l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)) + 8 * e.w, y: e.y, z: e.z, x: e.x }); if (e.z - pz < 600) pwTrack[key] = { n: e.n || "", l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)), y: e.y, z: e.z }; }
            else if (e.z > pz + 5 && Math.abs(e.x) < 30 && Math.abs(e.y) < 200 && coinZ.length < MAXC - 8) coinZ.push({ l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)) + (e.w ? 8 : 0), y: e.y, z: e.z, x: e.x });
        });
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
    // the board as the game has it (report 4.6): availability is read before a call, the result checked after it
    let boardOffF = -9999, boardFails = 0, boardsUsed = 0, boardSkipF = -9999, boardSkipWhy = "", walletN = -1, walletTried = -9999, walletF: any = null, walletP: NativePointer = NULL, psP: NativePointer = NULL, psOk = false;
    let lossF = -9999, dtfLast = 1 / 60, slackWas = 1, slackWhyWas = "";   // lossF: the last frame that ran well over the usual frame time (a lost frame)
    // ownF/ownMs: the last frame whose hook did heavy work (a plan, a heap scan) and how long the hook took. The game's next frame time includes it:
    // a long frame our own work explains is not an outside loss (no observe-only plan, no slack), it is only logged (slowplan.dtNext, guard.dtAfter)
    let ownF = -9, ownMs = 0, ownLongN = 0, pyF = -9, rejA = 0, rejF = -9999, rejWhy = "", holdN = 0, holdLogF = -9999, boardRetryOk = false;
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
    let halt = false, haltN = 0, prevFz = NaN, zStill = 0, obsWhy = "", obsLast = "", forcePlan = "", lastCls = "g", pend: any = null, pred: any = null, slowPend: any = null, planF = -9;
    let confN = 0, rejN = 0, driftN = 0, zDriftN = 0, forcedN = 0, dtAfterMax = 0, uState = "", uStateF = 0, uStateZ = 0, mCJ: any = null, mCJp: NativePointer = NULL;
    const KNOWN_ST = /^(Running|Jumping|Falling|Rolling|Diving|CustomJumping|Flying)$/;   // the motor states the model has physics for
    // a press as it was sent: what to check it against and what to put back if the game did not take it
    const mkPend = (a: number, why: string, st0: string): any => ({ a, why, f: frame, st0, tgt0: tgt, rollEnd0: rollEnd, lastAct0: lastAct, lastLane0: lastLane, lastDir0: lastDirA, flyHold0: flyHold, jc0: -1, dd0: -1, canJ: -1, tl: 0, q: 0 });
    const findPec = () => { const t0 = Date.now(); try { const arr = Il2Cpp.gc.choose(findClass("SYBO.Subway.PowerupEventController")); pec = arr.length ? arr[0] : null; send({ kind: "pec", f: frame, found: arr.length, ms: Date.now() - t0 }); } catch (e) { send({ kind: "err", e: "pec " + ("" + e).slice(0, 200) }); } };

    // ---- values the game itself uses (logs/model-vs-game-20261210.md, 5a). They are read from the game's objects; the number the
    // model had before stays only as the fallback of a read that failed, and every failed read is reported in the cfg event (errs).
    // Field offsets are those of the dump (logs/gamedump/classes.cs), getters are called only at a run's start and on a change.
    const live: any = { capAt: {}, jhsBad: 0, errs: {}, dirty: false, cfgF: -9999, cfgJs: "", key: "", paused: false, allowIn: true, noJump: false, stumSt: -1, boardCd: -1 };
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
    let reposAmt = 0, curMotor: NativePointer = NULL, mtN = 0, cjSeenF = -99, mCH: any = null, mCHp: NativePointer = NULL;
    const flyLand = (mh: NativePointer, pz: number): string => { try { return " land" + r1(mh.add(0xfc).readFloat() - pz) + " mode" + mh.add(0xf4).readS32(); } catch (e) { lerr("LandingPoint", e); return ""; } };   // RunStateInfo.LandingPoint / LastFlightMode
    // everything the model takes from the game's configuration, for the cfg event; what the plan path needs is kept in live
    function readCfg(motor: Il2Cpp.Object): { info: any, now: any, bad: any } {
        const mh = motor.handle as NativePointer, info: any = {}, now: any = {}, bad: any = {};
        const tryv = (o: any, k: string, fn: () => any): any => { try { const v = fn(); o[k] = typeof v === "number" ? f4(v) : v; return v; } catch (e) { bad[k] = ("" + e).slice(0, 100); return undefined; } };
        // a value outside what the model can take is a failed read too (the plan then keeps its own number): reported, not dropped
        const num = (k: string, v: any, lo: number, hi: number): number => { if (typeof v !== "number") return 0; if (v >= lo && v <= hi) return v; lerr("range " + k, "read " + v + ", kept the model's own"); return 0; };
        const ab = tryv({}, "abil", () => abilOf(mh)) as Il2Cpp.Object | null | undefined, A: any = {};
        if (ab) { for (const m of ["Gravity", "JumpHeight", "AirJumpHeight", "JumpLimit", "ColliderHeight", "LaneChangeDuration", "DiveSpeed", "RollDuration", "MinSpeed", "MaxSpeed", "SpeedMultiplier"]) A[m] = tryv(info, "abil." + m, () => ab.method("get_" + m).invoke());
            A.curve = tryv(info, "abil.JumpCurveOverride", () => { const c = ab.method("get_JumpCurveOverride").invoke() as Il2Cpp.Object; return !!c && !c.isNull(); }); }
        else if (!bad.abil) bad.abil = "motor+0xb0 is null";
        for (const m of ["GetLaneChangeDuration", "get_CanJump", "get_CanAccelerate", "get_SpeedModifier"]) tryv(now, "motor." + m.replace("get_", ""), () => motor.method(m).invoke());
        const C: any = {};
        tryv({}, "cfg", () => { const c = mh.add(0xa8).readPointer(); if (c.isNull()) throw new Error("motor+0xa8 is null");
            C.endRollAuto = tryv(info, "cfg._endRollAutomatically", () => c.add(0x60).readU8() !== 0);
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
        // Group +0x18, Duration +0x1c, DeathDelay +0x20 (classes.cs). Logged as group:duration/deathDelay
        const cih = ciH; if (cih) tryv(info, "stumble", () => { const cs = cih.add(0x30).readPointer(); if (cs.isNull()) throw new Error("ci+0x30 is null"); const arr = cs.add(0x20).readPointer(); if (arr.isNull()) throw new Error("CharacterStumble+0x20 is null");
            const n = arr.add(0x18).readS32(), o: string[] = []; for (let i = 0; i < n && i < 16; i++) { const p = arr.add(0x20 + 8 * i).readPointer(); if (!p.isNull()) o.push(p.add(0x18).readS32() + ":" + f4(p.add(0x1c).readFloat()) + "/" + f4(p.add(0x20).readFloat())); } return o.join(" "); });
        live.fjW = num("forgivingWindow", C.GroundedTimeExtensionForForgivingJumps, 0.01, 1);
        // RollDuration ends a roll only when the config says so (_endRollAutomatically, RollingState.OnAfterMovement 0x202a8bc); otherwise the clip's RollFinished does
        live.endRollAuto = C.endRollAuto === true; live.rollDur = live.endRollAuto ? (num("RollDuration", A.RollDuration, 0.1, 3) || num("cfg.RollDuration", C.RollDuration, 0.1, 3)) : 0;
        live.diveCfg = num("JumpDiveVelocityY", C.JumpDiveVelocityY === undefined ? undefined : Math.abs(C.JumpDiveVelocityY), 20, 1000); live.jhCfg = num("cfg.JumpHeight", C.JumpHeight, 3, 200);
        live.jumpLimit = num("JumpLimit", A.JumpLimit, 1, 10); live.airJumpH = num("AirJumpHeight", A.AirJumpHeight, 1, 200); if (A.curve !== undefined) live.curve = A.curve === true ? 2 : 1; live.collH = num("ColliderHeight", A.ColliderHeight, 1, 50);
        live.capH = num("capsule.height", K.height, 1, 50); live.capR = num("capsule.radius", K.radius, 0.1, 20); live.capSkin = num("capsule.skinWidth", K.skinWidth, 0, 5);
        live.spStart = num("speed.start", Sp.a, 10, 2000); live.spEnd = num("speed.end", Sp.b, 10, 2000); live.spTime = num("speed.increaseTime", Sp.t, 1, 10000);
        live.lcDur = num("LaneChangeDuration", A.LaneChangeDuration, 0.05, 2) || num("cfg.LaneChangeDuration", C.LaneChangeDuration, 0.05, 2);
        // what the model was built on (logs/model-vs-game-20261210.md): a value the game now gives otherwise is worth a look in the log
        const dev: any = {}, was: [string, any, number][] = [["abil.Gravity", A.Gravity, -200], ["abil.JumpHeight", A.JumpHeight, 20], ["abil.LaneChangeDuration", A.LaneChangeDuration, 0.27], ["abil.RollDuration", A.RollDuration, 0.6],
            ["cfg.GroundedTimeExtensionForForgivingJumps", C.GroundedTimeExtensionForForgivingJumps, 0.15], ["cfg.JumpDiveVelocityY", C.JumpDiveVelocityY, -90], ["cfg.MinimumTravelBeforeAllowingLaneChange", C.MinimumTravelBeforeAllowingLaneChange, 1.5],
            ["cfg.ColliderHeight", C.ColliderHeight, 9], ["cfg._endRollAutomatically", C.endRollAuto === undefined ? undefined : C.endRollAuto ? 1 : 0, 0], ["cfg.LaneChangeXCurveDev", C.xCurveDev, 0]];
        for (const [k, v, m] of was) if (typeof v === "number" && Math.abs(v - m) > 0.02 * Math.max(1, Math.abs(m))) dev[k] = f4(v);
        if (Object.keys(dev).length) info.dev = dev;
        live.cfgDev = Object.keys(dev).filter(k => k.startsWith("cfg.")).join(",");   // the config (not the abilities, which power-ups change): wider margins while it differs
        return { info, now, bad };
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
                    if (frame > 0) send({ kind: "death", f: frame, state, active, hist: hist.slice(-26), near: nearDump(lastPz) });
                    frame = 0; lastAct = -99; hist.length = 0; pend = null; pred = null; slowPend = null; halt = false; forcePlan = "";
                    // the clocks below count frames and frame starts again from 0: a value left from the last run would hold for most of the next one
                    lossF = boardOffF = boardTry = walletTried = boardSkipF = lastKill = rejF = -9999; boardFails = 0; walletN = -1; boardRetryOk = false; ownF = planF = pyF = -9; zStill = 0; prevFz = NaN;
                    for (const k in cache) cache[k].f = -1; for (const k in coinCache) delete coinCache[k];
                    farList = []; farAt = -999; coinZ = []; prevAlive = 200; tgt = 0;
                    cfgLogged = false; live.cfgF = -9999; ciTries = 0; if (!ciH) ciTried = -9999;   // the next run logs its own cfg
                    live.errs = {}; live.jhsBad = 0; mtN = 0;   // read errors are per run: a run's cfg shows only its own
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
            let hRp = false, hAl = true, dtNow = NaN, tsNow = NaN, vzNow = 0;
            try { const gb = (this.handle as NativePointer).add(0x28).readPointer(), mh0 = motor.handle as NativePointer; if (!gb.isNull()) hRp = gb.add(0x20).readU8() === 1;
                hAl = mh0.add(0x1d0).readU8() !== 0; vzNow = mh0.add(0x1dc).readFloat(); } catch (e) { lerr("halt", e); }
            if (timeSF) { try { dtNow = timeSF.add(4).readFloat(); tsNow = timeSF.add(0x14).readFloat(); } catch (e) { lerr("haltTime", e); } }
            // z standing still counts only in the states the model knows: in the others (Treadmilling, Idle, ...) the ustate path below watches
            zStill = KNOWN_ST.test(state) && vzNow > 1 && Math.abs(pz - prevFz) < 1e-4 ? zStill + 1 : 0; prevFz = pz;
            const hw: string[] = []; if (hRp) hw.push("runPaused"); if (dtNow <= 0) hw.push("dt0"); if (tsNow <= 0) hw.push("timeScale0"); if (zStill >= 2) hw.push("zStill");
            if (hw.length) { if (!halt) { halt = true; haltN = 0; send({ kind: "paused", on: true, f: frame, why: hw.join(","), dt: f4(dtNow), ts: f4(tsNow), runPaused: hRp, allow: hAl, vz: r1(vzNow), z: r1(pz), st: state, pend: pend ? AN[pend.a] : "" }); } haltN++; frame--; return ret; }
            if (halt) { halt = false; send({ kind: "paused", on: false, f: frame, frames: haltN, dt: f4(dtNow), ts: f4(tsNow), st: state }); obsWhy = "pause"; }
            // a long frame (over 2/60 s) took the runner further than any plan assumed: the next plan only looks. Not twice in a row for this
            // reason: a slow plan makes the next frame long, and a chain of looking-only plans would never act
            // A frame right after our own heavy work counts only for what that work does not explain (the planner runs inside the game's Update)
            const ownS = ownF === frame - 1 ? ownMs / 1000 : 0;
            if (dtNow > 2 / 60 && obsLast !== "dt" && !obsWhy) { if (dtNow - ownS > 2 / 60) obsWhy = "dt" + Math.round(dtNow * 1000); else ownLongN++; }
            // a lost frame: a missed vsync doubles the frame time, 1.5 of the median is the midpoint between one frame and two. The plans of the next
            // 30 frames want two steps of slack (report 4.4)
            if (dtNow > 1.5 * dtfLast && dtNow - ownS > 1.5 * dtfLast) lossF = frame;
            if (slowPend) { slowPend.dtNext = f4(dtNow); send(slowPend); slowPend = null; }   // the frame after a slow plan: how long the game's frame got
            if (planF === frame - 1 && dtNow > dtAfterMax) dtAfterMax = dtNow;
            // the game shifts the whole world back to z = 0 now and then (floating origin): everything cached is stale then
            // (the shift itself is the game's WorldReposition, hooked below; the jump in z stays as the check for a shift the hook did not see)
            if (reposAmt !== 0 || pz < lastPz - 200 || pz > lastPz + 2000) {
                // the game moves the world by the amount along z (WorldReposition 0x1f48320: position + a static direction * amount; report W2: -amount)
                // and the cached bounds move with it. The sign is the one the runner's own jump shows; a jump that fits neither, or one the hook did
                // not see (a teleport), drops the caches as before
                const moved = pz - lastPz, sh = reposAmt === 0 ? NaN : Math.abs(moved + reposAmt) < 60 ? -reposAmt : Math.abs(moved - reposAmt) < 60 ? reposAmt : NaN;
                if (sh === sh) { for (const k in cache) { cache[k].z0 += sh; cache[k].z1 += sh; } for (const k in coinCache) coinCache[k].z += sh; for (const k in pwTrack) pwTrack[k].z += sh; for (const c of coinZ) c.z += sh; }
                else { for (const k in cache) cache[k].f = -1; for (const k in coinCache) delete coinCache[k]; farList = []; farAt = -999; coinZ = []; }
                send({ kind: "origin", f: frame, from: r1(lastPz), to: r1(pz), by: reposAmt !== 0 ? "event" : "jump", amount: r1(reposAmt), kept: sh === sh ? r1(sh) : false }); reposAmt = 0; obsWhy = "origin"; pred = null;
            }
            lastPx = px; lastPy = py; lastPz = pz;
            // ---- every press is checked against what the game did with it (report 4.2). OnInputAction only queues it (+0x30); the next frame's
            // Update hands it to the motor state (ProcessQueueInput 0x1f4409c). By the second frame: L/R -> IsChangingLane (+0x108) towards the
            // expected TargetLane (+0x11c); U -> JumpCount (+0xec) up or a jump state (Jump eats a press while RunStateInfo.CanAccelerateForward,
            // +0xdd, is off: 0x1f4841c); D -> Rolling or Diving. A press not taken is undone: tgt, rollEnd and lastAct as before it, the queue slot
            // emptied (a press left armed fires later, one no plan holds), and a plan right away
            if (pend) {
                const mh0 = motor.handle as NativePointer, age = frame - pend.f; let q = -1, chg = -1, tl = -9, jc = -1, dd = -1, ok = false;
                try { q = (this.handle as NativePointer).add(0x30).readS32(); chg = mh0.add(0x108).readU8(); tl = mh0.add(0x11c).readS32(); jc = mh0.add(0xec).readS32(); dd = mh0.add(0xdd).readU8();
                    if (pend.q !== 0 && q !== pend.q) ok = pend.a <= 2 ? chg !== 0 && tl === pend.tl : pend.a === 3 ? jc > pend.jc0 || (state !== pend.st0 && /Jumping|Flying/.test(state)) : state === "Rolling" || state === "Diving";
                } catch (e) { ok = true; lerr("confirm", e); }
                // a U sent while +0xdd was 0 is eaten for sure (Jump 0x1f48404: jumps only when get_CanJump and +0xdd, sets +0xdd = 1 either way and
                // returns get_CanJump, so the queue slot is cleared as handled): once the slot is cleared and JumpCount stands, it is final at age 1
                const eaten = !ok && pend.a === 3 && pend.dd0 === 0 && pend.q !== 0 && q !== pend.q && jc === pend.jc0;
                if (ok) { pend = null; confN++; }
                else if (age >= 2 || eaten) {
                    const why = eaten ? "eaten" : pend.q === 0 ? "dropped" : q === pend.q ? "armed" : "no effect";
                    if (why === "armed") { try { (this.handle as NativePointer).add(0x30).writeS32(0); } catch (e) { lerr("unqueue", e); } }
                    tgt = pend.tgt0; rollEnd = pend.rollEnd0; lastAct = pend.lastAct0; lastLane = pend.lastLane0; lastDirA = pend.lastDir0; flyHold = pend.flyHold0;
                    rejN++; send({ kind: "reject", f: frame, a: AN[pend.a], why, age, from: pend.why, st0: pend.st0, st: state, jc0: pend.jc0, jc, dd0: pend.dd0, dd, canJ: pend.canJ, chg, tl, exp: pend.tl, x: r1(px), y: r1(py) });
                    rejA = pend.a; rejF = frame; rejWhy = why; pend = null; pred = null; forcePlan = "reject";
                }
            }
            // a change between ground and air, or into or out of a dive, that the last plan did not expect (walked off an edge, landed early, thrown
            // up): plan now, not at the next third frame (report 4.1). RunStateInfo.Grounded (+0xd0) by offset: this runs every frame
            let grNow = true; try { grNow = (motor.handle as NativePointer).add(0xd0).readU8() !== 0; } catch (e) { }
            { const cls = (grNow ? "g" : "a") + (state === "Diving" ? "d" : "");
              if (cls !== lastCls) { if (frame % 3 !== 0 && pred && cls !== pred.cls1 && !forcePlan) forcePlan = "state " + lastCls + ">" + cls; lastCls = cls; } }
            // ---- the last plan against what the game did, every frame (report 4.1): its state after one step (planner.c, out[34..43]) taken
            // linearly from where the plan started, k frames of its 3 (gravity bends y by under 0.07 in three frames). Thresholds of the report: x 1.5,
            // vy one frame of gravity (only in Jumping / Falling: ballistic, Velocity.y +0x1d8 exact; a curve jump has its own speed), y one frame at
            // the predicted vertical speed plus gravity and 0.2, z one frame of running (below),
            // the target lane (+0x11c, from k 2 on: the press is handled a frame after it is sent), and at k 3 air / dive / roll as planned.
            // A breach off the plan cadence plans at once
            let driftS = "";
            if (pred && !pred.done && frame - pred.f >= 1 && frame - pred.f <= 3) {
                const k = frame - pred.f, u = k / 3, mh0 = motor.handle as NativePointer, airN = grNow ? 0 : 1, diveN = state === "Diving" ? 1 : 0, bad: string[] = [];
                let vyG = 0, tlG = -9, chgG = 0; try { vyG = mh0.add(0x1d8).readFloat(); tlG = mh0.add(0x11c).readS32(); chgG = mh0.add(0x108).readU8(); } catch (e) { lerr("drift", e); }
                const ex = pred.x0 + (pred.x - pred.x0) * u, ey = pred.y0 + (pred.y - pred.y0) * u, evy = pred.vy0 + (pred.vy - pred.vy0) * u, dz = pz - pred.z - pred.dz * u;
                if (Math.abs(px - ex) > 1.5) bad.push("x");
                if (pred.air && airN && (state === "Jumping" || state === "Falling") && Math.abs(vyG - evy) > pred.g * dtfLast) bad.push("vy");
                if (Math.abs(py - ey) > Math.abs(pred.vy) * dtfLast + pred.g * dtfLast * dtfLast + 0.2) bad.push("y");
                if (k >= 2 && !pend && tlG !== -9 && tlG !== pred.lane - 1) bad.push("lane");
                if (k === 3 && (airN !== pred.air || diveN !== pred.dive)) bad.push("state");
                if (k === 3 && pred.roll > 0 && !pred.air && !pred.dive && airN === 0 && state !== "Rolling") bad.push("roll");
                // z two ways: against the game's own time since the plan (the runner's speed or position differs from the model: a breach) and against
                // the plan's three median frames (the frames ran long: counted, and a breach only when a lost frame no work of ours explains came in between)
                let dtK = 0; if (dtCnt >= k) for (let j = 1; j <= k; j++) dtK += dtRing[(dtI + 32 - j) & 31];
                const dzG = dtK > 0 ? pz - pred.z - pred.v * dtK : 0;
                if (Math.abs(dzG) > pred.v * dtfLast) bad.push("z");
                else if (Math.abs(dz) > pred.v * dtfLast) { zDriftN++; if (lossF > pred.f) bad.push("zt"); }
                if (bad.length) { driftN++; pred.done = true; driftS = " DRIFT:" + bad.join(",");
                    send({ kind: bad.length === 1 && bad[0] === "x" && (pred.lc > 0 || chgG) ? "lcdiff" : "drift", f: frame, k, what: bad.join(","), a: pred.a,
                        pred: [r1(ex), r1(ey), r1(evy), pred.air, pred.dive, pred.roll, pred.lane - 1, pred.lc], now: [r1(px), r1(py), r1(vyG), airN, diveN, state, tlG], dz: r1(dz), dzG: r1(dzG) });
                    if (frame % 3 !== 0 && !forcePlan) forcePlan = "drift"; }
            }
            // the roll clock is the game's own flag (graphics controller +0x1f0, IsRolling): set when the roll clip is triggered, cleared by its
            // RollFinished event 33-34 frames later. A jump moves the event to 9-12 frames after the jump (sneakers 12-15), a lane change on
            // the ground to 2-5 after it; while the flag is set a new Down starts no clip, so that roll dies with the pending event.
            if (!gfxTried) { gfxTried = true; try { for (const o of Il2Cpp.gc.choose(findClass("SYBO.Subway.CharacterGraphicsController"))) { if ((o.handle as NativePointer).add(0xb8).readPointer().equals(motor.handle as NativePointer)) { gfxH = o.handle as NativePointer; break; } } } catch (e) { } send({ kind: "gfx", f: frame, ok: !!gfxH }); }
            if (gfxH) { const fl = gfxH.add(0x1f0).readU8() !== 0;
                if (fl && !rollFlag) { flagRise = frame; rollEnd = frame + 34; }
                if (!fl && rollFlag) { if (Math.abs(frame - rollEnd) > 2) send({ kind: "rollend", f: frame, n: ++rollOddN, exp: rollEnd, age: frame - flagRise, st: state }); }
                rollFlag = fl; }
            if ((state === "Rolling" || state === "Diving") && prevState !== "Rolling" && prevState !== "Diving") rollStart = frame;
            // a sneakers jump keeps its curve even when the power-up runs out in mid-air or in the two frames between our
            // jump press and the take-off (then it was taken for a pogo launch: no dive allowed, died under a tunnel roof)
            if (state !== "CustomJumping") sneakJump = false; else if (sneakers || (prevState !== "CustomJumping" && frame - sneakOffAt <= 12)) { if (!sneakJump) sjF = frame; sneakJump = true; }
            prevState = state;
            // CharacterInfo (power-ups, stumble) is found by a heap scan of ~40 ms: never on a plan frame nor on findPec's, at most 3 tries a run
            if (!ciH && frame % 3 === 1 && !forcePlan && frame > 10 && ciTries < 3 && frame - ciTried > 600 && frame - pecTried > 30) { findCi(motor.handle as NativePointer); ownF = frame; ownMs = Date.now() - hT0; }
            if (frame % 3 !== 0 && !forcePlan) return ret;
            // input: a paused run drops every press (OnInputAction checks _runPaused: controller +0x28 -> +0x20), and the motor's states take none
            // while AllowInput (+0x1d0) is off (MotorState.ProcessInput 0x2029640). Read before any branch that presses
            let paused = false, allowIn = true, inRead = 0;
            try { const gb = (this.handle as NativePointer).add(0x28).readPointer(); if (!gb.isNull()) paused = gb.add(0x20).readU8() === 1; allowIn = (motor.handle as NativePointer).add(0x1d0).readU8() !== 0; inRead = 1; } catch (e) { lerr("input", e); }
            if (paused !== live.paused || allowIn !== live.allowIn) { live.paused = paused; live.allowIn = allowIn; send({ kind: "input", f: frame, paused, allow: allowIn }); }
            const inOK = !paused && allowIn;   // a press now would be dropped: none is sent, and tgt does not move
            // a motor state the model has no physics for (DeterministicJumping, Treadmilling, Idle, ...): a plan on Running physics would act on a
            // world that is not there, so the bot only watches (report 4.10). The tick heartbeat goes on while the run moves
            if (!KNOWN_ST.test(state)) {
                if (uState !== state) { if (!uState) uStateF = frame; uState = state; send({ kind: "ustate", on: true, f: frame, st: state, x: r1(px), y: r1(py), z: r1(pz) }); }
                if (frame % 30 === 0 && pz !== uStateZ) { uStateZ = pz; send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: 0, ms: 0, msMax: 0, part: "watch", s: state }); }
                prevAlive = 200; pred = null; forcePlan = ""; return ret;
            }
            if (uState) { send({ kind: "ustate", on: false, f: frame, st: uState, frames: frame - uStateF, now: state }); uState = ""; obsWhy = obsWhy || "state"; }
            const forced = forcePlan; forcePlan = ""; if (forced) forcedN++;
            const obs = obsWhy; obsWhy = ""; obsLast = obs.replace(/[0-9]+$/, "");   // this plan only looks (no press, no board): after a halt, a long frame, an origin shift, a revive
            // jetpack / flight: the motor holds the height and the game handles the run, nothing to plan. Keep the tick
            // heartbeat (play.py taps the screen after 7 s without one; flights last longer).
            // the same goes for a run on the station / tunnel roof (y 92, where the pogo stick drops us): the planner knows no floor there
            // falling back down from a pogo stick is planned like any other fall: the landing lane has to be chosen up there
            // (steering started at y 70, the fall was too fast by then: landed in a lane closed in by trains, died)
            if (state === "Flying" || (py > 70 && state !== "Falling")) {
                prevAlive = 200; prevPy = py; pyF = frame; prevT = Date.now(); if (frame > flyHold) tgt = Math.max(-1, Math.min(1, Math.round(px / 20)));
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
                if ((state === "Flying" || state === "Running") && bD <= stepZ * 1.5 && Math.abs(px - tgt * 20) < 2 && frame - lastAct >= 4 && inOK && !obs) {
                    const dirA = bL > tgt ? "R" : "L";
                    const pq = mkPend(dirA === "L" ? 1 : 2, "fly", state);
                    this.method("OnInputAction").invoke(ACT[dirA]); lastAct = frame; lastLane = frame; lastDirA = dirA === "L" ? 1 : 2;
                    tgt = bL; flyHold = frame + 24; flyLcAt = frame; flyLcZ = pz;   // the lane we are heading for, as in the planned branch (it was left at the old lane: the planner then saw a lane change the other way)
                    pq.tl = bL; try { pq.q = (this.handle as NativePointer).add(0x30).readS32(); } catch (e) { } pend = pq;
                    send({ kind: "act", f: frame, a: dirA, why: "fly", s: flyInfo });
                }
                if (frame % 30 === 0) send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: 0, ms: 0, msMax: 0, part: "fly", s: "lane" + tgt + " y" + r1(py) + " " + state + " " + flyInfo + (state === "Flying" ? flyLand(motor.handle as NativePointer, pz) : "") });
                return ret;
            }
            const t0 = Date.now(); stage = "state";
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
            // super sneakers: the jump follows an override curve that peaks ~37 above the take-off point (used only when the game's height did not say so)
            if (sneakers && jumpH < 30) { if (++live.jhsBad >= 5) lerr("JumpHeight(sneakers)", "read " + jumpH + " with sneakers on for 5 plans, 37.5 used"); jumpH = 37.5; } else live.jhsBad = 0;
            { const lk = grav + "/" + jhRaw + "/" + (sneakers ? 1 : 0); if (lk !== live.key || (sneakers && live.curve !== 2 && frame % 30 === 0)) { if (lk !== live.key) live.dirty = true; live.key = lk;   // with the sneakers on and no curve seen yet: again twice a second (the ability may come a few frames after the flag)
                try { const c = abilO ? abilO.method("get_JumpCurveOverride").invoke() as Il2Cpp.Object : null; if (c) live.curve = c.isNull() ? 1 : 2; } catch (e) { lerr("JumpCurveOverride", e); } } }   // the curve comes with a jump ability, which changes the height or the sneakers: read on that change only
            // the frame time the plan assumes: the median of the last 32 frames (a dropped frame now and then does not make the next ones longer, a mean
            // would have run the whole 10 s ahead fast after each). The planner's step is three of them, to 0.5 ms: at a steady 60 fps exactly 0.05
            let dtMed = 0, tScale = 0; if (dtCnt >= 16) { const a = Array.from(dtRing.subarray(0, dtCnt)).sort((p, q) => p - q); dtMed = a[dtCnt >> 1]; }
            const stepDt = dtMed > 0 ? Math.max(0.04, Math.min(0.07, Math.round(3 * dtMed * 2000) / 2000)) : 0.05, dtf = dtMed > 0 ? dtMed : 1 / 60; dtfLast = dtf;
            const dt3 = dtCnt >= 3 ? dtRing[(dtI + 31) & 31] + dtRing[(dtI + 30) & 31] + dtRing[(dtI + 29) & 31] : 0;
            if (timeSF) { try { tScale = timeSF.add(0x14).readFloat(); } catch (e) { lerr("timeScale", e); } }
            // power-ups and the stumble window, from the runner's CharacterInfo. Power: +0x38 elapsed, +0x3c duration, +0x40 cooldown timer, +0x44 time ratio,
            // +0x78 config, +0x80 status (1 = active); GetRealTimeLeft = (duration - elapsed) / ratio. StumbleBehaviour (CharacterStumble +0x60): +0x3c state,
            // +0x70 group timer -> +0x20 entries (each: +0x10 active, +0x18 time left). The board's Power: status 1 active, 2 on cooldown (Deactivate
            // 0x1f34f70, for PowerConfig._cooldown +0x18 seconds), 3 paused (jetpack, random board); in all three HandleDoubleTap gives no board
            // (IsPowerActive 0x1f7518c for types 1 and 204), and only 1 takes a crash (HandleRevive 0x25c4954)
            let snkLeft = -1, boardSt = -1, boardCd = 0, stumSt = -1, stumLeft = 0, rbSt = -1, pwRead = false;
            try {
                if (ciH && !ciH.add(0x28).readPointer().equals(mh)) ciH = null;
                if (ciH) {
                    const cpw = ciH.add(0x98).readPointer(), lst = cpw.isNull() ? NULL : cpw.add(0x30).readPointer();
                    if (!lst.isNull()) { const items = lst.add(0x10).readPointer(), n = lst.add(0x18).readS32(); pwRead = true;
                        for (let i = 0; i < n && i < 16; i++) { const p = items.add(0x20 + 8 * i).readPointer(); if (p.isNull()) continue;
                            const c = p.add(0x78).readPointer(), ck = c.toString(); let nm = pwName[ck]; if (nm === undefined) nm = pwName[ck] = c.isNull() ? "" : new Il2Cpp.Object(c).class.name;
                            const s = p.add(0x80).readS32();
                            if (/SuperSneaker/.test(nm)) { const r = p.add(0x44).readFloat(), tl = (p.add(0x3c).readFloat() - p.add(0x38).readFloat()) / r; if ((s === 1 || s === 3) && r > 0 && tl >= 0 && tl < 600) snkLeft = tl; }   // 3: paused under a flight power-up (IsActiveOrPaused 0x1f33ba8: status & ~2 == 1), the time left holds
                            else if (nm === "PowerConfigDefaultBoard") { boardSt = s; boardCd = p.add(0x40).readFloat(); const cc = c.add(0x18).readFloat(); if (cc >= 0 && cc < 120) live.boardCd = cc; else lerr("boardCooldown", "read " + cc); }
                            else if (nm === "PowerConfigMysteryRandomBoard") rbSt = s; } }
                    const cs = ciH.add(0x30).readPointer(), sb = cs.isNull() ? NULL : cs.add(0x60).readPointer();
                    if (!sb.isNull()) { stumSt = sb.add(0x3c).readS32(); const gt = sb.add(0x70).readPointer(), en = gt.isNull() ? NULL : gt.add(0x20).readPointer();
                        if (!en.isNull()) { const n = en.add(0x18).readS32(); for (let i = 0; i < n && i < 8; i++) { const g = en.add(0x20 + 8 * i).readPointer(); if (!g.isNull() && g.add(0x10).readU8() !== 0) { const t = g.add(0x18).readFloat(); if (t > stumLeft && t < 60) stumLeft = t; } } } }
                    if (stumSt !== live.stumSt) { live.stumSt = stumSt; send({ kind: "stumst", f: frame, st: stumSt, left: f4(stumLeft) }); }
                }
            } catch (e) { lerr("powers/stumble", e); }
            const vel: any = motor.field("Velocity").value;
            const speed = Math.max(60, vel.field("z").value as number);
            // vertical speed from what the character actually did (power-up jumps follow a curve, not the motor's velocity)
            const vyM = vel.field("y").value as number, dtR = (t0 - prevT) / 1000;
            // normal jumps and falls are ballistic and the motor's velocity is exact; only the power-up jump (a curve) is
            // taken from what the character actually did
            // the game's own time since prevPy was taken (three frames on the plan cadence, one or two after a plan out of it), the wall clock only without it
            let nPy = frame - pyF; if (!(nPy >= 1 && nPy <= 30)) nPy = 3; let dtS = 0; if (dtCnt >= nPy) for (let k = 1; k <= nPy; k++) dtS += dtRing[(dtI + 32 - k) & 31];
            const dtC = Math.max(0.04 * nPy / 3, Math.min(0.07 * nPy / 3, dtS > 0 ? dtS : dtR));
            let vy = vyM; const vyMeas = (py - prevPy) / dtC - grav / 2 * dtC; vyMeasT = vyMeas;
            if (state === "CustomJumping") vy = prevGrounded ? 115 : (py - prevPy) / dtC - grav / 2 * dtC;   // 115: first step of the fitted sneakers table, replaced below by the game's curve whenever that is read
            prevPy = py; pyF = frame; prevT = t0;
            // cfg: everything read from the game, at the start of a run, when a value the plan uses changes, and on a new read error
            if (!cfgLogged || ((live.dirty || frame - live.cfgF >= 600) && frame - live.cfgF >= 30)) {
                const why = !cfgLogged ? "run start" : live.dirty ? "changed" : "check";
                cfgLogged = true; live.dirty = false; live.cfgF = frame;
                const c = readCfg(motor), js = JSON.stringify(c.info) + JSON.stringify(c.bad) + JSON.stringify(live.errs);
                diveV = live.diveCfg > 0 ? live.diveCfg : 100;
                if (why === "run start" || js !== live.cfgJs) { live.cfgJs = js; send({ kind: "cfg", f: frame, why, info: JSON.stringify(c.info), now: c.now, bad: c.bad, errs: live.errs,
                    use: { grav, jumpH, stepDt, dtMed: f4(dtMed), sneakers, fjW: live.fjW || "fallback 0.15", rollN: live.rollDur > 0 ? live.rollDur : "clip (11 steps)", diveV: live.diveCfg || "fallback 90", lcDur: live.lcDur || "fallback 0.5*v", curve: live.curve || "not read", jhN: live.jhN, jhS: live.jhS || "fallback 37.5", head: [live.hRun || "fallback 9.2", live.hRoll || "fallback 4.7"], ci: !!ciH } }); }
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
                const v0j = Math.sqrt(2 * grav * (live.jhS > 0 ? live.jhS : 37.5)), e2 = v0j * v0j - 2 * grav * (py - takeoffY);   // the peak of the sneakers' curve as read from the game (37.5: the fitted peak, if no curve was read yet)
                vy = (py >= lastPyPlan - 0.05 ? 1 : -1) * Math.sqrt(Math.max(0, e2));
                // near the top the height says little about the speed (the real peak is ~0.7 below the nominal one, the
                // formula then still reports +17 at the apex: a plan built on that came down later than the character did
                // and died at a train front). There the speed is taken from the height change since the last tick.
            }
            lastTickF = frame;
            lastPyPlan = py;
            prevGrounded = grounded;
            const cur = Math.max(-1, Math.min(1, Math.round(px / 20)));
            const range = Math.min(2600, speed * stepDt * 200 + 60);   // the planner's horizon (200 steps) and some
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
                const dL = Math.max(3, 0.5 * speed * stepDt), tab = [20]; let o = 20 - 0.66 * 0.5 * speed * stepDt; while (tab.length < 6 && o > 0.5) { tab.push(o); o -= dL; } tab.push(0);
                const nL = tab.length; let bi = 1; for (let j = 1; j < nL - 1; j++) if (Math.abs(tab[j] - off) < Math.abs(tab[bi] - off)) bi = j;
                lc = off > (tab[0] + tab[1]) / 2 ? nL : nL - bi; ldir = tgt * 20 > px ? 1 : -1; }
            const canAct = frame - lastAct >= 3 && inOK && !obs;   // paused / input off: the game would drop the press; a plan that only looks presses nothing
            stF[0] = tgt + 1; stF[1] = lc; stF[2] = ldir; stF[3] = py; stF[4] = grounded ? 0 : vy; stF[5] = grounded ? 0 : 1; stF[6] = state === "Diving" ? 1 : 0;
            if (gfxH) { const left = rollEnd - frame;
                stF[7] = !rollFlag ? (state === "Rolling" ? 1 : 0) : state === "Rolling" ? Math.max(1, Math.floor(left / 3)) : state === "Diving" ? Math.max(1, Math.floor(left / 3)) : -Math.max(1, Math.ceil((left + 1) / 3)); }
            else { const rf = live.rollDur > 0 ? live.rollDur / dtf : 36;   // the roll's frames: RollDuration only where the config ends rolls by it, else the clip's 36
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
            let fjLeft = !grounded && state === "Falling" && frame - offEdgeAt < fjFr ? Math.ceil((fjFr - (frame - offEdgeAt)) / 3) : 0, jcNow = 0, disJ = false;
            try { const ut = mh.add(0xd4).readFloat(), jc = mh.add(0xec).readS32(); disJ = mh.add(0x100).readU8() !== 0; jcNow = jc;
                if (disJ !== live.noJump) { live.noJump = disJ; send({ kind: "nojump", f: frame, on: disJ, st: state }); }
                if (!grounded && state === "Falling" && ut >= 0 && ut < 50 && jc >= 0 && jc < 5) { const g = jc === 0 && !disJ && ut / dtf < fjFr ? Math.ceil((fjFr - ut / dtf) / 3) : 0; if (g !== fjLeft && fjDiffN++ < 80) send({ kind: "fjdiff", f: frame, ut: Math.round(ut * 1000) / 1000, jc, ours: fjLeft, game: g }); fjLeft = g; } } catch (e) { lerr("forgiving", e); }
            const fj = fjLeft > 0;
            // super sneakers: what is left of them in planner steps, with half a second kept back. From the power itself (GetRealTimeLeft); counted from
            // the pick-up (10 s, measured 584..601 frames) only when the power was not found
            if (sneakers && snkLeft < 0 && ciH) lerr("sneakersTime", "no active SuperSneaker power among the runner's powers");
            stF[18] = sneakers ? Math.max(1, snkLeft >= 0 ? Math.floor((snkLeft - 0.5) / stepDt) : Math.floor((570 * (1 / 60) / dtf - (frame - sneakOnAt)) / 3)) : 0;
            stF[19] = Math.sqrt(2 * grav * (live.jhN > 0 ? live.jhN : live.jhCfg > 0 ? live.jhCfg : 20));   // the plain jump: the height the game gave without sneakers, else the config's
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
            if (cjPend && frame >= cjPend.f) { cjChkN++; send({ kind: "cjchk", f: frame, pred: r1(cjPend.y), act: r1(py), err: r1(py - cjPend.y) }); cjPend = null; }
            cinF[0] = 0; stF[49] = 0;
            if (!grounded && state === "CustomJumping") {
                try {
                    const so = (motor.handle as NativePointer).add(0x1a8).readPointer();
                    // the jump's own settings (CustomJumpSettings at +0x20: +0x28 speed, +0x38 no double tap, +0x39 fast dive, +0x3a no jump, +0x3b started by the user)
                    { const b0 = so.add(0x38).readU8(), b1 = so.add(0x39).readU8(), b2 = so.add(0x3a).readU8(), b3 = so.add(0x3b).readU8(); stF[49] = 16 + (b0 ? 1 : 0) + (b1 ? 2 : 0) + (b2 ? 4 : 0) + (b3 ? 8 : 0);
                      if (frame - cjSeenF > 3) send({ kind: "cj", f: frame, speed: r1(so.add(0x28).readFloat()), H: r1(so.add(0x2c).readFloat()), T: f4(so.add(0x44).readFloat()), noDoubleTap: !!b0, fastDive: !!b1, noJump: !!b2, user: !!b3, falling: so.add(0x54).readU8() !== 0, sneak: sneakJump }); cjSeenF = frame; }
                    const cvP = so.add(0x20).readPointer(), H = so.add(0x2c).readFloat(), el = so.add(0x40).readFloat(), T = so.add(0x44).readFloat(), y0 = so.add(0x48).readFloat(), yMax = so.add(0x50).readFloat();
                    if (!cvP.isNull() && T > 0.05 && T < 10 && el >= 0 && Math.abs(H) < 1000) {
                        const key = cvP.toString(); let C = curveCache[key];
                        if (!C) { C = new Float32Array(65); const co = new Il2Cpp.Object(cvP); for (let k = 0; k <= 64; k++) C[k] = co.method("Evaluate").invoke(k / 64) as number; curveCache[key] = C; if (sneakJump && H > 3 && H < 200) { let m = 0; for (let k = 0; k <= 64; k++) m = Math.max(m, C[k]); live.jhS = Math.min(m * H, yMax > y0 + 1 ? yMax - y0 : 1e9); } send({ kind: "curve", f: frame, st: state, sneak: sneakJump, T: Math.round(T * 1000) / 1000, H: r1(H), y0: r1(y0), yMax: r1(yMax), el: Math.round(el * 1000) / 1000, py: r1(py), c: Array.from(C).filter((_, k) => k % 8 === 0).map(x => Math.round(x * 1000) / 1000) }); }
                        const ev = (p: number) => { if (p <= 0) return C[0]; if (p >= 1) return C[64]; const x = p * 64, k = Math.floor(x); return C[k] + (C[k + 1] - C[k]) * (x - k); };
                        const cap = yMax > y0 + 1 ? yMax : 1e9, yAt = (tt: number) => Math.min(y0 + ev(tt / T) * H, cap), dF = dtf;
                        if (Math.abs(yAt(el) - py) < 4) {
                            let K = 0; for (let i = 0; i < 60; i++) { const tt = Math.min(el + 3 * (i + 1) * dF, T); cinF[1 + i] = yAt(tt); cinF[65 + i] = (yAt(tt) - yAt(tt - dF)) / dF; K = i + 1; if (tt >= T) break; }
                            /* a ceiling over the jump (tunnel roof, bridge): the game stops the rise there and keeps maxY under it for the rest of the curve
                               (peaked at 60.8 under a roof at 70: the planner flew on to 69.4, hit the roof and called the board for nothing). Only when the
                               head comes up to it from below; a roof met at the front is a real crash and stays one */
                            let ceilHit = 0; const hd = live.hRun > 3 ? live.hRun : 9.2;   // the capsule's top standing (height + skin), 9.2 measured when not read
                            { let capR = 1e9, yP = py; for (let i = 0; i < K; i++) { const zi = speed * dF * 3 * (i + 1); let c = 1e9;
                                for (let k = 0; k < nb; k++) { const o = k * 8; if (bxF[o + 2] > py + 3 && bxF[o] < px + 2 && bxF[o + 1] > px - 2 && bxF[o + 4] <= zi && bxF[o + 5] >= zi && bxF[o + 2] < c) c = bxF[o + 2]; }
                                if (capR > 1e8 && c < 1e8 && yP + hd <= c + 0.5 && cinF[1 + i] + hd >= c - 0.5) {   /* >=: once the game has clamped, its maxY already holds the runner at the ceiling (60.8 + 9.2 = 70): that is still the ceiling case (missed it, board called for nothing) */ capR = c - hd; ceilHit = c; }
                                if (cinF[1 + i] > capR) { cinF[1 + i] = capR; cinF[65 + i] = 0; }
                                yP = cinF[1 + i]; } }
                            /* the planner keeps the body plus a 4.8 margin over the feet free (planner.c, hdRun); held at maxY the real body just fits: lift that ceiling by the margin (+0.1) */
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
            stF[23] = coinHalfW > 0 ? coinHalfW + (live.capR > 0 ? live.capR : 2.0) + 0.7 : 0;   // coin collider half-width + runner radius (the capsule's, 2.0 if not read) + margin
            stF[21] = minTravel; stF[22] = 0; if (changing) { try { const tv = motor.handle.add(0x118).readFloat(); if (tv >= 0 && tv < 5000) stF[22] = tv; } catch (e) { } }
            // read from the game, for the planner and for the offline replay (layout: tests/st_format.h; 0 = not read). [49] is set with the jump curve above
            stF[24] = dtMed; stF[25] = tScale; stF[26] = stF[27] = stF[28] = stF[29] = 0;
            if (changing) { try { const d = mh.add(0x110).readFloat(), tl = mh.add(0x11c).readS32(); if (d > 0 && d < 5 && tl >= -1 && tl <= 1) { stF[26] = mh.add(0x10c).readFloat(); stF[27] = d; stF[28] = mh.add(0x120).readFloat(); stF[29] = tl + 1; } } catch (e) { lerr("lane", e); } }   // LaneStateInfo (+0x108): elapsed, duration, source x, target lane
            stF[30] = live.fjW > 0 ? fjWin : 0; stF[31] = disJ ? 1 : 0; stF[32] = jcNow; stF[33] = live.jumpLimit || 0; stF[34] = live.airJumpH || 0; stF[35] = live.curve || 0; stF[36] = live.diveCfg || 0;
            stF[37] = stumSt >= 0 ? stumSt + 1 : 0; stF[38] = stumLeft;
            // the capsule's top over the feet, standing and rolling (height + skin width, report R8): read once the state has settled, again now and then
            if ((state === "Running" || state === "Rolling") && state === live.capSt && frame - (live.capAt[state] || -9999) > 300) { live.capAt[state] = frame;
                try { const p = mh.add(0xc0).readPointer(); if (p.isNull()) throw new Error("motor+0xc0 is null"); if (!mCH || !p.equals(mCHp)) { mCH = new Il2Cpp.Object(p).method("get_height"); mCHp = p; }
                    const hh = (mCH as any).invoke() as number, top = hh + (live.capSkin || 0); if (hh > 1 && hh < 40) { if (state === "Running") live.hRun = top; else live.hRoll = top; } else lerr("capsule.height", "read " + hh + " " + state); } catch (e) { mCH = null; lerr("capsule.height", e); } }
            live.capSt = state;
            stF[39] = live.hRun || 0; stF[40] = live.capR || 0; stF[41] = live.capSkin || 0; stF[42] = live.hRoll || 0;
            try { stF[43] = mh.add(0xe0).readFloat(); stF[44] = mh.add(0xf0).readFloat(); } catch (e) { stF[43] = stF[44] = 0; lerr("speed", e); }   // RunStateInfo.ForwardSpeedTarget, ElapsedRunTime
            stF[45] = live.spStart || 0; stF[46] = live.spEnd || 0; stF[47] = live.spTime || 0;
            stF[48] = sneakers && snkLeft > 0 ? snkLeft : 0; stF[50] = inRead ? 1 + (paused ? 2 : 0) + (allowIn ? 0 : 4) : 0;
            stF[51] = live.rollDur > 0 ? Math.floor((live.rollDur / dtf - 1) / 3 + 0.001) : 0;   // only when the config ends rolls by RollDuration: low for the frames press+1 .. press+RollDuration-1
            // a lane change begun now lasts LaneChangeDuration / max(1, speed / MinSpeed) (GetLaneChangeDuration 0x1f4922c: Velocity.z at motor+0x1dc, MinSpeed at abilities +0x70)
            stF[52] = 0; if (live.lcDur > 0 && !abilH.isNull()) { try { const ms = abilH.add(0x70).readFloat(), vz = mh.add(0x1dc).readFloat(); if (ms > 1 && ms < 2000) stF[52] = live.lcDur / Math.max(1, vz / ms); else lerr("MinSpeed", "read " + ms); } catch (e) { lerr("laneDuration", e); } }
            stF[53] = dt3;   // the last three frames, for the log: the plan assumes three of the median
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
            if (!pec && frame - pecTried > 600) { pecTried = frame; findPec(); }   /* looked up ahead of time: the heap scan is too slow for the moment it is needed */
            stage = "plan";
            { const sn: any = { f: frame, st: Array.from(stF), bx: Array.from(bxF.subarray(0, nb * 8)).map(r1), rp: Array.from(rpF.subarray(0, nr * 4)).map(r1), cn: Array.from(cnF.subarray(0, nc * 4)).map(r1) }; if (cinF[0] > 0) sn.cin = Array.from(cinF); snaps.push(sn); if (snaps.length > 14) snaps.shift(); }   /* cin: the jump curve the planner got (only while one is in use); without it an offline replay (replay.sh) of a curve jump plans a plain one */
            let a = planFn(bxMem, nb, rpMem, nr, cnMem, nc, stMem, work) as number;
            // no-pickups mode: a pickup counts as a crash only while a route without one exists. When every such route ends, plan again with pickups as a heavy cost instead: a real crash is worse than a coin, but the fewest pickups still win
            if (NOPICK && outMem.add(4).readS32() < 60) {   /* under 3 s: a pickup that only becomes unavoidable further out is left for later plans */ const a1 = outMem.add(4).readS32(); stF[20] = 2; stMem.writeByteArray(stF.buffer as ArrayBuffer); a = planFn(bxMem, nb, rpMem, nr, cnMem, nc, stMem, work) as number; noPickFall++; if (noPickFall % 20 === 1) { const cs: string[] = []; for (let k = 0; k < nc && cs.length < 12; k++) if (cnF[k * 4 + 2] < stepDt * speed * (a1 + 3)) cs.push(cnF[k * 4] + ":" + r1(cnF[k * 4 + 3]) + "/" + r1(cnF[k * 4 + 1]) + "/" + r1(cnF[k * 4 + 2])); send({ kind: "nopickfall", f: frame, n: noPickFall, strictAlive: a1, x: r1(px), y: r1(py), st: state, coins: cs }); } }
            // steps of the chosen plan that have no safety step before an obstacle (0 = the plan keeps its slack everywhere)
            const tight = outMem.add(268).readS32(); let mode = tight > 0 ? " T" + tight : "";
            const tC = Date.now(); msS += tSense; msC += tB - tA; msP += tC - tB;
            // the search's own report (planner.c, out[30..33]): boxes a full step list left out, the step the time budget stopped it at, the passes run
            const lcapD = outMem.add(120).readS32(), cut = outMem.add(124).readS32(), passes = outMem.add(128).readS32(), usP = outMem.add(132).readS32();
            // stopped by the budget, in any pass: "alive" is as far as it got (quick pass cut: the steps searched; full pass cut short of the quick one:
            // the narrow quick beam's dead end, never confirmed by the full one). Not a dead end: no board, no surprise / doom, prevAlive kept
            const lowerBound = cut > 0;
            if (lcapD > 0) ovf("LCAP", { drop: lcapD, nb });
            planF = frame; if (passes >= 2 || tC - tB >= 12) slowPend = { kind: "slowplan", f: frame, ms: tC - tB, us: usP, passes, cut, alive: outMem.add(4).readS32(), budget: r1(stF[54]), nb };   // logged next frame with that frame's time
            mode += (cut ? " CUT@" + cut + (passes === 3 ? "q" : "") : passes >= 2 ? " FULL" : "") + (obs ? " OBS:" + obs : "") + (forced ? " F:" + forced : "") + driftS;
            stage = "after";
            alive = outMem.add(4).readS32();
            const np = outMem.add(12).readS32();
            planStr = "";
            for (let i = 0; i < np; i++) planStr += " " + AN[outMem.add(24 + i * 8).readS32()] + "@" + (outMem.add(20 + i * 8).readS32() * stepDt).toFixed(2);
            line = "lane" + cur + (lc ? ">" + tgt : "") + " y" + r1(py) + " " + state + " g" + (grounded ? 1 : 0) + (jumpH !== 20 ? " J" + r1(jumpH) : "") + (fj ? " fj" : "") + (grounded ? "" : " vy" + Math.round(vy) + "/" + Math.round(vyM)) + mode + " h" + (outMem.add(264).readS32() * stepDt).toFixed(1) + " | " + (alive >= 200 ? "ok" : "DIES " + (alive * stepDt).toFixed(2) + "s") + " sc" + (outMem.add(16).readS32() / 10) + " st" + outMem.add(8).readS32() + " b" + nb + "/r" + nr + "/c" + nc + " far" + Math.round(maxAhead) + " |" + planStr;
            hist.push("f" + frame + " z" + r1(pz) + " x" + r1(px) + " " + line); if (hist.length > 60) hist.shift();
            // the plan was fine a moment ago and now there is no way out: the world or the physics differ from the model
            if (prevAlive >= 200 && alive < 60 && !lowerBound) { const rs: string[] = []; for (let k = 0; k < nr; k++) rs.push("ramp lane" + (rpF[k * 4] - 1) + " z" + r1(rpF[k * 4 + 1]) + ".." + r1(rpF[k * 4 + 2])); send({ kind: "surprise", f: frame, z: r1(pz), dz: 0, was: prevLine, now: line, before: fmtBoxes(prevBx, prevNb), after: fmtBoxes(bxF, nb), ramps: rs, st: Array.from(stF), stPrev: prevSt.slice(), bx: Array.from(bxF.subarray(0, nb * 8)).map(r1), bxPrev: Array.from(prevBx.subarray(0, prevNb * 8)).map(r1), rp: Array.from(rpF.subarray(0, nr * 4)).map(r1) }); }
            if (prevAlive >= 200 && alive >= 60 && alive < 200 && !lowerBound) { const dzD = alive * stepDt * speed, tmp = new Float32Array(40 * 8); let nt = 0; for (let k = 0; k < nb && nt < 40; k++) { const z0 = bxF[k * 8 + 4] - bxF[k * 8 + 6] * alive * stepDt, z1 = bxF[k * 8 + 5] - bxF[k * 8 + 6] * alive * stepDt; if (z1 > dzD - 250 && z0 < dzD + 150) { tmp.set(bxF.subarray(k * 8, k * 8 + 8), nt * 8); nt++; } } send({ kind: "doom", f: frame, z: r1(pz), dz: r1(dzD), was: prevLine, now: line, boxes: fmtBoxes(tmp, nt) }); }
            /* no way out within 0.5 s: call the hoverboard (as a double tap would). The board takes the crash and the run goes on; the crash is logged as a death (boarddeath) */
            // What the game does with the double tap is kept: it never reaches the handler in Flying, in a CustomJumping jump whose settings
            // disable it (state +0x38, stF[49] bit 1) or in a paused run (ProcessQueueInput 0x1f44134, report D8). The handler is still called
            // directly and not through the input queue: the queue has one slot (it would cost a move) and runs a frame later, while the direct
            // call shows in the same frame whether the board came on (OnActivated runs inside it).
            const dCause = outMem.add(176).readS32(), dBest = outMem.add(184).readS32();   // planner.c out[44], out[46]: what killed the last states alive (DK_*)
            if (boardFails && frame - boardTry > 300) boardFails = 0;
            if (alive < 10 && prevAlive < 60 && !paused && !obs && !lowerBound && !(state === "CustomJumping" && !sneakJump && !(cinF[0] > 0)) && state !== "Flying" && (grounded || Math.abs(vy - vyM) < 30)) {   /* vy: what the model assumes, vyM: what the game shows. Far apart, the model is lost and its "dies" means nothing (a jump on a roof turned into a super-sneakers jump on the frame the sneakers were picked up, 101 against 325: board called for nothing) */   /* two plans in a row see no way out, and the state is one the model knows: on a pogo-stick launch it reads "dies" for flight it cannot model (board called for nothing) */
                let skip = bAvail, pre = { canDT: -1, boards: walletN };
                // nothing but a ceiling over the head (DK_HEAD = 8: the body itself stays under it, only the planner's head margin reaches it): the game holds the runner under a roof, it does not kill (f57522: falling under a tunnel roof, board called for nothing)
                if (!skip && dCause === 8) skip = "ceiling";
                if (!skip && (stF[49] & 17) === 17) skip = "cjNoDoubleTap";
                // a refused call is tried again with the next plan, up to 3 times, when the wallet is known to hold boards (so the refusal cannot have opened
                // the shop screen) and the refused call took none (HandleDoubleTap pays, RemoveCurrency 0x1f540dc, before TriggerDoubleTap); otherwise after 90 frames as before
                if (!skip && frame - boardTry <= (boardFails > 0 && boardFails < 3 && walletN > 0 && boardRetryOk ? 2 : 90)) skip = "wait";
                if (!skip) { if (!pec) findPec(); pre = boardPre(); if (pre.boards >= 0) walletN = pre.boards; if (pre.canDT === 0) skip = "canDoubleTap0"; else if (pre.boards === 0) skip = "noBoards"; }
                if (skip) { if (skip !== "wait" && skip !== "on" && (skip !== boardSkipWhy || frame - boardSkipF > 90)) { boardSkipWhy = skip; boardSkipF = frame; send({ kind: "boardskip", f: frame, z: r1(pz), alive, why: skip, cause: dCause, causeBest: dBest, bp: [boardSt, r1(boardCd), live.boardCd, rbSt], src: bSrc, boards: walletN, s: line, snap: skip === "ceiling" ? snaps[snaps.length - 1] : undefined }); } }
                else {
                    boardTry = frame; let ok = "no instance", post = pre;
                    try { if (pec) { pec.method("HandleDoubleTap").invoke(); ok = boardOn ? "on" : "refused"; post = boardPre(); if (post.boards >= 0) walletN = post.boards; } } catch (e) { ok = "err " + ("" + e).slice(0, 150); pec = null; }
                    // charged and no board: a retry would pay again
                    const charged = !boardOn && pre.boards >= 0 && post.boards >= 0 && post.boards < pre.boards; boardRetryOk = !boardOn && pre.boards > 0 && post.boards === pre.boards;
                    if (boardOn) { boardFails = 0; boardsUsed++; } else boardFails++;
                    /* bp: the board power (PowerConfigDefaultBoard) as the game had it before the call: status (-1 none), cooldown timer, the config's cooldown, the random board's status. boards: the wallet before and after (a board given costs one) */
                    send({ kind: "boardcall", f: frame, z: r1(pz), alive, ok, s: line, cause: dCause, causeBest: dBest, bp: [boardSt, r1(boardCd), live.boardCd, rbSt], src: bSrc, canDT: pre.canDT, boards: [pre.boards, post.boards], used: boardsUsed, fails: boardFails, snap: snaps[snaps.length - 1] });
                    // the handler returns silently when it gives no board (f48114: "called" during the cooldown, no board): said out loud, and tried again (above)
                    if (!boardOn) { send({ kind: "boardfail", f: frame, z: r1(pz), ok, n: boardFails, charged, retry: boardRetryOk && boardFails < 3, bp: [boardSt, r1(boardCd), live.boardCd, rbSt], src: bSrc, canDT: pre.canDT, boards: [pre.boards, post.boards], st: state }); }
                }
            }
            prevSt = Array.from(stF); if (!lowerBound) prevAlive = alive; prevNb = nb; prevLine = line; prevBx.set(bxF.subarray(0, nb * 8));
            // jetpack / pogo flight: the game steers height itself, nothing to plan
            // a launch that is not the sneaker jump (pogo stick: up to y 130+) follows physics the model does not know:
            // only sideways moves there, no roll-dive into whatever is below
            const launch = state === "CustomJumping" && !sneakJump; let sentA = false;
            if (a > 0 && canAct && state !== "Flying" && !(launch && a >= 3)) {
                const pq = mkPend(a, "plan", state);
                if (a === 3) { try { pq.jc0 = mh.add(0xec).readS32(); pq.dd0 = mh.add(0xdd).readU8(); if (!mCJ || !mh.equals(mCJp)) { mCJ = motor.method("get_CanJump"); mCJp = mh; } pq.canJ = (mCJ.invoke() as boolean) ? 1 : 0; } catch (e) { mCJ = null; lerr("preJump", e); } }   // before the press (report 4.2): a jump the game is going to eat shows here
                // Held back (report 4.2): a U while get_CanJump is off can only be refused, and a refused press stays armed for 0.5 s and fires when it becomes
                // legal, a jump no plan holds; the same press within one planner step (3 frames) of its reject (not after an eaten U: that one is final and
                // the second press is the real jump). Nothing is sent, so nothing of the plan's state moves and no prediction is kept
                const hold = a === 3 && pq.canJ === 0 ? "canJump0" : a === rejA && frame - rejF < 3 && rejWhy !== "eaten" ? "reject " + rejWhy : "";
                if (hold) { holdN++; if (frame - holdLogF >= 30) { holdLogF = frame; send({ kind: "hold", f: frame, a: AN[a], why: hold, n: holdN, st: state, pre: a === 3 ? [pq.jc0, pq.dd0, pq.canJ] : undefined }); } }
                else {
                if (a === 3 && pq.dd0 === 0 && pq.canJ === 1) pq.why = "plan eat";   // +0xdd off: this press only sets it, the reject at age 1 sends the real one
                this.method("OnInputAction").invoke(ACT[AN[a]]); lastAct = frame; if (a <= 2) { lastLane = frame; lastDirA = a; }
                if (rollFlag) { if (AN[a] === "U") { const e = frame + (sneakers ? 16 : 13); rollEnd = frame - flagRise < 9 ? Math.max(rollEnd, e) : e; } else if (a <= 2 && grounded && state === "Rolling" && !changing) rollEnd = frame + 6; }
                if (a === 1) tgt = Math.max(-1, tgt - 1); else if (a === 2) tgt = Math.min(1, tgt + 1);
                pq.tl = tgt; try { pq.q = (this.handle as NativePointer).add(0x30).readS32(); } catch (e) { } pend = pq; sentA = true;
                send({ kind: "act", f: frame, a: AN[a], why: "plan" + planStr, z: r1(pz), s: line, pre: a === 3 ? [pq.jc0, pq.dd0, pq.canJ] : undefined });
                }
            }
            // what this plan expects one step on, for the drift check of the next tick: only when the game got what the plan's first step holds
            pred = outMem.add(136).readS32() === 1 && (a === 0 || sentA) ? { f: frame, a: AN[a], y: outMem.add(144).readFloat(), vy: outMem.add(148).readFloat(), x: outMem.add(152).readFloat(), air: outMem.add(156).readFloat(), dive: outMem.add(160).readFloat(),
                roll: outMem.add(164).readFloat(), lane: outMem.add(168).readFloat(), lc: outMem.add(172).readFloat(), z: pz, dz: speed * stepDt, cls1: "",
                x0: px, y0: py, vy0: grounded ? 0 : stF[4], g: grav, v: speed, done: false } : null;   // x0..vy0: where the plan started, for the per-frame check
            if (pred) pred.cls1 = (pred.air ? "a" : "g") + (pred.dive ? "d" : "");
            const ms = Date.now() - t0; msAcc += ms; plans++; if (ms > msMax) msMax = ms; ownF = frame; ownMs = Date.now() - hT0;
            if (frame % 30 === 0) { send({ kind: "tick", f: frame, z: r1(pz), y: r1(py), v: r1(speed), ms: r1(msAcc / Math.max(1, plans)), msMax, part: r1(msS / Math.max(1, plans)) + "/" + r1(msC / Math.max(1, plans)) + "/" + r1(msP / Math.max(1, plans)), s: line, guard: { conf: confN, rej: rejN, drift: driftN, zdrift: zDriftN, forced: forcedN, dtAfter: f4(dtAfterMax), ownLong: ownLongN, hold: holdN, slack: stF[55], board: bAvail || "ready", boards: walletN } }); msAcc = 0; plans = 0; msMax = 0; msS = 0; msC = 0; msP = 0; confN = rejN = driftN = zDriftN = forcedN = ownLongN = holdN = 0; dtAfterMax = 0; }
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
        hook(mOff, function (this: any, ...a: any[]) { if (!stopping) { const dur = frame - boardAt; boardOn = false; boardOffF = frame;
            /* off long before its time: a crash broke it. That is the death the board saved us from */
            if (dur < 1700 && frame - lastKill < 15) { boardDeaths++; send({ kind: "boarddeath", f: frame, z: r1(lastPz), dur, n: boardDeaths, hist: hist.slice(-26), near: nearDump(lastPz) }); } else send({ kind: "board", on: false, f: frame, dur, crash: frame - lastKill < 15 }); }
            return (mOff as any).bind(this).invoke(...a); });
    } catch (e) { send({ kind: "err", e: "board hook " + ("" + e).slice(0, 200) }); }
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
                    near = nearDump(lastPz);
                    if (m.name === "Kill") lastKill = frame;
                    send({ kind: m.name === "Kill" ? "kill" : "stumble", f: frame, z: r1(lastPz), pos: "x" + r1(lastPx) + " y" + r1(lastPy), args: args.map(a => describe(a).slice(0, 400)), imp: impactOf(curMotor), s: line, near });
                } catch (e) { }
                return (m as any).bind(this).invoke(...args);
            });
        }
    } catch (e) { send({ kind: "err", e: "stumble hook " + ("" + e).slice(0, 200) }); }
    // Clean shutdown: restore the original methods before the script is unloaded, otherwise the game can crash.
    recv("stop", () => { stopping = true; try { for (const m of hookedAll) Interceptor.revert(m.virtualAddress); Interceptor.flush(); } catch (e) { send({ kind: "err", e: "revert " + ("" + e).slice(0, 200) }); } send({ kind: "stopped" }); });   // the array pin is left in place: a hook call still in progress may use the array
    send({ kind: "ready" });
}, "free");   // "main" made the bridge keep a managed delegate that it patches at unload, long after the game has freed it
