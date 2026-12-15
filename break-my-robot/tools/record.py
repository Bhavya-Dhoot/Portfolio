#!/usr/bin/env python3
"""Record the live dashboard state into a replay file for the static page.

usage: python3 tools/record.py http://<qnx-vm-ip>:8080 60 docs/replay.json
Run your attacks (in the browser or with --script) while it records.
  --script : fire a fixed attack sequence automatically (good for a clean replay)
"""
import json, sys, time, threading, urllib.request

base, secs, out = sys.argv[1].rstrip("/"), float(sys.argv[2]), sys.argv[3]
SCRIPT = [(6, "flood"), (16, "kill"), (24, "freeze"), (34, "poison"), (42, "flood")]

def fire():
    t0 = time.time()
    for at, action in SCRIPT:
        time.sleep(max(0, at - (time.time() - t0)))
        req = urllib.request.Request(base + "/api/chaos", data=json.dumps({"action": action}).encode(),
                                     headers={"Content-Type": "application/json"}, method="POST")
        try:
            print(action, urllib.request.urlopen(req, timeout=3).read().decode())
        except Exception as e:
            print(action, "failed:", e)

if "--script" in sys.argv:
    threading.Thread(target=fire, daemon=True).start()

frames, t_end, platform = [], time.time() + secs, None
while time.time() < t_end:
    t = time.time()
    try:
        s = json.load(urllib.request.urlopen(base + "/api/state", timeout=2))
        platform = s.get("platform")
        frames.append({"t": round(t, 3), "s": s})
    except Exception as e:
        print("poll failed:", e)
    time.sleep(max(0, 0.1 - (time.time() - t)))

json.dump({"platform": platform, "recorded_at": time.strftime("%Y-%m-%d %H:%M UTC", time.gmtime()),
           "frames": frames}, open(out, "w"), separators=(",", ":"))
print("wrote %d frames to %s" % (len(frames), out))
