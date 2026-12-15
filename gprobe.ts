import "frida-il2cpp-bridge";
send({kind:"pre", mods: Process.enumerateModules().filter(m=>/il2cpp|unity/.test(m.name)).map(m=>m.name)});
Il2Cpp.perform(() => {
  const t0 = Date.now();
  const as = Il2Cpp.domain.assemblies.map(a => a.name);
  send({kind:"asm", n: as.length, as, ms: Date.now()-t0});
  const a = Il2Cpp.domain.assembly("Assembly-CSharp");
  const t1 = Date.now(); const cl = a.image.classes; send({kind:"cls", n: cl.length, ms: Date.now()-t1});
  send({kind:"done"});
}, "main");
