/* What the menu screens need from the console beyond the player's plat.h.
 * Implemented by src/plat_ps4.c and, for tests on a PC, host/plat_host.c. */
#ifndef CONSOLE_H
#define CONSOLE_H

#include <stddef.h>

/* The folder of the program's own files on the console. */
#define CONFIG_DIR   "/data/cinnamonroll"

/* Where screenshots are saved. */
#define SHOTS_DIR    CONFIG_DIR "/screenshots"

/* The system's on-screen keyboard, editing the UTF-8 text in buf.
 * Returns 1 if confirmed, 0 if cancelled, -1 if there is no such keyboard
 * (the caller then uses its own). redraw() is called once per frame and
 * must draw and flip. */
int plat_keyboard(const char *title, char *buf, int buf_size, int password, void (*redraw)(void));

/* True when the console is connected to a network. On the PC test build
 * this is always false, so previews never touch the network. */
int plat_network_online(void);

/* Fetches an http(s) URL. On success returns 0 and stores a malloc()ed
 * buffer in *data and its length in *len; the caller frees it. body may be
 * NULL for a GET; with body this is a POST (used for AniList's GraphQL).
 * authorization, when not NULL, is sent as the Authorization header (TMDB
 * v4 read tokens use "Bearer ..."). timeout_ms covers connect/recv/send.
 * Returns negative on any failure. */
int plat_http_request(const char *url, const char *content_type, const void *body, size_t body_len,
                      const char *authorization, char **data, size_t *len, size_t max_len, int timeout_ms);

int plat_update_get(const char *url,char **data,size_t *len,size_t limit,char *error);
#endif
