import "frida-il2cpp-bridge";

// Stage 0: dump the classes we need (names, fields, offsets, methods) so the bot can be written against them.
Il2Cpp.perform(() => {
    const want = /(^|\.)(Lane|Character|Train|Blocker|Motor|Obstacle|Track|Run(Controller|State|Position)|Stumble)/i;
    const out: string[] = [];
    let total = 0;
    for (const asm of Il2Cpp.domain.assemblies) {
        const an = asm.name;
        if (/^(System|mscorlib|Unity\.|UnityEngine|Mono\.|Newtonsoft|Google|Firebase|netstandard)/.test(an)) continue;
        for (const k of asm.image.classes) {
            total++;
            const full = (k.namespace ? k.namespace + "." : "") + k.name;
            if (!/^SYBO\.(RunnerCore|Subway)/.test(full) || !want.test(k.name)) continue;
            try { out.push("// " + an + "\n" + k.toString()); } catch (e) { out.push("// ERR " + full + " " + e); }
        }
    }
    send({ kind: "dump", total, count: out.length, unity: Il2Cpp.unityVersion, text: out.join("\n\n") });
}, "main");
