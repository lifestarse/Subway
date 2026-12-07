import "frida-il2cpp-bridge";
Il2Cpp.perform(() => {
    const out: any = { kind: "phys" };
    for (const a of Il2Cpp.domain.assemblies) {
        for (const n of ["UnityEngine.Physics", "UnityEngine.Collider", "UnityEngine.CharacterController", "UnityEngine.BoxCollider", "UnityEngine.RaycastHit", "UnityEngine.Bounds", "UnityEngine.GameObject", "UnityEngine.Object", "UnityEngine.Transform"]) {
            const k = a.image.tryClass(n);
            if (k) out[n] = k.methods.map(m => (m.isStatic ? "static " : "") + m.returnType.name.replace("UnityEngine.", "").replace("System.", "") + " " + m.name + "(" + m.parameters.map(p => p.type.name.replace("UnityEngine.", "").replace("System.", "") + " " + p.name).join(", ") + ")");
        }
    }
    send(out);
}, "main");
