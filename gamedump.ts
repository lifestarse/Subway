import "frida-il2cpp-bridge";
const RX = /Character|Motor|Jump|Roll|Lane|Dive|Stumble|Collision|Collider|Train|Track|Obstacle|Ramp|Roof|Hoverboard|Board|Power|Jetpack|Pogo|Sneaker|Flying|Fly|Speed|Input|Swipe|Ability|Curve|Surface|Platform|Gravity|Physics|Kill|Death|Crash|Blocker|Movement|Velocity|Run(Controller|State|Session)|GameTime|TimeScale|Magnet|Camera(Follow|Controller)|WorldPlacer|Origin|Chunk|Spawn|Pickup|Barrier|Tunnel|Bridge|Elevat/;
function safe<T>(f: () => T, d: T): T { try { return f(); } catch (e) { return d; } }
function val(v: any, depth: number): any {
  if (v === null || v === undefined) return null;
  const t = typeof v; if (t === "number" || t === "boolean" || t === "string") return v;
  if (t === "bigint" || (v && v.constructor && v.constructor.name === "Int64")) return "" + v;
  if (v instanceof NativePointer) return v.isNull() ? null : "ptr";
  try {
    if (v instanceof Il2Cpp.String) return v.isNull() ? null : v.content;
    if (v instanceof Il2Cpp.Array) { if (v.isNull()) return null; const n = v.length; const a: any[] = []; for (let i = 0; i < n && i < 64; i++) a.push(val(v.get(i), depth - 1)); if (n > 64) a.push("...+" + (n - 64)); return a; }
    if (v instanceof Il2Cpp.ValueType || v instanceof Il2Cpp.Object) {
      if ((v as any).isNull && (v as any).isNull()) return null;
      const k = (v as any).class as Il2Cpp.Class; const name = k.type.name;
      if (name === "UnityEngine.AnimationCurve" && v instanceof Il2Cpp.Object) {
        const keys = safe(() => v.method("get_keys").invoke() as Il2Cpp.Array<any>, null as any);
        const out: any[] = []; if (keys) for (let i = 0; i < keys.length && i < 40; i++) { const kf = keys.get(i); out.push([kf.field("m_Time").value, kf.field("m_Value").value, kf.field("m_InTangent").value, kf.field("m_OutTangent").value]); }
        return { curve: out, pre: safe(() => "" + v.method("get_preWrapMode").invoke(), "?"), post: safe(() => "" + v.method("get_postWrapMode").invoke(), "?") };
      }
      if (depth <= 0) return "<" + name + ">";
      if (v instanceof Il2Cpp.Object && (k.isEnum)) return "" + v;
      const o: any = { _t: name };
      for (const f of safe(() => k.fields, [] as Il2Cpp.Field[])) { if (f.isStatic) continue; o[f.name] = safe(() => val((v as any).field(f.name).value, depth - 1), "?"); }
      if (k.isEnum) return safe(() => "" + v, "?");
      return o;
    }
  } catch (e) { return "err " + e; }
  return "" + v;
}
Il2Cpp.perform(() => {
  const base = Process.getModuleByName("libil2cpp.so").base;
  let nCls = 0, nM = 0, batch: string[] = [];
  const flush = () => { if (batch.length) { send({ kind: "methods", rows: batch }); batch = []; } };
  const rel: Il2Cpp.Class[] = [];
  for (const asm of Il2Cpp.domain.assemblies) {
    const an = asm.name;
    const full = /Assembly-CSharp|SYBO|RunnerCore|Subway/i.test(an) || /UnityEngine\.(CoreModule|PhysicsModule|AnimationModule)$/.test(an);
    if (!full) continue;
    let classes: Il2Cpp.Class[] = []; try { classes = asm.image.classes; } catch (e) { continue; }
    for (const k of classes) {
      nCls++;
      const kn = safe(() => k.type.name, "?");
      for (const m of safe(() => k.methods, [] as Il2Cpp.Method[])) {
        const va = safe(() => m.virtualAddress, NULL); if (va.isNull()) continue; nM++;
        batch.push("0x" + va.sub(base).toString(16) + "\t" + kn + "\t" + m.name + "\t" + safe(() => m.returnType.name + " (" + m.parameters.map(p => p.type.name + " " + p.name).join(", ") + ")", "?"));
        if (batch.length >= 2000) flush();
      }
      if (/Assembly-CSharp|SYBO|RunnerCore|Subway/i.test(an) && RX.test(kn)) rel.push(k);
    }
  }
  flush();
  send({ kind: "count", nCls, nM, rel: rel.length });
  for (const k of rel) {
    const kn = k.type.name;
    let s = "// " + safe(() => k.image.name, "?") + "\n" + (k.isEnum ? "enum " : k.isValueType ? "struct " : k.isInterface ? "interface " : "class ") + kn + safe(() => k.parent ? " : " + k.parent.type.name : "", "") + "\n{\n";
    for (const f of safe(() => k.fields, [] as Il2Cpp.Field[])) {
      let line = "    " + (f.isStatic ? "static " : "") + safe(() => f.type.name, "?") + " " + f.name;
      if (f.isStatic || k.isEnum) { const v = safe(() => JSON.stringify(val(f.value, 2)), "?"); if (v && v.length < 2000) line += " = " + v; }
      line += safe(() => (f.isStatic || f.isLiteral) ? "" : "; // 0x" + f.offset.toString(16), "");
      s += line + "\n";
    }
    for (const m of safe(() => k.methods, [] as Il2Cpp.Method[])) {
      const va = safe(() => m.virtualAddress, NULL);
      s += "    " + (m.isStatic ? "static " : "") + safe(() => m.returnType.name, "?") + " " + m.name + "(" + safe(() => m.parameters.map(p => p.type.name + " " + p.name).join(", "), "?") + "); // " + (va.isNull() ? "abstract/none" : "0x" + va.sub(base).toString(16)) + "\n";
    }
    s += "}\n";
    send({ kind: "cls", text: s });
  }
  // live instances of config-like objects
  for (const k of rel) {
    if (k.isEnum || k.isInterface || k.isValueType) continue;
    const kn = k.type.name;
    if (!/Config|Blueprint|Settings|Data|Ability|Motor|Collision|Stumble|Speed|Curve|Hoverboard|Board|Power|Input|RunController/.test(kn)) continue;
    let inst: Il2Cpp.Object[] = []; try { inst = Il2Cpp.gc.choose(k); } catch (e) { continue; }
    if (!inst.length) continue;
    const vals = inst.slice(0, 6).map(o => { const r: any = {}; for (const f of safe(() => k.fields, [] as Il2Cpp.Field[])) { if (f.isStatic) continue; r[f.name] = safe(() => val(o.field(f.name).value, 3), "?"); } let p = k.parent; while (p && !/^(UnityEngine|System)\./.test(p.type.name)) { for (const f of safe(() => p!.fields, [] as Il2Cpp.Field[])) { if (f.isStatic) continue; r[p.type.name + "." + f.name] = safe(() => val(o.field(f.name).value, 3), "?"); } p = p.parent; } return r; });
    send({ kind: "inst", cls: kn, n: inst.length, vals });
  }
  send({ kind: "done" });
});
