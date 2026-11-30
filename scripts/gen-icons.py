#!/usr/bin/env python3
"""gen-icons.py -- Material Design Icons (SVG 24px) -> droidicons.dri

Le shell natif ne barque aucun PNG : les icones sont stockees comme donnees de tracé
SVG (grille 24x24) et rastérizées par le meme rastériseur vectoriel que les glyphes.
Avantages : netteté a toutes les densités, ~120 octets/icones, zero dépendance.

Entree : ui-android10/icons/svg/*.svg   (material-design-icons, licence Apache-2.0)
Sortie : ui-android10/native/assets/icons.dri   (format texte DRI1)
"""
import glob, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC  = os.path.join(ROOT, "ui-android10/icons/svg")
OUT  = os.path.join(ROOT, "ui-android10/native/assets/icons.dri")

PATH_RE = re.compile(r"<path\b[^>]*>", re.S)
D_RE    = re.compile(r'\bd\s*=\s*"([^"]*)"')
F_RE    = re.compile(r'\bfill\s*=\s*"([^"]*)"')

def num(x):
    s = "%.1f" % float(x)
    return s.rstrip("0").rstrip(".") if "." in s else s

def shape_to_d(tag):
    """Convertit <circle>/<ellipse>/<rect>/<polygon> en pathData (certains icons Material
    n'utilisent pas <path>). Retourne None si ce n'est pas une forme connue."""
    def at(name, default=None):
        m = re.search(r'\b%s\s*=\s*"([^"]*)"' % name, tag)
        return float(m.group(1)) if m else default
    if tag.startswith("<circle") or "<circle" in tag[:8]:
        cx, cy, r = at("cx", 0), at("cy", 0), at("r", 0)
        return circle_d(cx, cy, r, r)
    if "<ellipse" in tag[:9]:
        return circle_d(at("cx", 0), at("cy", 0), at("rx", 0), at("ry", 0))
    if "<rect" in tag[:6]:
        x, y, w, h = at("x", 0), at("y", 0), at("width", 0), at("height", 0)
        rx = min(at("rx", 0) or 0, w / 2.0)
        if rx <= 0.01:
            return "M%s %s H%s V%s H%s Z" % (num(x), num(y), num(x + w), num(y + h), num(x))
        return rounded_rect_d(x, y, w, h, rx)
    if "<polygon" in tag[:9] or "<polyline" in tag[:11]:
        pts = re.search(r'\bpoints\s*=\s*"([^"]*)"', tag)
        if not pts:
            return None
        v = [float(x) for x in re.split(r"[,\s]+", pts.group(1).strip()) if x]
        d = "M" + " ".join("%s %s" % (num(v[i]), num(v[i + 1])) for i in range(0, len(v) - 1, 2))
        return d + (" Z" if "<polygon" in tag[:9] else "")
    return None

K = 0.5522847498307936  # approx cubique d'un quart de cercle

def circle_d(cx, cy, rx, ry):
    kx, ky = rx * K, ry * K
    r, l, b, t = cx + rx, cx - rx, cy + ry, cy - ry
    return ("M%s %s C%s %s %s %s %s %s C%s %s %s %s %s %s C%s %s %s %s %s %s C%s %s %s %s %s %s Z"
            % (num(r), num(cy), num(r), num(cy + ky), num(cx + kx), num(b), num(cx), num(b),
               num(cx - kx), num(b), num(l), num(cy + ky), num(l), num(cy),
               num(l), num(cy - ky), num(cx - kx), num(t), num(cx), num(t),
               num(cx + kx), num(t), num(r), num(cy - ky), num(r), num(cy)))

def rounded_rect_d(x, y, w, h, r):
    k = r * K
    return ("M%s %s H%s C%s %s %s %s %s %s V%s C%s %s %s %s %s %s H%s C%s %s %s %s %s %s V%s "
            "C%s %s %s %s %s %s Z"
            % (num(x + r), num(y), num(x + w - r),
               num(x + w - r + k), num(y), num(x + w), num(y + r - k), num(x + w), num(y + r),
               num(y + h - r),
               num(x + w), num(y + h - r + k), num(x + w - r + k), num(y + h), num(x + w - r), num(y + h),
               num(x + r),
               num(x + r - k), num(y + h), num(x), num(y + h - r + k), num(x), num(y + h - r),
               num(y + r),
               num(x), num(y + r - k), num(x + r - k), num(y), num(x + r), num(y)))

def tidy(d):
    """Normalise une chaine pathData : espace -> separateurs, nombres compacts."""
    d = re.sub(r"[,\s]+", " ", d.strip())
    # insere un espace avant les signes '−' collés et avant les lettres de commande
    d = re.sub(r"(?<=[0-9])(?=[-+])", " ", d)
    d = re.sub(r"(?=[MLCQSTAVHZmlcqstavhz])\s*", " ", d)
    d = re.sub(r"\s+", " ", d).strip()
    return d

def main():
    if not os.path.isdir(SRC):
        sys.exit("entree absente: %s" % SRC)
    files = sorted(glob.glob(os.path.join(SRC, "*.svg")))
    icons, total = [], 0
    for f in files:
        name = os.path.splitext(os.path.basename(f))[0]
        svg  = open(f, encoding="utf-8").read()
        vb = re.search(r'viewBox\s*=\s*"([^"]+)"', svg)
        vb = [float(x) for x in vb.group(1).split()] if vb else [0, 0, 24, 24]
        subs = []
        tag_re = re.compile(r"<(path|circle|ellipse|rect|polygon|polyline)\b[^>]*/?>", re.S)
        for m in tag_re.finditer(svg):
            tag = m.group(0)
            fill = F_RE.search(tag)
            if fill and fill.group(1).lower() in ("none", "transparent"):
                continue                      # boites englobantes / rectangles vides
            if m.group(1) == "path":
                d = D_RE.search(tag)
                d = d.group(1) if d else ""
                if not d.strip():
                    continue
                d = tidy(d)
            else:
                d = shape_to_d(tag)
                if not d:
                    continue
            if d:
                subs.append(d)
        if not subs:
            print("skip (pas de trace): %s" % name, file=sys.stderr); continue
        icons.append((name, vb[2] / max(vb[0], 1e-9) if False else vb[2], subs))
        total += sum(len(s) for s in subs)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8", newline="\n") as o:
        o.write("DRI1 %d 24\n" % len(icons))
        for name, _vb, subs in icons:
            o.write("%s\t%s\n" % (name, "\x1f".join(subs)))   # 0x1f = separateur de sous-traces
    kb = os.path.getsize(OUT) / 1024.0
    print("%d icones -> %s (%.1f Ko, %.0f o/icones)" % (len(icons), OUT, kb, os.path.getsize(OUT) / max(len(icons), 1)))

if __name__ == "__main__":
    main()
