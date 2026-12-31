#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "font.h"
#include "osd.h"
#include "plat.h"
#include "ui.h"

#define UI_LINES 540            /* the menu and the overlay are as large as on a picture this high */

int ui_picture_ref(int W, int H)
{
    int by_width = W * 9 / 16;
    return by_width < H ? by_width : H;
}

static int g_follow_screen;
static int text_face=FONT_BODY;
void ui_typeface(int face) { text_face=face; }
static int g_clip_x0 = INT_MIN, g_clip_y0 = INT_MIN, g_clip_x1 = INT_MAX, g_clip_y1 = INT_MAX;

void ui_follow_screen(int on) { g_follow_screen = on; }

void ui_set_clip(int x, int y, int w, int h)
{
    g_clip_x0 = x;
    g_clip_y0 = y;
    g_clip_x1 = w > 0 ? x + w : x;
    g_clip_y1 = h > 0 ? y + h : y;
}

void ui_clear_clip(void)
{
    g_clip_x0 = g_clip_y0 = INT_MIN;
    g_clip_x1 = g_clip_y1 = INT_MAX;
}

int ui_ref(int W, int H)
{
    int fixed = (int)(UI_LINES * plat_scale() + 0.5), room = ui_picture_ref(W, H);
    return g_follow_screen || room < fixed ? room : fixed;
}

int ui_text_width(int px, const char *text)
{
    int w = 0;

    while (*text) {
        const FontGlyph *g = font_glyph(text_face, px, font_next_cp(&text));
        if (g)
            w += g->advance;
    }
    return w;
}

int ui_text(uint32_t *fb, int W, int H, int x, int baseline, int px, const char *text, uint32_t colour)
{
    int cr = (colour >> 16) & 255, cg = (colour >> 8) & 255, cb = colour & 255;

    while (*text) {
        const FontGlyph *g = font_glyph(text_face, px, font_next_cp(&text));
        if (!g)
            continue;
        int x0 = x + g->xoff, y0 = baseline + g->yoff;
        for (int row = 0; row < g->h; row++) {
            int py = y0 + row;
            if (py < 0 || py >= H || py < g_clip_y0 || py >= g_clip_y1)
                continue;
            for (int col = 0; col < g->w; col++) {
                int qx = x0 + col, a = g->cov[row * g->w + col];
                if (!a || qx < 0 || qx >= W || qx < g_clip_x0 || qx >= g_clip_x1)
                    continue;
                uint32_t *d = &fb[(size_t)py * W + qx];
                int r = (*d >> 16) & 255, gr = (*d >> 8) & 255, b = *d & 255;
                r += (cr - r) * a / 255;
                gr += (cg - gr) * a / 255;
                b += (cb - b) * a / 255;
                *d = 0xFF000000u | (uint32_t)r << 16 | (uint32_t)gr << 8 | (uint32_t)b;
            }
        }
        x += g->advance;
    }
    return x;
}

void ui_fit(int px, const char *text, int max_w, char *out, size_t out_size)
{
    const char *p = text, *cut = text;      /* cut: how much fits together with the "…" */
    int w = 0, dots = ui_text_width(px, "\xE2\x80\xA6");

    while (*p) {
        const FontGlyph *g = font_glyph(text_face, px, font_next_cp(&p));
        int adv = g ? g->advance : 0;
        if (w + adv > max_w) {
            size_t n = (size_t)(cut - text);
            if (n + 4 > out_size)
                n = out_size > 4 ? out_size - 4 : 0;
            if (out_size >= 4) {
                memcpy(out, text, n);
                memcpy(out + n, "\xE2\x80\xA6", 4);
            } else if (out_size > 0) {
                out[0] = '\0';
            }
            return;
        }
        w += adv;
        if (w + dots <= max_w)
            cut = p;
    }
    if (out_size > 0) {
        size_t n = strlen(text);
        if (n >= out_size)
            n = out_size - 1;
        memcpy(out, text, n);
        out[n] = '\0';
    }
}

void ui_dim(uint32_t *fb, int W, int H, int x, int y, int w, int h, int keep)
{
    int x1 = x + w > W ? W : x + w, y1 = y + h > H ? H : y + h;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    for (int py = y; py < y1; py++) {
        uint32_t *d = &fb[(size_t)py * W + x];
        for (int qx = x; qx < x1; qx++, d++) {
            uint32_t rb = ((*d & 0x00FF00FFu) * (unsigned)keep >> 8) & 0x00FF00FFu;
            uint32_t g = ((*d & 0x0000FF00u) * (unsigned)keep >> 8) & 0x0000FF00u;
            *d = 0xFF000000u | rb | g;
        }
    }
}

void ui_frame(uint32_t *fb, int W, int H, int x, int y, int w, int h, int thick, uint32_t colour)
{
    osd_fill(fb, W, H, x, y, w, thick, colour);
    osd_fill(fb, W, H, x, y + h - thick, w, thick, colour);
    osd_fill(fb, W, H, x, y + thick, thick, h - 2 * thick, colour);
    osd_fill(fb, W, H, x + w - thick, y + thick, thick, h - 2 * thick, colour);
}

void ui_stretch(uint32_t *fb, int W, int H, const uint32_t *src, int sw, int sh)
{
    if (sw == W && sh == H) {
        memcpy(fb, src, (size_t)W * H * sizeof(*fb));
        return;
    }
    for (int y = 0; y < H; y++) {
        const uint32_t *row = src + (size_t)((int64_t)y * sh / H) * sw;
        uint32_t *d = fb + (size_t)y * W;
        for (int x = 0; x < W; x++)
            d[x] = row[(int64_t)x * sw / W];
    }
}

void ui_round_box(uint32_t *fb, int W, int H, int x, int y, int w, int h, int r, uint32_t color)
{
    if (w<=0 || h<=0) return;
    if (r>w/2) r=w/2;
    if (r>h/2) r=h/2;
    for (int j=0;j<h;j++) {
        if (y+j<0 || y+j>=H) continue;
        int edge=j<h-1-j?j:h-1-j;
        float dy=r-edge-0.5f;
        float inset=edge<r ? r-sqrtf(r*r-dy*dy) : 0;
        int skip=(int)inset;
        unsigned a=(unsigned)((1-(inset-skip))*256);
        uint32_t *row=fb+(size_t)(y+j)*W;
        for (int i=skip;i<w-skip;i++) {
            if (x+i<0 || x+i>=W) continue;
            uint32_t c=color;
            if (a<256 && (i==skip || i==w-1-skip)) {
                uint32_t bg=row[x+i];
                unsigned rb=((bg&0xff00ff)*(256-a)+(color&0xff00ff)*a)>>8;
                unsigned g=((bg&0xff00)*(256-a)+(color&0xff00)*a)>>8;
                c=0xff000000u|(rb&0xff00ff)|(g&0xff00);
            }
            row[x+i]=c;
        }
    }
}
