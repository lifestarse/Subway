import "frida-il2cpp-bridge";
function findClass(full: string): Il2Cpp.Class {
    for (const a of Il2Cpp.domain.assemblies) { const k = a.image.tryClass(full); if (k) return k; }
    throw new Error("class not found " + full);
}
const v3 = (v: any) => [v.field("x").value as number, v.field("y").value as number, v.field("z").value as number];
const r2 = (n: number) => Math.round(n * 100) / 100;
Il2Cpp.perform(() => {
    const Motor = findClass("SYBO.RunnerCore.Character.CharacterMotor");
    const Physics = findClass("UnityEngine.Physics");
    const Vector3 = findClass("UnityEngine.Vector3");
    const RaycastAll = Physics.method("RaycastAll", 5);
    const QIgnore: any = findClass("UnityEngine.QueryTriggerInteraction").field("Ignore").value;
    const mk = (x: number, y: number, z: number): any => { const o = Vector3.alloc(); o.method(".ctor", 3).invoke(x, y, z); return o.unbox(); };
    send({ kind: "hitcls", t: findClass("UnityEngine.RaycastHit").toString().slice(0, 2500) });
    let frame = 0, cfgSent = false;
    Motor.method("UpdateMovement").implementation = function (this: any) {
        const ret = this.method("UpdateMovement").invoke();
        try {
            frame++;
            if (!cfgSent) {
                cfgSent = true;
                const cfg = this.method("get_Config").invoke() as Il2Cpp.Object; const o: any = { kind: "cfg" };
                for (const f of cfg.class.fields) { if (f.isStatic) continue; try { o[f.name] = "" + cfg.field(f.name).value; } catch (e) { o[f.name] = "?"; } }
                const ls: any = this.field("_laneStateInfo").value; const lo: any = {};
                for (const f of ls.type.class.fields) { if (f.isStatic) continue; try { lo[f.name] = "" + ls.field(f.name).value; } catch (e) { lo[f.name] = "?"; } }
                o._lane = lo; send(o);
            }
            if (frame % 12 === 0) {
                const p = v3(this.method("get_WorldPlacerPosition").invoke());
                const vel = v3(this.field("Velocity").value as any);
                const st: any = { kind: "tick", f: frame, pos: p.map(r2), vel: vel.map(r2), g: this.method("get_Grounded").invoke(),
                    state: (this.method("get_CurrentState").invoke() as Il2Cpp.Object).class.name, rays: [] };
                const fwd = mk(0, 0, 1);
                for (const x of [-30, -20, -15, -10, 0, 10, 15, 20, 30]) for (const h of [2, 5, 8.5, 14]) {
                    const hits = RaycastAll.invoke(mk(x, p[1] + h, p[2] - 1), fwd, 400, -1, QIgnore) as Il2Cpp.Array<any>;
                    let best: any = null;
                    for (let i = 0; i < hits.length; i++) {
                        const hit = hits.get(i);
                        const c = hit.method("get_collider").invoke() as Il2Cpp.Object;
                        const d = hit.field("m_Distance").value as number;
                        if (best && best.d <= d) continue;
                        const go = c.method("get_gameObject").invoke() as Il2Cpp.Object;
                        let path = (go.method("get_name").invoke() as Il2Cpp.String).content;
                        let t = (go.method("get_transform").invoke() as Il2Cpp.Object).method("get_parent").invoke() as Il2Cpp.Object;
                        for (let k = 0; k < 2 && !t.isNull(); k++) { path = (t.method("get_name").invoke() as Il2Cpp.String).content + "/" + path; t = t.method("get_parent").invoke() as Il2Cpp.Object; }
                        const n = v3(hit.field("m_Normal").value);
                        best = { d: r2(d - 1), n: path, L: go.method("get_layer").invoke(), ct: c.class.name, ny: r2(n[1]), nz: r2(n[2]) };
                    }
                    st.rays.push([x, h, best]);
                }
                send(st);
            }
        } catch (e) { send({ kind: "err", e: ("" + e).slice(0, 300) }); }
        return ret;
    };
    send({ kind: "ready" });
}, "main");
