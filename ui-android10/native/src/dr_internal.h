/* dr_internal.h -- helpers partages par les modules de libdroidui (prives). */
#ifndef DR_INTERNAL_H
#define DR_INTERNAL_H
#include "dr/dr.h"
#include <string.h>

static inline DrPixel dr_bl(DrPixel src, DrPixel dst) {
    uint32_t sa = src >> 24;
    if (sa == 0)   return dst;
    if (sa == 255) return src;
    uint32_t ia = 255 - sa;
    return ((sa + ((dst >> 24) * ia) / 255) << 24)
         | ((((src >> 16 & 255) + ((dst >> 16 & 255) * ia) / 255)) << 16)
         | ((((src >> 8  & 255) + ((dst >> 8  & 255) * ia) / 255)) << 8)
         |  ((src & 255) + ((dst & 255) * ia) / 255);
}
/* appliquer une couverture [0..1] a une couleur premultipliee */
static inline DrPixel dr_scale_pm(DrPixel c, float cov) {
    if (cov >= 0.998f) return c;
    if (cov <= 0.002f) return 0;
    return ((uint32_t)((c >> 24) * cov + .5f) << 24)
         | ((uint32_t)((c >> 16 & 255) * cov + .5f) << 16)
         | ((uint32_t)((c >> 8  & 255) * cov + .5f) << 8)
         |  (uint32_t)((c & 255) * cov + .5f);
}
static inline void dr_put_aa(DrSurface *s, int x, int y, DrPixel c, float cov) {
    DrPixel *dst = s->px + (size_t)y * s->stride + x;
    *dst = dr_bl(dr_scale_pm(c, cov), *dst);
}
/* couverture horizontale exacte d'un span [lx,rx] sur le pixel [px,px+1] */
static inline float dr_span_cov(float lx, float rx, int px) {
    float a = lx > (float)px ? lx : (float)px;
    float b = rx < (float)(px + 1) ? rx : (float)(px + 1);
    return b > a ? b - a : 0.f;
}
static inline DrPixel dr_pm(DrColor c) { return dr_premul(c); }

#endif /* DR_INTERNAL_H */
