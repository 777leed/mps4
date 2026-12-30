/* Host-only entry point for tools/ui_preview.py: runs the real browser
 * drawing code against player/test/plat_null.c and lets its scripted
 * controller end the program. The player engine and FFmpeg are not linked.
 * PLAYER_NOTICE_TITLE optionally opens the full-screen error surface first
 * (PLAYER_NOTICE_DETAIL and PLAYER_NOTICE_MISSING tune it) so previews can
 * cover the playback failure and missing-file screens. */
#include <stdio.h>
#include <stdlib.h>

#include "plat.h"
#include "browser.h"
#include "ui.h"

int main(void)
{
    char path[1500];
    double start = 0.0;

    if (plat_init() != 0)
        return 1;
    ui_follow_screen(1);
    const char *notice = getenv("PLAYER_NOTICE_TITLE");
    if (notice) {
        browser_notice(notice, getenv("PLAYER_NOTICE_DETAIL"),
                       getenv("PLAYER_NOTICE_MISSING") ? atoi(getenv("PLAYER_NOTICE_MISSING")) : 0);
        return 0;
    }
    if (browser_pick(path, sizeof(path), &start))
        printf("picked: %s from %.1f\n", path, start);
    return 0;
}
