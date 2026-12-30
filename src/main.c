/* Start-up and the main loop: pick something in the library, play it, update
 * watch history, and go back to the same page. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "browser.h"
#include "console.h"
#include "history.h"
#include "osd.h"
#include "plat.h"
#include "player.h"
#include "ui.h"

#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

/* --- what the shared player (player/) is told about this program ---------- */

static const char *const HELP_KEYS[] = { "D-pad left / right", "L1 / R1", "D-pad up / down", "Cross", "Circle",
                                         "Square", "OPTIONS", "Triangle" };
static const char *const HELP_DOES[] = { "10 seconds back / forward", "10 minutes back / forward", "Volume",
                                         "Show the overlay", "Pause, this menu", "Next audio track",
                                         "Next subtitle", "Diagnostics line" };

static const PlayerSetup SETUP = {
    .menu = PLAYER_MENU_CONTINUE | PLAYER_MENU_REWIND | PLAYER_MENU_EXIT,
    .help_keys = HELP_KEYS,
    .help_does = HELP_DOES,
    .help_count = 8,
    .files = NULL,                  /* this build only plays local files */
    .video_threads = 4,             /* the console has eight slow cores, and other threads need some */
    .video_threads_hd = 6,
};

/* Creates our folders: /data/video for media and /data/cinnamonroll for
 * settings, resume state, screenshots and the log. */
static void prepare_folders(void)
{
    if (mkdir("/data/video", 0777) != 0 && errno != EEXIST)
        osd_log("cannot create /data/video (%s)", strerror(errno));
    if (mkdir(CONFIG_DIR, 0777) != 0 && errno != EEXIST)
        osd_log("cannot create " CONFIG_DIR " (%s)", strerror(errno));
}

/* Shows the log until cross or circle is pressed. */
static void show_log_until_button(void)
{
    unsigned prev = plat_pad();

    osd_log("press X to go back");
    for (;;) {
        osd_show_log();
        unsigned pad = plat_pad();
        if ((pad & ~prev) & (PAD_CROSS | PAD_CIRCLE))
            return;
        prev = pad;
    }
}

static void report(int rc, const PlayerStats *stats)
{
    osd_log(rc == 0 ? "playback finished" : "playback failed");
    osd_log("played %.1f s, %d frames shown, %d dropped, scale %.1f ms (max %.1f), "
            "overlay %.1f ms (max %.1f), worst a/v %.0f ms",
            stats->seconds_played, stats->frames_shown, stats->frames_dropped,
            stats->avg_convert_ms, stats->max_convert_ms,
            stats->avg_overlay_ms, stats->max_overlay_ms, stats->max_abs_av_diff_ms);
}

int main(int argc, char **argv)
{
    char path[1500] = "";
    double start = 0.0;
    PlayerStats stats;

    setvbuf(stdout, NULL, _IONBF, 0);

    if (plat_init() != 0) {
        printf("[cinnamonroll] platform init failed\n");
        for (;;)
            plat_sleep_us(1000000);
    }
    osd_log("Cinnamonroll " APP_VERSION " - screen %dx%d", plat_width(), plat_height());
    player_setup(&SETUP);
    ui_follow_screen(1);                            /* a television: the menu and overlay grow with the screen mode */

    if (argc > 1) {                                 /* PC test: play one file and exit */
        osd_log("playing %s", argv[1]);
        int rc = player_run(argv[1], argc > 2 ? atof(argv[2]) : 0, &stats);
        report(rc, &stats);
        return rc == 0 ? 0 : 1;
    }

    if (!getenv("CINNAMONROLL_LOCAL")) {            /* set only when testing on a PC */
        prepare_folders();
        osd_log_to_file(CONFIG_DIR "/log.txt");
    }

    for (;;) {
        browser_pick(path, sizeof(path), &start);
        osd_log("playing %s from %.1f s", path, start);

        int rc = player_run_from(path, 0, start, &stats);
        report(rc, &stats);
        if (rc == 0) {
            double dur = stats.duration_seconds > 0.0 ? stats.duration_seconds : 0.0;
            double pos = stats.final_position > 0.0 ? stats.final_position : 0.0;
            history_update(path, pos, dur, stats.reached_end ? 1 : 0);
        } else {
            show_log_until_button();                /* otherwise the reason would be lost */
        }
    }
}
