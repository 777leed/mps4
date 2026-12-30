/* App settings, stored as plain text in /data/cinnamonroll/settings.txt.
 * The TMDB key never lives in the repository; it is entered on the PS4
 * (Settings > TMDB API key) and stays on the console. */
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stddef.h>

typedef struct {
    int  online;            /* fetch artwork and descriptions when online */
    char tmdb_key[256];     /* TMDB v3 API key or v4 read access token */
} Settings;

void      settings_load(void);
Settings *settings_get(void);
void      settings_save(void);

/* True when key looks like a TMDB v4 JWT read token (sent as a Bearer
 * token) rather than a 32-character v3 API key (sent as api_key=). */
int       settings_tmdb_is_bearer(const char *key);

#endif
