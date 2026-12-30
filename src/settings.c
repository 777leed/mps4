#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plat.h"
#include "settings.h"

static Settings g_settings;
static int g_loaded;

void settings_load(void)
{
    char path[1200], line[600];

    if (g_loaded)
        return;
    g_loaded = 1;
    memset(&g_settings, 0, sizeof(g_settings));
    g_settings.online = 1;
    snprintf(path, sizeof(path), "%ssettings.txt", plat_data_dir());
    FILE *f = plat_fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "online=", 7) == 0)
            g_settings.online = atoi(line + 7) != 0;
        else if (strncmp(line, "tmdb_key=", 9) == 0)
            snprintf(g_settings.tmdb_key, sizeof(g_settings.tmdb_key), "%s", line + 9);
    }
    fclose(f);
}

Settings *settings_get(void)
{
    if (!g_loaded)
        settings_load();
    return &g_settings;
}

void settings_save(void)
{
    char path[1200];

    snprintf(path, sizeof(path), "%ssettings.txt", plat_data_dir());
    FILE *f = plat_fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "online=%d\n", g_settings.online ? 1 : 0);
    if (g_settings.tmdb_key[0])
        fprintf(f, "tmdb_key=%s\n", g_settings.tmdb_key);
    fclose(f);
}

int settings_tmdb_is_bearer(const char *key)
{
    size_t n;

    if (!key)
        return 0;
    n = strlen(key);
    if (n > 80)
        return 1;
    if (strncmp(key, "eyJ", 3) == 0 && strchr(key, '.') != NULL)
        return 1;
    return 0;
}
