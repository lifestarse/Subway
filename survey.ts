import "frida-il2cpp-bridge";

// Stage 1: while a run is in progress, periodically log the character state and every collider ahead of it.
function findClass(full: string): Il2Cpp.Class {
    const i = full.lastIndexOf(".");
    for (const a of Il2Cpp.domain.assemblies) {
        const k = a.image.tryClass(full);
        if (k) return k;
    }
    throw new Error("class not found " + full + i);
}
const v3 = (v: any) => [v.field("x").value as number, v.field("y").value as number, v.field("z").value as number];
const r2 = (n: number) => Math.round(n * 100) / 100;

Il2Cpp.perform(() => {
    const Motor = findClass("SYBO.RunnerCore.Character.CharacterMotor");
    const Physics = findClass("UnityEngine.Physics");
    const Vector3 = findClass("UnityEngine.Vector3");
    const Quaternion = findClass("UnityEngine.Quaternion");
    const LayerMask = findClass("UnityEngine.LayerMask");
    const mk = (x: number, y: number, z: number) => {
        const o = Vector3.alloc(); o.method(".ctor", 3).invoke(x, y, z); return o.unbox();
    };
    const info: any = { kind: "info" };
    for (const n of ["SYBO.Common.Input.InputAction", "SYBO.RunnerCore.Entities.EntityType", "SYBO.RunnerCore.Character.SurfaceKind"]) {
        try { info[n] = findClass(n).toString(); } catch (e) { info[n] = "" + e; }
    }
    try { info.nested = Motor.nestedClasses.map(k => k.toString()).join("\n"); } catch (e) { info.nested = "" + e; }
    send(info);

    const ident: any = Quaternion.method("get_identity").invoke();
    let frame = 0;
    const upd = Motor.method("UpdateMovement");
    upd.implementation = function (this: any) {
        const ret = this.method("UpdateMovement").invoke();
        try {
            if (++frame % 20 === 0) {
                const p = v3(this.method("get_WorldPlacerPosition").invoke());
                const vel = v3(this.field("Velocity").value as any);
                const st: any = {
                    kind: "tick", f: frame, pos: p.map(r2), vel: vel.map(r2),
                    grounded: this.method("get_Grounded").invoke(), chg: this.method("get_IsChangingLane").invoke(),
                    state: this.method("get_CurrentState").invoke().class.name,
                    mask: this.field("_surfaceLayerMask").value, h: r2(this.method("get_Height").invoke() as number),
                };
                // box: all lanes, 0..8m high, 0..60m ahead of the character
                const cols = Physics.method("OverlapBox", 4).invoke(mk(0, 4, p[2] + 30), mk(8, 5, 30), ident, -1) as Il2Cpp.Array<Il2Cpp.Object>;
                const list: any[] = [];
                for (let i = 0; i < cols.length && i < 80; i++) {
                    const c = cols.get(i);
                    const go = c.method("get_gameObject").invoke() as Il2Cpp.Object;
                    const b: any = c.method("get_bounds").invoke();
                    const ce = v3(b.field("m_Center").value as any), ex = v3(b.field("m_Extents").value as any);
                    let path = (go.method("get_name").invoke() as Il2Cpp.String).content;
                    let t = (go.method("get_transform").invoke() as Il2Cpp.Object).method("get_parent").invoke() as Il2Cpp.Object;
                    for (let d = 0; d < 2 && !t.isNull(); d++) { path = (t.method("get_name").invoke() as Il2Cpp.String).content + "/" + path; t = t.method("get_parent").invoke() as Il2Cpp.Object; }
                    list.push({ n: path, t: c.class.name, L: go.method("get_layer").invoke(), tag: (go.method("get_tag").invoke() as Il2Cpp.String).content,
                        trg: c.method("get_isTrigger").invoke(), c: [r2(ce[0]), r2(ce[1]), r2(ce[2] - p[2])], e: ex.map(r2) });
                }
                st.n = cols.length; st.cols = list;
                send(st);
            }
        } catch (e) { send({ kind: "err", e: "" + e + "\n" + (e as Error).stack }); }
        return ret;
    };
    send({ kind: "ready" });
}, "main");
