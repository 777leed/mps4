#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "artwork.h"
#include "plat.h"
#include "ui.h"
#include "uikit.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define CACHE_COUNT 36
#define CACHE_BYTES (30u * 1024u * 1024u)
#define MAX_FILE    (24u * 1024u * 1024u)

typedef struct {
    char     key[1200];
    int      w, h;
    uint32_t *px;
    uint32_t stamp;
    int      used;
} Entry;

static Entry    g_cache[CACHE_COUNT];
static uint32_t g_stamp;
static size_t   g_bytes;

void art_cache_clear(void)
{
    for (int i = 0; i < CACHE_COUNT; i++) {
        free(g_cache[i].px);
        memset(&g_cache[i], 0, sizeof(g_cache[i]));
    }
    g_bytes = 0;
}

static void cache_evict_one(void)
{
    int pick = -1;
    uint32_t oldest = 0xFFFFFFFFu;

    for (int i = 0; i < CACHE_COUNT; i++) {
        if (g_cache[i].used && g_cache[i].stamp < oldest) {
            oldest = g_cache[i].stamp;
            pick = i;
        }
    }
    if (pick < 0) {
        for (int i = 0; i < CACHE_COUNT; i++) {
            if (!g_cache[i].used) {
                pick = i;
                break;
            }
        }
    }
    if (pick < 0)
        return;
    if (g_cache[pick].used)
        g_bytes -= (size_t)g_cache[pick].w * (size_t)g_cache[pick].h * 4;
    free(g_cache[pick].px);
    memset(&g_cache[pick], 0, sizeof(g_cache[pick]));
}

static Entry *cache_find(const char *key, int w, int h)
{
    for (int i = 0; i < CACHE_COUNT; i++) {
        if (g_cache[i].used && g_cache[i].w == w && g_cache[i].h == h &&
            strcmp(g_cache[i].key, key) == 0) {
            g_cache[i].stamp = ++g_stamp;
            return &g_cache[i];
        }
    }
    return NULL;
}

static Entry *cache_put(const char *key, int w, int h, uint32_t *px)
{
    size_t need = (size_t)w * (size_t)h * 4;
    Entry *slot = NULL;

    while (g_bytes + need > CACHE_BYTES) {
        size_t before = g_bytes;
        int count_used = 0;
        for (int i = 0; i < CACHE_COUNT; i++)
            count_used += g_cache[i].used;
        if (count_used == 0)
            break;
        cache_evict_one();
        if (g_bytes == before)
            break;
    }
    for (int i = 0; i < CACHE_COUNT; i++) {
        if (!g_cache[i].used) {
            slot = &g_cache[i];
            break;
        }
    }
    if (!slot) {
        cache_evict_one();
        for (int i = 0; i < CACHE_COUNT; i++) {
            if (!g_cache[i].used) {
                slot = &g_cache[i];
                break;
            }
        }
    }
    if (!slot) {
        free(px);
        return NULL;
    }
    snprintf(slot->key, sizeof(slot->key), "%s", key);
    slot->w = w;
    slot->h = h;
    slot->px = px;
    slot->stamp = ++g_stamp;
    slot->used = 1;
    g_bytes += need;
    return slot;
}

/* --- decoding local artwork ---------------------------------------------- */

static void src_rgb(const unsigned char *rgba, uint32_t *out)
{
    unsigned a = rgba[3];
    unsigned r = (rgba[0] * a + 0x10 * (255 - a)) / 255;
    unsigned g = (rgba[1] * a + 0x10 * (255 - a)) / 255;
    unsigned b = (rgba[2] * a + 0x12 * (255 - a)) / 255;
    *out = 0xFF000000u | r << 16 | g << 8 | b;
}

static uint32_t *decode_cover(const char *path, int tw, int th)
{
    FILE *f = plat_fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz <= 0 || (unsigned long)sz > MAX_FILE) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    unsigned char *file = malloc((size_t)sz);
    if (!file) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(file, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(file);
        return NULL;
    }
    int sw = 0, sh = 0, comp = 0;
    unsigned char *rgba = stbi_load_from_memory(file, (int)sz, &sw, &sh, &comp, 4);
    free(file);
    if (!rgba || sw <= 0 || sh <= 0) {
        if (rgba)
            stbi_image_free(rgba);
        return NULL;
    }

    double crop_w, crop_h, ox, oy;
    if ((double)sw / (double)sh > (double)tw / (double)th) {
        crop_h = sh;
        crop_w = (double)sh * tw / th;
        ox = ((double)sw - crop_w) * 0.5;
        oy = 0.0;
    } else {
        crop_w = sw;
        crop_h = (double)sw * th / tw;
        ox = 0.0;
        oy = ((double)sh - crop_h) * 0.5;
    }
    uint32_t *out = calloc((size_t)tw * (size_t)th, 4);
    if (!out) {
        stbi_image_free(rgba);
        return NULL;
    }
    for (int ty = 0; ty < th; ty++) {
        double sy = oy + ((double)ty + 0.5) * crop_h / th - 0.5;
        int y0 = (int)floor(sy), y1 = y0 + 1;
        double fy = sy - (double)y0;
        if (y0 < 0) { y0 = 0; fy = 0.0; }
        if (y1 < 0) y1 = 0;
        if (y0 >= sh) y0 = sh - 1;
        if (y1 >= sh) y1 = sh - 1;
        const unsigned char *r0 = rgba + (size_t)y0 * sw * 4;
        const unsigned char *r1 = rgba + (size_t)y1 * sw * 4;
        uint32_t *dst = out + (size_t)ty * tw;
        for (int tx = 0; tx < tw; tx++) {
            double sx = ox + ((double)tx + 0.5) * crop_w / tw - 0.5;
            int x0 = (int)floor(sx), x1 = x0 + 1;
            double fx = sx - (double)x0;
            if (x0 < 0) { x0 = 0; fx = 0.0; }
            if (x1 < 0) x1 = 0;
            if (x0 >= sw) x0 = sw - 1;
            if (x1 >= sw) x1 = sw - 1;
            uint32_t p00, p10, p01, p11;
            src_rgb(r0 + x0 * 4, &p00);
            src_rgb(r0 + x1 * 4, &p10);
            src_rgb(r1 + x0 * 4, &p01);
            src_rgb(r1 + x1 * 4, &p11);
            for (int shift = 0; shift <= 16; shift += 8) {
                double a = (double)((p00 >> shift) & 255), b = (double)((p10 >> shift) & 255);
                double c = (double)((p01 >> shift) & 255), d = (double)((p11 >> shift) & 255);
                double top = a + (b - a) * fx, bot = c + (d - c) * fx;
                int v = (int)(top + (bot - top) * fy + 0.5);
                if (v < 0) v = 0;
                if (v > 255) v = 255;
                dst[tx] |= (uint32_t)v << shift;
            }
            dst[tx] |= 0xFF000000u;
        }
    }
    stbi_image_free(rgba);
    return out;
}

/* --- original generated cards -------------------------------------------- */

/* Muted pairs (DESIGN.md section 07): plum/ink, pine/slate, clay/espresso. */
typedef struct {
    uint32_t top, bottom, arc;
} Palette;

static const Palette PALETTES[] = {
    { 0xFF3A2A3Eu, 0xFF15121Au, 0xFFD3A6BDu },     /* plum / ink */
    { 0xFF213B36u, 0xFF121820u, 0xFF9CC2B2u },     /* pine / slate */
    { 0xFF4A2E22u, 0xFF17110Fu, 0xFFE8AE84u },     /* clay / espresso */
};

static float clamp01(float v)
{
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

static uint32_t mix_col(uint32_t a, uint32_t b, float t)
{
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    int r = (int)(ar + (br - ar) * t), g = (int)(ag + (bg - ag) * t), bl = (int)(ab + (bb - ab) * t);
    return 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
}

static unsigned long long title_hash(const char *s)
{
    unsigned long long h = 1469598103934665603ull;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p;
        h *= 1099511628211ull;
    }
    return h;
}

/* Wraps a title into at most max_lines, ellipsizing the last line when the
 * text continues past it. */
static int card_wrap(int fpx, const char *text, int max_w, char out[][512], int max_lines)
{
    const char *p = text ? text : "";
    int n = 0;

    while (*p && n < max_lines) {
        while (*p && isspace((unsigned char)*p))
            p++;
        if (!*p)
            break;
        char line[512] = "";
        while (*p) {
            const char *ws = p;
            while (*p && !isspace((unsigned char)*p))
                p++;
            size_t wl = (size_t)(p - ws);
            if (wl > 200)
                wl = 200;
            char word[220], cand[760];
            memcpy(word, ws, wl);
            word[wl] = '\0';
            if (line[0])
                snprintf(cand, sizeof(cand), "%s %s", line, word);
            else
                snprintf(cand, sizeof(cand), "%s", word);
            if (!line[0] || ui_text_width(fpx, cand) <= max_w) {
                snprintf(line, sizeof(line), "%s", cand);
            } else {
                p = ws;
                break;
            }
        }
        if (n == max_lines - 1) {
            while (*p && isspace((unsigned char)*p))
                p++;
            if (*p) {
                char rest[1500];
                size_t used = (size_t)snprintf(rest, sizeof(rest), "%s", line);
                if (used > 0 && used + 2 < sizeof(rest)) {
                    rest[used++] = ' ';
                    rest[used] = '\0';
                }
                if (used < sizeof(rest))
                    snprintf(rest + used, sizeof(rest) - used, "%s", p);
                ui_fit(fpx, rest, max_w, out[n], 512);
                n++;
                break;
            }
        }
        ui_fit(fpx, line, max_w, out[n], 512);
        n++;
    }
    return n;
}

/* key picks the palette and arc placement deterministically; H scales the
 * live title and label so they stay in the standard type sizes. */
static uint32_t *generate_card(const char *key, const char *title, int kind, int backdrop,
                               int H, int tw, int th)
{
    uint32_t *px = malloc((size_t)tw * (size_t)th * 4);
    if (!px)
        return NULL;
    uint64_t kh = title_hash(key && *key ? key : (title ? title : "?"));
    const Palette *pal = &PALETTES[kh % (sizeof(PALETTES) / sizeof(PALETTES[0]))];
    float var = (float)((kh >> 11) & 255u) / 255.0f;
    float w = (float)tw, h = (float)th;

    /* One large cropped arc on the right, like the edge of a cinnamon roll. */
    float cx = backdrop ? w * (0.84f + 0.06f * var) : w * (0.90f + 0.10f * var);
    float cy = backdrop ? h * (0.40f + 0.14f * var) : h * (0.28f + 0.14f * var);
    float rad = backdrop ? h * (0.42f + 0.10f * var) : w * (0.50f + 0.10f * var);
    float thick = backdrop ? h * (0.085f + 0.02f * var) : w * (0.12f + 0.02f * var);
    float half_t = thick * 0.5f;

    for (int y = 0; y < th; y++) {
        uint32_t *row = px + (size_t)y * tw;
        float v = (float)y / (h > 1.0f ? h - 1.0f : 1.0f);
        for (int x = 0; x < tw; x++) {
            float u = (float)x / (w > 1.0f ? w - 1.0f : 1.0f);
            uint32_t col;
            if (backdrop) {
                /* Quiet ink on the left where the live copy sits, colour on the right. */
                uint32_t right = mix_col(pal->top, pal->bottom, clamp01(v * 0.9f));
                float f = u * u * 0.86f;
                col = mix_col(0xFF101012u, right, f);
            } else {
                col = mix_col(pal->top, pal->bottom, clamp01(v * 0.86f + u * 0.10f));
            }
            float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy;
            float dist = sqrtf(dx * dx + dy * dy);
            float band = fabsf(dist - rad);
            float cov = half_t - band + 0.5f;
            if (cov > 0.0f) {
                if (cov > 1.0f)
                    cov = 1.0f;
                col = mix_col(col, pal->arc, cov * (backdrop ? 0.50f : 0.62f));
            }
            row[x] = col;
        }
    }

    if (!backdrop) {
        /* Generated covers carry the title and kind, set live at standard sizes. */
        int pad = uk_px(H, 10.0f);
        if (pad < 4)
            pad = 4;
        int max_w = tw - 2 * pad;
        int tpx = uk_font(H, UK_T_BODY);
        int lpx = uk_font(H, UK_T_META);
        int step = uk_px(H, UK_L_META);
        char lines[3][512];
        int n = card_wrap(tpx, title && *title ? title : "Untitled", max_w, lines, 3);
        int label_base = pad + lpx;
        uint32_t label_col = mix_col(pal->arc, UK_PAPER, 0.55f);
        ui_text(px, tw, th, pad, label_base, lpx, kind == 0 ? "Series" : "Film", label_col);
        int last_base = th - pad;
        int first_base = last_base - (n > 0 ? n - 1 : 0) * step;
        for (int i = 0; i < n; i++)
            ui_text(px, tw, th, pad, first_base + i * step, tpx, lines[i], UK_PAPER);
    }
    return px;
}

/* --- blitting with rounded corners --------------------------------------- */

static void draw_entry(uint32_t *fb, int W, int H, Entry *e,
                       float x, float y, float w, float h, float radius)
{
    float s = uk_scale(H);
    int ox = (int)lroundf(x * s), oy = (int)lroundf(y * s);
    int ex = (int)lroundf((x + w) * s), ey = (int)lroundf((y + h) * s);
    int x0 = ox, y0 = oy, x1 = ex, y1 = ey;
    int iw = e->w, ih = e->h;

    if (x1 <= x0 || y1 <= y0)
        return;
    /* clip_box equivalent, honouring the ui clip set by uk_clip() */
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    {
        int cx0 = 0, cy0 = 0, cx1 = W, cy1 = H;
        uk_clip_bounds(W, H, &cx0, &cy0, &cx1, &cy1);
        if (x0 < cx0) x0 = cx0;
        if (y0 < cy0) y0 = cy0;
        if (x1 > cx1) x1 = cx1;
        if (y1 > cy1) y1 = cy1;
    }
    if (x0 >= x1 || y0 >= y1)
        return;

    float rad = radius * s;
    float hw = iw * 0.5f, hh = ih * 0.5f;
    if (rad > hw) rad = hw;
    if (rad > hh) rad = hh;
    if (rad < 0.0f) rad = 0.0f;
    float pcx = ox + hw, pcy = oy + hh;
    float inx = hw - rad, iny = hh - rad;

    for (int py = y0; py < y1; py++) {
        int sy = py - oy;
        if (sy < 0 || sy >= ih)
            continue;
        uint32_t *dst = fb + (size_t)py * W;
        const uint32_t *src = e->px + (size_t)sy * iw;
        int row_inner = 0;
        float dy = 0.0f;
        if (rad > 0.0f) {
            float t = fabsf((float)py + 0.5f - pcy) - iny;
            if (t > 0.0f)
                dy = t;
            else {
                dy = 0.0f;
                row_inner = 1;
            }
        }
        for (int px = x0; px < x1; px++) {
            int sx = px - ox;
            if (sx < 0 || sx >= iw)
                continue;
            if (rad <= 0.0f || row_inner) {
                dst[px] = src[sx];
                continue;
            }
            float dxv = fabsf((float)px + 0.5f - pcx) - inx;
            float adx = dxv > 0.0f ? dxv : 0.0f;
            float sd = sqrtf(adx * adx + dy * dy) + (dxv > dy ? (dxv < 0.0f ? dxv : 0.0f) : (dy < 0.0f ? dy : 0.0f)) - rad;
            float cov = 0.5f - sd;
            if (cov <= 0.0f)
                continue;
            uint32_t sc = src[sx];
            if (cov >= 1.0f) {
                dst[px] = sc;
                continue;
            }
            uint32_t dc = dst[px];
            unsigned a = (unsigned)(cov * 256.0f + 0.5f);
            if (a > 256) a = 256;
            unsigned ia = 256 - a;
            unsigned r = (((dc >> 16) & 255) * ia + ((sc >> 16) & 255) * a) >> 8;
            unsigned g = (((dc >> 8) & 255) * ia + ((sc >> 8) & 255) * a) >> 8;
            unsigned b = ((dc & 255) * ia + (sc & 255) * a) >> 8;
            dst[px] = 0xFF000000u | r << 16 | g << 8 | b;
        }
    }
}

static void target_size(int W, int H, float x, float y, float w, float h, int *tw, int *th)
{
    float s = uk_scale(H);
    (void)W;
    int x0 = (int)lroundf(x * s), y0 = (int)lroundf(y * s);
    int x1 = (int)lroundf((x + w) * s), y1 = (int)lroundf((y + h) * s);
    *tw = x1 - x0;
    *th = y1 - y0;
    if (*tw < 1) *tw = 1;
    if (*th < 1) *th = 1;
    if (*tw > 2400) *tw = 2400;
    if (*th > 1600) *th = 1600;
}

int art_draw_path(uint32_t *fb, int W, int H, const char *path,
                  float x, float y, float w, float h, float radius)
{
    int tw, th;
    Entry *e;

    if (!path || !*path)
        return 0;
    target_size(W, H, x, y, w, h, &tw, &th);
    e = cache_find(path, tw, th);
    if (!e) {
        uint32_t *px = decode_cover(path, tw, th);
        if (!px)
            return 0;
        e = cache_put(path, tw, th, px);
        if (!e)
            return 0;
    }
    draw_entry(fb, W, H, e, x, y, w, h, radius);
    return 1;
}

void art_draw_generated(uint32_t *fb, int W, int H, const char *key, const char *title, int kind,
                        int backdrop, float x, float y, float w, float h, float radius)
{
    char ck[1240];
    int tw, th;
    Entry *e;

    target_size(W, H, x, y, w, h, &tw, &th);
    snprintf(ck, sizeof(ck), "@g:%s:%d:%d:%llx", key ? key : "?", kind, backdrop,
             title_hash(title ? title : ""));
    e = cache_find(ck, tw, th);
    if (!e) {
        /* The placeholder's monogram is drawn into its own small bitmap, so
         * temporarily lift the screen clip set by the scrolling panel. */
        ui_clear_clip();
        uint32_t *px = generate_card(key, title ? title : "Untitled", kind, backdrop, H, tw, th);
        uk_clip_reapply();
        if (!px)
            return;
        e = cache_put(ck, tw, th, px);
        if (!e)
            return;
    }
    draw_entry(fb, W, H, e, x, y, w, h, radius);
}
