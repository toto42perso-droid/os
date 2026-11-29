/* dr/fbdev.h -- acces direct au framebuffer (fbdev) : ioctl + mmap, sans
 * dependance externe.  Le shell et les apps autonomes partagent ce chemin
 * d'affichage ; c'est le seul fichier qui connait /dev/fb*. */
#ifndef DR_FBDEV_H
#define DR_FBDEV_H
#include "dr.h"
#include <linux/fb.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct DrFb {
    int      fd;
    uint8_t *map;
    size_t   len;
    int      w, h, stride, bpp, vyres;
    int      dbuf;                    /* 1 = double buffer par yoffset        */
    int      cur;
    struct fb_var_screeninfo orig;
    int      have_orig;
    DrSurface *front[2];              /* creees et cachees par dr_fb_front() */
} DrFb;

/* Ouvre `dev` (/dev/fb0 par defaut) en 32 bpp XRGB.  want_w/want_h != 0 :
 * demande explicite, sinon on prend la taille du fb.  Renvoie 0, ou -1 avec
 * un message expliquant comment rendre une scene sans framebuffer.          */
int   dr_fb_open(DrFb *f, const char *dev, int *io_w, int *io_h);
void  dr_fb_close(DrFb *f);
/* Surface pointant sur le plan a dessiner (plan cache si double buffer).    */
DrSurface *dr_fb_front(DrFb *f);
/* Echange les plans ; des qu'un pilote refuse FBIOPAN_DISPLAY, bascule en
 * rendu direct (plan unique) pour rester utilisable.                        */
void  dr_fb_flip(DrFb *f);

#ifdef __cplusplus
}
#endif
#endif
