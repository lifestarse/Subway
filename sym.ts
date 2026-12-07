import "frida-il2cpp-bridge";
Il2Cpp.perform(() => {
    const base = Process.getModuleByName("libil2cpp.so").base;
    const targets = [0x1e189f0, 0x1eabcac, 0x1eabbe4, 0x240f114, 0x3811b68, 0x2411b80, 0x1e8dad4, 0x1e8da20];
    const best: { a: number, n: string }[] = targets.map(() => ({ a: 0, n: "?" }));
    let nm = 0, nc = 0;
    for (const asm of Il2Cpp.domain.assemblies) {
        let classes: Il2Cpp.Class[] = [];
        try { classes = asm.image.classes; } catch (e) { continue; }
        for (const k of classes) {
            nc++;
            let ms: Il2Cpp.Method[] = [];
            try { ms = k.methods; } catch (e) { continue; }
            for (const m of ms) {
                let va: NativePointer; try { va = m.virtualAddress; } catch (e) { continue; }
                if (va.isNull()) continue;
                const off = Number(va.sub(base)); nm++;
                for (let i = 0; i < targets.length; i++) if (off <= targets[i] && off > best[i].a) { best[i].a = off; best[i].n = asm.name + " | " + k.type.name + " :: " + m.name + "(" + m.parameterCount + ")"; }
            }
        }
    }
    send({ kind: "sym", nc, nm, res: targets.map((t, i) => "0x" + t.toString(16) + " = " + best[i].n + " +0x" + (t - best[i].a).toString(16)) });
});
