/* Decoded and resized poster/backdrop cache, plus generated fallback cards
 * for titles without artwork. Drawing happens in the same 1280x720 design
 * coordinates as uikit.h. */
#ifndef ARTWORK_H
#define ARTWORK_H

#include <stdint.h>

void art_cache_clear(void);

/* Draws a JPEG or PNG located at path, cropped to fill the rounded box.
 * Returns 1 when the file could be decoded and drawn, 0 otherwise. */
int  art_draw_path(uint32_t *fb, int W, int H, const char *path,
                   float x, float y, float w, float h, float radius);

/* Draws the original Cinnamonroll placeholder card for an item. key keeps
 * the cache entry stable per library item; title and kind pick the colours
 * and monogram. */
void art_draw_generated(uint32_t *fb, int W, int H, const char *key, const char *title, int kind,
                        int backdrop, float x, float y, float w, float h, float radius);

#endif
