/* Watch history: one entry per video file, stored in the config folder as
 * tab-separated text. Used by the library's Continue Watching row and to
 * resume a video from where it was left. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "history.h"
#include "plat.h"

typedef struct {
    char     path[1200];
    double   position;
    double   duration;
    long long last;
    int      finished;
} Entry;

static Entry *g_entries;
static int    g_count, g_cap;
static int    g_loaded;

static void history_path(char *out, size_t size)
{
    snprintf(out, size, "%shistory.tsv", plat_data_dir());
}

static void add_entry(const char *path, double pos, double dur, long long last, int finished)
{
    if (g_count == g_cap) {
        int cap = g_cap ? g_cap * 2 : 64;
        Entry *grown = realloc(g_entries, (size_t)cap * sizeof(*grown));
        if (!grown)
            return;
        g_entries = grown;
        g_cap = cap;
    }
    Entry *e = &g_entries[g_count++];
    snprintf(e->path, sizeof(e->path), "%s", path);
    e->position = pos;
    e->duration = dur;
    e->last = last;
    e->finished = finished;
}

void history_load(void)
{
    char file[1200], line[1600];

    if (g_loaded)
        return;
    g_loaded = 1;
    history_path(file, sizeof(file));
    FILE *f = plat_fopen(file, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *t1 = strchr(line, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        char *t3 = t2 ? strchr(t2 + 1, '\t') : NULL;
        char *t4 = t3 ? strchr(t3 + 1, '\t') : NULL;
        if (!t4)
            continue;
        *t1 = *t2 = *t3 = *t4 = '\0';
        add_entry(t4 + 1, atof(line), atof(t1 + 1), atoll(t2 + 1), atoi(t3 + 1));
    }
    fclose(f);
}

static void save(void)
{
    char file[1200];

    history_path(file, sizeof(file));
    FILE *f = plat_fopen(file, "w");
    if (!f)
        return;
    for (int i = 0; i < g_count; i++)
        fprintf(f, "%.1f\t%.1f\t%lld\t%d\t%s\n", g_entries[i].position, g_entries[i].duration,
                g_entries[i].last, g_entries[i].finished, g_entries[i].path);
    fclose(f);
}

const HistoryEntry *history_find(const char *path)
{
    history_load();
    for (int i = 0; i < g_count; i++)
        if (strcmp(g_entries[i].path, path) == 0)
            return (const HistoryEntry *)&g_entries[i];
    return NULL;
}

void history_update(const char *path, double pos, double dur, int finished)
{
    history_load();
    if (finished) {
        pos = 0.0;
    } else if (pos < 10.0 || (dur > 0.0 && pos > dur - 15.0)) {
        pos = 0.0;                                  /* the start and credits are not worth resuming */
    }
    int found = -1;
    for (int i = 0; i < g_count; i++)
        if (strcmp(g_entries[i].path, path) == 0) {
            found = i;
            break;
        }
    long long now = (long long)time(NULL);
    if (found >= 0) {
        Entry *e = &g_entries[found];
        e->position = pos;
        if (dur > 0.0)
            e->duration = dur;
        e->finished = finished;
        e->last = now;
    } else {
        add_entry(path, pos, dur, now, finished);
    }
    save();
}

void history_clear(void)
{
    history_load();
    g_count = 0;
    save();
}

int history_count(void)
{
    history_load();
    return g_count;
}

const HistoryEntry *history_at(int index)
{
    history_load();
    return index >= 0 && index < g_count ? (const HistoryEntry *)&g_entries[index] : NULL;
}
