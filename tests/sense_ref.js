'use strict';
/* tests/sense_ref.js: the reference for tests/sense_test.c. The world-reading code of bot.ts (HEAD 3f5f775: ovf 103, readBounds 108,
   entOf 115, overlapEach/overlap 145, take/sense 161-232, mtDist/mtOn/zNow/mtFor 236-248, senseCoins 258-299, cn 885, death 491-494,
   origin shift 558-559), carried over almost word for word, runs on the world sense_test.c wrote (the same fake game: queries,
   bounds, names, trains), and its output is compared frame by frame with the C output: boxes, ramps, box of each GameObject, coin
   list, cn, cext, and the events as bot.ts would send them (C events converted as bot.ts does in C mode).
   Usage: node tests/sense_ref.js world.json c_out.jsonl. Exit 1 on any difference or a scenario case not met. */
const fs = require('fs');
const fr = Math.fround;
const [worldPath, cPath] = process.argv.slice(2);
const W = JSON.parse(fs.readFileSync(worldPath, 'utf8'));
for (const n of W.incs) { n.c = n.c.map(fr); n.h = n.h.map(fr); }   // floats printed with 9 digits
for (const t of W.trains) { t.s = fr(t.s); t.wagons = fr(t.wagons); t.dist = t.dist.map(fr); }
const C = fs.readFileSync(cPath, 'utf8').trim().split('\n').map(l => JSON.parse(l));
const CEND = C.pop();
for (const r of C) {   // C floats are printed with 9 digits: back to the float
    if (r.s) { r.s.bx = r.s.bx.map(fr); r.s.rp = r.s.rp.map(fr); r.s.maxA = fr(r.s.maxA); }
    if (r.c) { r.c.chw = fr(r.c.chw); for (const x of r.c.cl) { x[8] = fr(x[8]); x[9] = fr(x[9]); } }
    if (r.cn) r.cn = r.cn.map(fr);
}

/* Expected differences from bot.ts (spec sections 2-4, a1.txt). The reference applies them, so that C and JS stay comparable:
   seen     sn_reset sets seen = -1 (JS: the old seen may equal a frame number of the next run and drop the object for a frame)
   alias    a cached address whose m_CachedPtr changed is a new object (JS keeps the old record and its name); event alias
   dead     a destroyed collider from the query, or a new object whose GameObject / parent is destroyed, is skipped (JS would throw)
   Not differences: ovf repeats of one call are one C record with k (JS: ovf() once, then n += k - 1); rampb/nm dedup by name in JS;
   lerr once per key per call in C, once per run in JS. */
const DEVIATIONS = ['seen', 'alias', 'dead'];

/* ---------------- the fake game (as in sense_test.c) */
const nSlot = 1 + Math.max(...W.incs.map(n => n.slot));
const GARB = [null, [-1001233, 0, 0, 0.5, 0.5, 0.5], [fr(7e28), fr(7e28), fr(7e28), 0, 0, 0], [0, 0, 0, 0, 0, 0]];   // 4: true x, z; y1 -12.5
let T = 0, Wt = 0;
const cur = new Int32Array(nSlot), rcT = new Int32Array(nSlot), rc = new Int32Array(nSlot);
const inw = (t, w) => t >= w[0] && t < w[1];
function worldAt(t) {
    T = t; Wt = 0; for (const [st, sh] of W.shifts) if (st <= t) Wt += sh;
    cur.fill(-1); W.incs.forEach((n, i) => { if (n.from <= t) cur[n.slot] = i; });
}
function trueCenter(n) {
    let x = n.c[0], y = n.c[1], z = n.c[2];
    for (const m of n.mv) if (m[0] <= T) { x += m[1]; y += m[2]; z += m[3]; }
    z += Wt; if (n.train >= 0) z += W.trains[n.train].dist[T];
    return [fr(x), fr(y), fr(z)];
}
function boundsRead(slot) {
    const n = W.incs[cur[slot]];
    if (!(T < n.to)) throw new Error('get_bounds on a destroyed collider');
    if (rcT[slot] !== T) { rcT[slot] = T; rc[slot] = 0; }
    const k = rc[slot]++;
    for (const g of n.gb) if (T >= g[0] && T < g[1] && k < g[2]) {
        if (g[3] === 4) { const c = trueCenter(n); return [c[0], fr(-12.5 - n.h[1]), c[2], n.h[0], n.h[1], n.h[2]]; }
        return GARB[g[3]]; }
    const c = trueCenter(n); return [c[0], c[1], c[2], n.h[0], n.h[1], n.h[2]];
}
const qkey = s => Math.imul((s ^ Math.imul(T, 7919)) >>> 0, 0x9E3779B1) >>> 0;
let arrItems = [];
function query(cz, hz, mask) {   // the box center (0, 95, cz), half (32, 105, hz): floats, as written to cMem / eMem
    const lo = [-32, -10, cz - hz], hi = [32, 200, cz + hz], hits = [];
    for (let s = 0; s < nSlot; s++) {
        const i = cur[s]; if (i < 0) continue;
        const n = W.incs[i]; if (!(T < n.to) && !(T < n.ghost1)) continue;
        if (inw(T, n.hide)) continue;
        if (!((mask >> n.L) & 1)) continue;
        const c = trueCenter(n); let ok = true;
        for (let j = 0; j < 3; j++) if (!(c[j] + n.h[j] >= lo[j] && c[j] - n.h[j] <= hi[j])) ok = false;
        if (ok) hits.push(s);
    }
    hits.sort((a, b) => qkey(a) - qkey(b));
    arrItems = hits.slice(0, W.arrN);
    return arrItems.length;
}
const NULLOBJ = { isNull: () => true, alive: () => false, handle: { toString: () => '0x0' } };
const sv = o => ({ field: k => ({ value: o[k] }) });   // a struct value of the bridge
const v3 = (x, y, z) => sv({ x, y, z });
function trainObj(k) {
    const tr = W.trains[k];
    const rd = off => off === 0xa8 ? tr.s : off === 0xac ? tr.wagons : off === 0xcc ? tr.dist[T] : NaN;
    return { isNull: () => false, handle: { toString: () => 'T' + k, add: off => ({ readFloat: () => rd(off), readU8: () => off === 0xd0 ? tr.show[T] : NaN }) } };
}
const gcip = (go, type) => { const n = W.incs[go.inc]; if (type !== MTTYPE) throw new Error('type'); return n.train >= 0 ? trainObj(n.train) : NULLOBJ; };
const MTTYPE = { name: 'SYBO.Subway.MovingTrain' };
const findClass = () => ({ type: { object: MTTYPE } });
const goObj = W.incs.map((n, i) => ({
    inc: i, isNull: () => false, handle: { toString: () => 'g' + i },
    alive: () => T < n.to && !inw(T, n.goDead),
    class: { method: () => ({ overload: () => ({ bind: go => ({ invoke: type => gcip(go, type) }) }) }) },
    method(m) { const go = this; return { invoke: () => {
        if (!go.alive()) throw new Error('destroyed GameObject');
        if (m === 'get_name') return { content: n.name };
        if (m === 'get_transform') return trObj[i];
        if (m === 'get_layer') return n.L;
        throw new Error(m); } }; } }));
const parObj = W.incs.map((n, i) => ({ isNull: () => false, alive: () => !inw(T, n.parDead), method: m => ({ invoke: () => {
    if (inw(T, n.parDead)) throw new Error('destroyed parent'); if (m === 'get_name') return { content: n.par }; throw new Error(m); } }) }));
const trObj = W.incs.map((n, i) => ({ isNull: () => false, method: m => ({ invoke: () => {
    if (m === 'get_parent') return n.hasPar ? parObj[i] : NULLOBJ;
    if (m === 'get_position') { if (inw(T, n.tbad)) return v3(0, 0, 0); const c = trueCenter(n); return v3(c[0], c[1], c[2]); }
    throw new Error(m); } }) }));
const coll = [];
for (let s = 0; s < nSlot; s++) coll.push({ slot: s, isNull: () => false, handle: { toString: () => 'c' + s },
    alive: () => cur[s] >= 0 && T < W.incs[cur[s]].to, native: () => W.incs[cur[s]].native,
    method: m => ({ invoke: () => {
        if (!(T < W.incs[cur[s]].to)) throw new Error('destroyed collider');
        if (m === 'get_bounds') { const b = boundsRead(s); return sv({ m_Center: v3(b[0], b[1], b[2]), m_Extents: v3(b[3], b[4], b[5]) }); }
        if (m === 'get_gameObject') return goObj[cur[s]];
        if (m === 'get_transform') return trObj[cur[s]];
        throw new Error(m); } }) });
const arr = { get: i => coll[arrItems[i]] };

/* ---------------- bot.ts, the world-reading code */
function runRef(dev, onFrame) {
    const cov = {};
    const cv = k => { cov[k] = (cov[k] || 0) + 1; };
    let out = [];
    const send = o => out.push(o);
    const r1 = n => Math.round(n * 10) / 10;
    const f4 = n => Math.round(n * 10000) / 10000;
    const live = { errs: {}, dirty: false };
    const lerr = (k, e) => { if (!live.errs[k]) { live.errs[k] = ("" + e).slice(0, 140); live.dirty = true; send({ kind: "lerr", k, e: live.errs[k] }); } };   // TEST: logged when first set
    const OBST_MASK = (1 << 10) | (1 << 13) | (1 << 21);
    const MAXB = W.maxB, MAXC = W.maxC, MAXR = W.maxR, CNS = 7, ARRN = W.arrN;
    const bxF = new Float32Array(MAXB * 8), rpF = new Float32Array(MAXR * 4), cnF = new Float32Array(MAXC * CNS);
    let cextN = 0, coinHalfW = 0, ftN = 0, mtN = 0, aliasN = 0, deaths = 0, lastDropB = 0;
    const cache = {}, seen13 = {}, coinNat = {};
    let frame = 0, nb = 0, nr = 0, nc = 0, maxAhead = 0;
    const bxGo = [];
    const ovfS = {};
    const ovf = (what, info) => { const s = ovfS[what] || (ovfS[what] = { n: 0, at: -9999 }); s.n++; if (frame - s.at >= 300 || frame < s.at) { s.at = frame; info.kind = "ovf"; info.what = what; info.f = frame; info.n = s.n; send(info); } };
    function readBounds(c, e) {
        const bd = c.method("get_bounds").invoke();
        const ce = bd.field("m_Center").value, ex = bd.field("m_Extents").value;
        const x = ce.field("x").value, y = ce.field("y").value, z = ce.field("z").value;
        const hx = ex.field("x").value, hy = ex.field("y").value, hz = ex.field("z").value;
        e.x0 = x - hx; e.x1 = x + hx; e.y0 = y - hy; e.y1 = y + hy; e.z0 = z - hz; e.z1 = z + hz; e.zero = hx === 0 && hz === 0; e.f = frame;
    }
    function entOf(c, obst) {
        const key = c.handle.toString();
        let e = cache[key], old = null;
        if (dev.alias && e && obst && e.nat !== c.native()) { old = e; e = undefined; }   // DEVIATION alias
        if (!e) {
            const go = c.method("get_gameObject").invoke();
            if (dev.dead && !go.alive()) { cv("deadGo"); return null; }   // DEVIATION dead
            const name = go.method("get_name").invoke().content || "";
            const par = go.method("get_transform").invoke().method("get_parent").invoke();
            if (dev.dead && !par.isNull() && !par.alive()) { cv("deadParent"); return null; }   // DEVIATION dead
            const pn = par.isNull() ? "" : (par.method("get_name").invoke().content || "");
            const L = go.method("get_layer").invoke();
            e = cache[key] = { n: pn + "/" + name, L, ramp: pn === "Rigidbody" || /Ramp/i.test(name), skip: L === 13 && !/bush|powerbox/i.test(pn + "/" + name), f: -1, x0: 0, x1: 0, y0: 0, y1: 0, z0: 0, z1: 0, zero: false, go, nat: c.native() };
            if (e.n.split("/").length > 2) cv("slashName");
            if (L === 13 && !seen13[e.n]) { seen13[e.n] = 1; send({ kind: "l13", n: e.n, skip: e.skip }); cv(e.skip ? "l13skip" : "l13keep"); }   // TEST: trig/differs need the game
            // tag (bot.ts:133) needs get_tag: sent by the JS name callback in C mode, not by sense.c
            if (old) { cv("aliasObj"); if (aliasN < 20) { aliasN++; send({ kind: "alias", f: frame, coin: 0, n: old.n }); } }   // DEVIATION alias
            if (ftN < 6 && /Falling/i.test(e.n)) { ftN++; send({ kind: "ftrain", n: e.n }); }   // TEST: the game's numbers are read by the JS callback
            if (mtN < 6 && /Train_Moving/i.test(e.n)) { mtN++; send({ kind: "mtrain6", n: e.n }); if (deaths >= 2) cv("mtrain6AfterDeath"); }
        }
        return e;
    }
    function overlapEach(pz, zA, zB, mask, what, fn, depth = 0) {
        const n = overlap(pz, zA, zB, mask);
        if (n >= ARRN) { ovf("query", { q: what, z: [r1(zA), r1(zB)], depth, lost: depth >= 3 }); cv(depth >= 3 ? "queryLost" : "querySplit");
            if (depth < 3) { const zm = (zA + zB) / 2; overlapEach(pz, zA, zm, mask, what, fn, depth + 1); overlapEach(pz, zm, zB, mask, what, fn, depth + 1); return; } }
        for (let i = 0; i < n; i++) { const c = arr.get(i); if (dev.dead && !c.alive()) { cv("deadCollider"); continue; } fn(c); }   // DEVIATION dead
    }
    function overlap(pz, zA, zB, mask) { return query(fr(pz + (zA + zB) / 2), fr((zB - zA) / 2), mask); }
    let farList = [], farAt = -999;
    let bbadN = 0, bmoveN = 0; const rampSeen = {};
    function take(c, pz) {
        const e = entOf(c, true);
        if (!e) return null;   // DEVIATION dead
        if (e.skip) return null;
        if (e.f < 0 || e.z1 < pz - 45 || frame - e.f > (e.z0 - pz < 400 ? 45 : 150)) {
            if (e.f >= 0 && e.z1 < pz - 45) cv("behindReread");
            const zc = (e.z0 + e.z1) / 2, yt = e.y1, had = e.f > 0;
            readBounds(c, e);
            let tries = 0;
            const inQ = () => e.x1 >= -34 && e.x0 <= 34 && e.y1 >= -12 && e.y0 <= 202 && e.z1 >= pz - 60 && e.z0 <= pz + 2700;
            while (!inQ() && tries < 2) { tries++; readBounds(c, e); }
            if (tries) {
                cv(inQ() ? "bbadOk" : "bbadFail");
                if (bbadN++ < 60) send({ kind: "bbad", f: frame, n: e.n, tries, ok: inQ(), x: [r1(e.x0), r1(e.x1)], y: [r1(e.y0), r1(e.y1)], dz: [r1(e.z0 - pz), r1(e.z1 - pz)] });
                if (!inQ()) { e.f = -1; return null; }
            }
            if (had && (Math.abs((e.z0 + e.z1) / 2 - zc) > 1 || Math.abs(e.y1 - yt) > 1)) cv("bmove");
            if (had && (Math.abs((e.z0 + e.z1) / 2 - zc) > 1 || Math.abs(e.y1 - yt) > 1) && bmoveN++ < 80) send({ kind: "bmove", f: frame, n: e.n, L: e.L, dzc: r1((e.z0 + e.z1) / 2 - zc), dy: r1(e.y1 - yt), y: [r1(e.y0), r1(e.y1)], dz: [r1(e.z0 - pz), r1(e.z1 - pz)] });
            if (e.ramp && !rampSeen[e.n]) { rampSeen[e.n] = 1; send({ kind: "rampb", n: e.n, x: [r1(e.x0), r1(e.x1)], y: [r1(e.y0), r1(e.y1)], len: r1(e.z1 - e.z0) }); }
        }
        if (e.zero) cv("zero");
        return e.zero ? null : e;
    }
    function sense(pz, range) {
        const list = [];
        overlapEach(pz, -40, 360, OBST_MASK, "near", (c) => { const e = take(c, pz); if (e && e.seenOld !== undefined) { if (e.seenOld === frame) cv("seenAfterDeath"); e.seenOld = undefined; }   // TEST
            if (e && e.seen !== frame) { e.seen = frame; list.push(e); } });
        if (frame - farAt >= 24) {
            farAt = frame; farList = [];
            const inFar = {};
            overlapEach(pz, 340, range, OBST_MASK, "far", (c) => { const e = take(c, pz), k = c.handle.toString(); if (e && !inFar[k]) { inFar[k] = 1; farList.push(e); } });
        }
        for (const e of farList) if (e.seen !== frame) list.push(e);
        nb = 0; nr = 0; maxAhead = 0; let dropB = 0;
        const rampParts = [];
        const plats = [];
        for (const e of list) {
            const z0 = e.z0 - pz, z1 = e.z1 - pz;
            if (z1 < -8 || e.x1 < -32 || e.x0 > 32) continue;
            if (e.ramp) { rampParts.push({ l: Math.max(-1, Math.min(1, Math.round((e.x0 + e.x1) / 40))), z0, z1 }); continue; }
            if (nb >= MAXB) { dropB++; continue; }
            if (e.y1 > 5 && e.y1 < 20 && e.y0 < 5 && z1 - z0 > 60) { plats.push({ x0: e.x0, x1: e.x1, y0: e.y0, y1: e.y1, z0, z1, go: [e.go.handle.toString()] }); continue; }
            const o = nb * 8;
            bxF[o] = e.x0; bxF[o + 1] = e.x1; bxF[o + 2] = e.y0; bxF[o + 3] = e.y1; bxF[o + 4] = z0; bxF[o + 5] = z1; bxF[o + 6] = 0; bxF[o + 7] = 0; bxGo[nb] = [e.go.handle.toString()];
            nb++; if (z0 > maxAhead) maxAhead = z0;
        }
        plats.sort((a, b) => a.x0 - b.x0 || a.z0 - b.z0);
        for (let k = 0; k < plats.length; k++) {
            const p = plats[k];
            if (k + 1 < plats.length && Math.abs(plats[k + 1].x0 - p.x0) < 1 && Math.abs(plats[k + 1].y1 - p.y1) >= 0.5 && plats[k + 1].z0 <= p.z1 + 2) cv("platNoMergeY");
            while (k + 1 < plats.length && Math.abs(plats[k + 1].x0 - p.x0) < 1 && Math.abs(plats[k + 1].y1 - p.y1) < 0.5 && plats[k + 1].z0 <= p.z1 + 2) { cv("platMerge"); if (plats[k + 1].z1 > p.z1) p.z1 = plats[k + 1].z1; p.go.push(...plats[k + 1].go); k++; }
            if (nb >= MAXB) { dropB += plats.length - k; break; }
            const o = nb * 8;
            bxF[o] = p.x0; bxF[o + 1] = p.x1; bxF[o + 2] = p.y0; bxF[o + 3] = p.y1; bxF[o + 4] = p.z0; bxF[o + 5] = p.z1; bxF[o + 6] = 0; bxF[o + 7] = 0; bxGo[nb] = p.go;
            nb++; if (p.z0 > maxAhead) maxAhead = p.z0;
        }
        rampParts.sort((a, b) => a.z0 - b.z0);
        const open = {}, spans = [];
        for (const e of rampParts) {
            const cur = open[e.l];
            if (cur && e.z0 <= cur.z1 + 5) { cv("rampMerge"); if (e.z1 > cur.z1) cur.z1 = e.z1; }
            else if (spans.length < MAXR) { if (cur) cv("twoRampsLane"); open[e.l] = { l: e.l, z0: e.z0, z1: e.z1 }; spans.push(open[e.l]); }
            else cv("maxR");
        }
        nr = spans.length;
        for (let k = 0; k < nr; k++) { rpF[k * 4] = spans[k].l + 1; rpF[k * 4 + 1] = spans[k].z0; rpF[k * 4 + 2] = spans[k].z1; rpF[k * 4 + 3] = 0; }
        if (dropB) { cv("maxB"); ovf("MAXB", { drop: dropB, kept: nb, far: r1(maxAhead) }); }
        lastDropB = dropB;
    }
    const mtOf = {}; let mtType = null, mtChkN = 0;
    const mtDist = (m) => { if (m.f !== frame) { m.f = frame; try { m.sh = m.p.add(0xd0).readU8(); if (m.sh) m.d = m.p.add(0xcc).readFloat(); } catch (e) { lerr("movingTrain", e); } } return m.d; };
    const mtOn = (m) => { mtDist(m); return m.sh !== 0; };
    const zNow = (c) => c.m && c.ds !== false ? c.z + mtDist(c.m) - c.dr : c.z;
    let gcipM = null;
    const mtFor = (ent) => { try { if (!mtType) mtType = findClass("SYBO.Subway.MovingTrain").type.object;
            if (!gcipM) gcipM = ent.go.class.method("GetComponentInParent").overload("System.Type"); const mo = gcipM.bind(ent.go).invoke(mtType); if (!mo || mo.isNull()) return null;
            const k = mo.handle.toString(); let m = mtOf[k]; if (m && m.deaths < deaths) cv("trainKeptAfterDeath");
            if (!m) { const p = mo.handle, s = p.add(0xa8).readFloat(); if (!(s >= 0 && s < 5)) { lerr("MovingTrain._speed", "read " + s); return null; } m = mtOf[k] = { p, s, d: 0, f: -1, sh: 0, deaths, ti: +k.slice(1) }; send({ kind: "mtrain", n: ent.n, speed: f4(s), wagons: f4(p.add(0xac).readFloat()), dist: r1(p.add(0xcc).readFloat()), show: p.add(0xd0).readU8() }); }
            return m; } catch (e) { lerr("movingTrain", e); return null; } };
    const extOf = {};
    const coinCache = {};
    let staleN = 0, cposN = 0, cposBad = 0, offLaneN = 0;
    let pwTrack = {};
    const seenNm = {};
    let coinZ = [];
    function senseCoins(pz, range) {
        coinZ = []; const seenK = {};
        overlapEach(pz, 0, range, 1 << 22, "coins", (c) => {
            const key = c.handle.toString();
            if (dev.alias) {   // DEVIATION alias: the coin record keeps m_CachedPtr from its first visit
                if (coinNat[key] !== undefined && coinNat[key] !== c.native()) { cv("aliasCoin");
                    if ((cache[key] || coinCache[key]) && aliasN < 20) { aliasN++; send({ kind: "alias", f: frame, coin: 1, n: cache[key].n }); }
                    delete coinCache[key]; delete cache[key]; }
                coinNat[key] = c.native();
            }
            if (seenK[key]) return; seenK[key] = 1;
            if (coinZ.length >= MAXC) { cv("maxC"); ovf("MAXC", { range: r1(range) }); return; }
            let e = coinCache[key];
            const zc0 = e ? zNow(e) : 0, stale = !!e && (zc0 > pz + range + 10 || Math.abs(e.x) > 33 || e.y < -12 || e.y > 202);
            if (stale) cv("cstale");
            if (stale && staleN++ < 30) send({ kind: "cstale", f: frame, n: e.n, x: r1(e.x), y: r1(e.y), dz: r1(zc0 - pz), mt: e.m ? f4(e.m.s) : 0 });
            const fresh = !e || zc0 < pz - 5 || stale;
            if (!fresh && !(frame - (e.f || 0) > 120) && e.m && e.ds === false && mtOn(e.m)) cv("trainShown");
            if (fresh || frame - (e.f || 0) > 120 || (e.m && e.ds === false && mtOn(e.m))) {
                const bnd = c.method("get_bounds").invoke(); const ce = bnd.field("m_Center").value;
                if (cextN < 40) { try { const ex = bnd.field("m_Extents").value; const hx = ex.field("x").value, hy = ex.field("y").value, hz = ex.field("z").value; if (hx > 0.2 && hx < 8) { cextN++; if (hx > coinHalfW) coinHalfW = hx; if (cextN <= 6 || cextN === 40) send({ kind: "cext", f: frame, h: [r1(hx), r1(hy), r1(hz)], max: r1(coinHalfW) }); } } catch (e) { cextN = 99; send({ kind: "cext", err: ("" + e).slice(0, 120) }); } }
                const ent = entOf(c, false);
                if (!ent) return;   // DEVIATION dead
                let cx = ce.field("x").value, cy = ce.field("y").value, cz = ce.field("z").value;
                const okPos = (x, y, z) => z > pz - 6 && z < pz + range + 10 && Math.abs(x) < 33 && y > 2 && y < 202;
                if (!okPos(cx, cy, cz) || cposN < 25) {
                    const tp = c.method("get_transform").invoke().method("get_position").invoke();
                    const tx = tp.field("x").value, ty = tp.field("y").value, tz = tp.field("z").value;
                    const bad = !okPos(cx, cy, cz);
                    if (bad) cv(okPos(tx, ty, tz) ? "cposBadUsed" : "cposBadDropped");
                    if (cposN++ < 60 || (bad && cposBad++ < 40)) send({ kind: "cpos", f: frame, n: ent.n, bad, b: [r1(cx), r1(cy), r1(cz - pz)], t: [r1(tx), r1(ty), r1(tz - pz)] });
                    if (bad) { if (!okPos(tx, ty, tz)) { delete coinCache[key]; return; } cx = tx; cy = ty; cz = tz; }
                }
                if (Math.abs(cx - 20 * Math.round(cx / 20)) > 2.5) cv("coff");
                if (Math.abs(cx - 20 * Math.round(cx / 20)) > 2.5 && offLaneN++ < 60) send({ kind: "coff", f: frame, n: ent.n, x: r1(cx), y: r1(cy), dz: r1(cz - pz) });
                const nm = ent.n.split("/")[1] || ""; let hy = 0, hx = 0;
                try { const ex = bnd.field("m_Extents").value; hy = ex.field("y").value; hx = ex.field("x").value; } catch (e2) { }
                if (hy > 0.5 && hy < 40 && hx > 0.5 && hx < 15 && okPos(ce.field("x").value, ce.field("y").value, ce.field("z").value)) extOf[nm] = [hy, hx]; else if (extOf[nm]) { cv("extOf"); [hy, hx] = extOf[nm]; } else hy = hx = 0;
                const m = fresh ? mtFor(ent) : e.m || null;
                if (m && !fresh) cv("mtcoin");
                if (m && !fresh && mtChkN < 40) { mtChkN++; send({ kind: "mtcoin", f: frame, s: f4(m.s), pred: r1(zc0 - pz), read: r1(cz - pz), d: r1(mtDist(m)) }); }
                e = coinCache[key] = { f: frame, x: cx, y: cy, z: cz, w: /coin/i.test(ent.n) ? 0 : /Token/i.test(ent.n) ? 2 : 1, n: nm, m, dr: m ? mtDist(m) : 0, ds: m ? m.sh !== 0 : true, hy, hx };
                const k2 = "22 " + ent.n;
                if (!seenNm[k2]) { seenNm[k2] = 1; const ex = c.method("get_bounds").invoke().field("m_Extents").value; send({ kind: "nm", L: 22, n: ent.n, x: r1(e.x), y: r1(e.y), dz: r1(e.z - pz), hy: r1(ex.field("y").value) }); }
            }
            const zc = zNow(e), it = { l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)) + 8 * e.w, y: e.y, z: e.z, x: e.x, m: e.m, dr: e.dr, ds: e.ds, hy: e.hy, hx: e.hx, key };   // TEST: key for the comparison
            if (e.w && zc > pz + 5 && Math.abs(e.x) < 30 && Math.abs(e.y) < 200) { coinZ.unshift(it); if (zc - pz < 600) pwTrack[key] = { n: e.n || "", l: Math.max(0, Math.min(2, Math.round(e.x / 20) + 1)), y: e.y, z: e.z, x: e.x, m: e.m, dr: e.dr, ds: e.ds, hy: e.hy, hx: e.hx }; }
            else if (zc > pz + 5 && Math.abs(e.x) < 30 && Math.abs(e.y) < 200 && coinZ.length < MAXC - 8) coinZ.push(it);
        });
    }
    /* ---- the frames */
    let dead = false;
    for (let t = 0; t < W.NT; t++) {
        worldAt(t);
        const s = W.sched[t];
        if (s.dead) {
            if (!dead) {   // bot.ts:484-494
                dead = true; deaths++; frame = 0;
                for (const k in cache) { cache[k].f = -1; cache[k].seenOld = cache[k].seen; if (dev.seen) cache[k].seen = -1; }   // DEVIATION seen
                for (const k in coinCache) delete coinCache[k];
                farList = []; farAt = -999; coinZ = [];
                live.errs = {}; mtN = 0;
            }
            onFrame(t, null); continue;
        }
        frame++; dead = false; out = [];
        if (s.shift !== 0) {   // bot.ts:557-559
            const sh = s.shift === "nan" ? NaN : s.shift;
            cv(sh === sh ? "shift" : "shiftNaN");
            if (sh === sh) { for (const k in cache) { cache[k].z0 += sh; cache[k].z1 += sh; } for (const k in coinCache) coinCache[k].z += sh; for (const k in pwTrack) pwTrack[k].z += sh; for (const c of coinZ) c.z += sh; }
            else { for (const k in cache) cache[k].f = -1; for (const k in coinCache) delete coinCache[k]; farList = []; farAt = -999; coinZ = []; }
        }
        const pz = s.pz, R = { t, f: frame };
        if (s.range > 0) {
            if (pz > 49000) cv("z50000");
            const far = frame - farAt >= 24;
            sense(pz, s.range);
            const bog = {};
            for (let i = 0; i < nb; i++) for (const g of bxGo[i]) if (!(g in bog)) {   // bot.ts:1033-1034 for every GameObject in a box
                let k = -1, bd = 1e9;
                for (let j = 0; j < nb; j++) if (bxGo[j] && bxGo[j].indexOf(g) >= 0) { const d = Math.max(0, bxF[j * 8 + 4], -bxF[j * 8 + 5]); if (d < bd) { bd = d; k = j; } }
                bog[g.slice(1)] = k; }
            R.s = { nb, nr, far: far ? 1 : 0, dropB: lastDropB, maxA: fr(maxAhead), bx: Array.from(bxF.subarray(0, nb * 8)), rp: Array.from(rpF.subarray(0, nr * 4)), bog };
            out.push({ mark: 1 });
        }
        if (s.crange > 0) {
            senseCoins(pz, s.crange);
            R.c = { n: coinZ.length, cextN, chw: fr(coinHalfW), cl: coinZ.map(c => [c.z, c.x, c.y, c.dr, +c.key.slice(1), c.l, c.m ? c.m.ti : -1, c.m ? (c.ds ? 1 : 0) : 1, fr(c.hy), fr(c.hx)]) };
        }
        if (s.cn) {
            nc = 0;
            for (const c of coinZ) { const dz = zNow(c) - pz; if (dz < 3) continue; const o = nc * CNS; cnF[o] = c.l; cnF[o + 1] = c.y; cnF[o + 2] = dz; cnF[o + 3] = c.x; cnF[o + 4] = c.m && c.ds !== false && mtOn(c.m) ? c.m.s : 0; cnF[o + 5] = c.hy; cnF[o + 6] = c.hx; if (cnF[o + 4] > 0) cv("cnTrain"); nc++; }
            R.cn = Array.from(cnF.subarray(0, nc * CNS));
        }
        R.ev = out;
        onFrame(t, R);
    }
    return cov;
}

/* ---------------- C events as bot.ts sends them in C mode (a1.txt, the event table) */
function cConverter() {
    const r1 = n => Math.round(n * 10) / 10, f4 = n => Math.round(n * 10000) / 10000;
    const st = { frame: 0, ovfS: {}, errs: {}, rampSeen: {}, seenNm: {} };
    const LERRK = [null, "senseName", "senseNames", "senseTrains", "MovingTrain._speed"];
    const QN = ["near", "far", "coins"], OVN = [null, "query", "MAXC", "SNOBJ", "SNCOIN", "SNLIST"];
    return {
        death() { st.errs = {}; },
        frame(f, evs, sres) {
            st.frame = f; const out = [];
            const send = o => out.push(o);
            const ovf = (what, info) => { const s = st.ovfS[what] || (st.ovfS[what] = { n: 0, at: -9999 }); s.n++; if (st.frame - s.at >= 300 || st.frame < s.at) { s.at = st.frame; info.kind = "ovf"; info.what = what; info.f = st.frame; info.n = s.n; send(info); } };
            /* k repeats of one call: ovf() once, then n += k - 1 (in this order the sent n is that of bot.ts, where the first repeat sends) */
            const ovfK = (what, info, k) => { ovf(what, info); st.ovfS[what].n += k - 1; };
            const lerr = (k, e) => { if (!st.errs[k]) { st.errs[k] = ("" + e).slice(0, 140); send({ kind: "lerr", k, e: st.errs[k] }); } };
            for (const v of evs) {
                if (v.mark) { if (sres && sres.dropB) ovf("MAXB", { drop: sres.dropB, kept: sres.nb, far: r1(sres.maxA) }); out.push({ mark: 1 }); continue; }
                if (v.cb) { send(v.cb === 1 ? { kind: "l13", n: v.n, skip: !!v.skip } : { kind: v.cb === 2 ? "ftrain" : "mtrain6", n: v.n }); continue; }
                const i = v.i, d = v.d, n = v.n, f = v.f;
                switch (v.k) {
                case 1: send({ kind: "bbad", f, n, tries: i[0], ok: !!i[1], x: [r1(d[0]), r1(d[1])], y: [r1(d[2]), r1(d[3])], dz: [r1(d[4]), r1(d[5])] }); break;
                case 2: send({ kind: "bmove", f, n, L: i[0], dzc: r1(d[0]), dy: r1(d[1]), y: [r1(d[2]), r1(d[3])], dz: [r1(d[4]), r1(d[5])] }); break;
                case 3: if (!st.rampSeen[n]) { st.rampSeen[n] = 1; send({ kind: "rampb", n, x: [r1(d[0]), r1(d[1])], y: [r1(d[2]), r1(d[3])], len: r1(d[4]) }); } break;
                case 4: send({ kind: "cstale", f, n: n.split("/")[1] || "", x: r1(d[0]), y: r1(d[1]), dz: r1(d[2]), mt: d[3] ? f4(d[3]) : 0 }); break;
                case 5: send({ kind: "cpos", f, n, bad: !!i[0], b: [r1(d[0]), r1(d[1]), r1(d[2])], t: [r1(d[3]), r1(d[4]), r1(d[5])] }); break;
                case 6: send({ kind: "coff", f, n, x: r1(d[0]), y: r1(d[1]), dz: r1(d[2]) }); break;
                case 7: send({ kind: "cext", f, h: [r1(d[0]), r1(d[1]), r1(d[2])], max: r1(d[3]) }); break;
                case 8: send({ kind: "mtrain", n, speed: f4(d[0]), wagons: f4(d[1]), dist: r1(d[2]), show: i[1] }); break;
                case 9: send({ kind: "mtcoin", f, s: f4(d[0]), pred: r1(d[1]), read: r1(d[2]), d: r1(d[3]) }); break;
                case 10: { const k2 = "22 " + n; if (!st.seenNm[k2]) { st.seenNm[k2] = 1; send({ kind: "nm", L: 22, n, x: r1(d[0]), y: r1(d[1]), dz: r1(d[2]), hy: r1(d[3]) }); } break; }
                case 11: { const w = OVN[i[0]], info = w === "query" ? { q: QN[i[4]], z: [r1(d[0]), r1(d[1])], depth: i[2], lost: !!i[3] } : w === "MAXC" ? { range: r1(d[2]) } : { lost: i[3] };
                    ovfK(w, info, i[1]); break; }
                case 12: lerr(LERRK[i[0]], i[0] === 4 ? "read " + d[0] : i[0] === 1 ? "length " + i[1] : "full " + i[1]); break;
                case 13: send({ kind: "alias", f, coin: i[0], n }); break;
                case 14: send({ kind: "mtfree", f, id: i[0] }); break;
                default: send({ kind: "?" + v.k });
                }
            }
            return out;
        },
    };
}

/* ---------------- comparison */
const canon = v => JSON.stringify(v, (k, x) => x && typeof x === 'object' && !Array.isArray(x) ? Object.keys(x).sort().reduce((o, kk) => (o[kk] = x[kk], o), {}) : x);
function compare(dev, verbose) {
    const byT = new Map(C.map(r => [r.t, r]));
    const conv = cConverter();
    const diffs = {}, firstDiffs = [];
    let frames = 0, nEv = 0, nBox = 0, nCoin = 0, nCn = 0;
    const diff = (cat, t, msg) => { diffs[cat] = (diffs[cat] || 0) + 1; if (firstDiffs.length < 12) firstDiffs.push('t ' + t + ' ' + cat + ': ' + msg); };
    const cov = runRef(dev, (t, R) => {
        const c = byT.get(t);
        if (!c) { diff('frames', t, 'no C frame'); return; }
        if (!R) { if (!c.dead) diff('frames', t, 'C not dead'); else conv.death(); return; }
        frames++;
        if (c.f !== R.f) diff('frames', t, 'frame ' + c.f + ' vs ' + R.f);
        const cev = conv.frame(c.f, c.ev, c.s);
        nEv += R.ev.length;
        if (canon(cev) !== canon(R.ev)) {
            let k = 0; while (k < cev.length && k < R.ev.length && canon(cev[k]) === canon(R.ev[k])) k++;
            diff('events', t, '#' + k + ' C ' + canon(cev[k]) + ' | JS ' + canon(R.ev[k]) + ' (C ' + cev.length + ', JS ' + R.ev.length + ')');
        }
        if (!!c.s !== !!R.s) diff('sense', t, 'call'); else if (R.s) {
            const a = c.s, b = R.s; nBox += b.nb;
            for (const k of ['nb', 'nr', 'far', 'dropB', 'maxA']) if (a[k] !== b[k]) diff('sense.' + k, t, a[k] + ' vs ' + b[k]);
            if (canon(a.bx) !== canon(b.bx)) {
                const set = x => { const r = []; for (let i = 0; i < x.length; i += 8) r.push(x.slice(i, i + 8).join(' ')); return r.sort(); };
                const A = set(a.bx), B = set(b.bx);
                if (canon(A) !== canon(B)) { const miss = B.filter(x => !A.includes(x)), extra = A.filter(x => !B.includes(x)); diff('bx', t, 'C lacks [' + miss.slice(0, 2).join('; ') + '] has [' + extra.slice(0, 2).join('; ') + ']'); }
                else diff('bx.order', t, 'same set, other order');
            }
            if (canon(a.rp) !== canon(b.rp)) diff('rp', t, canon(a.rp) + ' vs ' + canon(b.rp));
            if (canon(a.bog) !== canon(b.bog)) diff('bxGo', t, 'box of GameObject differs');
        }
        if (!!c.c !== !!R.c) diff('coins', t, 'call'); else if (R.c) {
            const a = c.c, b = R.c; nCoin += b.n;
            if (a.n !== b.n) diff('coins.n', t, a.n + ' vs ' + b.n);
            if (a.cextN !== b.cextN || a.chw !== b.chw) diff('coins.cext', t, a.cextN + ' ' + a.chw + ' vs ' + b.cextN + ' ' + b.chw);
            const A = a.cl.map(x => x.slice(0, 10)), B = b.cl;
            if (canon(A) !== canon(B)) { let k = 0; while (k < A.length && canon(A[k]) === canon(B[k])) k++; diff('coins.list', t, '#' + k + ' C ' + canon(A[k]) + ' JS ' + canon(B[k])); }
        }
        if (!!c.cn !== !!R.cn) diff('cn', t, 'call'); else if (R.cn) {
            nCn += R.cn.length / 7;
            if (canon(c.cn) !== canon(R.cn)) {
                const set = x => { const r = []; for (let i = 0; i < x.length; i += 7) r.push(x.slice(i, i + 7).join(' ')); return r; };
                const A = set(c.cn), B = set(R.cn);
                diff(canon(A.slice().sort()) === canon(B.slice().sort()) ? 'cn.order' : 'cn', t, A.length + ' vs ' + B.length + ': C ' + (A.find(x => !B.includes(x)) || '-') + ' | JS ' + (B.find(x => !A.includes(x)) || '-'));
            }
        }
    });
    return { diffs, firstDiffs, cov, frames, nEv, nBox, nCoin, nCn };
}

const res = compare({ seen: true, alias: true, dead: true });
const NEED = ['seenAfterDeath', 'platMerge', 'platNoMergeY', 'rampMerge', 'twoRampsLane', 'zero', 'bbadOk', 'bbadFail', 'behindReread', 'bmove', 'querySplit', 'queryLost', 'maxB', 'maxR',
    'deadCollider', 'deadGo', 'deadParent', 'aliasObj', 'aliasCoin', 'slashName', 'l13skip', 'l13keep', 'mtrain6AfterDeath', 'shift', 'shiftNaN', 'z50000',
    'maxC', 'cstale', 'cposBadUsed', 'cposBadDropped', 'coff', 'extOf', 'mtcoin', 'trainShown', 'trainKeptAfterDeath', 'cnTrain'];
const evKinds = {}; for (const r of C) for (const v of r.ev || []) if (v.k) evKinds[v.k] = (evKinds[v.k] || 0) + 1;
const missing = NEED.filter(k => !res.cov[k]);
if (!evKinds[12]) missing.push('lerr MovingTrain._speed');
if (!(CEND.cov.nameCbNoTable >= 1)) missing.push('name part over 255 (no name record)');
if (!(CEND.cov.ghostRet >= 1)) missing.push('destroyed collider returned');
const nd = Object.values(res.diffs).reduce((a, b) => a + b, 0);
console.log('sense_ref: ' + res.frames + ' live frames compared: ' + res.nBox + ' boxes, ' + res.nCoin + ' coin-list items, ' + res.nCn + ' cn items, ' + res.nEv + ' events (bot.ts HEAD vs sense.c)');
console.log('  expected differences applied: ' + DEVIATIONS.join(', '));
console.log('  cases: ' + NEED.map(k => k + ' ' + (res.cov[k] || 0)).join(', '));
if (nd) { console.log('  DIFFERENCES: ' + Object.entries(res.diffs).map(([k, v]) => k + ' ' + v + ' frames').join(', ')); for (const s of res.firstDiffs) console.log('    ' + s); }
if (missing.length) console.log('  CASES NOT MET: ' + missing.join(', '));
if (!nd) {   // the expected differences are real: without them the reference parts from C
    const strict = compare({ seen: false, alias: false, dead: true });
    console.log('  without seen/alias the reference differs in ' + Object.entries(strict.diffs).map(([k, v]) => k + ' ' + v).join(', ') + ' frames');
}
console.log(nd || missing.length ? 'sense_ref: FAIL' : 'sense_ref: OK');
process.exit(nd || missing.length ? 1 : 0);
