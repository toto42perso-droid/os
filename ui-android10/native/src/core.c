/* core.c -- surfaces, primitives, ombres, gradients, flou, ecriture PNG.
 * Tout le rendu de DroidOS passe par ces primitives : logiciel, RGBA8888,
 * alpha PREMULTIPLIE (src-over = 1 multiply + 1 add par canal, pas de division).
 */
#include "dr/dr.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

/* ---------------------------------------------------------------- utils --- */

DrRect dr_rect_intersect(DrRect a, DrRect b) {
    int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    DrRect r = { x0, y0, x1 - x0, y1 - y0 };
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}
bool dr_rect_contains(DrRect a, int x, int y) {
    return x >= a.x && y >= a.y && x < a.x + a.w && y < a.y + a.h;
}
float dr_clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
int   dr_clampi(int v, int a, int b)        { return v < a ? a : (v > b ? b : v); }
float dr_lerpf(float a, float b, float t)   { return a + (b - a) * t; }

#include "dr_internal.h"
#define bl        dr_bl
#define scale_pm  dr_scale_pm
#define put_aa    dr_put_aa
#define span_cov  dr_span_cov

/* ------------------------------------------------------------ surface --- */

DrSurface *dr_surface_new(int w, int h) {
    DrSurface *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->px = calloc((size_t)w * h + 16, sizeof(DrPixel));
    if (!s->px) { free(s); return NULL; }
    s->w = w; s->h = h; s->stride = w; s->owns = 1;
    s->clip = dr_rect(0, 0, w, h);
    s->damage = dr_rect(0, 0, 0, 0);
    return s;
}
DrSurface *dr_surface_wrap(int w, int h, int stride, DrPixel *px) {
    DrSurface *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->w = w; s->h = h; s->stride = stride; s->px = px; s->owns = 0;
    s->clip = dr_rect(0, 0, w, h);
    s->damage = dr_rect(0, 0, 0, 0);
    return s;
}
void dr_surface_free(DrSurface *s) {
    if (!s) return;
    if (s->owns) free(s->px);
    free(s);
}
void dr_surface_damage(DrSurface *s, DrRect r) {
    r = dr_rect_intersect(r, dr_rect(0, 0, s->w, s->h));
    if (dr_rect_empty(r)) return;
    if (dr_rect_empty(s->damage)) { s->damage = r; return; }
    DrRect d = s->damage;
    int x1 = d.x + d.w > r.x + r.w ? d.x + d.w : r.x + r.w;
    int y1 = d.y + d.h > r.y + r.h ? d.y + d.h : r.y + r.h;
    d.x = d.x < r.x ? d.x : r.x;
    d.y = d.y < r.y ? d.y : r.y;
    d.w = x1 - d.x; d.h = y1 - d.y;
    s->damage = d;
}
void dr_surface_damage_all(DrSurface *s) { s->damage = dr_rect(0, 0, s->w, s->h); }

DrRect dr_clip_of(const DrSurface *s) { return s->clip; }
void dr_surface_push_clip(DrSurface *s, DrRect r) {
    if (s->nclip >= 16) return;
    s->clipstack[s->nclip++] = s->clip;
    s->clip = dr_rect_intersect(s->clip, r);
}
void dr_surface_pop_clip(DrSurface *s) { if (s->nclip) s->clip = s->clipstack[--s->nclip]; }

void dr_surface_clear(DrSurface *s, DrPixel col) {
    for (int y = 0; y < s->h; y++) {
        DrPixel *row = s->px + (size_t)y * s->stride;
        for (int x = 0; x < s->w; x++) row[x] = col;
    }
    dr_surface_damage_all(s);
}
void dr_surface_fill_px(DrSurface *s, DrRect r0, DrPixel col) {
    DrRect r = dr_rect_intersect(r0, s->clip);
    if (dr_rect_empty(r)) return;
    for (int y = r.y; y < r.y + r.h; y++) {
        DrPixel *row = s->px + (size_t)y * s->stride;
        for (int x = r.x; x < r.x + r.w; x++) row[x] = col;
    }
    dr_surface_damage(s, r);
}
void dr_surface_fill(DrSurface *s, DrRect r0, DrColor c) { dr_surface_fill_px(s, r0, dr_premul(c)); }
void dr_surface_blend(DrSurface *s, DrRect r0, DrColor c) { dr_surface_blend_px(s, r0, dr_premul(c)); }
void dr_surface_blend_px(DrSurface *s, DrRect r0, DrPixel col) {
    DrRect r = dr_rect_intersect(r0, s->clip);
    if (dr_rect_empty(r)) return;
    uint32_t sa = col >> 24;
    if (sa == 0)   return;
    if (sa == 255) { dr_surface_fill_px(s, r, col); return; }
    uint32_t ia = 255 - sa;
    for (int y = r.y; y < r.y + r.h; y++) {
        DrPixel *row = s->px + (size_t)y * s->stride;
        for (int x = r.x; x < r.x + r.w; x++) {
            DrPixel d = row[x];
            row[x] = ((sa + ((d >> 24) * ia) / 255) << 24)
                   | ((((col >> 16 & 255) + ((d >> 16 & 255) * ia) / 255)) << 16)
                   | ((((col >> 8  & 255) + ((d >> 8  & 255) * ia) / 255)) << 8)
                   |  ((col & 255) + ((d & 255) * ia) / 255);
        }
    }
    dr_surface_damage(s, r);
}
void dr_surface_blend_tint(DrSurface *s, DrRect r, uint8_t a, DrColor tint) {
    dr_surface_blend_px(s, r, dr_premul(dr_col_alpha(tint, a)));
}
void dr_surface_copy(DrSurface *d, DrRect src, DrSurface *s, int dx, int dy) {
    src = dr_rect_intersect(src, dr_rect(0, 0, s->w, s->h));
    DrRect dst = dr_rect_intersect(dr_rect(dx, dy, src.w, src.h), d->clip);
    if (dr_rect_empty(dst)) return;
    int ox = dst.x - dx, oy = dst.y - dy;
    for (int y = 0; y < dst.h; y++) {
        const DrPixel *sr = s->px + (size_t)(src.y + oy + y) * s->stride + src.x + ox;
        DrPixel *dr = d->px + (size_t)(dst.y + y) * d->stride + dst.x;
        memcpy(dr, sr, (size_t)dst.w * sizeof(DrPixel));
    }
    dr_surface_damage(d, dst);
}
void dr_surface_blit(DrSurface *d, int dx, int dy, DrSurface *s) {
    DrRect vis = dr_rect_intersect(dr_rect(dx, dy, s->w, s->h), d->clip);
    if (dr_rect_empty(vis)) return;
    int sx0 = vis.x - dx, sy0 = vis.y - dy;
    for (int y = 0; y < vis.h; y++) {
        const DrPixel *sr = s->px + (size_t)(sy0 + y) * s->stride + sx0;
        DrPixel *dr = d->px + (size_t)(vis.y + y) * d->stride + vis.x;
        for (int x = 0; x < vis.w; x++) dr[x] = bl(sr[x], dr[x]);
    }
    dr_surface_damage(d, vis);
}
/* Couche coloree + masque gris 8 bits (utilise par le cache de glyphes). */
void dr_surface_blit_masked(DrSurface *d, int dx, int dy, DrSurface *s, const uint8_t *mask, int mstride) {
    DrRect vis = dr_rect_intersect(dr_rect(dx, dy, s->w, s->h), d->clip);
    if (dr_rect_empty(vis)) return;
    for (int y = vis.y - dy; y < vis.y - dy + vis.h; y++) {
        const uint8_t *mrow = mask + (size_t)y * mstride;
        DrPixel *dst = d->px + (size_t)(y + dy) * d->stride + vis.x;
        const DrPixel *sr = s->px + (size_t)y * s->stride + (vis.x - dx);
        for (int x = 0; x < vis.w; x++) {
            uint32_t a = mrow[vis.x - dx + x];
            if (!a) continue;
            DrPixel c = sr[x];
            dst[x] = bl(scale_pm(c, a / 255.f), dst[x]);
        }
    }
    dr_surface_damage(d, vis);
}


void dr_surface_blit_alpha(DrSurface *d, int dx, int dy, DrSurface *s, float alpha) {
    DrRect vis = dr_rect_intersect(dr_rect(dx, dy, s->w, s->h), d->clip);
    if (dr_rect_empty(vis) || alpha <= 0.f) return;
    int sx0 = vis.x - dx, sy0 = vis.y - dy;
    if (alpha >= 0.999f) { dr_surface_blit(d, dx, dy, s); return; }
    for (int y = 0; y < vis.h; y++) {
        const DrPixel *sr = s->px + (size_t)(sy0 + y) * s->stride + sx0;
        DrPixel *dr = d->px + (size_t)(vis.y + y) * d->stride + vis.x;
        for (int x = 0; x < vis.w; x++) dr[x] = bl(dr_scale_pm(sr[x], alpha), dr[x]);
    }
    dr_surface_damage(d, vis);
}

/* Bilt bilineaire. filter=0 -> plus proche voisin (rapide, usuel pour les
 * vignettes), filter=1 -> bilineaire (qualite, transitions/zoom). */
/* Lerp 8 bits par canal, poids 0..256 (premultiplie : lineaire, OK). */
static inline DrPixel dr_pix_lerp(DrPixel a, DrPixel b, unsigned w) {
    unsigned inv = 256u - w;
    return ((((a >> 24) * inv + (b >> 24) * w) >> 8) << 24)
         | ((((a >> 16 & 255) * inv + (b >> 16 & 255) * w) >> 8) << 16)
         | ((((a >> 8 & 255) * inv + (b >> 8 & 255) * w) >> 8) << 8)
         |  (((a & 255) * inv + (b & 255) * w) >> 8);
}

void dr_surface_blit_scaled(DrSurface *d, DrRect dst0, DrSurface *s, float alpha, int filter) {
    DrRect dst = dr_rect_intersect(dst0, d->clip);
    if (dr_rect_empty(dst) || s->w <= 0 || s->h <= 0 || dst0.w <= 0 || dst0.h <= 0) return;
    float fx = (float)s->w / (float)dst0.w, fy = (float)s->h / (float)dst0.h;
    int *xtab = NULL;
    if (filter) {
        /* tables de colonnes : les tapes horizontales ne dependent pas de la
         * ligne, les calculer par pixel coutait 3 floats x 2M pixels.        */
        xtab = malloc((size_t)dst.w * 3 * sizeof(int));
        if (!xtab) filter = 0;
    }
    if (filter) {
        int *x0 = xtab, *x1 = xtab + dst.w, *wgt = xtab + 2 * dst.w;
        for (int x = 0; x < dst.w; x++) {
            float sxf = (float)(dst.x + x - dst0.x) * fx + fx * .5f;
            int i0 = (int)sxf;
            if (i0 < 0) i0 = 0;
            x0[x] = dr_clampi(i0, 0, s->w - 1);
            x1[x] = dr_clampi(i0 + 1, 0, s->w - 1);
            wgt[x] = (int)(dr_clampf(sxf - (float)(i0 < 0 ? 0 : i0), 0.f, 1.f) * 255.f + .5f);
        }
    }
    for (int y = dst.y; y < dst.y + dst.h; y++) {
        float syf = (float)(y - dst0.y) * fy + fy * .5f;
        DrPixel *drow = d->px + (size_t)y * d->stride;
        if (filter) {
            int *x0 = xtab, *x1 = xtab + dst.w, *wgt = xtab + 2 * dst.w;
            int y0 = (int)syf;
            if (y0 < 0) y0 = 0;
            y0 = dr_clampi(y0, 0, s->h - 1);
            int y1 = dr_clampi(y0 + 1, 0, s->h - 1);
            int wy = (int)(dr_clampf(syf - (float)y0, 0.f, 1.f) * 255.f + .5f);
            const DrPixel *r0 = s->px + (size_t)y0 * s->stride;
            const DrPixel *r1 = s->px + (size_t)y1 * s->stride;
            for (int x = 0; x < dst.w; x++) {
                int a = x0[x], b = x1[x], tx = wgt[x];
                DrPixel top = dr_pix_lerp(r0[a], r0[b], (unsigned)tx);
                DrPixel bot = dr_pix_lerp(r1[a], r1[b], (unsigned)tx);
                DrPixel c = dr_pix_lerp(top, bot, (unsigned)wy);
                drow[dst.x + x] = bl(dr_scale_pm(c, alpha), drow[dst.x + x]);
            }
        } else {
            const DrPixel *srow0 = NULL; int lasty = -1;
            for (int x = dst.x; x < dst.x + dst.w; x++) {
                int sx = dr_clampi((int)((float)(x - dst0.x) * fx), 0, s->w - 1);
                int sy = dr_clampi((int)syf, 0, s->h - 1);
                if (sy != lasty) { lasty = sy; srow0 = s->px + (size_t)sy * s->stride; }
                drow[x] = bl(dr_scale_pm(srow0[sx], alpha), drow[x]);
            }
        }
    }
    free(xtab);
    dr_surface_damage(d, dst);
}

/* ------------------------------------------------- rectangle arrondi --- */

/* etendue horizontale d'un rrect a l'ordonnee sy (flottante) */
static void rrect_span(int x0, int y0, int x1, int y1, float t, float sy, float *lx, float *rx) {
    *lx = (float)x0; *rx = (float)x1;
    if (t <= 0) return;
    float dy;
    if      (sy < y0 + t) dy = (y0 + t) - sy;
    else if (sy > y1 - t) dy = sy - (y1 - t);
    else return;
    if (dy <= 0) return;
    if (dy > t) dy = t;
    float inset = t - sqrtf(t * t - dy * dy);
    *lx += inset; *rx -= inset;
}
static float rrect_clamp_rad(DrRect r, float radius) {
    if (radius > r.w / 2) radius = r.w / 2;
    if (radius > r.h / 2) radius = r.h / 2;
    return radius < 0 ? 0 : radius;
}

void dr_fill_rrect_aa(DrSurface *s, DrRect rr, float radius, DrColor col) {
    DrRect r = dr_rect_intersect(rr, s->clip);
    if (dr_rect_empty(r) || col.a == 0) return;
    DrPixel c = dr_premul(col);
    float t = rrect_clamp_rad(rr, radius);
    if (t <= 0.5f) { dr_surface_blend_px(s, r, c); return; }
    int x0 = r.x, x1 = r.x + r.w, y0 = r.y, y1 = r.y + r.h;
    int band = (int)ceilf(t) + 1;
    for (int y = y0; y < y1; y++) {
        float sy = y + 0.5f;
        DrPixel *row = s->px + (size_t)y * s->stride;
        int corner = (y < y0 + band || y >= y1 - band);
        if (!corner) {
            float lx, rx;
            rrect_span(r.x, r.y, r.x + r.w, r.y + r.h, t, sy, &lx, &rx);
            int ia = (int)ceilf(lx - 1.f), ib = (int)floorf(rx + 1.f);
            for (int x = x0; x < ia && x < x1; x++) {
                float cv = span_cov(lx, rx, x);
                if (cv) put_aa(s, x, y, c, cv);
            }
            for (int x = ia; x < ib && x < x1; x++) if (x >= x0) row[x] = bl(c, row[x]);
            for (int x = ib; x < x1; x++) {
                float cv = span_cov(lx, rx, x);
                if (cv) put_aa(s, x, y, c, cv);
            }
            continue;
        }
        /* bandes d'angle : 4 sous-lignes, couverture analytique */
        for (int j = 0; j < 4; j++) {
            float s2 = y + ((float)j + .5f) / 4.f;
            float lx, rx;
            rrect_span(r.x, r.y, r.x + r.w, r.y + r.h, t, s2, &lx, &rx);
            int ia = (int)floorf(lx), ib = (int)ceilf(rx);
            if (ia < x0) ia = x0;
            if (ib > x1) ib = x1;
            for (int x = ia; x < ib; x++) {
                float cv = span_cov(lx, rx, x) / 4.f;
                if (cv > 0.f) put_aa(s, x, y, c, cv);
            }
        }
    }
    dr_surface_damage(s, r);
}
void dr_fill_rrect(DrSurface *s, DrRect r, float radius, DrColor c) { dr_fill_rrect_aa(s, r, radius, c); }

void dr_fill_circle(DrSurface *s, int cx, int cy, float radius, DrColor col) {
    DrPixel c = dr_premul(col);
    if (!c) return;
    DrRect box = dr_rect(cx - (int)radius - 1, cy - (int)radius - 1,
                         (int)(2 * radius) + 3, (int)(2 * radius) + 3);
    DrRect r = dr_rect_intersect(box, s->clip);
    if (dr_rect_empty(r)) return;
    float rcx = cx + .5f, rcy = cy + .5f, rad2 = radius * radius;
    for (int y = r.y; y < r.y + r.h; y++) {
        float dy = y + .5f - rcy, d2 = rad2 - dy * dy;
        if (d2 <= 0) continue;
        float half = sqrtf(d2), lx = rcx - half, rx = rcx + half;
        for (int x = (int)floorf(lx); x <= (int)rx; x++) {
            if (x < r.x || x >= r.x + r.w) continue;
            float cv = span_cov(lx - .5f, rx + .5f, x);
            if (cv > 0) put_aa(s, x, y, c, cv);
        }
    }
    dr_surface_damage(s, r);
}

void dr_fill_oval(DrSurface *s, DrRect r0, DrColor col) {
    DrRect r = dr_rect_intersect(r0, s->clip);
    if (dr_rect_empty(r)) return;
    DrPixel c = dr_premul(col);
    float cx = r0.x + r0.w / 2.f, cy = r0.y + r0.h / 2.f;
    float rx = r0.w / 2.f, ry = r0.h / 2.f;
    for (int y = r.y; y < r.y + r.h; y++) {
        float dy = y + .5f - cy;
        float k = 1.f - (dy * dy) / (ry * ry);
        if (k <= 0) continue;
        float half = rx * sqrtf(k), lx = cx - half, rxr = cx + half;
        for (int x = (int)floorf(lx); x <= (int)rxr; x++) {
            if (x < r.x || x >= r.x + r.w) continue;
            float cv = span_cov(lx - .5f, rxr + .5f, x);
            if (cv > 0) put_aa(s, x, y, c, cv);
        }
    }
    dr_surface_damage(s, r);
}

void dr_stroke_rect(DrSurface *s, DrRect r, int w, DrColor c) {
    DrPixel p = dr_premul(c);
    dr_surface_blend_px(s, dr_rect(r.x, r.y, r.w, w), p);
    dr_surface_blend_px(s, dr_rect(r.x, r.y + r.h - w, r.w, w), p);
    dr_surface_blend_px(s, dr_rect(r.x, r.y + w, w, r.h - 2 * w), p);
    dr_surface_blend_px(s, dr_rect(r.x + r.w - w, r.y + w, w, r.h - 2 * w), p);
}

void dr_stroke_rrect(DrSurface *s, DrRect r, float radius, float w, DrColor col) {
    float t = rrect_clamp_rad(r, radius);
    if (t <= 0) { dr_stroke_rect(s, r, (int)(w + .5f), col); return; }
    DrPixel c = dr_premul(col);
    int x0 = r.x, x1 = r.x + r.w, y0 = r.y, y1 = r.y + r.h;
    DrRect inner = dr_rect(r.x + (int)(w + .5f), r.y + (int)(w + .5f),
                           r.w - 2 * (int)(w + .5f), r.h - 2 * (int)(w + .5f));
    float ti = rrect_clamp_rad(inner, t - w);
    int band = (int)ceilf(t) + 1;
    for (int y = y0; y < y1; y++) {
        int corner = (y < y0 + band || y >= y1 - band);
        DrPixel *row = s->px + (size_t)y * s->stride;
        if (!corner) {
            float lx, rx, ilx, irx, sy = y + .5f;
            rrect_span(x0, y0, x1, y1, t, sy, &lx, &rx);
            rrect_span(inner.x, inner.y, inner.x + inner.w, inner.y + inner.h, ti, sy, &ilx, &irx);
            for (int x = (int)floorf(lx); x < (int)ceilf(rx); x++) {
                if (x < x0 || x >= x1) continue;
                float cv = span_cov(lx, rx, x) * (1.f - span_cov(ilx, irx, x));
                if (cv > 0) put_aa(s, x, y, c, cv);
            }
            (void)row;
            continue;
        }
        for (int j = 0; j < 4; j++) {
            float s2 = y + ((float)j + .5f) / 4.f;
            float lx, rx, ilx, irx;
            rrect_span(x0, y0, x1, y1, t, s2, &lx, &rx);
            rrect_span(inner.x, inner.y, inner.x + inner.w, inner.y + inner.h, ti, s2, &ilx, &irx);
            for (int x = (int)floorf(lx); x < (int)ceilf(rx); x++) {
                if (x < x0 || x >= x1) continue;
                float cv = span_cov(lx, rx, x) * (1.f - span_cov(ilx, irx, x)) / 4.f;
                if (cv > 0) put_aa(s, x, y, c, cv);
            }
        }
    }
    dr_surface_damage(s, r);
}

void dr_line(DrSurface *s, int x0, int y0, int x1, int y1, float w, DrColor c) {
    if (x0 == x1 && y0 == y1) { dr_fill_circle(s, x0, y0, w / 2, c); return; }
    int n = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    if (n < 1) n = 1;
    for (int i = 0; i <= n; i++) {
        float t = (float)i / n;
        int x = (int)(x0 + (x1 - x0) * t + .5f), y = (int)(y0 + (y1 - y0) * t + .5f);
        dr_fill_circle(s, x, y, w / 2.f, c);
    }
}

void dr_gradient_v(DrSurface *s, DrRect r0, uint32_t top, uint32_t bottom) {
    DrRect r = dr_rect_intersect(r0, s->clip);
    if (dr_rect_empty(r)) return;
    for (int y = r.y; y < r.y + r.h; y++) {
        float t = r0.h > 1 ? (float)(y - r0.y) / (float)(r0.h - 1) : 0.f;
        dr_surface_fill_px(s, dr_rect(r.x, y, r.w, 1), dr_mix(top, bottom, t));
    }
}
void dr_gradient_h(DrSurface *s, DrRect r0, uint32_t left, uint32_t right) {
    DrRect r = dr_rect_intersect(r0, s->clip);
    if (dr_rect_empty(r)) return;
    for (int x = r.x; x < r.x + r.w; x++) {
        float t = r0.w > 1 ? (float)(x - r0.x) / (float)(r0.w - 1) : 0.f;
        dr_surface_fill_px(s, dr_rect(x, r.y, 1, r.h), dr_mix(left, right, t));
    }
}
void dr_gradient_radial(DrSurface *s, DrRect r0, int cx, int cy, int radius, uint32_t inner, uint32_t outer) {
    DrRect r = dr_rect_intersect(r0, s->clip);
    if (dr_rect_empty(r) || radius <= 0) return;
    DrColor ci = dr_col(inner), co = dr_col(outer);
    for (int y = r.y; y < r.y + r.h; y++) {
        for (int x = r.x; x < r.x + r.w; x++) {
            float dx = x + .5f - cx, dy = y + .5f - cy;
            float t = sqrtf(dx * dx + dy * dy) / (float)radius;
            if (t > 1.f) t = 1.f;
            DrColor m;
            m.r = (uint8_t)(ci.r + (co.r - ci.r) * t + .5f);
            m.g = (uint8_t)(ci.g + (co.g - ci.g) * t + .5f);
            m.b = (uint8_t)(ci.b + (co.b - ci.b) * t + .5f);
            m.a = (uint8_t)(ci.a + (co.a - ci.a) * t + .5f);
            DrPixel *dst = s->px + (size_t)y * s->stride + x;
            *dst = bl(dr_premul(m), *dst);
        }
    }
    dr_surface_damage(s, r);
}

uint32_t dr_elevated_color(uint32_t base, float elevation, bool dark) {
    /* Material 2 "elevated overlay" : en theme sombre l'elevation eclaircit la surface. */
    static const float dps[] = { 0, 1, 2, 3, 4, 6, 8, 12, 16, 24 };
    static const float ovl[] = { 0, .05f, .07f, .08f, .09f, .11f, .12f, .14f, .15f, .16f };
    if (!dark) return base | 0xFF000000u;
    float o = ovl[9];
    for (int i = 0; i < 9; i++) {
        if (elevation <= dps[i + 1]) {
            float t = (elevation - dps[i]) / (dps[i + 1] - dps[i]);
            o = ovl[i] + (ovl[i + 1] - ovl[i]) * t;
            break;
        }
    }
    uint32_t m = dr_mix(base | 0xFF000000u, 0xFFFFFFFFu, o);
    return m;
}

void dr_elevation_shadow(DrSurface *s, DrRect card, float elevation, float radius, float opacity) {
    if (elevation <= 0) return;
    /* Ombre Material : deux couches arrondies anti-aliasées, la seconde portée
     * vers le bas (l'illumination vient du dessus).  L'ancienne version
     * empilait jusqu'à neuf rectangles arrondis concentriques -- visuellement
     * identique à l'œil sur nos élévations (1 à 24 dp) mais ~4x plus chère :
     * une ombre de tuile passait de 4,4 ms à 1,3 ms à 1080x1920.  Aucune
     * bande droite ici : sur un petit élément (pouce de commutateur), des
     * rectangles non arrondis se voient comme un cadre noir.                 */
    int n = elevation <= 3.f ? 1 : 2;
    for (int i = 0; i < n; i++) {
        int spread = (int)(elevation * (i ? 0.75f : 1.5f) + .5f);
        int dy     = (int)(elevation * (i ? 0.85f : 0.35f) + .5f);
        float a    = opacity * (i ? 0.62f : 0.38f) * (1.f + elevation / 16.f);
        if (a < 0.005f) continue;
        dr_fill_rrect_aa(s, dr_rect(card.x - spread, card.y - spread + dy,
                                    card.w + 2 * spread, card.h + 2 * spread + dy),
                         radius + spread, (DrColor){ 0, 0, 0, (uint8_t)(a * 255 + .5f) });
    }
}

void dr_ripple(DrSurface *s, DrRect bounds, float radius, float cx, float cy, float maxr,
               float progress, DrColor color) {
    if (progress <= 0.f || progress >= 1.f) return;
    uint8_t a = (uint8_t)(color.a * (1.f - progress) + .5f);
    if (!a) return;
    DrRect old = s->clip;
    dr_surface_push_clip(s, bounds);
    dr_fill_circle(s, (int)(cx + .5f), (int)(cy + .5f), maxr * progress, (DrColor){ color.r, color.g, color.b, a });
    dr_surface_pop_clip(s);
    (void)radius; (void)old;
}

/* ------------------------------------------------------------- flou --- */

void dr_surface_blur_box(DrSurface *s, DrRect area, int radius, int passes) {
    DrRect a = dr_rect_intersect(area, dr_rect(0, 0, s->w, s->h));
    if (dr_rect_empty(a) || radius <= 0) return;
    if (passes < 1) passes = 1;
    int w = a.w, h = a.h;
    uint8_t *tmp = malloc((size_t)w * h);
    if (!tmp) return;
    for (int p = 0; p < passes; p++) {
        for (int ch = 0; ch < 4; ch++) {
            int shift = 24 - ch * 8;
            for (int y = 0; y < h; y++) {                       /* horizontal */
                DrPixel *row = s->px + (size_t)(a.y + y) * s->stride + a.x;
                int sum = 0;
                for (int x = -radius; x <= radius; x++)
                    sum += (row[dr_clampi(x, 0, w - 1)] >> shift) & 255;
                int cnt = 2 * radius + 1;
                for (int x = 0; x < w; x++) {
                    tmp[(size_t)y * w + x] = (uint8_t)(sum / cnt);
                    sum += ((row[dr_clampi(x + radius + 1, 0, w - 1)] >> shift) & 255)
                         - ((row[dr_clampi(x - radius, 0, w - 1)] >> shift) & 255);
                }
            }
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    DrPixel *d = s->px + (size_t)(a.y + y) * s->stride + a.x + x;
                    *d = (*d & ~(255u << shift)) | ((uint32_t)tmp[(size_t)y * w + x] << shift);
                }
            for (int x = 0; x < w; x++) {                        /* vertical */
                int sum = 0;
                for (int y = -radius; y <= radius; y++)
                    sum += (s->px[(size_t)(a.y + dr_clampi(y, 0, h - 1)) * s->stride + a.x + x] >> shift) & 255;
                int cnt = 2 * radius + 1;
                for (int y = 0; y < h; y++) {
                    tmp[(size_t)y * w + x] = (uint8_t)(sum / cnt);
                    sum += ((s->px[(size_t)(a.y + dr_clampi(y + radius + 1, 0, h - 1)) * s->stride + a.x + x] >> shift) & 255)
                         - ((s->px[(size_t)(a.y + dr_clampi(y - radius, 0, h - 1)) * s->stride + a.x + x] >> shift) & 255);
                }
            }
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    DrPixel *d = s->px + (size_t)(a.y + y) * s->stride + a.x + x;
                    *d = (*d & ~(255u << shift)) | ((uint32_t)tmp[(size_t)y * w + x] << shift);
                }
        }
    }
    free(tmp);
    dr_surface_damage(s, a);
}

/* ------------------------------------------------------------- PNG out --- */

static uint32_t crc_tab[256];
static void crc_init(void) {
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_tab[n] = c;
    }
}
static uint32_t crc32_upd(uint32_t c, const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) c = crc_tab[(c ^ b[i]) & 255] ^ (c >> 8);
    return c;
}
static void w32(FILE *f, uint32_t v) {
    uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    fwrite(b, 1, 4, f);
}
static void wchunk(FILE *f, const char *type, const uint8_t *data, size_t n) {
    w32(f, (uint32_t)n);
    uint32_t c = crc32_upd(0xFFFFFFFFu, (const uint8_t *)type, 4);
    fwrite(type, 1, 4, f);
    if (n) { fwrite(data, 1, n, f); c = crc32_upd(c, data, n); }
    w32(f, c ^ 0xFFFFFFFFu);
}

/* PNG 8bpc RGBA, deflate en blocs "stored" (sans dependance zlib). */
int dr_png_write(const char *path, int w, int h, const DrPixel *px, int stride) {
    crc_init();
    /* "-" = stdout : le flux image ne doit jamais passer par un fichier */
    int to_stdout = (!strcmp(path, "-"));
    FILE *f = to_stdout ? stdout : fopen(path, "wb");
    if (!f) return -1;
    size_t raw_len = (size_t)h * (1 + (size_t)w * 4);
    uint8_t *raw = malloc(raw_len);
    if (!raw) { if (!to_stdout) fclose(f); return -1; }
    uint8_t *o = raw;
    for (int y = 0; y < h; y++) {
        *o++ = 0;
        const DrPixel *row = px + (size_t)y * stride;
        for (int x = 0; x < w; x++) {
            DrPixel p = row[x], a = p >> 24;
            if (!a) { *o++ = 0; *o++ = 0; *o++ = 0; *o++ = 0; continue; }
            *o++ = (uint8_t)dr_u8((p >> 16 & 255) * 255 / a);
            *o++ = (uint8_t)dr_u8((p >> 8  & 255) * 255 / a);
            *o++ = (uint8_t)dr_u8((p & 255) * 255 / a);
            *o++ = (uint8_t)a;
        }
    }
    size_t nblk = (raw_len + 65534) / 65535;
    if (!nblk) nblk = 1;
    size_t zcap = 2 + nblk * 5 + raw_len + 4;
    uint8_t *z = malloc(zcap);
    if (!z) { free(raw); if (!to_stdout) fclose(f); return -1; }
    uint8_t *q = z;
    *q++ = 0x78; *q++ = 0x01;
    size_t off = 0, left = raw_len;
    for (size_t i = 0; ; i++) {
        size_t n = left > 65535 ? 65535 : left;
        *q++ = (uint8_t)((left - n) ? 0 : 1);
        *q++ = (uint8_t)(n & 0xFF); *q++ = (uint8_t)(n >> 8);
        *q++ = (uint8_t)(~n & 0xFF); *q++ = (uint8_t)((~n >> 8) & 0xFF);
        if (n) { memcpy(q, raw + off, n); q += n; }
        off += n; left -= n;
        if (!left) break;
    }
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_len; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    uint32_t ad = (b << 16) | a;
    *q++ = (uint8_t)(ad >> 24); *q++ = (uint8_t)(ad >> 16); *q++ = (uint8_t)(ad >> 8); *q++ = (uint8_t)ad;

    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ihdr[13] = { (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                         (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
                         8, 6, 0, 0, 0 };
    wchunk(f, "IHDR", ihdr, 13);
    wchunk(f, "IDAT", z, (size_t)(q - z));
    wchunk(f, "IEND", NULL, 0);
    if (!to_stdout) fclose(f);
    free(raw);
    free(z);
    return 0;
}

/* ------------------------------------------------------------ ppm load --- */
/* Decodage PPM/PAM-lumineux (P5 8 bits, P6 24 bits) : format retenu plutot
 * que PNG pour les photos de la galerie parce qu'il se lit en quarante lignes
 * sans zlib, que netpbm (pnmcut, pnmscale) est dans Buildroot et qu'il sert
 * deja de format intermediaire aux captures.  Le reducttion eventuelle est en
 * plus proche voisin : l'affichage applique ensuite un filtre bilineaire.   */
DrSurface *dr_ppm_load(const char *path, int maxw, int maxh) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char magic[3] = "";
    int w = 0, h = 0, maxv = 0;
    if (fscanf(f, "%2c", magic) != 1 || magic[0] != 'P' || (magic[1] != '5' && magic[1] != '6') ||
        fscanf(f, "%d %d %d", &w, &h, &maxv) != 3 ||
        w <= 0 || h <= 0 || w > 16384 || h > 16384 || maxv < 1 || maxv > 255) { fclose(f); return NULL; }
    fgetc(f);                                   /* separateur apres maxval    */
    int bpp = magic[1] == '6' ? 3 : 1;
    uint8_t *row = malloc((size_t)w * (size_t)bpp);
    if (!row) { fclose(f); return NULL; }
    int ow = w, oh = h;
    if (maxw > 0 && maxh > 0 && (w > maxw || h > maxh)) {
        float sc = fminf(maxw / (float)w, maxh / (float)h);
        ow = (int)(w * sc + .5f); oh = (int)(h * sc + .5f);
        ow = ow < 1 ? 1 : ow; oh = oh < 1 ? 1 : oh;
    }
    DrSurface *s = dr_surface_new(ow, oh);
    if (!s) { free(row); fclose(f); return NULL; }
    for (int y = 0; y < h; y++) {
        if (fread(row, bpp, (size_t)w, f) != (size_t)w) break;
        int dy = (int)((long)y * oh / h);
        for (int x = 0; x < w; x++) {
            uint32_t r, g, b;
            if (bpp == 3) { r = row[(size_t)x * 3]; g = row[(size_t)x * 3 + 1]; b = row[(size_t)x * 3 + 2]; }
            else { r = g = b = row[x]; }
            if (maxv != 255) { r = r * 255 / (uint32_t)maxv; g = g * 255 / (uint32_t)maxv; b = b * 255 / (uint32_t)maxv; }
            int dx = (int)((long)x * ow / w);
            s->px[(size_t)dy * s->stride + dx] = dr_rgb_opaque((r << 16) | (g << 8) | b);
        }
    }
    free(row); fclose(f);
    return s;
}
