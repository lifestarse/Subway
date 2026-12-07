import frida, sys, time, json
# usage: run.py agent.js seconds out.jsonl
agent, secs, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
dev = frida.get_device_manager().add_remote_device("127.0.0.1:27042")
pid = next(p.pid for p in dev.enumerate_processes() if "subway" in p.name.lower())
s = dev.attach(pid)
sc = s.create_script(open(agent).read())
f = open(out, "w"); n = [0]
def on(m, d):
    n[0] += 1
    f.write(json.dumps(m.get("payload", m), ensure_ascii=False) + "\n"); f.flush()
sc.on("message", on); sc.load()
t = time.time()
while time.time() - t < secs: time.sleep(0.2)
try:
    sc.post({"type": "stop"}); time.sleep(0.6)
except Exception as e: print("stop", e)
try: sc.unload(); s.detach()
except Exception as e: print("detach", e)
print("messages", n[0])
