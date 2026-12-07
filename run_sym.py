import frida, sys, time, json
dev = frida.get_device_manager().add_remote_device("127.0.0.1:27042")
pid = next(p.pid for p in dev.enumerate_processes() if "subway" in p.name.lower())
s = dev.attach(pid); sc = s.create_script(open("/root/subway-bot/sym.js").read()); done = []
def on(m, d):
    print(json.dumps(m.get("payload", m), indent=1)[:6000]); done.append(1)
sc.on("message", on); sc.load(); t = time.time()
while not done and time.time() - t < 240: time.sleep(0.5)
time.sleep(0.5)
try: sc.unload(); s.detach()
except Exception as e: print("detach", e)
print("ok" if done else "timeout")
