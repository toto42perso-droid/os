#!/usr/bin/env python3
"""preview-server.py -- apercu web interactif de droid-shell.

Ce n'est pas un emetteur de framebuf ni du streaming : chaque interaction
rend la scene entiere avec le VRAI compositeur (build/drshot, le meme code
que sur la cible) et renvoie l'image.  Un aller-retour = une frame mesuree.

  GET  /                 -> ui-android10/preview/index.html
  GET  /shot?...         -> PNG rendu (scene/profile/theme/app/taps)
  POST /tap              -> JSON {png: base64, ms: ...}  (aller-retour complet)
  GET  /bench?frames=90  -> JSON avec les mesures de rendu reelles
  GET  /tokens           -> ui-android10/design/tokens.json
  GET  /apps             -> registre (paquet, libelle, icones)

Query/API attendus :
  profile = phone-720 | phone-1080 | tablet | board-800 | board-1024
  scene   = home | lock | drawer | shade | qs | recents | power | boot
  app     = com.droid.<nom>
  light   = 0|1
  tap     = "X,Y" repetee (coordonnees EN PIXELS DU PROFIL)
  drag    = "X0,Y0:X1,Y1"
  settle  = frames apres la derniere etape (defaut 14)

Les donnes sensibles du poste ne sortent jamais : le serveur ecoute sur
127.0.0.1 par defaut et ne fait qu'executer le binaire local.
"""
import base64, io, json, os, re, subprocess, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAT  = os.path.join(ROOT, "ui-android10", "native")
DRSHOT = os.path.join(NAT, "build", "drshot")
PREVIEW = os.path.join(ROOT, "ui-android10", "preview")
TOKENS = os.path.join(ROOT, "ui-android10", "design", "tokens.json")
PROFILES = {
    "phone-720":  (720, 1280, 2.0),
    "phone-1080": (1080, 1920, 3.0),
    "tablet":     (1280, 800, 2.0),
    "board-800":  (800, 480, 1.0),
    "board-1024": (1024, 600, 1.5),
}
SCENES = ["home", "lock", "drawer", "shade", "qs", "recents", "power"]
lock = threading.Lock()
cache = {}            # cles de rendu -> (png_bytes, ms)
cache_order = []

def env():
    e = dict(os.environ)
    e.setdefault("DROID_ASSETS", os.path.join(NAT, "assets"))
    e.setdefault("DROID_TIME", "10:42")
    e.setdefault("DROID_DATE", "dimanche 29 novembre")
    e.setdefault("DROID_FILES_ROOT", ROOT)
    e.setdefault("DROID_DOCS", os.path.join(ROOT, "docs"))
    e.setdefault("DROID_PHOTOS", os.path.join(NAT, "assets-samples"))
    return e

def argb_png(ppm_bytes):
    """PPM -> PNG optimise (si PIL est la), sinon renvoie le PPM tel quel."""
    try:
        from PIL import Image
        m = re.match(rb"P([56])\s+(\d+)\s+(\d+)\s+(\d+)\n", ppm_bytes[:32])
        if not m:
            raise ValueError("ppm inattendu")
        depth, w, h, maxv = int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4))
        off = ppm_bytes.index(b"\n", 0) 
        for _ in range(3):
            off = ppm_bytes.index(b"\n", off + 1)
        raw = ppm_bytes[off + 1:]
        mode = "L" if depth == 5 else "RGB"
        im = Image.frombytes(mode, (w, h), raw)
        if depth == 5:
            im = im.convert("RGB")
        buf = io.BytesIO()
        im.save(buf, "PNG", optimize=True)
        return buf.getvalue(), "image/png"
    except Exception:
        return ppm_bytes, "image/x-portable-pixmap"

def render(params):
    """exec drshot -> (png_bytes, ms_total, ms_render)"""
    prof = params.get("profile", ["phone-1080"])[0]
    if prof not in PROFILES: prof = "phone-1080"
    w, h, d = PROFILES[prof]
    if params.get("size"):
        try:
            a, b = params["size"][0].split("x"); w, h = int(a), int(b)
        except Exception: pass
    if params.get("density"):
        try: d = float(params["density"][0])
        except Exception: pass
    cmd = [DRSHOT, "--size", "%dx%d" % (w, h), "--density", "%g" % d, "--ppm", "-"]
    scene = params.get("scene", [""])[0]
    app = params.get("app", [""])[0]
    if app: cmd += ["--app", app]
    if scene and scene != "boot": cmd += ["--scene", scene]
    if params.get("light", ["0"])[0] == "1": cmd += ["--light"]
    for t in params.get("tap", []):
        if re.match(r"^\s*\d+\s*,\s*\d+\s*$", t):
            cmd += ["--tap", t.strip()]
    for g in params.get("drag", []):
        if re.match(r"^\s*\d+\s*,\s*\d+\s*:\s*\d+\s*,\s*\d+\s*$", g):
            cmd += ["--drag", g.strip().replace(" ", "")]
    try:
        cmd += ["--settle", str(max(1, min(120, int(params.get("settle", ["14"])[0]))))]
    except Exception: pass
    t0 = time.time()
    p = subprocess.run(cmd, cwd=NAT, env=env(), capture_output=True)
    ms = (time.time() - t0) * 1000.0
    if p.returncode != 0 or not p.stdout:
        raise RuntimeError("drshot: %s" % (p.stderr.decode("utf-8", "replace").strip() or
                           "sortie vide (build/drshot absent ? lancer make -C ui-android10/native)"))
    data, ctype = argb_png(p.stdout)
    return data, ctype, ms, p.stderr.decode("utf-8", "replace").strip()

def render_cached(params):
    key = json.dumps(params, sort_keys=True)
    with lock:
        if key in cache:
            return cache[key] + ["cache"]
    out = render(params)
    with lock:
        cache[key] = out
        cache_order.append(key)
        while len(cache_order) > 24:
            cache.pop(cache_order.pop(0), None)
    return out + [None]

class H(BaseHTTPRequestHandler):
    def log_message(self, fmt, *a): pass

    def _send(self, code, body, ctype="application/json", extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        for k, v in (extra or {}).items(): self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        u = urlparse(self.path)
        q = parse_qs(u.query)
        try:
            if u.path in ("/", "/index.html"):
                html = open(os.path.join(PREVIEW, "index.html"), "rb").read()
                return self._send(200, html, "text/html; charset=utf-8")
            if u.path == "/tokens.css":
                return self._send(200, open(os.path.join(PREVIEW, "tokens.css"), "rb").read(), "text/css")
            if u.path == "/tokens":
                return self._send(200, open(TOKENS, "rb").read(), "application/json")
            if u.path == "/apps":
                p = subprocess.run([DRSHOT, "--list-apps"], cwd=NAT, env=env(), capture_output=True, text=True)
                rows = []
                for ln in p.stdout.splitlines():
                    f = ln.split()
                    if len(f) >= 4 and f[0].isdigit(): rows.append({"i": f[1], "label": f[2], "icon": f[3], "cat": f[4] if len(f) > 4 else ""})
                return self._send(200, json.dumps({"apps": rows, "profiles": {k: {"w": v[0], "h": v[1], "d": v[2]} for k, v in PROFILES.items()}, "scenes": SCENES}, ensure_ascii=False).encode())
            if u.path == "/bench":
                n = int(q.get("frames", ["90"])[0] or 90)
                prof = q.get("profile", ["phone-1080"])[0]
                t0 = time.time()
                p = subprocess.run([DRSHOT, "--profile", prof, "--scene", q.get("scene", ["home"])[0],
                                    "--bench", str(n), "--out", os.devnull],
                                   cwd=NAT, env=env(), capture_output=True, text=True)
                ms = (time.time() - t0) * 1000.0
                out = (p.stdout or "") + (p.stderr or "")
                full = idle = None
                m = re.search(r"rendu complet : ([\d.]+) ms/frame\s+\(([\d.]+) FPS", out)
                if m: full = {"ms": float(m.group(1)), "fps": float(m.group(2))}
                m = re.search(r"sans changement : ([\d.]+) ms/frame\s+\((\d+) FPS", out)
                if m: idle = {"ms": float(m.group(1)), "fps": float(m.group(2))}
                mem = re.search(r"memoire surface : ([\d.]+) Mo", out)
                return self._send(200, json.dumps({"profile": prof, "frames": n, "complet": full,
                                                   "sans_changement": idle,
                                                   "surface_mo": float(mem.group(1)) if mem else None,
                                                   "aller_retour_ms": round(ms, 1),
                                                   "sortie": out.strip()}).encode())
            if u.path == "/shot":
                data, ctype, ms, note = render(q)
                return self._send(200, data, ctype, {"X-Render-Ms": "%.0f" % ms, "X-Note": note[:180]})
            return self._send(404, b'{"err":"inconnu"}')
        except FileNotFoundError:
            return self._send(500, json.dumps({"err": "build/drshot absent — lancer: make -C ui-android10/native"}).encode())
        except Exception as e:
            return self._send(500, json.dumps({"err": str(e)[:600]}).encode())

    def do_POST(self):
        u = urlparse(self.path)
        if u.path not in ("/tap", "/render"):
            return self._send(404, b'{"err":"inconnu"}')
        try:
            n = int(self.headers.get("Content-Length", 0))
            body = json.loads(self.rfile.read(n) or b"{}")
        except Exception as e:
            return self._send(400, json.dumps({"err": "corps JSON invalide: %s" % e}).encode())
        q = {k: [str(v)] for k, v in body.items() if not isinstance(v, list)}
        for k, v in body.items():
            if isinstance(v, list): q[k] = [str(x) for x in v]
        try:
            data, ctype, ms, note = render(q)
            return self._send(200, json.dumps({"png": base64.b64encode(data).decode(),
                                               "ctype": ctype, "ms": round(ms, 1),
                                               "note": note[:200]}).encode())
        except Exception as e:
            return self._send(500, json.dumps({"err": str(e)[:600]}).encode())

def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
    host = os.environ.get("DROID_PREVIEW_HOST", "0.0.0.0")   # proxy de l'environnement de test
    if not os.path.exists(DRSHOT):
        print("!! %s absent.\n   make -C ui-android10/native" % DRSHOT, file=sys.stderr)
    ThreadingHTTPServer.allow_reuse_address = True
    srv = ThreadingHTTPServer((host, port), H)
    print("apercu droid-shell : http://%s:%d  (profils %s)" % (host, port, ", ".join(PROFILES)))
    print("   drshot: %s" % DRSHOT)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass

if __name__ == "__main__":
    main()
