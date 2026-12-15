import frida, sys, time, json, os
D = "/root/subway-bot/logs/gamedump/"; os.makedirs(D, exist_ok=True)
dev = frida.get_device_manager().add_remote_device("127.0.0.1:27042")
pid = next(p.pid for p in dev.enumerate_processes() if "subway" in p.name.lower())
s = dev.attach(pid); sc = s.create_script(open("/root/subway-bot/gamedump.js").read())
fm = open(D + "methods.tsv", "w"); fc = open(D + "classes.cs", "w"); fi = open(D + "instances.jsonl", "w"); st = {}
def on(m, d):
    if m.get("type") == "error": print("ERR", m.get("description"), m.get("stack", "")[:800], flush=True); st["done"] = 1; return
    p = m["payload"]; k = p.get("kind")
    if k == "methods": fm.write("\n".join(p["rows"]) + "\n")
    elif k == "cls": fc.write(p["text"] + "\n")
    elif k == "inst": fi.write(json.dumps(p, ensure_ascii=False) + "\n")
    elif k == "count": print(p, flush=True)
    elif k == "done": st["done"] = 1
sc.on("message", on); sc.load(); t = time.time()
while not st.get("done") and time.time() - t < 900: time.sleep(0.5)
for f in (fm, fc, fi): f.close()
try: sc.unload(); s.detach()
except Exception as e: print("detach", e)
print("ok" if st.get("done") else "timeout", time.time() - t)
