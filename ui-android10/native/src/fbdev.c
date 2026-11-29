/* fbdev.c -- le seul fichier qui touche /dev/fb*.  Voir dr/fbdev.h. */
#include "dr/fbdev.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

int dr_fb_open(DrFb *f, const char *dev, int *io_w, int *io_h) {
    memset(f, 0, sizeof *f);
    f->fd = -1;
    if (!dev || !*dev) dev = getenv("DROID_FB");
    if (!dev || !*dev) dev = "/dev/fb0";
    f->fd = open(dev, O_RDWR);
    if (f->fd < 0) {
        fprintf(stderr, "dr_fb_open(%s) : %s\n", dev, strerror(errno));
        fprintf(stderr, "  sans framebuffer, rendre une scene se fait avec :\n"
                        "    build/drshot --size 720x1280 --scene home --out /tmp/home.png\n");
        return -1;
    }
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo fi;
    if (ioctl(f->fd, FBIOGET_VSCREENINFO, &v) < 0 || ioctl(f->fd, FBIOGET_FSCREENINFO, &fi) < 0) {
        fprintf(stderr, "dr_fb_open: FBIOGET_* : %s\n", strerror(errno));
        close(f->fd); f->fd = -1; return -1;
    }
    f->orig = v; f->have_orig = 1;
    if (v.bits_per_pixel != 32 || v.red.offset != 16 || v.green.offset != 8 || v.blue.offset != 0) {
        v.bits_per_pixel = 32;
        v.red.offset = 16; v.red.length = 8;
        v.green.offset = 8; v.green.length = 8;
        v.blue.offset = 0; v.blue.length = 8;
        v.transp.offset = 24; v.transp.length = 0;
        v.grayscale = 0;
        if (ioctl(f->fd, FBIOPUT_VSCREENINFO, &v) < 0)
            fprintf(stderr, "dr_fb_open: FBIOPUT_VSCREENINFO refuse (%s), on garde %dbpp\n",
                    strerror(errno), (int)f->orig.bits_per_pixel);
        ioctl(f->fd, FBIOGET_VSCREENINFO, &v);
    }
    f->bpp = (int)v.bits_per_pixel;
    f->w = (int)v.xres; f->h = (int)v.yres;
    f->stride = (int)fi.line_length / 4;
    f->vyres = (int)v.yres_virtual;
    f->dbuf = f->bpp == 32 && f->vyres >= 2 * f->h;
    f->len = fi.smem_len ? fi.smem_len : (size_t)f->stride * 4 * (size_t)(f->dbuf ? 2 * f->h : f->h);
    f->map = mmap(NULL, f->len, PROT_READ | PROT_WRITE, MAP_SHARED, f->fd, 0);
    if (f->map == MAP_FAILED) {
        fprintf(stderr, "dr_fb_open: mmap(%zu) : %s\n", f->len, strerror(errno));
        f->map = NULL; close(f->fd); f->fd = -1; return -1;
    }
    if (io_w && io_h) {
        if (*io_w && *io_h && (*io_w != f->w || *io_h != f->h))
            fprintf(stderr, "dr_fb_open: %dx%d demande, framebuffer %dx%d : on rend a la taille du fb\n",
                    *io_w, *io_h, f->w, f->h);
        *io_w = f->w; *io_h = f->h;
    }
    return 0;
}
DrSurface *dr_fb_front(DrFb *f) {
    int i = f->dbuf ? f->cur : 0;
    if (!f->front[i]) {
        int yoff = f->dbuf ? i * f->h : 0;
        DrPixel *px = (DrPixel *)(f->map + (size_t)yoff * (size_t)f->stride * 4);
        f->front[i] = dr_surface_wrap(f->w, f->h, f->stride, px);
    }
    return f->front[i];
}
void dr_fb_flip(DrFb *f) {
    if (!f->dbuf) return;
    struct fb_var_screeninfo v;
    ioctl(f->fd, FBIOGET_VSCREENINFO, &v);
    v.yoffset = f->cur * f->h;
    v.yres_virtual = (uint32_t)f->vyres;
    if (ioctl(f->fd, FBIOPAN_DISPLAY, &v) < 0) {
        f->dbuf = 0;
        if (f->front[1]) { dr_surface_free(f->front[1]); f->front[1] = NULL; }
        fprintf(stderr, "dr_fb_flip: FBIOPAN_DISPLAY : %s (rendu sans double buffer)\n", strerror(errno));
        return;
    }
    f->cur ^= 1;
}
void dr_fb_close(DrFb *f) {
    for (int i = 0; i < 2; i++) if (f->front[i]) { dr_surface_free(f->front[i]); f->front[i] = NULL; }
    if (f->map) munmap(f->map, f->len);
    if (f->have_orig && f->fd >= 0) ioctl(f->fd, FBIOPUT_VSCREENINFO, &f->orig);
    if (f->fd >= 0) close(f->fd);
    memset(f, 0, sizeof *f);
    f->fd = -1;
}
