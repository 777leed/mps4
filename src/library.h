#ifndef LIBRARY_H
#define LIBRARY_H

#include <stddef.h>

/* A video in /data/video turned into library entries: folders are shows
 * (episodes collected recursively), loose files are movies unless their
 * names carry a TV episode marker like S01E02. */
enum { LIB_SHOW = 0, LIB_MOVIE = 1 };

typedef struct {
    char path[1200];
    char still[1232];
    char title[240];
    int  season, episode;
} LibEpisode;

typedef struct {
    int  kind;
    char title[240];
    char identity[1200];
    char sort_title[240];
    int  year;
    char folder[1200];          /* show folder, or the folder holding a movie */
    char movie_path[1200];      /* loose movie file */
    LibEpisode *eps;
    int  n_eps;
    char poster_local[1200];
    char backdrop_local[1200];
    char poster_online[1200];
    char backdrop_online[1200];
    char overview[700];
    char provider[24];
    char meta_key[24];
    int  refresh_episode; /* one-based array index, zero when idle */
    int  meta_loaded;           /* fields below were loaded or filled in */
    int  meta_cached;           /* a cache/meta/<key>.txt exists (even a negative one) */
    int  meta_tried;            /* worker already tried this item this run */
} LibItem;

typedef struct {
    LibItem *items;
    int      count;
    int      cap;
} Library;

int library_rename_locked(LibItem *it,int ep,const char *name);
const char *library_delete_error(void);
int library_delete_locked(LibItem *it,int ep);
void library_init(void);        /* create cache folders and scan /data/video */
const char *library_scan_warning(void);
void library_scan(void);        /* rescan /data/video, keeping cached metadata */
Library *library_get(void);
void library_lock(void);
void library_unlock(void);

/* Called by the online metadata worker once an item is matched/downloaded.
 * Paths are cache file paths; pass "" for one that was not downloaded.
 * expect_key guards against a rescan having moved the item at index. */
void library_update_meta_checked(int index, const char *expect_key, int year, const char *overview,
                                 const char *provider, const char *poster_path, const char *backdrop_path);
void library_store_meta_locked(int index);

/* Lets the worker look at every item again (the "fetch missing artwork"
 * action): cached files stay on disk and are overwritten on success. */
void library_mark_refresh(void);

const char *library_data_dir(void);     /* /data/cinnamonroll/ (or test folder) */
void library_meta_path(const char *key, char *out, size_t size);
void library_art_path(const char *key, int backdrop, char *out, size_t size);

#endif
