#!/usr/bin/env python3
"""Break My Robot - web front end (runs ON the QNX target, stdlib only).

GET  /             -> dashboard (index.html)
GET  /api/state    -> merged JSON from /tmp/bmr/*.json
POST /api/chaos    -> {"action": "flood"|"kill"|"freeze"|"poison"}
                      whitelisted, per-visitor cooldown, global cooldown,
                      executed via the fixed `bmrctl` binary (no user input
                      ever reaches a shell or argv except a whitelisted word).

Run it ABOVE the CPU hogs so the page stays alive during a flood:
    QNX:   on -p 40 python3 server.py
    Linux: chrt -f 40 python3 server.py
"""
import json, os, subprocess, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
STATE_DIR = os.environ.get("BMR_DIR", "/dev/shm/bmr" if sys.platform.startswith("linux") else "/tmp/bmr")
BMRCTL = os.environ.get("BMRCTL", os.path.join(HERE, "..", "bin", "bmrctl"))
PORT = int(os.environ.get("PORT", "8080"))
PLATFORM = os.environ.get("BMR_PLATFORM") or " ".join(os.uname()[i] for i in (0, 2, 4))

ACTIONS = {                       # action -> (bmrctl argv, global cooldown s)
    "flood":  (["flood", "5"], 9.0),
    "kill":   (["kill"], 2.0),
    "freeze": (["freeze", "3"], 5.0),
    "poison": (["poison"], 4.0),
}
PER_IP_COOLDOWN = 3.0
lock = threading.Lock()
last_ip, last_action = {}, {}
attacks = {"total": 0}


def read_state():
    out = {"platform": PLATFORM, "server_t": time.time(), "attacks": attacks["total"]}
    for name in ("safety", "twin", "planner", "supervisor"):
        try:
            with open(os.path.join(STATE_DIR, name + ".json")) as f:
                out[name] = json.load(f)
        except (OSError, ValueError):
            out[name] = None
    return out


class H(BaseHTTPRequestHandler):
    server_version = "BreakMyRobot/1.0"

    def log_message(self, fmt, *a):
        if "/api/state" not in (a[0] if a else ""):
            sys.stderr.write("[web] %s %s\n" % (self.client(), fmt % a))

    def client(self):
        return (self.headers.get("CF-Connecting-IP")
                or (self.headers.get("X-Forwarded-For") or "").split(",")[0].strip()
                or self.client_address[0])

    def send(self, code, body, ctype="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/api/state":
            return self.send(200, read_state())
        if path in ("/", "/index.html"):
            with open(os.path.join(HERE, "index.html"), "rb") as f:
                return self.send(200, f.read(), "text/html; charset=utf-8")
        if path == "/replay.json":
            try:
                with open(os.path.join(HERE, "replay.json"), "rb") as f:
                    return self.send(200, f.read())
            except OSError:
                pass
        self.send(404, {"error": "not found"})

    def do_POST(self):
        if self.path.split("?")[0] != "/api/chaos":
            return self.send(404, {"error": "not found"})
        try:
            n = min(int(self.headers.get("Content-Length", "0")), 256)
            action = json.loads(self.rfile.read(n) or b"{}").get("action")
        except (ValueError, AttributeError):
            return self.send(400, {"error": "bad request"})
        if action not in ACTIONS:
            return self.send(400, {"error": "unknown action"})
        argv, cool = ACTIONS[action]
        ip, now = self.client(), time.time()
        with lock:
            if now - last_ip.get(ip, 0) < PER_IP_COOLDOWN:
                return self.send(429, {"error": "easy there - wait %.0f s" % (PER_IP_COOLDOWN - (now - last_ip[ip]))})
            if now - last_action.get(action, 0) < cool:
                return self.send(429, {"error": "someone just did that - wait %.0f s" % (cool - (now - last_action[action]))})
            last_ip[ip] = last_action[action] = now
            if len(last_ip) > 5000:
                last_ip.clear()
        try:
            r = subprocess.run([BMRCTL] + argv, capture_output=True, text=True, timeout=3)
        except (OSError, subprocess.TimeoutExpired) as e:
            return self.send(503, {"error": "controller unreachable: %s" % type(e).__name__})
        if r.returncode == 0:
            attacks["total"] += 1
        return self.send(200 if r.returncode == 0 else 409,
                         {"ok": r.returncode == 0, "result": (r.stdout or r.stderr).strip()})


if __name__ == "__main__":
    print("Break My Robot web on :%d  (state %s, ctl %s)" % (PORT, STATE_DIR, BMRCTL), flush=True)
    ThreadingHTTPServer(("0.0.0.0", PORT), H).serve_forever()
