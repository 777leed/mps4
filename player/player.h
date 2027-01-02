/* The player: plays one video file with its overlay and pause menu. It is
 * shared by Orbis Mozi (PlayStation 4) and PCMozi (desktop); what differs
 * between them is told to it once with player_setup(). */
#ifndef PLAYER_H
#define PLAYER_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    double seconds_played;
    int    frames_shown;
    int    frames_dropped;
    double avg_convert_ms;      /* colour conversion + scaling per frame   */
    double max_convert_ms;      /* worst colour conversion + scaling frame */
    double avg_overlay_ms;      /* timeline overlay drawing, while visible */
    double max_overlay_ms;      /* worst timeline overlay frame            */
    double max_abs_av_diff_ms;  /* worst video-vs-audio offset when shown  */
    double duration_seconds;    /* length of the video, 0 if unknown       */
    double final_position;      /* where playback stopped, in seconds      */
    int    reached_end;         /* played to the end or past the credits   */
} PlayerStats;

/* Files that the system cannot open by their path, such as those on a
 * network share. The player asks handles() for every path it is given. */
typedef struct {
    int      (*handles)(const char *path);
    void    *(*open)(const char *path, char *err, size_t err_size);    /* NULL and a message on failure */
    int      (*read)(void *file, uint8_t *buf, int size);              /* bytes read, 0 at the end, -1 on error */
    int64_t  (*seek)(void *file, int64_t offset, int whence);          /* new position or -1 */
    int64_t  (*size)(void *file);
    void     (*close)(void *file);
    /* The path as it may be shown and stored: without a password. */
    void     (*display_name)(const char *path, char *out, size_t out_size);
} PlayerFiles;

/* Lines of the pause menu that only some programs have. Subtitles, Audio,
 * Picture and Repeat are always there. */
#define PLAYER_MENU_CONTINUE    1u  /* first line; after a choice the menu is back on it */
#define PLAYER_MENU_FIT_WINDOW  2u  /* the window takes the video's size (see plat_fit_window) */
#define PLAYER_MENU_REWIND      4u  /* back to the start, for machines without a key for it */
#define PLAYER_MENU_EXIT        8u  /* ends the video; player_run() returns */

typedef struct {
    unsigned            menu;           /* PLAYER_MENU_* */
    /* The "Help" page of the pause menu: keys[i] does does[i]. No Help
     * line without it. */
    const char *const  *help_keys, *const *help_does;
    int                 help_count;
    const PlayerFiles  *files;          /* NULL: every path is a local file */
    /* Decoder threads for videos up to 1280x720 and for larger ones.
     * 0: as many as the processor has cores. */
    int                 video_threads, video_threads_hd;
} PlayerSetup;

/* Tells the player what kind of program it runs in. The setup is copied;
 * what it points to must stay. Without a call: no extra menu lines, no
 * Help, local files only. */
void player_setup(const PlayerSetup *setup);

/* The files of the setup, for the player's own parts. May be NULL. */
const PlayerFiles *player_files(void);

/* Plays one file until it ends, the user leaves it (the menu's Exit), it
 * has to make room (see plat_leave), or max_seconds have passed (if > 0).
 * Returns 0 on success, negative if the file could not be played. */
int player_run(const char *path, double max_seconds, PlayerStats *stats);

/* Same as player_run(), but starts at start_seconds when it is 0 or more,
 * instead of using the engine's own last-position file. A negative value
 * keeps the original behaviour. The app uses this to resume each episode
 * from its own library history. */
void player_set_next(int available);
int player_next_requested(void);
int player_confirm_next(int season,int episode);
int player_run_from(const char *path, double max_seconds, double start_seconds, PlayerStats *stats);

#endif
