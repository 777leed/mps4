#include <string.h>

#include "art.h"
#include "blob.h"
#include "ui.h"

BLOB(uiart_blob, "src/uiart.bin");

static unsigned rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static unsigned rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

void ui_image(uint32_t *fb, int W, int H, int cx, int cy, int image)
{
    const uint8_t *b = uiart_blob;

    if (memcmp(b, "MZA1", 4) != 0 || image < 0 || image >= (int)rd16(b + 4))
        return;
    const uint8_t *e = b + 6 + 8 * image;
    int w = (int)rd16(e), h = (int)rd16(e + 2);
    const uint8_t *px = b + rd32(e + 4);
    int x0 = cx - w / 2, y0 = cy - h / 2;

    for (int row = 0; row < h; row++) {
        int y = y0 + row;
        if (y < 0 || y >= H)
            continue;
        for (int col = 0; col < w; col++) {
            const uint8_t *s = px + ((size_t)row * w + col) * 4;
            int x = x0 + col, keep = 255 - s[3];
            if (!s[3] || x < 0 || x >= W)
                continue;
            uint32_t *d = &fb[(size_t)y * W + x];
            /* The picture's colours are already multiplied by its alpha. */
            unsigned r = s[0] + ((*d >> 16) & 255) * keep / 255;
            unsigned g = s[1] + ((*d >> 8) & 255) * keep / 255;
            unsigned bl = s[2] + (*d & 255) * keep / 255;
            *d = 0xFF000000u | r << 16 | g << 8 | bl;
        }
    }
}

int ui_hint(uint32_t *fb, int fb_w, int fb_h, int x, int image, const char *label)
{
    ui_image(fb, fb_w, fb_h, x + 24, 635, image);
    return ui_text(fb, fb_w, fb_h, x + 67, 644, UI_FONT_TEXT, label, 0xFFFFFFFFu) + 79;
}
