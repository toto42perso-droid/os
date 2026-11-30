#!/usr/bin/env python3
"""preview-server.py -- lancer et utiliser DroidOS depuis un navigateur.

Deux modes, meme binaire, meme code de rendu que la cible :

  SESSION  (le navigateur pilote le systeme)
    un processus `drshot --serve` reste vivant : l'etat du shell persiste entre
    les gestes, les animations avancent a la demande, les applis s'ouvrent pour
    de vrai.  Les frames partent en continu vers <img src="/stream">.
      GET  /                       -> page de pilotage
      GET  /stream                 -> multipart PNG, une image par rendu
      GET  /frame                  -> PNG de l'etat courant (sans attendre)
      POST /session                {"action":"start","profile":"tablet","scale":1}
                                    {"action":"stop"}
      POST /cmd                    {"line":"tap 120 340"} | {"lines":[...]}

  CAPTURE (aller-retour unique, sans etat)
      GET  /shot?...               -> PNG rendu
      POST /tap                    -> JSON {png: base64, ms}
      GET  /bench?frames=90        -> mesures de rendu reelles
      GET  /tokens  /apps          -> design/tokens.json, registre des applis

Query/API du mode capture :
  profile = phone-720 | phone-1080 | tablet | board-800 | board-1024
  scene   = home | lock | drawer | shade | qs | recents | power | boot
  app     = com.droid.<nom>        light = 0|1
  tap     = "X,Y" repetee (coordonnees EN PIXELS DU PROFIL)
  drag    = "X0,Y0:X1,Y1"          settle = frames apres la derniere etape

Reglages d'une session : elle demarre avec `animate 0` + `settle 16` (une image
par commande, a l'etat repose) ; la console de la page peut taper `animate 1`
pour recevoir l'animation complete d'un geste, au prix de ~100 ms par commande.

Aucune donnee du poste ne sort vers le reseau : le serveur n'execute que le
binaire local et ne sert que des fichiers du depot.  Il ecoute sur 0.0.0.0 pour
etre atteignable par le proxy de l'environnement de test
(DROID_PREVIEW_HOST=127.0.0.1 pour ne servir que la boucle locale), y compris
l'api de session -- qui, elle, manipule les vraies donnees de la machine.

Documentation : docs/08-navigateur.md ; controles : `make preview-check`
(scripts/preview-check.py), qui joue une session entiere sans navigateur.
"""
import atexit, json, os, re, signal, struct, subprocess, sys, threading, time, zlib
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAT = os.path.join(ROOT, "ui-android10", "native")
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
TILES = ["wifi", "bt", "dnd", "hotspot", "airplane", "location",
         "saver", "rotation", "theme", "cast", "torch", "sleep"]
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

def png_from_rgb(w, h, rgb, level=1):
    """RGB24 -> PNG sans dependance (zlib du stdlib, filtre 0 par ligne).

    Le rendu est plat (aplats, texte) : le niveau 1 suffit et coute moins cher
    que la compression de la frame entiere.  La taille fait w*h*3 + h octets
    avant compression, 60-200 Ko apres sur une interface."""
    stride = w * 3
    parts = deque()
    for y in range(h):
        o = y * stride
        parts.append(b"\x00")
        parts.append(bytes(memoryview(rgb)[o:o + stride]))
    data = zlib.compress(b"".join(parts), level)
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", data) + chunk(b"IEND", b""))

def argb_png(ppm_bytes):
    """PPM -> PNG (le mode capture passe par la, comme avant)."""
    m = re.match(rb"P([56])\s+(\d+)\s+(\d+)\s+(\d+)\n", ppm_bytes[:32])
    if not m:
        raise ValueError("PPM inattendu")
    depth, w, h = int(m.group(1)), int(m.group(2)), int(m.group(3))
    off = -1
    for _ in range(3):
        off = ppm_bytes.index(b"\n", off + 1)
    raw = ppm_bytes[off + 1:]
    if depth == 5:                                    # P5 = niveaux de gris
        rgb = bytearray(w * h * 3)
        for i in range(w * h):
            v = raw[i]
            rgb[i * 3:i * 3 + 3] = bytes((v, v, v))
        raw = bytes(rgb)
    return png_from_rgb(w, h, raw), "image/png"

# ------------------------------------------------------------------ session --
class Session:
    """Un `drshot --serve` vivant + le decodage de son protocole.

    Le lecteur unique tire stdout en continu : les lignes FR deviennent des PNG
    poussees aux clients /stream, les lignes OK/ERR sont la reponse a la
    commande en cours.  Une seule commande a la fois (le protocole est seqence),
    d'ou le verrou ; les frames, elles, sont partagees.
    """
    def __init__(self):
        self.proc = None
        self.prof = None
        self.w = self.h = 0
        self.d = 1.0
        self.meta = {}
        self.speed = 1.0                # repere du ralenti pour /stream
        self.cmd_lock = threading.RLock()      # start() et send() se tiennent la main
        self.last_answer_ms = 0.0
        self.cv = threading.Condition()
        self.seq = 0
        self.latest = None
        # les frames d'un geste (animate 1) arrivent en rafale : sans file, la
        # deuxieme ecrase la premiere avant que le navigateur l'ait vue, et le
        # geste se lit comme un saut.  La file les garde dans l'ordre.
        self.queue = deque(maxlen=32)
        self.answers = deque()
        self.reader = None
        self.last_use = 0.0
        self.ttl = float(os.environ.get("DROID_SESSION_TTL", "1800"))
        # thread daemon : un import du module (make check, test) ne doit pas
        # empecher l'interpretation de se terminer.
        threading.Thread(target=self._watchdog, name="drshot-watchdog", daemon=True).start()

    # -- cycle de vie --------------------------------------------------------
    def start(self, prof="tablet", scale=1.0, size=None):
        with self.cmd_lock:
            self._stop_locked()
            if not os.path.exists(DRSHOT):
                raise RuntimeError("build/drshot absent — lancer: make -C ui-android10/native")
            if size:
                m = re.match(r"(\d+)x(\d+)(?:@(\d*\.?\d+))?$", str(size))
                if not m:
                    raise RuntimeError('size attendu "LARGExHAUTEUR" ou "LARGExHAUTEUR@DENSITE"')
                w, h = int(m.group(1)), int(m.group(2))
                d = float(m.group(3)) if m.group(3) else 1.0
            else:
                if prof not in PROFILES:
                    raise RuntimeError("profil inconnu : %s (attendu %s)" % (prof, "|".join(PROFILES)))
                w, h, d = PROFILES[prof]
                if scale and scale != 1.0:
                    w, h, d = int(w * scale), int(h * scale), d * scale
            w, h = max(160, min(4096, w)), max(160, min(4096, h))
            args = [DRSHOT, "--serve", "--size", "%dx%d" % (w, h), "--density", "%.4g" % d]
            e = env()
            # en session, l'heure suit l'horloge reelle de la machine hote
            e.pop("DROID_TIME", None)
            e.pop("DROID_DATE", None)
            self.proc = subprocess.Popen(args, cwd=NAT, env=e,
                                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                         stderr=subprocess.DEVNULL, bufsize=0)
            banner = self._readline()
            m = re.match(r"OK drshot (\d+) (\d+) d([\d.]+)", banner or "")
            if not m:
                self._stop_locked()
                raise RuntimeError("banniere inattendue : %s" % (banner or "aucune (drshot a rendu la main)"))
            self.w, self.h, self.d = int(m.group(1)), int(m.group(2)), float(m.group(3))
            self.prof = prof
            self.reader = threading.Thread(target=self._pump, name="drshot-out", daemon=True)
            self.reader.start()
            self.last_use = time.time()
            # animate 0 : une commande = une image, l'image finale.  Les 16
            # frames de reglages donnent le temps aux animations Material (250
            # ms) de se terminer avant le rendu.  Le mode « continu » de la page
            # bascule sur animate 1 pour voir le geste se derouler.
            self.send("animate 0")
            self.send("settle 16")
            self.send("frame")                # premiere image, pour que /stream ait quoi envoyer
            return self.status()

    def stop(self):
        with self.cmd_lock:
            self._stop_locked()
        return self.status()

    def _stop_locked(self):
        p = self.proc
        self.proc = None
        if p and p.poll() is None:
            try:
                p.stdin.write(b"quit\n")
                p.stdin.flush()
            except Exception:
                pass
            try:
                p.wait(timeout=1.5)
            except Exception:
                p.terminate()
        with self.cv:
            self.latest = None
            self.queue.clear()
            self.meta.pop("queued", None)
            self.seq += 1
            self.cv.notify_all()

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def _watchdog(self):
        while True:
            time.sleep(15)
            try:
                if self.alive() and self.last_use and time.time() - self.last_use > self.ttl:
                    self.stop()          # evite un drshot orphelin apres un onglet ferme
            except Exception:
                pass

    # -- protocole -----------------------------------------------------------
    def _readline(self):
        f = self.proc.stdout if self.proc else None
        if not f:
            return None
        try:
            ln = f.readline()
        except Exception:
            return None
        return ln.decode("utf-8", "replace").rstrip("\r\n") if ln else None

    def _read_exact(self, n):
        f = self.proc.stdout
        buf = bytearray()
        while len(buf) < n:
            ch = f.read(n - len(buf))
            if not ch:
                break
            buf += ch
        return bytes(buf)

    def _pump(self):
        """Lit stdout jusqu'a la fin du processus : FR -> frame, sinon reponse."""
        try:
            while self.alive():
                ln = self._readline()
                if ln is None:
                    break
                if ln.startswith("FR "):
                    f = ln.split()
                    if len(f) < 6:
                        continue
                    w, h, n, ms = int(f[1]), int(f[2]), int(f[3]), float(f[4])
                    body = self._read_exact(n)
                    if len(body) != n:
                        break
                    t0 = time.time()
                    png = png_from_rgb(w, h, body)
                    # 8 champs depuis que la frame porte le temps virtuel : il
                    # sert a cadencer /stream a la vitesse reels du geste.
                    if len(f) >= 8:
                        vnow, scene, app = float(f[5]), f[6], " ".join(f[7:])
                    else:
                        vnow, scene, app = None, f[5], " ".join(f[6:])
                    with self.cv:
                        self.latest = (png, w, h, ms, scene, app, (time.time() - t0) * 1000.0, vnow)
                        self.queue.append(self.latest)
                        self.seq += 1
                        # l'en-tete de frame porte deja scene/appli : pas besoin
                        # d'un aller-retour "state" supplementaire pour l'afficher
                        if self.alive():
                            # merge, pas remplacement : `tiles=` vient de "state"
                            self.meta.update({"scene": scene,
                                              "app": app if app != "-" else None,
                                              "render_ms": round(ms, 1),
                                              "png_ms": round((time.time() - t0) * 1000.0, 1),
                                              "queued": len(self.queue)})
                        self.cv.notify_all()
                elif ln.startswith("AP "):
                    pass                                  # sortie de "apps" : ignoree ici
                else:
                    with self.cv:
                        self.answers.append(ln)
                        self.cv.notify_all()
        except Exception as e:
            with self.cv:
                self.answers.append("ERR lecteur : %s" % e)
                self.cv.notify_all()
        finally:
            p = self.proc
            if p:
                try:
                    p.stdin.close()
                except Exception:
                    pass

    def send(self, line):
        """Une commande, sa reponse.  Les frames eventuelles partent au /stream."""
        p = self.proc
        if not p or not self.alive():
            raise RuntimeError("session arretee — la demarrer depuis la page ou POST /session")
        with self.cmd_lock:
            self.last_use = time.time()
            try:
                p.stdin.write((line + "\n").encode("utf-8", "replace"))
                p.stdin.flush()
            except Exception as e:
                raise RuntimeError("drshot a coupe : %s" % e)
            t0 = time.time()
            with self.cv:
                ok = self.cv.wait_for(lambda: bool(self.answers) or not self.alive(), timeout=12)
                if self.answers:
                    ans = self.answers.popleft()
                else:
                    ans = "ERR timeout de reponse" if ok else "ERR drshot termine"
            self.last_answer_ms = (time.time() - t0) * 1000.0
            return ans

    def frame(self, last_seq=0, timeout=20.0, drain=True):
        """L'image suivante.

        `drain` : une frame d'animation en file prime sur la derniere — c'est
        l'ordre chronologique qui fait la fluidite.  Sans file, on attend la
        prochaine image (ou `timeout` s'ecoule) puis on rend la derniere.
        """
        with self.cv:
            if drain and self.queue:
                return self.queue.popleft(), self.seq
            if last_seq and self.seq == last_seq:
                self.cv.wait_for(lambda: self.seq > last_seq or not self.alive(), timeout)
            if drain and self.queue:
                return self.queue.popleft(), self.seq
            return self.latest, self.seq

    def queued(self):
        with self.cv:
            return len(self.queue)

    def status(self):
        return {"alive": self.alive(), "profile": self.prof, "w": self.w, "h": self.h,
                "density": round(self.d, 3), "seq": self.seq,
                "ttl_s": int(self.ttl) if self.alive() else None,
                "scene": self.meta.get("scene"), "app": self.meta.get("app")}

    def poll_from(self, ans):
        """Met a jour self.meta depuis une reponse "state" deja lue.

        Merge, jamais remplacement : `render_ms`/`png_ms`/`queued` viennent du
        lecteur de frames et l'en-tete "state" ne les connait pas — un
        remplacement les effacait et le compteur « rendu » de la page restait a
        son tiret.
        """
        m = re.match(r"OK (\S+) (\S+) w=(\d+) h=(\d+).*tiles=([01]*)"
                     r"(?:.* open=(\S+))?", ans)
        if m:
            self.meta.update({"scene": m.group(1), "app": None if m.group(2) == "-" else m.group(2),
                              "tiles": m.group(5), "raw": ans[3:],
                              "open": (m.group(6) or "-").split()[0]})

    def poll_state(self):
        """Ligne d'etat complete (scene, appli, tuiles) -> self.meta."""
        return self.poll_from(self.send("state"))

SESSION = Session()
atexit.register(SESSION.stop)

# ----------------------------------------------------------------- capture ---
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

# -------------------------------------------------------------------- HTTP ---
class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"          # keep-alive : un POST = 0 RTT de plus
    # TCP_NODELAY.  Sans lui, chaque reponse sur une connexion garde en vie
    # coutait ~44 ms de plus que son travail : les en-tetes partent dans une
    # premiere write(), le corps dans une seconde, Nagle attend l'acquittement
    # retarde du client.  Mesure : /cmd "state" passait de 0,3 ms (serveur) a
    # 44,0 ms aller-retour.  Les deux remedes sont ici, parce que l'un ne
    # remplace pas l'autre : desactiver Nagle, et n'ecrire qu'une fois.
    disable_nagle_algorithm = True

    def log_message(self, fmt, *a): pass

    def _send(self, code, body, ctype="application/json", extra=None):
        # Un seul write() pour l'en-tete et le corps : pas de petit segment qui
        # puisse rester bloque par l'ACK retarde du client.
        self.send_response_only(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Connection", "keep-alive")
        for k, v in (extra or {}).items(): self.send_header(k, v)
        buf = bytearray(b"".join(self._headers_buffer or []))
        buf += b"\r\n"
        buf += body
        self._headers_buffer = []
        try:
            self.wfile.write(bytes(buf))
            self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError):
            self.close_connection = True       # le navigateur est parti en cours

    def _file(self, path, ctype):
        try:
            with open(path, "rb") as f:
                return self._send(200, f.read(), ctype)
        except OSError:
            return self._send(404, json.dumps({"err": "fichier absent: %s" % path}).encode())

    # -- GET ----------------------------------------------------------------
    def do_GET(self):
        u = urlparse(self.path)
        q = parse_qs(u.query)
        try:
            if u.path in ("/", "/index.html"):
                return self._file(os.path.join(PREVIEW, "index.html"), "text/html; charset=utf-8")
            if u.path == "/tokens.css":
                return self._file(os.path.join(PREVIEW, "tokens.css"), "text/css")
            if u.path == "/tokens":
                return self._file(TOKENS, "application/json")
            if u.path == "/apps":
                rows, icons = self._registry()
                return self._send(200, json.dumps({
                    "apps": rows, "icons": icons, "tiles": TILES,
                    "profiles": {k: {"w": v[0], "h": v[1], "d": v[2]} for k, v in PROFILES.items()},
                    "scenes": SCENES,
                }, ensure_ascii=False).encode())
            if u.path == "/session":
                return self._send(200, json.dumps(SESSION.status()).encode())
            if u.path == "/frame":
                if not SESSION.alive():
                    return self._send(409, json.dumps({"err": "pas de session"}).encode())
                drain = q.get("drain", ["1"])[0] not in ("0", "non", "no")
                fr, _ = SESSION.frame(drain=drain)
                if not fr:
                    return self._send(409, json.dumps({"err": "aucune frame rendue"}).encode())
                return self._send(200, fr[0], "image/png", {"X-Scene": fr[4], "X-App": fr[5],
                                                             "X-Render-Ms": "%.1f" % fr[3],
                                                             "X-Queue": str(SESSION.queued()),
                                                             "X-Vnow": "%.1f" % fr[7] if fr[7] is not None else "-"})
            if u.path == "/stream":
                return self._stream(q)
            if u.path == "/queue":
                return self._send(200, json.dumps({"queued": SESSION.queued(),
                                                    "alive": SESSION.alive()}).encode())
            if u.path == "/bench":
                return self._bench(q)
            if u.path == "/shot":
                data, ctype, ms, note = render(q)
                return self._send(200, data, ctype, {"X-Render-Ms": "%.0f" % ms, "X-Note": note[:180]})
            return self._send(404, b'{"err":"inconnu"}')
        except FileNotFoundError:
            return self._send(500, json.dumps({"err": "build/drshot absent — lancer: make -C ui-android10/native"}).encode())
        except Exception as e:
            return self._send(500, json.dumps({"err": str(e)[:600]}).encode())

    def _registry(self):
        p = subprocess.run([DRSHOT, "--list-apps"], cwd=NAT, env=env(), capture_output=True, text=True)
        rows = []
        for ln in p.stdout.splitlines():
            f = ln.split()
            if len(f) >= 4 and f[0].isdigit():
                rows.append({"i": f[1], "label": f[2], "icon": f[3], "cat": f[4] if len(f) > 4 else ""})
        n = subprocess.run([DRSHOT, "--list-icons", "0"], cwd=NAT, env=env(), capture_output=True, text=True)
        m = re.search(r"(\d+)", n.stdout)
        return rows, int(m.group(1)) if m else 0

    def _bench(self, q):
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

    # -- flux d'images -------------------------------------------------------
    def _stream(self, q=None):
        q = q or {}
        if not SESSION.alive():
            return self._send(409, json.dumps({"err": "pas de session — POST /session {\"action\":\"start\"}"}).encode())
        self.send_response(200)
        self.send_header("Content-Type", 'multipart/x-mixed-replace; boundary="droid"')
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        self.end_headers()
        # cadence : les frames d'un geste sont emises le plus vite possible par
        # le shell (2 a 4 ms chacune) mais representent 16,7 ms de temps virtuel.
        # Les pousser telles quelles = 8 images en 30 ms, un flou.  On dort le
        # delta de temps virtuel / `speed` : le volet se deploie en 267 ms vues.
        speed = float(q.get("speed", [os.environ.get("DROID_STREAM_SPEED", "1")]
                        )[0] or 1)
        speed = max(.05, min(8.0, speed))
        # un onglet qui arrive en retard ne doit pas rejouer la file entassee
        # pendant qu'il se connectait : on repart de l'image la plus recente.
        with SESSION.cv:
            while len(SESSION.queue) > 1:
                SESSION.queue.popleft()
        seq = 0
        vprev = tprev = None
        try:
            while SESSION.alive():
                fr, seq2 = SESSION.frame(seq)
                if fr is None:
                    break
                seq = seq2
                png, w, h = fr[0], fr[1], fr[2]
                head = ('--droid\r\nContent-Type: image/png\r\nContent-Length: %d\r\n'
                        'X-Droid-Scene: %s\r\nX-Droid-App: %s\r\nX-Droid-Ms: %.1f\r\n'
                        'X-Droid-Vnow: %s\r\n\r\n'
                        % (len(png), fr[4], fr[5], fr[3],
                           "%.1f" % fr[7] if fr[7] is not None else "-")).encode()
                self.wfile.write(head + png + b"\r\n")
                self.wfile.flush()
                v = fr[7]
                now = time.time()
                if vprev is not None and v is not None and v > vprev:
                    lag = (v - vprev) / 1000.0 / speed - (now - (tprev or now))
                    if lag > 0:
                        time.sleep(min(lag, .25))   # .25 : une pause, pas un gel
                vprev, tprev = v, time.time()
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass                                  # l'onglet est parti : normal
        try:
            self.wfile.write(b"--droid--\r\n\r\n")
        except Exception:
            pass

    # -- POST ---------------------------------------------------------------
    def _body(self):
        try:
            n = int(self.headers.get("Content-Length", 0))
            return json.loads(self.rfile.read(n) or b"{}")
        except Exception as e:
            raise RuntimeError("corps JSON invalide: %s" % e)

    def do_POST(self):
        u = urlparse(self.path)
        try:
            body = self._body()
        except Exception as e:
            return self._send(400, json.dumps({"err": str(e)[:400]}).encode())
        try:
            if u.path == "/session":
                act = body.get("action", "start")
                if act == "stop":
                    return self._send(200, json.dumps(SESSION.stop()).encode())
                st = SESSION.start(body.get("profile", "tablet"),
                                   float(body.get("scale", 1) or 1), body.get("size"))
                if body.get("scene"):
                    st["state"] = SESSION.send("scene " + str(body["scene"]))
                if body.get("frame", True):
                    SESSION.send("frame")
                fr, _ = SESSION.frame(0, 6)
                return self._send(200, json.dumps({**st, "png": bool(fr),
                                                   "answer_ms": round(getattr(SESSION, "last_answer_ms", 0), 1)}).encode())
            if u.path == "/cmd":
                lines = body.get("lines") or ([body["line"]] if body.get("line") else [])
                if not lines:
                    return self._send(400, json.dumps({"err": ' {"line":"..."} ou {"lines":[...]}, '
                                                       'ex {"line":"tap 120 340"}'}).encode())
                out = []
                for ln in lines:
                    ln = str(ln).strip()
                    if not ln or "\n" in ln:
                        out.append({"line": ln, "answer": "ERR ligne vide"})
                        continue
                    t0 = time.time()
                    ans = SESSION.send(ln)
                    if ans.startswith("OK ") and " w=" in ans:
                        SESSION.poll_from(ans)      # reponse de "state" : source de verite
                    out.append({"line": ln, "answer": ans, "ms": round((time.time() - t0) * 1000, 1)})
                # une ligne d'etat fraiche pour la page : les tuiles et les
                # pourcentages d'animation ne passent que par "state", et un
                # `tile wifi` n'en renvoie pas.  Coût mesure : 0,3 ms.
                if not (out and " w=" in out[-1].get("answer", "")) and SESSION.alive():
                    SESSION.poll_state()
                fr, seq = SESSION.frame(0, 0, drain=False)
                return self._send(200, json.dumps({"reponses": out, "seq": seq,
                                                   "queued": SESSION.queued(),
                                                   "state": SESSION.meta}).encode())
            if u.path in ("/tap", "/render"):
                q = {k: [str(v)] for k, v in body.items() if not isinstance(v, list)}
                for k, v in body.items():
                    if isinstance(v, list): q[k] = [str(x) for x in v]
                data, ctype, ms, note = render_cached(q)
                return self._send(200, json.dumps({"png": __import__("base64").b64encode(data).decode(),
                                                   "ctype": ctype, "ms": round(ms, 1),
                                                   "note": note[:200]}).encode())
            return self._send(404, b'{"err":"inconnu"}')
        except RuntimeError as e:
            return self._send(409 if "session" in str(e) else 500, json.dumps({"err": str(e)[:600]}).encode())
        except Exception as e:
            return self._send(500, json.dumps({"err": str(e)[:600]}).encode())

def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else int(os.environ.get("DROID_PREVIEW_PORT", "8765"))
    host = os.environ.get("DROID_PREVIEW_HOST", "0.0.0.0")   # proxy de l'environnement de test
    if not os.path.exists(DRSHOT):
        print("!! %s absent.\n   make -C ui-android10/native" % DRSHOT, file=sys.stderr)
    ThreadingHTTPServer.allow_reuse_address = True
    srv = ThreadingHTTPServer((host, port), H)
    print("apercu droid-shell : http://%s:%d  (session + captures, profils %s)" % (host, port, ", ".join(PROFILES)))
    print("   drshot: %s" % DRSHOT)
    print("   session : demarrer depuis la page, ou curl -d '{\"action\":\"start\",\"profile\":\"tablet\"}' http://%s:%d/session" % (host, port))
    if os.environ.get("DROID_SESSION_AUTOSTART"):
        try:
            print("   autostart :", SESSION.start(os.environ["DROID_SESSION_AUTOSTART"]))
        except Exception as e:
            print("   autostart echoue : %s" % e, file=sys.stderr)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        SESSION.stop()

if __name__ == "__main__":
    main()
