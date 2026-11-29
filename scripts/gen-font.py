#!/usr/bin/env python3
"""gen-font.py -- prepare Roboto et exporte ses tracés pour le rastériseur C du shell.

Deux productions :
  1. third_party/roboto/Roboto-{Regular,Medium,Bold}.ttf  (instances statiques, sous-ensembles)
     -> installees dans la racine du systeme (/usr/share/fonts/truetype/roboto), Apache-2.0
  2. ui-android10/native/assets/roboto.drp
     -> outlines de glyphes, quadratiques TrueType converties en cubiques (exact),
        en unites/em normalisees a 1000, y vers le haut, origine = baseline.
        Le shell natif les rend avec le MEME rastériseur que les icones :
        pas de FreeType, pas d'atlas bitmap, net a toutes les tailles.

Entree : Roboto[wdth,wght].ttf (police variable) posee par scripts/fetch-roboto.sh
Usage  : scripts/gen-font.py [--force]
Dep    : pip install fonttools
"""
import os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS_OUT = os.path.join(ROOT, "third_party/roboto")
ASSET     = os.path.join(ROOT, "ui-android10/native/assets/roboto.drp")
VARIABIL  = "/tmp/gf/ofl/roboto/Roboto[wdth,wght].ttf"
UPEM      = 1000

try:
    from fontTools.ttLib import TTFont
    from fontTools.varLib.instancer import instantiateVariableFont
    from fontTools.subset import Subsetter, Options
    from fontTools.pens.recordingPen import RecordingPen
    try:
        # DecomposingRecordingPen expande les composants : les lettres
        # accentuees (e + accent) sont des glyphes composes dans Roboto, sans
        # cela elles disparaitraient silencieusement du sous-ensemble.
        from fontTools.pens.recordingPen import DecomposingRecordingPen
    except ImportError:
        DecomposingRecordingPen = RecordingPen
except ImportError:
    sys.exit("fontTools manquant -- pip install fonttools")

WEIGHTS = {"Regular": 400, "Medium": 500, "Bold": 700}
CHARS = sorted(set(
    list(range(0x20, 0x7F)) + list(range(0xA0, 0x180)) +
    [0x192, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026,
     0x2039, 0x203A, 0x20AC, 0x2190, 0x2191, 0x2192, 0x2193, 0x21BB, 0x2212,
     0x2248, 0x2264, 0x2265, 0x25A0, 0x25A1, 0x25CF, 0x2713, 0x2717, 0xFE0F, 0x00AD,
     # maths et ponctuation utilisees par les apps (calculatrice, horloge...)
     0x03BC, 0x03C0, 0x03A3, 0x0394, 0x221A, 0x221E, 0x00B2, 0x00B3, 0x2260, 0x00B1,
     0x00D7, 0x00F7, 0x2044, 0x00BD, 0x2153, 0x00A0, 0x25CC, 0x2009, 0x202F]
))

UPEM_OUT = 1000     # quantifie a l'unite em -> coordonnees entieres (erreur < 0.02 px a 32 px)

def f2(x):
    return "%d" % int(round(x))

def quad2cubic(p0, p1, p2):
    """elevation de degre exacte : la cubique passe par les memes points."""
    return (p0,
            (p0[0] + 2.0 * (p1[0] - p0[0]) / 3.0, p0[1] + 2.0 * (p1[1] - p0[1]) / 3.0),
            (p2[0] + 2.0 * (p1[0] - p2[0]) / 3.0, p2[1] + 2.0 * (p1[1] - p2[1]) / 3.0),
            p2)

def flatten_ops(pen_value):
    """RecordingPen -> liste d'operations canoniques ['M'|'L'|'C', pts...], ['Z']."""
    ops, cur, start = [], (0.0, 0.0), (0.0, 0.0)
    for kind, args in pen_value:
        if kind == "moveTo":
            cur = start = args[0]; ops.append(["M", cur])
        elif kind == "lineTo":
            cur = args[0]; ops.append(["L", cur])
        elif kind == "curveTo":
            p1, p2, p3 = args
            cur = p3; ops.append(["C", p1, p2, p3])
        elif kind == "qCurveTo":
            pts = list(args)
            if pts[-1] is None:                      # contour ferme, dernier = 1er
                pts = pts[:-1] + [start]
            for i, q in enumerate(pts):
                nxt = pts[i + 1] if i + 1 < len(pts) else cur
                if i + 1 == len(pts):                # dernier point = sur la courbe
                    on = nxt
                else:                                # segment "off-curve only" : milieu = sur courbe
                    on = ((q[0] + nxt[0]) / 2.0, (q[1] + nxt[1]) / 2.0)
                a, b, c, d = quad2cubic(cur, q, on)
                ops.append(["C", b, c, d]); cur = d
        elif kind in ("closePath", "endPath"):
            if ops:
                ops.append(["Z"]); cur = start
    return ops

def ops_to_d(ops, sc):
    out = []
    for op in ops:
        k = op[0]
        if k == "M":
            out.append("M%s,%s" % (f2(op[1][0] * sc), f2(-op[1][1] * sc)))
        elif k == "L":
            out.append("L%s,%s" % (f2(op[1][0] * sc), f2(-op[1][1] * sc)))
        elif k == "C":
            out.append("C" + " ".join("%s,%s" % (f2(p[0] * sc), f2(-p[1] * sc)) for p in op[1:4]))
        else:
            out.append("Z")
    return " ".join(out)

def main():
    force = "--force" in sys.argv
    os.makedirs(FONTS_OUT, exist_ok=True)
    os.makedirs(os.path.dirname(ASSET), exist_ok=True)
    if not os.path.exists(VARIABIL):
        sys.exit("police variable absente (%s) -- lancer scripts/fetch-roboto.sh" % VARIABIL)
    charset = "".join(chr(c) for c in CHARS)
    statics = {}
    for name, wght in WEIGHTS.items():
        dst = os.path.join(FONTS_OUT, "Roboto-%s.ttf" % name)
        if force or not os.path.exists(dst):
            f = TTFont(VARIABIL)
            instantiateVariableFont(f, {"wght": wght, "wdth": 100}, inplace=True)
            o = Options(); o.layout_features = ["kern"]; o.name_IDs = [1, 2, 3, 4, 6]
            o.notdef_outline = True; o.recalc_bounds = False; o.drop_tables += ["DSIG"]
            s = Subsetter(options=o); s.populate(text=charset); s.subset(f)
            for tab in ("GSUB", "GPOS", "GDEF"):
                if tab in f:
                    del f[tab]
            f.save(dst)
        statics[name] = dst
        print("ttf %s (%.0f Ko)" % (os.path.relpath(dst, ROOT), os.path.getsize(dst) / 1024))

    lines, n = ["DRP1 %d" % UPEM], 0
    for fname, path in statics.items():
        f = TTFont(path)
        sc = UPEM / float(f["head"].unitsPerEm)
        hhea, os2 = f["hhea"], f["OS/2"]
        asc  = getattr(os2, "sTypoAscender", hhea.ascender)
        desc = getattr(os2, "sTypoDescender", hhea.descender)
        gap  = hhea.lineGap
        cap  = getattr(os2, "sCapHeight", asc)
        xh   = getattr(os2, "sxHeight", asc)
        cmap, gs, hmtx = f.getBestCmap(), f.getGlyphSet(), f["hmtx"]
        lines.append("F %s %d %d %d %d %d %d" % (fname, UPEM, round(asc * sc), round(desc * sc),
                                                  round(gap * sc), round(cap * sc), round(xh * sc)))
        for c in CHARS:
            g = cmap.get(c)
            if not g:
                continue
            adv = round(hmtx[g][0] * sc)
            pen = DecomposingRecordingPen(gs)
            try:
                gs[g].draw(pen)
            except Exception:
                continue
            d = ops_to_d(flatten_ops(pen.value), sc)
            if not d:
                continue
            lines.append("G %04X %d %s" % (c, adv, d))
            n += 1
    with open(ASSET, "w", encoding="utf-8", newline="\n") as o:
        o.write("\n".join(lines) + "\n")
    print("drp %s -- %d glyphes, %.0f Ko" % (os.path.relpath(ASSET, ROOT), n, os.path.getsize(ASSET) / 1024))

if __name__ == "__main__":
    main()
