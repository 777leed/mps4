/* What the menu screens need from the console beyond the player's plat.h.
 * Implemented by src/plat_ps4.c and, for tests on a PC, host/plat_host.c. */
#ifndef CONSOLE_H
#define CONSOLE_H

/* The folder of the program's own files on the console. */
#define CONFIG_DIR   "/data/cinnamonroll"

/* Where screenshots are saved. */
#define SHOTS_DIR    CONFIG_DIR "/screenshots"

/* The system's on-screen keyboard, editing the UTF-8 text in buf.
 * Returns 1 if confirmed, 0 if cancelled, -1 if there is no such keyboard
 * (the caller then uses its own). redraw() is called once per frame and
 * must draw and flip. */
int plat_keyboard(const char *title, char *buf, int buf_size, int password, void (*redraw)(void));

#endif
