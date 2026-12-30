/* The page behind every library screen is solid Ink (#101012). Artwork and
 * its scrims supply the colour on Home and the detail pages; everything
 * else stays on the quiet ink page so spacing and type can lead. */
#include <stddef.h>

#include "backdrop.h"

void backdrop_draw(uint32_t *fb, int W, int H)
{
    size_t n = (size_t)W * (size_t)H;

    if (!fb)
        return;
    for (size_t i = 0; i < n; i++)
        fb[i] = 0xFF101012u;
}

void backdrop_shade(uint32_t *fb, int W, int H, int x, int y, int w, int h)
{
    (void)fb; (void)W; (void)H; (void)x; (void)y; (void)w; (void)h;
}
