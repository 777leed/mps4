/* Optional online metadata and artwork. When the console is online and the
 * setting is on, a background thread looks up titles that have no cached
 * metadata on TMDB (when a key is set), then AniList and Jikan. Replies and
 * images are cached under /data/cinnamonroll/cache/ so the next start is
 * instant and offline-safe. The menu never waits for this thread. */
#ifndef ONLINE_H
#define ONLINE_H

/* Starts the background worker if it is not running (called at start-up and
 * after the settings are changed). Does nothing while offline or disabled. */
void online_start(void);
void online_kick(void);
int  online_active(void);

#endif
