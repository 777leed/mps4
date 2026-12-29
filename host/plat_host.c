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
