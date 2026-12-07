import frida, sys, time
dev = frida.get_device_manager().add_remote_device("127.0.0.1:27042")
pid = next(p.pid for p in dev.enumerate_processes() if p.name in ("Subway Surf", "com.kiloo.subwaysurf") or "subway" in p.name.lower())
s = dev.attach(pid)
sc = s.create_script(open("/root/subway-bot/probe.js").read())
done = []
def on(m, d):
    if m["type"] == "send" and m["payload"].get("kind") == "dump":
        p = m["payload"]; open("/root/subway-bot/dump.cs", "w").write(p["text"])
        print("unity", p["unity"], "classes scanned", p["total"], "dumped", p["count"], "-> /root/subway-bot/dump.cs")
    else: print(m)
    done.append(1)
sc.on("message", on); sc.load()
t = time.time()
while not done and time.time() - t < 120: time.sleep(0.5)
print("ok" if done else "timeout")
