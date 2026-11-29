#!/usr/bin/env python3
"""check-assets.py -- verifie que les ressources CITES par le code existent.

Deux familles de bugs silencieux sont evitees ici :
  * un nom d'icones frappe a la main qui n'est pas dans icons.dri :
    dr_icon_draw() renvoie faux et l'element disparait sans bruit ;
  * un caractere hors du sous-ensemble Roboto : il rend un blanc (ou un
    square) et personne ne s'en apercoit avant la cible.

Le script verifie aussi que generateurs et fichiers generes sont synchronises
(tokens.h / tokens.css / icons.dri / roboto.drp plus recents que leurs sources).
Sortie 1 a la premiere divergence : utilisable en CI et par build.sh --run-tests.
"""
import os, re, sys, glob, subprocess, unicodedata

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAT  = os.path.join(ROOT, "ui-android10", "native")
ICON_RE = re.compile(r'"([a-z0-9_]{2,32})"')
USE_RES = [
    re.compile(r'dr_icon_draw(?:_in|_idx)?\s*\([^,]+,\s*"([a-z0-9_]+)"'),
    re.compile(r'dr_icon_index\s*\(\s*"([a-z0-9_]+)"'),
    re.compile(r'\.icon\s*=\s*"([a-z0-9_]+)"'),
    # tables de tuiles rapides : { "cle", "icone", "Libelle", ... }
    re.compile(r'\{\s*"[a-z_]+",\s*"([a-z0-9_]+)",\s*"[A-ZÉÀÂ]'),
    # table du registre : { "com.x.y", "Libelle", "icone", ... }
    re.compile(r'\{\s*"com\.[a-z0-9_.]+",\s*"[^"]+",\s*"([a-z0-9_]+)"'),
]

def icon_names():
    p = os.path.join(NAT, "assets", "icons.dri")
    names = set()
    with open(p, encoding="utf-8") as f:
        head = f.readline().split()
        assert head and head[0] == "DRI1", "en-tete icons.dri inattendu: %r" % head
        for ln in f:
            if "\t" in ln:
                names.add(ln.split("\t", 1)[0])
        n = int(head[1]) if len(head) > 1 and head[1].isdigit() else -1
    if n != len(names):
        print("  ! icons.dri annonce %d entrees, %d noms trouves" % (n, len(names)))
    return names

def font_chars():
    p = os.path.join(NAT, "assets", "roboto.drp")
    have = set()
    with open(p, encoding="utf-8", errors="replace") as f:
        for ln in f:
            if ln.startswith("G "):
                try: have.add(int(ln.split()[1], 16))
                except (ValueError, IndexError): pass
    return have

def used_icons():
    out = {}
    for f in glob.glob(os.path.join(NAT, "**", "*.c"), recursive=True) + \
             glob.glob(os.path.join(NAT, "**", "*.h"), recursive=True):
        txt = open(f, encoding="utf-8", errors="replace").read()
        for rx in USE_RES:
            for m in rx.finditer(txt):
                out.setdefault(m.group(1), set()).add(os.path.relpath(f, ROOT))
    return out

def used_chars():
    out = {}
    for f in glob.glob(os.path.join(NAT, "**", "*.c"), recursive=True):
        txt = open(f, encoding="utf-8", errors="replace").read()
        # seule la chaine littérale compte : les commentaires ne s'affichent pas
        for m in re.finditer(r'"((?:[^"\\\n]|\\.)*)"', txt):
            for c in set(m.group(1)):
                if ord(c) > 127:
                    out.setdefault(c, set()).add(os.path.relpath(f, ROOT))
    return out

def doc_chars():
    """Les .md installes dans /usr/share/droid/docs sont affiches par Documents
    et par Navigateur : leurs glyphes doivent etre dans le sous-ensemble, sinon
    la documentation de la carte rend des carres."""
    out = {}
    files = [os.path.join(ROOT, "README.md")] + \
            sorted(glob.glob(os.path.join(ROOT, "docs", "*.md")))
    for f in files:
        if not os.path.exists(f): continue
        txt = open(f, encoding="utf-8", errors="replace").read()
        for c in set(txt):
            if ord(c) > 127:
                out.setdefault(c, set()).add(os.path.relpath(f, ROOT))
    return out

def fresh():
    """generateurs et fichiers generes sont-ils d'accord ?"""
    bad = []
    r = subprocess.run([sys.executable, os.path.join(ROOT, "scripts", "gen-tokens.py"), "--check"],
                       cwd=ROOT, capture_output=True, text=True)
    if r.returncode != 0:
        bad.append(("tokens.h/tokens.css", "scripts/gen-tokens.py --check",
                    (r.stdout + r.stderr).strip().splitlines()[-1:][0:1] or ["different"]))
    # toute svg du depot doit etre dans icons.dri (sinon gen-icons.py n'a pas ete relance)
    dri = icon_names()
    svgdir = os.path.join(ROOT, "ui-android10", "icons", "svg")
    missing = [f for f in sorted(os.listdir(svgdir)) if f.endswith(".svg") and f[:-4] not in dri]
    if missing:
        bad.append(("icons.dri", "%d svg non reprises" % len(missing), ", ".join(x[:-4] for x in missing[:6])))
    return bad

def main():
    err = 0
    icons, have = icon_names(), font_chars()
    ui = used_icons()
    miss = {k: v for k, v in ui.items() if k not in icons}
    print("icons.dri : %d icones, %d nom cites par le code" % (len(icons), len(ui)))
    for k in sorted(miss):
        print("  X icon absente de icons.dri : %-22s %s" % (k, ", ".join(sorted(miss[k]))[:110]))
        err = 1
    unused = sorted(icons - set(ui))
    if unused:
        print("  . %d icones vendorees mais jamais citees (ok, surjeu)" % len(unused))
    uc = used_chars()
    bad = {c: v for c, v in uc.items() if ord(c) not in have}
    print("roboto.drp : %d codepoints, %d caracteres non-ASCII utilises" % (len(have), len(uc)))
    for c in sorted(bad):
        print("  X glyphes hors sous-ensemble : %r U+%04X %s  -> %s" % (
            c, ord(c), unicodedata.name(c, "?"), ", ".join(sorted(bad[c]))[:90]))
        err = 1
    dc = doc_chars()
    dmiss = {c: v for c, v in dc.items() if ord(c) not in have}
    print("docs installees : %d caracteres non-ASCII, %d hors sous-ensemble" % (len(dc), len(dmiss)))
    for c in sorted(dmiss):
        print("  X glyphe de documentation absent du sous-ensemble : %r U+%04X %s  -> %s" % (
            c, ord(c), unicodedata.name(c, "?"), ", ".join(sorted(dmiss[c]))[:90]))
        err = 1
    ctrl = [c for c in uc if unicodedata.category(c).startswith("C")]
    for c in ctrl:
        print("  X caractere de controle dans une chaine : %r -> %s" % (c, ", ".join(sorted(uc[c]))[:90]))
        err = 1
    st = fresh()
    for o, s, why in st:
        print("  X %s perime : %s (%s)" % (o, s, why)); err = 1
    print("check-assets:", "ECHEC" if err else "ok")
    return err

if __name__ == "__main__":
    sys.exit(main())
