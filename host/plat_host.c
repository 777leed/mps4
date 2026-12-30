/* PC test build of Cinnamonroll: the screen, the sound and the controller come
 * from player/test/plat_null.c (built as a console, see there for the
 * environment variables); this file adds what only the PS4 app's menu
 * screens ask for. */
#include "../src/console.h"

int plat_keyboard(const char *title, char *buf, int buf_size, int password, void (*redraw)(void))
{
    (void)title; (void)buf; (void)buf_size; (void)password; (void)redraw;
    return -1;                                      /* no system keyboard on the test host */
}

int plat_network_online(void)
{
    return 0;                                       /* previews never touch the network */
}

int plat_http_request(const char *url, const char *content_type, const void *body, size_t body_len,
                      const char *authorization, char **data, size_t *len, size_t max_len, int timeout_ms)
{
    (void)url; (void)content_type; (void)body; (void)body_len; (void)authorization;
    (void)data; (void)len; (void)max_len; (void)timeout_ms;
    return -1;
}
