#!/usr/bin/env python3
"""Controle le chemin « navigateur » sans navigateur.

`make preview-check` verifie ce que la page d'apercu est censee obtenir :
une session `drshot --serve` vivante, des gestes qui changent l'etat du shell,
un PNG dont les dimensions suivent le profil, et la meme image que le mode
capture pour une scene figee.  Aucune de ces verifications n'a besoin de
curl, de Pillow ou d'un port ouvert vers l'exterieur.

Sortie : une ligne par verification, `rc=0` si tout passe.  Le serveur est
tue a la fin, meme en cas d'erreur.

    python3 scripts/preview-check.py [--port 8791] [--keep] [--verbose]
"""
import argparse
import hashlib
import json
import os
import re
import socket
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request

RACINE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAT = os.path.join(RACINE, "ui-android10", "native")
SERVEUR = os.path.join(RACINE, "scripts", "preview-server.py")
DRSHOT = os.path.join(NAT, "build", "drshot")
ASSETS = os.path.join(NAT, "assets")
TIME, DATE = "10:42", "dimanche 29 novembre"

echecs = []
notes = []


def check(nom, condition, detail=""):
    """Enregistre une verification ; `condition` est un booléen."""
    notes.append("%-46s %s%s" % (nom, "ok  " if condition else "ECHEC", detail))
    if not condition:
        echecs.append(nom)
    return condition


def png_info(blob):
    """(largeur, hauteur) depuis l'IHDR, ou None si ce n'est pas un PNG."""
    if len(blob) < 24 or blob[:8] != b"\x89PNG\r\n\x1a\n" or blob[12:16] != b"IHDR":
        return None
    w, h = struct.unpack(">II", blob[16:24])
    return w, h


def loopback():
    """Un port libre sur 127.0.0.1, verifie par une connexion reelle.

    Retourne None si la boucle locale n'est pas utilisable : le controle de
    l'apercu n'a alors rien a mesurer, et il le dit au lieu d'echouer.
    """
    try:
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        s.listen(1)
        port = s.getsockname()[1]
        c = socket.create_connection(("127.0.0.1", port), 0.5)
        c.close()
        s.close()
        return port
    except OSError:
        return None


def http(url, body=None, timeout=25):
    """POST si `body` (dict -> JSON), sinon GET ; renvoie (octets, en-tetes)."""
    data = None
    hdr = {}
    if body is not None:
        data = json.dumps(body).encode()
        hdr["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=hdr)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read(), dict(r.headers)


def jget(url, body=None):
    raw, _ = http(url, body)
    return json.loads(raw.decode("utf-8", "replace"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--keep", action="store_true", help="laisser le serveur tourne")
    ap.add_argument("--verbose", action="store_true")
    opts = ap.parse_args()

    if not os.path.exists(DRSHOT):
        print("build/drshot absent : lancez `make` d'abord.", file=sys.stderr)
        return 2

    port = opts.port or loopback()
    if port is None:
        print("boucle locale indisponible : preview-check saute (le serveur "
              "d'apercu a besoin d'ecouter sur 127.0.0.1).", file=sys.stderr)
        return 0
    base = "http://127.0.0.1:%d" % port
    env = dict(os.environ, DROID_PREVIEW_HOST="127.0.0.1", DROID_ASSETS=ASSETS)
    srv = subprocess.Popen([sys.executable, SERVEUR, str(port)], env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True)

    def cmd(line):
        out = jget(base + "/cmd", {"line": line})
        r = out["reponses"][0]
        if opts.verbose:
            print("   %-28s %s" % (r["line"], r["answer"][:70]), file=sys.stderr)
        return r

    try:
        # --- le serveur repond, la page est servie -------------------------
        for _ in range(60):
            try:
                http(base + "/tokens", timeout=1)
                break
            except (urllib.error.URLError, ConnectionError, OSError):
                time.sleep(0.1)
        else:
            got = srv.poll() is not None
            print("le serveur d'apercu n'a pas repondu sur %s%s" % (
                base, " (il a rendu la main)" if got else ""), file=sys.stderr)
            return 2

        page, _ = http(base + "/")
        check("GET / sert la page de pilotage",
              b"/session" in page and b"drshot" in page and len(page) > 8000,
              "  (%d octets)" % len(page))
        apps = jget(base + "/apps")
        check("GET /apps annonce le registre complet", len(apps.get("apps", [])) == 23,
              "  (%d entrees, %d icones)" % (len(apps.get("apps", [])), apps.get("icons")))

        # --- demarrer une session a cadre connu ----------------------------
        t0 = time.time()
        st = jget(base + "/session", {"action": "start", "size": "640x400@1", "frame": False})
        check("POST /session démarre drshot --serve",
              st.get("alive") and (st.get("w"), st.get("h")) == (640, 400),
              "  (%dx%d d%.1f, %.0f ms)" % (st.get("w", 0), st.get("h", 0),
                                            st.get("density", 0), (time.time() - t0) * 1000))
        check("POST /session accepte un profil + une echelle",
              jget(base + "/session", {"action": "start", "profile": "tablet", "scale": 0.5}).get("w") == 640)

        cmd("env DROID_TIME=" + TIME)
        cmd("env DROID_DATE=" + DATE)
        cmd("settle 40")           # assez de frames pour finir les animations
        cmd("animate 0")           # une commande = une image, la finale

        # --- une frame, et sa taille ---------------------------------------
        png, hdr = http(base + "/frame")
        dims = png_info(png)
        check("GET /frame renvoie un PNG de la taille du cadre", dims == (640, 400),
              "  (%s, %d octets)" % (dims, len(png)))
        check("l'en-tete de /frame suit le rendu",
              hdr.get("X-Scene") and hdr.get("X-Render-Ms"),
              "  (%s en %s ms)" % (hdr.get("X-Scene"), hdr.get("X-Render-Ms")))

        # --- les gestes du shell -------------------------------------------
        r = cmd("tap 320 200")
        check("un tap est accepte", r["answer"].startswith("OK"), "  (%s)" % r["answer"][:40])

        w, h = 640, 400
        cmd("scene home")
        cmd("drag %d 18 %d 200 6" % (w // 2, w // 2))
        s1 = cmd("state")["answer"]
        cmd("drag %d 200 %d 380 6" % (w // 2, w // 2))
        s2 = cmd("state")["answer"]
        cmd("drag %d 380 %d 120 6" % (w // 2, w // 2))
        s3 = cmd("state")["answer"]
        open_shade = re.search(r"shade=(\d+)", s1)
        open_qs = re.search(r"qs=(\d+)", s2)
        closed = re.search(r"shade=(\d+) qs=(\d+)", s3)
        check("tirer depuis la barre d'etat ouvre le volet",
              bool(open_shade) and int(open_shade.group(1)) > 90,
              "  (%s)" % s1.split(" w=")[-1])
        check("le volet plein, tirer encore donne les reglages rapides",
              bool(open_qs) and int(open_qs.group(1)) > 90,
              "  (%s)" % s2.split(" w=")[-1])
        check("remonter replie tout",
              bool(closed) and closed.group(1) == "0" and closed.group(2) == "0",
              "  (%s)" % s3.split(" w=")[-1])

        before = cmd("state")["answer"]
        bits_before = re.search(r"tiles=(\d+)", before).group(1)
        r = cmd("tile wifi")
        bits_after = re.search(r"tiles=(\d+)", cmd("state")["answer"]).group(1)
        check("une tuile se bascule et l'etat le dit",
              r["answer"].startswith("OK") and bits_before != bits_after,
              "  (%s -> %s)" % (bits_before, bits_after))

        # --- une appli ouverte, fermee par le bouton precedent -------------
        r = cmd("app com.droid.calc")
        a = cmd("state")["answer"]
        check("app <pkg> ouvre l'appli au premier plan",
              " app=com.droid.calc" in a.replace("  ", " ") or "com.droid.calc" in a,
              "  (%s)" % a[:52])
        cmd("back")
        check("back ferme l'appli", "app=com.droid.calc" not in cmd("state")["answer"])

        # --- erreurs dues, pas du silence ---------------------------------
        check("une scene inconnue est refusee", cmd("scene zzz")["answer"].startswith("ERR"))
        check("un paquet inconnu est refuse", cmd("app com.droid.nope")["answer"].startswith("ERR"))
        check("une commande inconnue est refusee", cmd("light 1")["answer"].startswith("ERR"))

        # --- l'image de session est celle du mode capture ------------------
        cmd("scene home")
        cmd("frame")
        sess = cmd("shot /tmp/droid-preview-check.png")
        dig_session = ""
        if os.path.exists("/tmp/droid-preview-check.png"):
            dig_session = hashlib.md5(open("/tmp/droid-preview-check.png", "rb").read()).hexdigest()
        cli = subprocess.run([DRSHOT, "--size", "640x400", "--density", "1", "--scene", "home",
                              "--settle", "40", "--out", "/tmp/droid-preview-cli.png"],
                             cwd=NAT, env=dict(os.environ, DROID_ASSETS=ASSETS,
                                               DROID_TIME=TIME, DROID_DATE=DATE),
                             capture_output=True, text=True)
        dig_cli = ""
        if os.path.exists("/tmp/droid-preview-cli.png"):
            dig_cli = hashlib.md5(open("/tmp/droid-preview-cli.png", "rb").read()).hexdigest()
        check("session et capture rendent le meme pixel",
              bool(dig_session) and dig_session == dig_cli,
              "  (%s vs %s)" % (dig_session[:12], dig_cli[:12]))

        # --- le flux multipart existe --------------------------------------
        raw, hdr = http(base + "/bench?frames=60&profile=tablet&scene=home", timeout=60)
        check("GET /bench rend les mesures de drshot", b"ms" in raw and len(raw) > 40)

        st = jget(base + "/session", {"action": "stop"})
        check("POST /session arrete le processus", not st.get("alive"))
    finally:
        if opts.keep:
            print("serveur laisse sur %s (Ctrl-C pour l'arreter)" % base, file=sys.stderr)
            try:
                srv.wait()
            except KeyboardInterrupt:
                srv.terminate()
        else:
            srv.terminate()
            try:
                srv.wait(timeout=5)
            except subprocess.TimeoutExpired:
                srv.kill()

    print("\n".join(notes))
    print("\npreview-check : %d verifications, %d echec%s"
          % (len(notes), len(echecs), "s" if len(echecs) > 1 else ""))
    if echecs:
        print("en echec : " + ", ".join(echecs), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
