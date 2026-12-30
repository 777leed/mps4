#ifndef HISTORY_H
#define HISTORY_H

/* One entry for a video file. position is in seconds from the start; it is
 * 0 when the video is finished or has not been started far enough to resume. */
typedef struct {
    char     path[1200];
    double   position;
    double   duration;
    long long last;
    int      finished;
} HistoryEntry;

void history_load(void);
const HistoryEntry *history_find(const char *path);
void history_update(const char *path, double pos, double dur, int finished);
void history_clear(void);
int  history_count(void);
const HistoryEntry *history_at(int index);

#endif
