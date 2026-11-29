/* dr/registry.h -- table des applications installees (generee a la main,
 * le paquet Buildroot `droid-apps` installe les binaires dans /usr/bin). */
#ifndef DR_REGISTRY_H
#define DR_REGISTRY_H
#include "dr/dr.h"
#ifdef __cplusplus
extern "C" {
#endif
int         dr_app_n(void);
int         dr_app_count(void);
const char *dr_app_label(int i);
const char *dr_app_icon(int i);
const char *dr_app_exec(int i);
const char *dr_app_cat(int i);
int         dr_app_dock(int i);
const char *dr_app_pkg(int i);
int         dr_app_index_of(const char *pkg);
int         dr_app_alpha_index(int slot);
const DrAppDef *dr_app_get(int i);
#ifdef __cplusplus
}
#endif
#endif
