#!/root/subway-bot/venv/bin/python
"""Runs the Subway Surfers bot: attaches to the running game, logs to bot.jsonl, restarts the run after each death.
usage: play.py [seconds=0 (forever)] [--no-restart] [--once] [--no-pickups] [--bare] [--sense-mode=0|1|2]
--once: start one run, stop at its first death (for analysing each game over before the next run).
When the planner sees no way out the bot calls the hoverboard: that crash is logged as a death (boarddeath), the run goes on."""
import frida, sys, time, json, subprocess
secs = float(sys.argv[1]) if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else 0
restart = "--no-restart" not in sys.argv
once = "--once" in sys.argv
D = "/root/subway-bot/"
def su(cmd):
    subprocess.run(["nsenter", "-t", "1", "-m", "--", "/debug_ramdisk/su", "-c", cmd + " </dev/null >/dev/null 2>&1"], timeout=20)
def focus():
    r = subprocess.run(["nsenter", "-t", "1", "-m", "--", "/debug_ramdisk/su", "-c", "dumpsys window </dev/null 2>/dev/null | grep mCurrentFocus"],
                       stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=20)
    return r.stdout
def tap(x, y):
    """Blind menu tap, only with the game on screen: in a Google Play window the same spot can be the buy button."""
    w = focus()
    if "com.android.vending" in w or "Billing" in w:
        print("Google Play window open: closing it, no tap", flush=True); su("input keyevent 4")
    elif "com.kiloo.subwaysurf" in w: su("input tap %d %d" % (x, y))
dev = frida.get_device_manager().add_remote_device("127.0.0.1:27042")
pid = next(p.pid for p in dev.enumerate_processes() if "subway" in p.name.lower())
s = dev.attach(pid)
src = open(D + "bot.js").read()
if "--no-pickups" in sys.argv: assert '"NOPICK=0"' in src; src = src.replace('"NOPICK=0"', '"NOPICK=1"')   # mode: a coin, power-up or token counts as a crash
if "--bare" in sys.argv: assert '"BARE=0"' in src and "--no-pickups" not in sys.argv; src = src.replace('"BARE=0"', '"BARE=1"')   # mode: survival only, no goals (coins and power-ups are neither read nor planned for, roofs are worth nothing)
for a in sys.argv:   # --sense-mode=0|1|2: the world-reading layer (bot.ts SENSE_MODE): 0 JS, 1 sense.so, 2 sense.so checked against JS (default 1)
    if a.startswith("--sense-mode="): m = a.split("=", 1)[1]; assert m in ("0", "1", "2") and '"SENSE_MODE=1"' in src; src = src.replace('"SENSE_MODE=1"', '"SENSE_MODE=%s"' % m)
sc = s.create_script(src)
f = open(D + "bot.jsonl", "w")
st = {"last_tick": time.time(), "death": 0, "runs": 0, "best": 0, "z": 0}
def on(m, d):
    p = m.get("payload", m)
    f.write(json.dumps(p, ensure_ascii=False) + "\n"); f.flush()
    k = p.get("kind") if isinstance(p, dict) else None
    if k == "stopped": st["stopped"] = True
    if k == "tick": st["last_tick"] = time.time(); st["z"] = p["z"]
    elif k == "boarddeath":   # a crash the hoverboard took: counted as a death, the run goes on
        st["bdeaths"] = st.get("bdeaths", 0) + 1
        print("board death %d at z=%s (run goes on)" % (st["bdeaths"], p.get("z")), flush=True)
    elif k == "death":
        st["death"] = time.time(); st["runs"] += 1; st["best"] = max(st["best"], st["z"])
        print("run %d ended at z=%s after %s frames (best %s)" % (st["runs"], st["z"], p["f"], st["best"]), flush=True)
sc.on("message", on); sc.load()
t0 = time.time(); last_try = 0; tries = 0
try:
    while not secs or time.time() - t0 < secs:
        time.sleep(0.5)
        if once and st["runs"] >= 1: time.sleep(1.5); break
        idle = time.time() - st["last_tick"]
        if restart and idle > 7 and time.time() - last_try > 5:
            # not running: results screen (PLAY bottom right), sometimes covered by a popup (X top right)
            last_try = time.time(); tries += 1
            if tries % 3 == 0: tap(991, 589); time.sleep(1.2)
            if tries % 7 == 0: tap(540, 2030); time.sleep(1.2)   # main menu "tap to play"
            tap(856, 2308)
        elif idle < 2: tries = 0
except KeyboardInterrupt: pass
try:
    sc.post({"type": "stop"})
    tw = time.time()
    while not st.get("stopped") and time.time() - tw < 4: time.sleep(0.05)   # hooks are reverted inside the game first
    time.sleep(0.7); sc.unload(); s.detach()
except Exception as e: print("detach", e)
print("runs", st["runs"], "best z", st["best"], "board deaths", st.get("bdeaths", 0))
