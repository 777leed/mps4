#ifndef CINNAMON_UPDATE_H
#define CINNAMON_UPDATE_H
#ifdef PLAT_NULL_CONSOLE
#include <string.h>
static inline void update_status(char *label,char *detail) {
    strcpy(label,"Check");
    strcpy(detail,"Check GitHub for a newer version of cinnamon.");
}
static inline void update_activate(void) {}
#else
void update_status(char *label,char *detail);
void update_activate(void);
#endif
#endif
