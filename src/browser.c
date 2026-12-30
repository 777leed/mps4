/* Cinnamonroll's library screens: Home, Browse, Search, title pages,
 * Settings and the raw Files fallback. Drawn in a 1280x720 design space with
 * uikit and artwork; every frame goes into the cached staging buffer, so
 * rounded cards, gradients and artwork blits are affordable on the PS4. */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "artwork.h"
#include "backdrop.h"
#include "browser.h"
#include "console.h"
#include "history.h"
#include "library.h"
#include "online.h"
#include "osd.h"
#include "plat.h"
#include "settings.h"
#include "ui.h"
#include "uikit.h"

#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

#define MAX_CONT    32
#define MAX_LIST    4096
#define MAX_SEASONS 64
#define PATH_LEN    1200
#define DESIGN_W    1280.0f
#define DESIGN_H    720.0f

typedef enum {
    SCR_HOME = 0, SCR_BROWSE, SCR_SEARCH, SCR_SETTINGS, SCR_SHOW, SCR_MOVIE, SCR_FILES
} Screen;

enum { TAB_HOME = 0, TAB_BROWSE, TAB_SEARCH, TAB_SETTINGS };
enum { HERO_TYPE = 0, CONT_TYPE = 1, SHOWS_TYPE = 2, MOVIES_TYPE = 3 };
enum { KB_SEARCH = 0, KB_TMDB = 1 };
enum { SHOW_BTN = 0, SHOW_SEASONS = 1, SHOW_EPS = 2 };

typedef struct {
    char path[1200];
    double pos, dur;
    long long last;
    int item, ep;
} ContCard;

typedef struct {
    int  is_dir;
    char name[300];
} FileEntry;

typedef struct {
    int      initialized;
    Screen   screen, return_screen;
    int      tab;
    int      home_row;
    int      home_hero_btn;
    int      home_sel[4];
    float    home_scroll;
    float    home_row_scroll[4];

    int      browse_chip, browse_chip_focus;
    int      browse_sel;
    float    browse_scroll;

    char     search[160];
    int      search_focus;
    int      search_sel;
    float    search_scroll;

    int      detail_index;
    int      show_focus, show_btn, show_season, show_ep_sel;
    float    show_scroll;
    int      show_seasons[MAX_SEASONS];
    int      show_nseasons;
    int      movie_btn;

    int      settings_sel;

    char     files_root[PATH_LEN];
    char     files_cur[PATH_LEN];
    FileEntry *files;
    int      files_count, files_sel;
    float    files_scroll;

    char     toast[220];
    double   toast_until;
    uint64_t last_frame_us;
    int      online_was_active;
} BState;

static BState B;

/* --- forward declarations ------------------------------------------------ */
static void render_frame(double dt);
static void open_show(int index);
static void open_movie(int index);
static void open_files(void);
static void open_keyboard(int target);
static void settings_activate(int row);

/* --- small helpers ------------------------------------------------------- */

static double now_seconds(void)
{
    return (double)plat_time_us() / 1000000.0;
}

static void toast(const char *text)
{
    snprintf(B.toast, sizeof(B.toast), "%s", text);
    B.toast_until = now_seconds() + 2.8;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static void smooth_to(float *cur, float target, double dt, float rate)
{
    if (dt <= 0.0)
        return;
    float k = 1.0f - expf(-(float)dt * rate);
    *cur += (target - *cur) * k;
    if (fabsf(target - *cur) < 0.4f)
        *cur = target;
}

static void fmt_time(double sec, char *out, size_t size)
{
    long s = (long)(sec + 0.5);

    if (s < 0)
        s = 0;
    long h = s / 3600, m = (s / 60) % 60, r = s % 60;
    if (h > 0)
        snprintf(out, size, "%ld:%02ld:%02ld", h, m, r);
    else
        snprintf(out, size, "%ld:%02ld", m, r);
}

static const char *item_poster(const LibItem *it)
{
    if (it->poster_local[0])
        return it->poster_local;
    if (it->poster_online[0])
        return it->poster_online;
    return NULL;
}

static const char *item_backdrop(const LibItem *it)
{
    if (it->backdrop_local[0])
        return it->backdrop_local;
    if (it->backdrop_online[0])
        return it->backdrop_online;
    return NULL;
}

static const char *item_key(const LibItem *it)
{
    return it->meta_key[0] ? it->meta_key : it->title;
}

static const char *item_provider(const LibItem *it)
{
    return it->provider[0] ? it->provider : "LOCAL";
}

static void draw_poster(uint32_t *fb, int W, int H, const LibItem *it,
                        float x, float y, float w, float h, float radius)
{
    const char *p = item_poster(it);

    if (p && art_draw_path(fb, W, H, p, x, y, w, h, radius))
        return;
    art_draw_generated(fb, W, H, item_key(it), it->title, it->kind, 0, x, y, w, h, radius);
}

static void draw_backdrop(uint32_t *fb, int W, int H, const LibItem *it,
                          float x, float y, float w, float h, float radius)
{
    const char *p = item_backdrop(it);

    if (p && art_draw_path(fb, W, H, p, x, y, w, h, radius))
        return;
    art_draw_generated(fb, W, H, item_key(it), it->title, it->kind, 1, x, y, w, h, radius);
}

static void draw_ep_thumb(uint32_t *fb, int W, int H, const LibItem *it, const LibEpisode *ep,
                          float x, float y, float w, float h, float radius)
{
    const char *p = item_backdrop(it);

    if (p && art_draw_path(fb, W, H, p, x, y, w, h, radius))
        return;
    char key[120];
    snprintf(key, sizeof(key), "%s:%d:%d", item_key(it), ep->season, ep->episode);
    art_draw_generated(fb, W, H, key, ep->title, LIB_SHOW, 1, x, y, w, h, radius);
}

/* The Continue Watching cards, built from watch history. Called with the
 * library lock held. Sorted most recently watched first. */
static int cont_build_locked(ContCard *out, int max)
{
    Library *lib = library_get();
    int n = 0;

    for (int i = 0; i < history_count() && n < max; i++) {
        const HistoryEntry *h = history_at(i);
        if (!h || h->finished || h->position <= 0.0)
            continue;
        int item = -1, ep = -1;
        for (int k = 0; k < lib->count && item < 0; k++) {
            LibItem *it = &lib->items[k];
            if (it->kind == LIB_MOVIE) {
                if (strcmp(it->movie_path, h->path) == 0) {
                    item = k;
                    ep = -1;
                }
            } else {
                for (int e = 0; e < it->n_eps; e++) {
                    if (strcmp(it->eps[e].path, h->path) == 0) {
                        item = k;
                        ep = e;
                        break;
                    }
                }
            }
        }
        if (item < 0)
            continue;
        ContCard *c = &out[n++];
        memset(c, 0, sizeof(*c));
        snprintf(c->path, sizeof(c->path), "%s", h->path);
        c->pos = h->position;
        c->dur = h->duration;
        c->last = h->last;
        c->item = item;
        c->ep = ep;
    }
    for (int i = 1; i < n; i++) {
        ContCard key = out[i];
        int j = i - 1;
        while (j >= 0 && out[j].last < key.last) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = key;
    }
    return n;
}

/* Finds in-progress history for a show (most recent episode) or a movie. */
static int item_resume_pos_locked(const LibItem *it, char *path, size_t path_size,
                                  double *pos, char *label, size_t label_size)
{
    if (it->kind == LIB_MOVIE) {
        const HistoryEntry *h = history_find(it->movie_path);
        if (h && !h->finished && h->position > 0.0) {
            if (path) snprintf(path, path_size, "%s", it->movie_path);
            if (pos) *pos = h->position;
            if (label) snprintf(label, label_size, "Resume");
            return 1;
        }
        return 0;
    }
    for (int e = 0; e < it->n_eps; e++) {
        const HistoryEntry *h = history_find(it->eps[e].path);
        if (h && !h->finished && h->position > 0.0) {
            if (path) snprintf(path, path_size, "%s", it->eps[e].path);
            if (pos) *pos = h->position;
            if (label)
                snprintf(label, label_size, "Resume S%d E%d", it->eps[e].season, it->eps[e].episode);
            return 1;
        }
    }
    return 0;
}

static int count_shows_locked(const Library *lib)
{
    int n = 0;
    for (int i = 0; i < lib->count; i++)
        if (lib->items[i].kind == LIB_SHOW)
            n++;
    return n;
}

static int count_movies_locked(const Library *lib)
{
    int n = 0;
    for (int i = 0; i < lib->count; i++)
        if (lib->items[i].kind == LIB_MOVIE)
            n++;
    return n;
}

/* --- generic pieces ------------------------------------------------------ */

static void draw_action_button(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                               const char *label, int primary, int focused, int play_icon)
{
    if (focused) {
        uk_rrect(fb, W, H, x - 4, y - 4, w + 8, h + 8, (h + 8) * 0.5f, UK_BERRY, 70);
        uk_rrect_line(fb, W, H, x - 3, y - 3, w + 6, h + 6, (h + 6) * 0.5f, 2.0f, UK_CREAM, 230);
    }
    uk_rrect(fb, W, H, x, y, w, h, h * 0.5f, primary ? UK_BERRY : UK_PANEL_HI, primary ? 255 : 235);
    uint32_t fg = primary ? UK_ESPRESSO : UK_CREAM;
    float tw = uk_text_w(H, 16.5f, label);
    float total = tw + (play_icon ? 24.0f : 0.0f);
    float tx = x + (w - total) * 0.5f;
    if (play_icon) {
        uk_play_icon(fb, W, H, tx + 8.0f, y + h * 0.5f, 8.5f, fg, 255);
        tx += 24.0f;
    }
    uk_text(fb, W, H, tx, y + h * 0.5f + 5.5f, 16.5f, label, fg);
}

static void draw_chip(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                      const char *label, int active, int focused)
{
    if (focused) {
        uk_rrect(fb, W, H, x - 3, y - 3, w + 6, h + 6, (h + 6) * 0.5f, UK_BERRY, 70);
        uk_rrect_line(fb, W, H, x - 2, y - 2, w + 4, h + 4, (h + 4) * 0.5f, 2.0f, UK_CREAM, 235);
    }
    uk_rrect(fb, W, H, x, y, w, h, h * 0.5f, active ? UK_BERRY : UK_PANEL_HI, active ? 255 : 220);
    uint32_t fg = active ? UK_ESPRESSO : UK_SOFT;
    float tw = uk_text_w(H, 15.0f, label);
    uk_text(fb, W, H, x + (w - tw) * 0.5f, y + h * 0.5f + 5.0f, 15.0f, label, fg);
}

static void draw_progress(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                          double pos, double dur)
{
    float f = dur > 0.0 ? (float)(pos / dur) : 0.0f;

    f = clampf(f, 0.0f, 1.0f);
    uk_rrect(fb, W, H, x, y, w, h, h * 0.5f, UK_ESPRESSO, 200);
    if (f > 0.002f)
        uk_rrect(fb, W, H, x, y, w * f, h, h * 0.5f, UK_BERRY, 255);
}

static void draw_eyebrow(uint32_t *fb, int W, int H, float x, float baseline, const char *text)
{
    uk_text(fb, W, H, x, baseline, 13.0f, text, UK_BERRY);
}

static void draw_ring(uint32_t *fb, int W, int H, float x, float y, float w, float h, float r)
{
    uk_rrect(fb, W, H, x - 5, y - 5, w + 10, h + 10, r + 5, UK_BERRY, 56);
    uk_rrect_line(fb, W, H, x - 3, y - 3, w + 6, h + 6, r + 3, 2.5f, UK_BERRY, 255);
    uk_rrect_line(fb, W, H, x - 1, y - 1, w + 2, h + 2, r + 1, 1.0f, UK_CREAM, 220);
}

static void draw_topbar(uint32_t *fb, int W, int H, int active_tab)
{
    static const char *tabs[] = { "Home", "Browse", "Search", "Settings" };

    uk_gradient_v(fb, W, H, 0, 0, DESIGN_W, 84, UK_ESPRESSO, 210, 0);
    uk_text(fb, W, H, 64, 41, 27.0f, "cinnamonroll", UK_BERRY);
    uk_circle(fb, W, H, 244, 31, 3.0f, UK_CINNAMON, 255);

    float widths[4], gap = 26.0f, total = 0.0f;
    for (int i = 0; i < 4; i++) {
        widths[i] = uk_text_w(H, 15.5f, tabs[i]);
        total += widths[i] + (i ? gap : 0.0f);
    }
    float x = DESIGN_W - 64.0f - total;
    for (int i = 0; i < 4; i++) {
        if (i == active_tab) {
            uk_rrect(fb, W, H, x - 15, 14, widths[i] + 30, 32, 16, UK_BERRY, 34);
            uk_text(fb, W, H, x, 36, 15.5f, tabs[i], UK_CREAM);
            uk_rrect(fb, W, H, x + widths[i] * 0.5f - 9, 49, 18, 2.5f, 1.2f, UK_BERRY, 255);
        } else {
            uk_text(fb, W, H, x, 36, 15.5f, tabs[i], UK_MUTED);
        }
        x += widths[i] + gap;
    }
}

static void draw_footer_bg(uint32_t *fb, int W, int H)
{
    uk_gradient_v(fb, W, H, 0, 652, DESIGN_W, 68, UK_ESPRESSO, 0, 238);
}

static void draw_footer_hints(uint32_t *fb, int W, int H, int screen_kind)
{
    float x = 64.0f;

    if (screen_kind == 0) {                     /* detail pages */
        uk_hint(fb, W, H, &x, UK_BTN_CROSS, "Play");
        uk_hint(fb, W, H, &x, UK_BTN_SQUARE, "Start over");
        uk_hint(fb, W, H, &x, UK_BTN_CIRCLE, "Back");
    } else if (screen_kind == 1) {              /* keyboard */
        uk_hint(fb, W, H, &x, UK_BTN_CROSS, "Type");
        uk_hint(fb, W, H, &x, UK_BTN_SQUARE, "Delete");
        uk_hint(fb, W, H, &x, UK_BTN_TRIANGLE, "Clear");
        uk_hint(fb, W, H, &x, UK_BTN_OPTIONS, "Done");
        uk_hint(fb, W, H, &x, UK_BTN_CIRCLE, "Cancel");
    } else if (screen_kind == 2) {              /* files */
        uk_hint(fb, W, H, &x, UK_BTN_CROSS, "Open / Play");
        uk_hint(fb, W, H, &x, UK_BTN_CIRCLE, B.files_cur[0] && strcmp(B.files_cur, B.files_root) != 0 ? "Up" : "Back");
        uk_hint(fb, W, H, &x, UK_BTN_SQUARE, "Refresh");
    } else {
        uk_hint(fb, W, H, &x, UK_BTN_CROSS, "Select");
        uk_hint(fb, W, H, &x, UK_BTN_CIRCLE, "Back");
        if (screen_kind == 3) {
            uk_hint(fb, W, H, &x, UK_BTN_SQUARE, "Play");
            uk_hint(fb, W, H, &x, UK_BTN_L1, "L1 / R1  Tabs");
        } else if (screen_kind == 4) {
            uk_hint(fb, W, H, &x, UK_BTN_SQUARE, "Play");
            uk_hint(fb, W, H, &x, UK_BTN_L1, "L1 / R1  Tabs");
        } else if (screen_kind == 5) {
            uk_hint(fb, W, H, &x, UK_BTN_CIRCLE, "Back");
            uk_hint(fb, W, H, &x, UK_BTN_L1, "L1 / R1  Tabs");
        }
    }
}

static void draw_toast(uint32_t *fb, int W, int H)
{
    if (now_seconds() >= B.toast_until || !B.toast[0])
        return;
    float tw = uk_text_w(H, 15.5f, B.toast);
    if (tw > 1000.0f)
        tw = 1000.0f;
    float w = tw + 56.0f, x = (DESIGN_W - w) * 0.5f, y = 622.0f;
    uk_rrect(fb, W, H, x, y, w, 36, 18, UK_PANEL_HI, 246);
    uk_rrect_line(fb, W, H, x, y, w, 36, 18, 1.5f, UK_BERRY, 190);
    uk_text_fit(fb, W, H, x + 28, y + 23.5f, 15.5f, B.toast, w - 56, UK_CREAM);
}

/* --- fallback on-screen keyboard ----------------------------------------- */

static const char *const KB_ROWS[4][10] = {
    { "A", "B", "C", "D", "E", "F", "G", "H", "I", "J" },
    { "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T" },
    { "U", "V", "W", "X", "Y", "Z", "0", "1", "2", "3" },
    { "4", "5", "6", "7", "8", "9", "'", "-", ".", "_" },
};
static const char *const KB_ACTIONS[4] = { "Shift", "Space", "Delete", "Done" };

static struct {
    int  open, target, password, caps;
    int  row, col;
    char buf[256];
    char title[80];
} KB;

static void kb_set_buffer(char *dst, const char *src, size_t size)
{
    if (dst && size > 0) {
        snprintf(dst, size, "%s", src ? src : "");
    }
}

static void kb_open_fallback(int target, const char *title, const char *initial, int password)
{
    memset(&KB, 0, sizeof(KB));
    KB.open = 1;
    KB.target = target;
    KB.password = password;
    KB.caps = target == KB_SEARCH ? 1 : 0;
    KB.row = 0;
    KB.col = 0;
    kb_set_buffer(KB.buf, initial, sizeof(KB.buf));
    snprintf(KB.title, sizeof(KB.title), "%s", title);
}

static void kb_append(const char *s)
{
    size_t len = strlen(KB.buf), add = strlen(s);
    if (len + add + 1 < sizeof(KB.buf))
        memcpy(KB.buf + len, s, add + 1);
}

static void kb_delete(void)
{
    size_t len = strlen(KB.buf);
    if (len == 0)
        return;
    len--;
    while (len > 0 && ((unsigned char)KB.buf[len] & 0xC0) == 0x80)
        len--;
    KB.buf[len] = '\0';
}

static void kb_draw(uint32_t *fb, int W, int H)
{
    uk_clip_reset();
    uk_rect(fb, W, H, 0, 0, DESIGN_W, DESIGN_H, UK_ESPRESSO, 165);
    float px = 154.0f, py = 96.0f, pw = 972.0f, ph = 476.0f;

    uk_rrect(fb, W, H, px + 6, py + 8, pw, ph, 22, 0xFF000000u, 120);
    uk_rrect(fb, W, H, px, py, pw, ph, 22, UK_PANEL, 252);
    uk_rrect_line(fb, W, H, px, py, pw, ph, 22, 1.5f, UK_CINNAMON, 120);
    uk_text(fb, W, H, px + 42, py + 48, 21.0f, KB.title, UK_CREAM);

    /* text field */
    float fx = px + 42, fy = py + 62, fw = pw - 84, fh = 48;
    uk_rrect(fb, W, H, fx, fy, fw, fh, 12, UK_ESPRESSO, 230);
    uk_rrect_line(fb, W, H, fx, fy, fw, fh, 12, 1.5f, UK_BERRY, 180);
    char shown[300];
    if (KB.password) {
        size_t n = strlen(KB.buf);
        if (n > 80)
            n = 80;
        memset(shown, '*', n);
        shown[n] = '\0';
    } else {
        snprintf(shown, sizeof(shown), "%s", KB.buf);
    }
    int blink = (int)(now_seconds() * 2.0) % 2 == 0;
    float tx = fx + 16;
    if (shown[0]) {
        tx = uk_text_fit(fb, W, H, tx, fy + 31, 20.0f, shown, fw - 44, UK_CREAM);
    } else if (!KB.password) {
        uk_text(fb, W, H, tx, fy + 31, 18.0f, "Type here...", UK_DIM);
        tx += uk_text_w(H, 18.0f, "Type here...");
    }
    if (blink || shown[0])
        uk_rrect(fb, W, H, tx + 2, fy + 12, 2, 24, 1, UK_BERRY, blink ? 255 : 70);

    /* letter, number and symbol keys */
    float key_w = 72.0f, key_h = 44.0f, gap = 10.0f;
    float gx = (DESIGN_W - (10 * key_w + 9 * gap)) * 0.5f;
    float gy = py + 132.0f;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 10; c++) {
            float x = gx + c * (key_w + gap), y = gy + r * 54.0f;
            int focused = KB.row == r && KB.col == c;
            char label[4];
            const char *src = KB_ROWS[r][c];
            if (r < 3 && !KB.caps && src[0] >= 'A' && src[0] <= 'Z') {
                label[0] = (char)(src[0] - 'A' + 'a');
                label[1] = '\0';
            } else {
                snprintf(label, sizeof(label), "%s", src);
            }
            if (focused) {
                uk_rrect(fb, W, H, x - 3, y - 3, key_w + 6, key_h + 6, 11, UK_BERRY, 70);
                uk_rrect(fb, W, H, x, y, key_w, key_h, 9, UK_BERRY, 255);
            } else {
                uk_rrect(fb, W, H, x, y, key_w, key_h, 9, UK_PANEL_HI, 240);
            }
            float tw = uk_text_w(H, 17.0f, label);
            uk_text(fb, W, H, x + (key_w - tw) * 0.5f, y + 28.0f, 17.0f, label, focused ? UK_ESPRESSO : UK_CREAM);
        }
    }

    /* action keys */
    float aw = 192.0f, agap = 12.0f, ah = 44.0f;
    float ax0 = (DESIGN_W - (4 * aw + 3 * agap)) * 0.5f;
    float ay = gy + 4 * 54.0f + 4.0f;
    for (int i = 0; i < 4; i++) {
        float x = ax0 + i * (aw + agap);
        int focused = KB.row == 4 && KB.col == i;
        int active = (i == 0 && KB.caps);
        if (focused) {
            uk_rrect(fb, W, H, x - 3, ay - 3, aw + 6, ah + 6, 12, UK_BERRY, 70);
            uk_rrect(fb, W, H, x, ay, aw, ah, 10, UK_BERRY, 255);
        } else {
            uk_rrect(fb, W, H, x, ay, aw, ah, 10, active ? UK_BERRY_DEEP : UK_PANEL_HI, active ? 220 : 240);
        }
        uint32_t fg = focused ? UK_ESPRESSO : (active ? UK_CREAM : UK_SOFT);
        float tw = uk_text_w(H, 15.5f, KB_ACTIONS[i]);
        uk_text(fb, W, H, x + (aw - tw) * 0.5f, ay + ah * 0.5f + 5.5f, 15.5f, KB_ACTIONS[i], fg);
    }
}

static void kb_apply_and_close(int accept)
{
    if (accept) {
        if (KB.target == KB_SEARCH) {
            snprintf(B.search, sizeof(B.search), "%s", KB.buf);
            B.search_sel = 0;
            B.search_scroll = 0.0f;
            B.search_focus = 1;
        } else if (KB.target == KB_TMDB) {
            Settings *st = settings_get();
            snprintf(st->tmdb_key, sizeof(st->tmdb_key), "%s", KB.buf);
            settings_save();
            library_mark_refresh();
            online_kick();
            toast(st->tmdb_key[0] ? "TMDB key saved - refreshing artwork" : "TMDB key cleared");
        }
    }
    KB.open = 0;
}

/* Returns 1 when the keyboard consumed input for this frame. */
static int kb_handle(unsigned pressed)
{
    if (!KB.open)
        return 0;
    if (pressed & (PAD_RIGHT | PAD_LEFT)) {
        int maxc = KB.row == 4 ? 3 : 9;
        KB.col += (pressed & PAD_RIGHT) ? 1 : -1;
        if (KB.col < 0) KB.col = maxc;
        if (KB.col > maxc) KB.col = 0;
    } else if (pressed & (PAD_UP | PAD_DOWN)) {
        if (KB.row == 4) {
            if (pressed & PAD_UP) {
                int c = (KB.col * 9 + 1) / 3;
                KB.row = 3;
                KB.col = clampi(c, 0, 9);
            }
        } else {
            if (pressed & PAD_DOWN) {
                if (KB.row == 3) {
                    KB.row = 4;
                    KB.col = clampi((KB.col * 3 + 5) / 10, 0, 3);
                } else {
                    KB.row++;
                }
            } else {
                if (KB.row > 0)
                    KB.row--;
            }
        }
    } else if (pressed & PAD_CROSS) {
        if (KB.row == 4) {
            if (KB.col == 0)
                KB.caps = !KB.caps;
            else if (KB.col == 1)
                kb_append(" ");
            else if (KB.col == 2)
                kb_delete();
            else
                kb_apply_and_close(1);
        } else {
            char ch[4];
            const char *src = KB_ROWS[KB.row][KB.col];
            ch[0] = src[0];
            if (KB.row < 3 && !KB.caps && ch[0] >= 'A' && ch[0] <= 'Z')
                ch[0] = (char)(ch[0] - 'A' + 'a');
            ch[1] = '\0';
            kb_append(ch);
        }
    } else if (pressed & PAD_SQUARE) {
        kb_delete();
    } else if (pressed & PAD_TRIANGLE) {
        KB.buf[0] = '\0';
    } else if (pressed & PAD_OPTIONS) {
        kb_apply_and_close(1);
    } else if (pressed & PAD_CIRCLE) {
        kb_apply_and_close(0);
    }
    return 1;
}

/* Called when the system keyboard cannot be shown (or on the PC test host). */
static void redraw_once(void)
{
    render_frame(0.0);
}

static void open_keyboard(int target)
{
    const char *title = target == KB_SEARCH ? "Search your library" : "TMDB API key";
    char old[256];
    if (target == KB_SEARCH)
        snprintf(old, sizeof(old), "%s", B.search);
    else
        snprintf(old, sizeof(old), "%s", settings_get()->tmdb_key);

    char edit[256];
    snprintf(edit, sizeof(edit), "%s", old);
    int rc = plat_keyboard(title, edit, sizeof(edit), 0, redraw_once);
    if (rc == 1) {
        if (target == KB_SEARCH) {
            snprintf(B.search, sizeof(B.search), "%s", edit);
            B.search_sel = 0;
            B.search_scroll = 0.0f;
            B.search_focus = 1;
        } else {
            Settings *st = settings_get();
            snprintf(st->tmdb_key, sizeof(st->tmdb_key), "%s", edit);
            settings_save();
            library_mark_refresh();
            online_kick();
            toast(st->tmdb_key[0] ? "TMDB key saved - refreshing artwork" : "TMDB key cleared");
        }
    } else if (rc < 0) {
        kb_open_fallback(target, title, old, 0);
    }
}

/* --- picking a video ----------------------------------------------------- */

static struct {
    char   path[PATH_LEN];
    double start;
    int    ready;
} PICK;

static void play_path(const char *path, double start)
{
    if (!path || !*path)
        return;
    snprintf(PICK.path, sizeof(PICK.path), "%s", path);
    PICK.start = start > 0.0 ? start : 0.0;
    PICK.ready = 1;
}

static int contains_ci(const char *hay, const char *needle)
{
    if (!needle || !*needle)
        return 1;
    if (!hay)
        return 0;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == nl)
            return 1;
    }
    return 0;
}

static int nth_kind_locked(const Library *lib, int kind, int nth)
{
    for (int i = 0; i < lib->count; i++)
        if (lib->items[i].kind == kind && nth-- == 0)
            return i;
    return -1;
}

static int build_filtered_locked(int filter, int *out, int max)
{
    const Library *lib = library_get();
    int n = 0;
    for (int i = 0; i < lib->count && n < max; i++) {
        int kind = lib->items[i].kind;
        if (filter == 1 && kind != LIB_SHOW) continue;
        if (filter == 2 && kind != LIB_MOVIE) continue;
        out[n++] = i;
    }
    return n;
}

static int search_matches_locked(const LibItem *it, const char *query)
{
    if (!query || !*query)
        return 1;
    if (contains_ci(it->title, query) || contains_ci(it->provider, query) ||
        contains_ci(it->overview, query))
        return 1;
    if (it->kind == LIB_SHOW) {
        for (int e = 0; e < it->n_eps; e++)
            if (contains_ci(it->eps[e].title, query))
                return 1;
    }
    return 0;
}

static int build_search_locked(const char *query, int *out, int max)
{
    const Library *lib = library_get();
    int n = 0;
    for (int i = 0; i < lib->count && n < max; i++)
        if (search_matches_locked(&lib->items[i], query))
            out[n++] = i;
    return n;
}

/* --- Home ---------------------------------------------------------------- */

static int home_rows_locked(int *rows, int ncont, int nshows, int nmovies)
{
    int n = 0;
    rows[n++] = HERO_TYPE;
    if (ncont > 0) rows[n++] = CONT_TYPE;
    if (nshows > 0) rows[n++] = SHOWS_TYPE;
    if (nmovies > 0) rows[n++] = MOVIES_TYPE;
    return n;
}

static int home_type_count_locked(int type, int ncont, const Library *lib, int nshows, int nmovies)
{
    (void)lib;
    switch (type) {
    case HERO_TYPE: return 1;
    case CONT_TYPE: return ncont;
    case SHOWS_TYPE: return nshows;
    case MOVIES_TYPE: return nmovies;
    default: return 0;
    }
}

static float home_row_target(int type, int sel, int count)
{
    if (count <= 0 || sel <= 0)
        return 0.0f;
    float cw = type == CONT_TYPE ? 264.0f : 144.0f;
    float pitch = cw + 16.0f;
    float total = count * cw + (count - 1) * 16.0f;
    float maxs = total > 1152.0f ? total - 1152.0f : 0.0f;
    float lead = type == CONT_TYPE ? 150.0f : 62.0f;
    return clampf(sel * pitch - lead, 0.0f, maxs);
}

static void draw_continue_card(uint32_t *fb, int W, int H, const ContCard *c, const LibItem *it,
                               float x, float y, float w, float h, int focused)
{
    draw_backdrop(fb, W, H, it, x, y, w, h, 15.0f);
    uk_gradient_v(fb, W, H, x + 15, y + h - 70, w - 30, 64, UK_ESPRESSO, 0, 238);
    uk_gradient_h(fb, W, H, x + 15, y + h - 70, w - 30, 64, UK_ESPRESSO, 120, 0);
    char tag[64], title[240];
    if (it->kind == LIB_SHOW && c->ep >= 0 && c->ep < it->n_eps) {
        const LibEpisode *e = &it->eps[c->ep];
        snprintf(tag, sizeof(tag), "S%d E%d", e->season, e->episode);
        snprintf(title, sizeof(title), "%s", it->title);
    } else {
        snprintf(tag, sizeof(tag), "FILM");
        snprintf(title, sizeof(title), "%s", it->title);
    }
    uk_text(fb, W, H, x + 16, y + h - 39, 12.5f, tag, UK_BERRY);
    uk_text_fit(fb, W, H, x + 16, y + h - 18, 16.5f, title, w - 32, UK_CREAM);
    draw_progress(fb, W, H, x + 16, y + h - 9, w - 32, 3.5f, c->pos, c->dur);
    if (focused)
        draw_ring(fb, W, H, x, y, w, h, 15.0f);
}

static void draw_poster_card(uint32_t *fb, int W, int H, const LibItem *it,
                             float x, float y, float w, float h, int focused)
{
    draw_poster(fb, W, H, it, x, y, w, h, 13.0f);
    uk_gradient_v(fb, W, H, x + 12, y + h - 66, w - 24, 58, UK_ESPRESSO, 0, 232);
    char line[240];
    ui_fit(uk_font(H, 14.5f), it->title, uk_px(H, (w - 26.0f)), line, sizeof(line));
    uk_text(fb, W, H, x + 13, y + h - 13, 14.5f, line, UK_CREAM);
    if (it->kind == LIB_SHOW) {
        int ns = 0, last = -1;
        for (int e = 0; e < it->n_eps; e++) {
            if (it->eps[e].season != last) {
                ns++;
                last = it->eps[e].season;
            }
        }
        char sub[48];
        snprintf(sub, sizeof(sub), "%d season%s", ns, ns == 1 ? "" : "s");
        uk_text(fb, W, H, x + 13, y + h - 32, 11.5f, sub, UK_BERRY);
    } else if (it->year > 0) {
        char sub[24];
        snprintf(sub, sizeof(sub), "%d", it->year);
        uk_text(fb, W, H, x + 13, y + h - 32, 11.5f, sub, UK_BERRY);
    } else {
        uk_text(fb, W, H, x + 13, y + h - 32, 11.5f, "FILM", UK_BERRY);
    }
    if (focused)
        draw_ring(fb, W, H, x, y, w, h, 13.0f);
}

static void draw_home_row_title(uint32_t *fb, int W, int H, float x, float y, const char *text)
{
    uk_rrect(fb, W, H, x, y - 17, 4, 19, 2, UK_BERRY, 255);
    uk_text(fb, W, H, x + 15, y, 21.0f, text, UK_CREAM);
}

static void home_draw_empty(uint32_t *fb, int W, int H)
{
    uk_rrect(fb, W, H, 190, 160, 900, 372, 24, UK_PANEL, 235);
    uk_rrect_line(fb, W, H, 190, 160, 900, 372, 24, 1.5f, UK_CINNAMON, 110);
    art_draw_generated(fb, W, H, "empty-cinnamonroll", "Cinnamonroll", LIB_SHOW, 0,
                       240, 208, 160, 230, 16.0f);
    uk_text(fb, W, H, 448, 232, 35.0f, "Your library is waiting", UK_CREAM);
    uk_text_wrap(fb, W, H, 448, 272, 17.0f,
                 "Copy MKV and MP4 files or show folders into /data/video on the PS4, "
                 "then press Cross to scan again. Nothing leaves your console unless "
                 "you turn on online artwork.", 572, 4, 25.0f, UK_SOFT);
    draw_action_button(fb, W, H, 448, 408, 206, 44, "Scan /data/video", 1, 1, 0);
    draw_action_button(fb, W, H, 668, 408, 176, 44, "Open Files", 0, 0, 0);
    uk_text(fb, W, H, 448, 484, 14.0f, "Tip: each folder becomes a series; loose videos become films.", UK_MUTED);
    uk_text(fb, W, H, 448, 505, 14.0f, "Cross scans again, Square opens the raw file browser.", UK_MUTED);
}

static void home_draw(uint32_t *fb, int W, int H, double dt)
{
    library_lock();
    Library *lib = library_get();
    int total = lib->count;
    if (total == 0) {
        library_unlock();
        home_draw_empty(fb, W, H);
        return;
    }

    ContCard cont[MAX_CONT];
    int ncont = cont_build_locked(cont, MAX_CONT);
    int nshows = count_shows_locked(lib);
    int nmovies = count_movies_locked(lib);
    int rows[4], nrows = home_rows_locked(rows, ncont, nshows, nmovies);

    if (B.home_row >= nrows) B.home_row = nrows - 1;
    if (B.home_row < 0) B.home_row = 0;
    for (int r = 0; r < nrows; r++) {
        int type = rows[r];
        int count = home_type_count_locked(type, ncont, lib, nshows, nmovies);
        B.home_sel[type] = clampi(B.home_sel[type], 0, count > 0 ? count - 1 : 0);
    }

    /* Vertical layout in content coordinates. */
    float row_y[4] = { 0, 0, 0, 0 };
    float y = 348.0f;
    row_y[HERO_TYPE] = 0.0f;
    for (int r = 1; r < nrows; r++) {
        int type = rows[r];
        row_y[type] = y;
        y += type == CONT_TYPE ? 196.0f : 280.0f;
    }
    float content_bottom = y;
    float max_scroll = content_bottom > 596.0f ? content_bottom - 590.0f : 0.0f;
    float target = B.home_row == 0 ? 0.0f : row_y[rows[B.home_row]] - 92.0f;
    target = clampf(target, 0.0f, max_scroll);
    smooth_to(&B.home_scroll, target, dt, 11.0f);

    for (int t = CONT_TYPE; t <= MOVIES_TYPE; t++) {
        int count = home_type_count_locked(t, ncont, lib, nshows, nmovies);
        if (count > 0)
            smooth_to(&B.home_row_scroll[t], home_row_target(t, B.home_sel[t], count), dt, 13.0f);
    }

    int hero_idx = ncont > 0 && cont[0].item >= 0 && cont[0].item < total ? cont[0].item : 0;
    LibItem *hi = &lib->items[hero_idx];
    float scroll = B.home_scroll;

    uk_clip(W, H, 0, 64, DESIGN_W, 596);

    /* Hero backdrop with scrims and a solid floor below so rows stay readable. */
    float hy = -scroll;
    draw_backdrop(fb, W, H, hi, 0, hy, DESIGN_W, 420, 0);
    uk_gradient_v(fb, W, H, 0, hy + 170, DESIGN_W, 250, UK_ESPRESSO, 0, 255);
    uk_gradient_h(fb, W, H, 0, hy, 780, 420, UK_ESPRESSO, 238, 0);
    float floor_y = hy + 420;
    if (floor_y < 660)
        uk_rect(fb, W, H, 0, floor_y, DESIGN_W, 660 - floor_y + 2, UK_ESPRESSO, 255);

    /* Hero text */
    char eyebrow[96], primary[80], overview[760], clean_meta[160];
    snprintf(eyebrow, sizeof(eyebrow), "%s  •  %s", hi->kind == LIB_SHOW ? "FEATURED SERIES" : "FEATURED FILM",
             item_provider(hi));
    draw_eyebrow(fb, W, H, 64, hy + 104, eyebrow);
    uk_text_fit(fb, W, H, 64, hy + 160, 44.0f, hi->title, 720, UK_CREAM);

    int seasons = 0, last_season = -1;
    for (int e = 0; e < hi->n_eps; e++) {
        if (hi->eps[e].season != last_season) {
            seasons++;
            last_season = hi->eps[e].season;
        }
    }
    if (hi->kind == LIB_SHOW) {
        if (hi->year > 0)
            snprintf(clean_meta, sizeof(clean_meta), "%d  •  %d season%s  •  %d episodes", hi->year,
                     seasons, seasons == 1 ? "" : "s", hi->n_eps);
        else
            snprintf(clean_meta, sizeof(clean_meta), "%d season%s  •  %d episodes", seasons,
                     seasons == 1 ? "" : "s", hi->n_eps);
    } else {
        if (hi->year > 0)
            snprintf(clean_meta, sizeof(clean_meta), "%d  •  Film", hi->year);
        else
            snprintf(clean_meta, sizeof(clean_meta), "Film  •  Local library");
    }

    char resume_path[PATH_LEN] = "", resume_label[48] = "";
    double resume_pos = 0.0;
    int has_resume = item_resume_pos_locked(hi, resume_path, sizeof(resume_path), &resume_pos,
                                            resume_label, sizeof(resume_label));
    if (has_resume) {
        snprintf(primary, sizeof(primary), "%s", resume_label);
    } else if (hi->kind == LIB_SHOW && hi->n_eps > 0) {
        snprintf(primary, sizeof(primary), "Play S%d E%d", hi->eps[0].season, hi->eps[0].episode);
    } else {
        snprintf(primary, sizeof(primary), "Play");
    }
    if (hi->overview[0])
        snprintf(overview, sizeof(overview), "%s", hi->overview);
    else if (hi->kind == LIB_SHOW)
        snprintf(overview, sizeof(overview), "A complete series from your library, with %d episode%s ready to watch.",
                 hi->n_eps, hi->n_eps == 1 ? "" : "s");
    else
        snprintf(overview, sizeof(overview), "A film from your library, ready whenever you are.");

    uk_text(fb, W, H, 64, hy + 194, 15.5f, clean_meta, UK_SOFT);
    uk_text_wrap(fb, W, H, 64, hy + 226, 15.5f, overview, 610, 2, 21.0f, UK_SOFT);

    float btn_primary_w = 224.0f;
    float btn_secondary_w = 166.0f;
    draw_action_button(fb, W, H, 64, hy + 272, btn_primary_w, 43, primary, 1,
                       B.home_row == 0 && B.home_hero_btn == 0, 1);
    draw_action_button(fb, W, H, 64 + btn_primary_w + 14, hy + 272, btn_secondary_w, 43, "Details", 0,
                       B.home_row == 0 && B.home_hero_btn == 1, 0);

    /* Rows */
    for (int r = 1; r < nrows; r++) {
        int type = rows[r];
        float ry = row_y[type] - scroll;
        int focused_row = B.home_row == r;
        if (type == CONT_TYPE) {
            draw_home_row_title(fb, W, H, 64, ry + 24, "Continue Watching");
            float off = B.home_row_scroll[CONT_TYPE];
            for (int i = 0; i < ncont; i++) {
                float cx = 64 + i * (264.0f + 16.0f) - off;
                if (cx > DESIGN_W + 20 || cx + 264 < -20)
                    continue;
                int fi = cont[i].item;
                if (fi < 0 || fi >= lib->count) continue;
                draw_continue_card(fb, W, H, &cont[i], &lib->items[fi], cx, ry + 38, 264, 140,
                                   focused_row && B.home_sel[CONT_TYPE] == i);
            }
        } else {
            draw_home_row_title(fb, W, H, 64, ry + 24, type == SHOWS_TYPE ? "Shows" : "Movies");
            int nth = 0;
            float off = B.home_row_scroll[type];
            for (int k = 0; k < total; k++) {
                LibItem *it = &lib->items[k];
                if (it->kind != (type == SHOWS_TYPE ? LIB_SHOW : LIB_MOVIE))
                    continue;
                float cx = 64 + nth * (144.0f + 16.0f) - off;
                if (cx <= DESIGN_W + 20 && cx + 144 >= -20) {
                    draw_poster_card(fb, W, H, it, cx, ry + 38, 144, 208,
                                     focused_row && B.home_sel[type] == nth);
                    char cap[240];
                    ui_fit(uk_font(H, 14.0f), it->title, uk_px(H, 136), cap, sizeof(cap));
                    uint32_t col = (focused_row && B.home_sel[type] == nth) ? UK_BERRY : UK_MUTED;
                    uk_text(fb, W, H, cx + 3, ry + 38 + 208 + 21, 14.0f, cap, col);
                }
                nth++;
            }
        }
    }

    uk_clip_reset();
    library_unlock();
}

static void play_hero_locked(int hero_idx)
{
    Library *lib = library_get();
    if (hero_idx < 0 || hero_idx >= lib->count)
        return;
    LibItem *it = &lib->items[hero_idx];
    char path[PATH_LEN] = "";
    char label[48] = "";
    double pos = 0.0;
    if (item_resume_pos_locked(it, path, sizeof(path), &pos, label, sizeof(label))) {
        play_path(path, pos);
    } else if (it->kind == LIB_SHOW) {
        if (it->n_eps > 0)
            play_path(it->eps[0].path, 0.0);
    } else {
        play_path(it->movie_path, 0.0);
    }
}

static void home_input(unsigned pressed)
{
    if (!(pressed & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_CROSS | PAD_SQUARE)))
        return;

    library_lock();
    Library *lib = library_get();
    if (lib->count == 0) {
        library_unlock();
        if (pressed & PAD_CROSS) {
            library_scan();
            online_kick();
            art_cache_clear();
            toast("Library rescanned");
        } else if (pressed & PAD_SQUARE) {
            open_files();
        }
        return;
    }

    ContCard cont[MAX_CONT];
    int ncont = cont_build_locked(cont, MAX_CONT);
    int nshows = count_shows_locked(lib);
    int nmovies = count_movies_locked(lib);
    int rows[4], nrows = home_rows_locked(rows, ncont, nshows, nmovies);
    if (B.home_row >= nrows) B.home_row = nrows - 1;
    for (int r = 0; r < nrows; r++) {
        int type = rows[r];
        int count = home_type_count_locked(type, ncont, lib, nshows, nmovies);
        B.home_sel[type] = clampi(B.home_sel[type], 0, count > 0 ? count - 1 : 0);
    }

    int row = B.home_row;
    int type = rows[row];
    if (pressed & PAD_UP) {
        if (row > 0) B.home_row = row - 1;
    } else if (pressed & PAD_DOWN) {
        if (row + 1 < nrows) B.home_row = row + 1;
    } else if (pressed & (PAD_LEFT | PAD_RIGHT)) {
        int dir = (pressed & PAD_RIGHT) ? 1 : -1;
        if (type == HERO_TYPE) {
            B.home_hero_btn = clampi(B.home_hero_btn + dir, 0, 1);
        } else {
            int count = home_type_count_locked(type, ncont, lib, nshows, nmovies);
            B.home_sel[type] = clampi(B.home_sel[type] + dir, 0, count > 0 ? count - 1 : 0);
        }
    } else if (pressed & PAD_SQUARE) {
        if (type == HERO_TYPE || type == CONT_TYPE) {
            int hero_idx = ncont > 0 && cont[0].item >= 0 && cont[0].item < lib->count ? cont[0].item : 0;
            if (type == CONT_TYPE && ncont > 0) {
                int si = clampi(B.home_sel[CONT_TYPE], 0, ncont - 1);
                play_path(cont[si].path, cont[si].pos);
            } else {
                play_hero_locked(hero_idx);
            }
        } else if (type == SHOWS_TYPE) {
            int si = nth_kind_locked(lib, LIB_SHOW, B.home_sel[SHOWS_TYPE]);
            play_hero_locked(si);
        } else if (type == MOVIES_TYPE) {
            int si = nth_kind_locked(lib, LIB_MOVIE, B.home_sel[MOVIES_TYPE]);
            play_hero_locked(si);
        }
        library_unlock();
        return;
    } else if (pressed & PAD_CROSS) {
        int hero_idx = ncont > 0 && cont[0].item >= 0 && cont[0].item < lib->count ? cont[0].item : 0;
        if (type == HERO_TYPE) {
            if (B.home_hero_btn == 0) {
                play_hero_locked(hero_idx);
            } else {
                int hi = hero_idx, hk = lib->items[hi].kind;
                library_unlock();
                if (hk == LIB_SHOW) open_show(hi); else open_movie(hi);
                return;
            }
        } else if (type == CONT_TYPE && ncont > 0) {
            int si = clampi(B.home_sel[CONT_TYPE], 0, ncont - 1);
            play_path(cont[si].path, cont[si].pos);
        } else if (type == SHOWS_TYPE) {
            int si = nth_kind_locked(lib, LIB_SHOW, B.home_sel[SHOWS_TYPE]);
            library_unlock();
            open_show(si);
            return;
        } else if (type == MOVIES_TYPE) {
            int si = nth_kind_locked(lib, LIB_MOVIE, B.home_sel[MOVIES_TYPE]);
            library_unlock();
            open_movie(si);
            return;
        }
    }
    library_unlock();
}

/* --- Browse -------------------------------------------------------------- */

#define GRID_COLS    6
#define GRID_CX      117.0f
#define GRID_CY      170.0f
#define GRID_CW      156.0f
#define GRID_CH      234.0f
#define GRID_GX      22.0f
#define GRID_GY      16.0f
#define GRID_CLIP_H  486.0f

static float grid_scroll_target(int sel, int count)
{
    if (count <= 0)
        return 0.0f;
    int rows = (count + GRID_COLS - 1) / GRID_COLS;
    float total = rows * GRID_CH + (rows > 0 ? (rows - 1) * GRID_GY : 0.0f);
    float maxs = total > GRID_CLIP_H ? total - GRID_CLIP_H : 0.0f;
    float target = (float)(sel / GRID_COLS) * (GRID_CH + GRID_GY);
    return clampf(target, 0.0f, maxs);
}

static float chip_width(int H, const char *label)
{
    float w = uk_text_w(H, 15.0f, label) + 36.0f;
    return w < 74.0f ? 74.0f : w;
}

static void browse_draw(uint32_t *fb, int W, int H, double dt)
{
    static const char *chips[] = { "All", "Series", "Films" };
    int list[MAX_LIST];
    int n;

    library_lock();
    Library *lib = library_get();
    B.browse_chip = clampi(B.browse_chip, 0, 2);
    n = build_filtered_locked(B.browse_chip, list, MAX_LIST);
    if (n > 0)
        B.browse_sel = clampi(B.browse_sel, 0, n - 1);
    else
        B.browse_sel = 0;
    int total = lib->count;
    library_unlock();

    uk_text(fb, W, H, 64, 106, 31.0f, "Browse", UK_CREAM);
    char count_text[64];
    snprintf(count_text, sizeof(count_text), "%d title%s", n, n == 1 ? "" : "s");
    float cw = uk_text_w(H, 14.5f, count_text);
    uk_text(fb, W, H, DESIGN_W - 64 - cw, 105, 14.5f, count_text, UK_MUTED);

    float cx = 64.0f;
    for (int i = 0; i < 3; i++) {
        float w = chip_width(H, chips[i]);
        draw_chip(fb, W, H, cx, 122, w, 32, chips[i], i == B.browse_chip,
                  B.browse_chip_focus && i == B.browse_chip);
        cx += w + 10.0f;
    }
    float hint_w = uk_text_w(H, 13.5f, "Press Up for filters");
    if (!B.browse_chip_focus)
        uk_text(fb, W, H, DESIGN_W - 64 - hint_w, 143, 13.5f, "Press Up for filters", UK_DIM);

    smooth_to(&B.browse_scroll, grid_scroll_target(B.browse_sel, n), dt, 14.0f);

    if (total == 0) {
        uk_text(fb, W, H, 64, 330, 25.0f, "Nothing in the library yet", UK_CREAM);
        uk_text(fb, W, H, 64, 364, 16.0f, "Copy shows and films into /data/video, then rescan from Settings.", UK_SOFT);
        return;
    }
    if (n == 0) {
        const char *msg = B.browse_chip == 1 ? "No series in your library yet." : "No films in your library yet.";
        uk_text(fb, W, H, 64, 330, 25.0f, msg, UK_CREAM);
        uk_text(fb, W, H, 64, 364, 16.0f, "Choose another filter above.", UK_SOFT);
        return;
    }

    library_lock();
    lib = library_get();
    uk_clip(W, H, 0, 168, DESIGN_W, GRID_CLIP_H + 2);
    for (int i = 0; i < n; i++) {
        int col = i % GRID_COLS, row = i / GRID_COLS;
        float x = GRID_CX + col * (GRID_CW + GRID_GX);
        float y = GRID_CY + row * (GRID_CH + GRID_GY) - B.browse_scroll;
        if (y > 660 || y + GRID_CH < 160)
            continue;
        int idx = list[i];
        if (idx < 0 || idx >= lib->count)
            continue;
        int focused = !B.browse_chip_focus && i == B.browse_sel;
        draw_poster_card(fb, W, H, &lib->items[idx], x, y, GRID_CW, GRID_CH, focused);
    }
    uk_clip_reset();
    library_unlock();
}

static void browse_input(unsigned pressed)
{
    if (!(pressed & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_CROSS | PAD_SQUARE)))
        return;
    int list[MAX_LIST];
    library_lock();
    int n = build_filtered_locked(B.browse_chip, list, MAX_LIST);
    library_unlock();
    if (n > 0)
        B.browse_sel = clampi(B.browse_sel, 0, n - 1);
    else
        B.browse_sel = 0;

    if (pressed & PAD_UP) {
        if (!B.browse_chip_focus) {
            if (B.browse_sel < GRID_COLS) {
                B.browse_chip_focus = 1;
            } else {
                B.browse_sel -= GRID_COLS;
            }
        }
    } else if (pressed & PAD_DOWN) {
        if (B.browse_chip_focus) {
            if (n > 0)
                B.browse_chip_focus = 0;
        } else if (B.browse_sel + GRID_COLS < n) {
            B.browse_sel += GRID_COLS;
        }
    } else if (pressed & (PAD_LEFT | PAD_RIGHT)) {
        int dir = (pressed & PAD_RIGHT) ? 1 : -1;
        if (B.browse_chip_focus) {
            int next = (B.browse_chip + dir + 3) % 3;
            if (next != B.browse_chip) {
                B.browse_chip = next;
                B.browse_sel = 0;
                B.browse_scroll = 0.0f;
            }
        } else if (n > 0) {
            B.browse_sel = clampi(B.browse_sel + dir, 0, n - 1);
        }
    } else if (pressed & PAD_SQUARE) {
        if (!B.browse_chip_focus && n > 0) {
            library_lock();
            Library *lib = library_get();
            if (B.browse_sel < n && list[B.browse_sel] >= 0 && list[B.browse_sel] < lib->count)
                play_hero_locked(list[B.browse_sel]);
            library_unlock();
        }
    } else if (pressed & PAD_CROSS) {
        if (B.browse_chip_focus) {
            if (n > 0)
                B.browse_chip_focus = 0;
        } else if (n > 0 && B.browse_sel < n) {
            int idx = list[B.browse_sel];
            int kind = -1;
            library_lock();
            if (idx >= 0 && idx < library_get()->count)
                kind = library_get()->items[idx].kind;
            library_unlock();
            if (kind == LIB_SHOW) open_show(idx);
            else if (kind == LIB_MOVIE) open_movie(idx);
        }
    }
}

/* --- Search -------------------------------------------------------------- */

#define SEARCH_COLS   7
#define SEARCH_CX     88.0f
#define SEARCH_CY     194.0f
#define SEARCH_CW     144.0f
#define SEARCH_CH     204.0f
#define SEARCH_GX     16.0f
#define SEARCH_GY     16.0f
#define SEARCH_CLIP_H 456.0f

static float search_scroll_target(int sel, int count)
{
    if (count <= 0)
        return 0.0f;
    int rows = (count + SEARCH_COLS - 1) / SEARCH_COLS;
    float total = rows * SEARCH_CH + (rows > 0 ? (rows - 1) * SEARCH_GY : 0.0f);
    float maxs = total > SEARCH_CLIP_H ? total - SEARCH_CLIP_H : 0.0f;
    float target = (float)(sel / SEARCH_COLS) * (SEARCH_CH + SEARCH_GY);
    return clampf(target, 0.0f, maxs);
}

static void search_draw(uint32_t *fb, int W, int H, double dt)
{
    int list[MAX_LIST];
    int n;

    library_lock();
    Library *lib = library_get();
    n = build_search_locked(B.search, list, MAX_LIST);
    int total = lib->count;
    library_unlock();
    if (n > 0)
        B.search_sel = clampi(B.search_sel, 0, n - 1);
    else
        B.search_sel = 0;

    uk_text(fb, W, H, 64, 106, 31.0f, "Search", UK_CREAM);
    char count_text[80];
    if (B.search[0])
        snprintf(count_text, sizeof(count_text), "%d result%s", n, n == 1 ? "" : "s");
    else
        snprintf(count_text, sizeof(count_text), "%d title%s", n, n == 1 ? "" : "s");
    float cw = uk_text_w(H, 14.5f, count_text);
    uk_text(fb, W, H, DESIGN_W - 64 - cw, 105, 14.5f, count_text, UK_MUTED);

    float ix = 64, iy = 120, iw = 1152, ih = 52;
    int ifocus = B.search_focus == 0;
    if (ifocus) {
        uk_rrect(fb, W, H, ix - 4, iy - 4, iw + 8, ih + 8, 16, UK_BERRY, 48);
        uk_rrect_line(fb, W, H, ix - 2, iy - 2, iw + 4, ih + 4, 14, 2.0f, UK_BERRY, 235);
    }
    uk_rrect(fb, W, H, ix, iy, iw, ih, 13, UK_PANEL, 238);
    uk_rrect_line(fb, W, H, ix, iy, iw, ih, 13, 1.5f, ifocus ? UK_BERRY : UK_PANEL_HI, 210);

    char shown[200];
    float tx = ix + 20;
    if (B.search[0]) {
        if (ifocus) {
            char with_caret[220];
            snprintf(with_caret, sizeof(with_caret), "%s%s", B.search,
                     ((int)(now_seconds() * 2.0) % 2 == 0) ? "|" : "");
            tx = uk_text_fit(fb, W, H, tx, iy + 33, 19.0f, with_caret, iw - 200, UK_CREAM);
        } else {
            tx = uk_text_fit(fb, W, H, tx, iy + 33, 19.0f, B.search, iw - 200, UK_CREAM);
        }
    } else {
        if (ifocus) {
            snprintf(shown, sizeof(shown), "%s", ((int)(now_seconds() * 2.0) % 2 == 0) ? "|" : "");
            uk_text(fb, W, H, tx, iy + 33, 19.0f, "Search shows, films and episodes...", UK_DIM);
            float phw = uk_text_w(H, 19.0f, "Search shows, films and episodes...");
            uk_text(fb, W, H, tx + phw + 2, iy + 33, 19.0f, shown, UK_BERRY);
        } else {
            uk_text(fb, W, H, tx, iy + 33, 19.0f, "Search shows, films and episodes...", UK_DIM);
        }
    }
    const char *edit_hint = ifocus ? "Cross: type" : "Square: edit";
    float ehw = uk_text_w(H, 13.5f, edit_hint);
    uk_text(fb, W, H, ix + iw - 20 - ehw, iy + 32, 13.5f, edit_hint, ifocus ? UK_BERRY : UK_MUTED);

    smooth_to(&B.search_scroll, search_scroll_target(B.search_sel, n), dt, 14.0f);

    if (total == 0) {
        uk_text(fb, W, H, 64, 340, 25.0f, "Nothing to search yet", UK_CREAM);
        uk_text(fb, W, H, 64, 374, 16.0f, "Add videos to /data/video, then rescan from Settings.", UK_SOFT);
        return;
    }
    if (n == 0) {
        char msg[260];
        ui_fit(uk_font(H, 25.0f), B.search, uk_px(H, 760), msg, sizeof(msg));
        char line[340];
        snprintf(line, sizeof(line), "No titles match \"%s\"", msg);
        uk_text_fit(fb, W, H, 64, 342, 25.0f, line, 1100, UK_CREAM);
        uk_text(fb, W, H, 64, 380, 16.0f, "Try a shorter title, an episode name, or edit the search with Cross.", UK_SOFT);
        return;
    }

    library_lock();
    lib = library_get();
    uk_clip(W, H, 0, 190, DESIGN_W, SEARCH_CLIP_H + 4);
    for (int i = 0; i < n; i++) {
        int col = i % SEARCH_COLS, row = i / SEARCH_COLS;
        float x = SEARCH_CX + col * (SEARCH_CW + SEARCH_GX);
        float y = SEARCH_CY + row * (SEARCH_CH + SEARCH_GY) - B.search_scroll;
        if (y > 650 || y + SEARCH_CH < 188)
            continue;
        int idx = list[i];
        if (idx < 0 || idx >= lib->count)
            continue;
        int focused = B.search_focus == 1 && i == B.search_sel;
        draw_poster_card(fb, W, H, &lib->items[idx], x, y, SEARCH_CW, SEARCH_CH, focused);
    }
    uk_clip_reset();
    library_unlock();
}

static void search_input(unsigned pressed)
{
    if (!(pressed & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_CROSS | PAD_SQUARE)))
        return;
    int list[MAX_LIST];
    library_lock();
    int n = build_search_locked(B.search, list, MAX_LIST);
    library_unlock();
    if (n > 0)
        B.search_sel = clampi(B.search_sel, 0, n - 1);
    else
        B.search_sel = 0;

    if (pressed & PAD_UP) {
        if (B.search_focus == 1) {
            if (B.search_sel < SEARCH_COLS)
                B.search_focus = 0;
            else
                B.search_sel -= SEARCH_COLS;
        }
    } else if (pressed & PAD_DOWN) {
        if (B.search_focus == 0 && n > 0)
            B.search_focus = 1;
        else if (B.search_focus == 1 && B.search_sel + SEARCH_COLS < n)
            B.search_sel += SEARCH_COLS;
    } else if (pressed & (PAD_LEFT | PAD_RIGHT)) {
        if (B.search_focus == 1 && n > 0) {
            int dir = (pressed & PAD_RIGHT) ? 1 : -1;
            B.search_sel = clampi(B.search_sel + dir, 0, n - 1);
        }
    } else if (pressed & PAD_SQUARE) {
        if (B.search_focus == 0) {
            open_keyboard(KB_SEARCH);
        } else if (n > 0) {
            library_lock();
            if (B.search_sel < n && list[B.search_sel] >= 0 && list[B.search_sel] < library_get()->count)
                play_hero_locked(list[B.search_sel]);
            library_unlock();
        }
    } else if (pressed & PAD_CROSS) {
        if (B.search_focus == 0) {
            open_keyboard(KB_SEARCH);
        } else if (n > 0 && B.search_sel < n) {
            int idx = list[B.search_sel];
            int kind = -1;
            library_lock();
            if (idx >= 0 && idx < library_get()->count)
                kind = library_get()->items[idx].kind;
            library_unlock();
            if (kind == LIB_SHOW) open_show(idx);
            else if (kind == LIB_MOVIE) open_movie(idx);
        }
    }
}

/* --- Show detail --------------------------------------------------------- */

static int show_season_index(void)
{
    for (int i = 0; i < B.show_nseasons; i++)
        if (B.show_seasons[i] == B.show_season)
            return i;
    return -1;
}

static void show_season_range(const LibItem *it, int season, int *start, int *count)
{
    *start = 0;
    *count = 0;
    for (int i = 0; i < it->n_eps; i++) {
        if (it->eps[i].season == season) {
            if (*count == 0)
                *start = i;
            (*count)++;
        } else if (*count > 0) {
            break;
        }
    }
}

static void open_show(int index)
{
    library_lock();
    Library *lib = library_get();
    if (index < 0 || index >= lib->count || lib->items[index].kind != LIB_SHOW) {
        library_unlock();
        return;
    }
    if (B.screen != SCR_SHOW && B.screen != SCR_MOVIE)
        B.return_screen = B.screen;
    B.screen = SCR_SHOW;
    B.detail_index = index;
    B.show_btn = 0;
    B.show_focus = SHOW_EPS;
    B.show_scroll = 0.0f;
    B.show_nseasons = 0;
    LibItem *it = &lib->items[index];
    int last = -1;
    for (int e = 0; e < it->n_eps; e++) {
        if (it->eps[e].season != last) {
            if (B.show_nseasons < MAX_SEASONS)
                B.show_seasons[B.show_nseasons++] = it->eps[e].season;
            last = it->eps[e].season;
        }
    }
    int resume_ep = -1;
    long long best_last = -1;
    for (int e = 0; e < it->n_eps; e++) {
        const HistoryEntry *h = history_find(it->eps[e].path);
        if (h && !h->finished && h->position > 0.0 && h->last > best_last) {
            best_last = h->last;
            resume_ep = e;
        }
    }
    int target_ep = resume_ep >= 0 ? resume_ep : 0;
    if (B.show_nseasons > 0) {
        B.show_season = B.show_seasons[0];
        B.show_ep_sel = 0;
        if (target_ep >= 0 && target_ep < it->n_eps) {
            B.show_season = it->eps[target_ep].season;
            int start, count;
            show_season_range(it, B.show_season, &start, &count);
            if (target_ep >= start && target_ep < start + count)
                B.show_ep_sel = target_ep - start;
        }
    } else {
        B.show_season = 1;
        B.show_ep_sel = 0;
    }
    osd_log("open show: %s", it->title);
    library_unlock();
}

static void show_draw(uint32_t *fb, int W, int H, double dt)
{
    library_lock();
    Library *lib = library_get();
    if (B.detail_index < 0 || B.detail_index >= lib->count ||
        lib->items[B.detail_index].kind != LIB_SHOW) {
        library_unlock();
        uk_text(fb, W, H, 64, 320, 28.0f, "This series is no longer in the library.", UK_CREAM);
        uk_text(fb, W, H, 64, 356, 16.0f, "Press Circle to go back.", UK_SOFT);
        return;
    }
    LibItem *it = &lib->items[B.detail_index];

    if (B.show_nseasons <= 0 || show_season_index() < 0) {
        B.show_season = B.show_nseasons > 0 ? B.show_seasons[0] : 1;
        B.show_ep_sel = 0;
    }
    int sidx = show_season_index();
    int start = 0, count = 0;
    show_season_range(it, B.show_season, &start, &count);
    if (count > 0)
        B.show_ep_sel = clampi(B.show_ep_sel, 0, count - 1);
    else
        B.show_ep_sel = 0;

    draw_backdrop(fb, W, H, it, 0, 0, DESIGN_W, DESIGN_H, 0);
    uk_gradient_v(fb, W, H, 0, 0, DESIGN_W, 190, UK_ESPRESSO, 190, 0);
    uk_gradient_h(fb, W, H, 0, 0, 1010, 440, UK_ESPRESSO, 236, 0);
    uk_gradient_v(fb, W, H, 0, 170, DESIGN_W, 550, UK_ESPRESSO, 20, 255);

    draw_poster(fb, W, H, it, 64, 96, 188, 282, 16.0f);

    char eyebrow[96], meta[128], overview[760], primary[64];
    snprintf(eyebrow, sizeof(eyebrow), "SERIES  •  %s", item_provider(it));
    draw_eyebrow(fb, W, H, 282, 116, eyebrow);
    uk_text_fit(fb, W, H, 282, 164, 40.0f, it->title, 640, UK_CREAM);

    int seasons = B.show_nseasons;
    if (it->year > 0)
        snprintf(meta, sizeof(meta), "%d  •  %d season%s  •  %d episodes", it->year, seasons,
                 seasons == 1 ? "" : "s", it->n_eps);
    else
        snprintf(meta, sizeof(meta), "%d season%s  •  %d episodes", seasons,
                 seasons == 1 ? "" : "s", it->n_eps);
    uk_text(fb, W, H, 282, 197, 15.5f, meta, UK_SOFT);

    if (it->overview[0])
        snprintf(overview, sizeof(overview), "%s", it->overview);
    else
        snprintf(overview, sizeof(overview),
                 "Every episode is right here in your library. Pick an episode below, or start from the beginning.");
    uk_text_wrap(fb, W, H, 282, 226, 15.0f, overview, 640, 3, 21.0f, UK_SOFT);

    char rpath[PATH_LEN] = "", rlabel[48] = "";
    double rpos = 0.0;
    int has_resume = item_resume_pos_locked(it, rpath, sizeof(rpath), &rpos, rlabel, sizeof(rlabel));
    if (has_resume)
        snprintf(primary, sizeof(primary), "%s", rlabel);
    else if (it->n_eps > 0)
        snprintf(primary, sizeof(primary), "Play S%d E%d", it->eps[0].season, it->eps[0].episode);
    else
        snprintf(primary, sizeof(primary), "Play");

    draw_action_button(fb, W, H, 282, 286, 220, 43, primary, 1,
                       B.show_focus == SHOW_BTN && B.show_btn == 0, 1);
    draw_action_button(fb, W, H, 282 + 220 + 14, 286, 176, 43, "Start over", 0,
                       B.show_focus == SHOW_BTN && B.show_btn == 1, 0);

    uk_rect(fb, W, H, 64, 360, 1152, 1.2f, UK_CREAM, 34);
    uk_text(fb, W, H, 64, 392, 23.0f, "Episodes", UK_CREAM);

    /* Season chips, right aligned on the Episodes header line. */
    if (B.show_nseasons > 0) {
        float sw[MAX_SEASONS];
        float total = 0.0f;
        for (int i = 0; i < B.show_nseasons; i++) {
            char label[40];
            snprintf(label, sizeof(label), "Season %d", B.show_seasons[i]);
            sw[i] = uk_text_w(H, 14.5f, label) + 30.0f;
            if (sw[i] < 78.0f) sw[i] = 78.0f;
            total += sw[i] + (i ? 7.0f : 0.0f);
        }
        float sx = DESIGN_W - 64 - total;
        if (sx < 180.0f) sx = 180.0f;
        for (int i = 0; i < B.show_nseasons; i++) {
            char label[40];
            snprintf(label, sizeof(label), "Season %d", B.show_seasons[i]);
            draw_chip(fb, W, H, sx, 367, sw[i], 33, label, i == sidx,
                      B.show_focus == SHOW_SEASONS && i == sidx);
            sx += sw[i] + 7.0f;
        }
    }

    float max_scroll = count * 56.0f > 232.0f ? count * 56.0f - 232.0f : 0.0f;
    float target = B.show_ep_sel > 0 ? (B.show_ep_sel - 1) * 56.0f : 0.0f;
    target = clampf(target, 0.0f, max_scroll);
    smooth_to(&B.show_scroll, target, dt, 14.0f);

    uk_clip(W, H, 64, 420, 1152, 234);
    for (int i = 0; i < count; i++) {
        float ry = 424.0f + i * 56.0f - B.show_scroll;
        if (ry > 656 || ry + 50 < 418)
            continue;
        const LibEpisode *ep = &it->eps[start + i];
        const HistoryEntry *h = history_find(ep->path);
        int focused = B.show_focus == SHOW_EPS && i == B.show_ep_sel;
        uk_rrect(fb, W, H, 64, ry, 1152, 50, 11, focused ? UK_PANEL_HI : UK_PANEL, focused ? 245 : 195);
        if (focused) {
            uk_rrect(fb, W, H, 64, ry + 9, 4, 32, 2, UK_BERRY, 255);
            uk_rrect_line(fb, W, H, 64, ry, 1152, 50, 11, 1.8f, UK_BERRY, 210);
        }
        draw_ep_thumb(fb, W, H, it, ep, 78, ry + 2.5f, 80, 45, 7.0f);

        char tag[48], num[64];
        snprintf(tag, sizeof(tag), "S%d E%d", ep->season, ep->episode);
        uk_text(fb, W, H, 174, ry + 19, 12.5f, tag, UK_BERRY);
        snprintf(num, sizeof(num), "%s", ep->title);
        uk_text_fit(fb, W, H, 174, ry + 39, 16.5f, num, 580, focused ? UK_CREAM : UK_SOFT);

        if (h && h->finished) {
            float ww = uk_text_w(H, 13.0f, "Watched");
            uk_text(fb, W, H, DESIGN_W - 64 - 22 - ww, ry + 30, 13.0f, "Watched", UK_GREEN);
        } else if (h && h->position > 0.0) {
            char tm[32], rt[64];
            fmt_time(h->position, tm, sizeof(tm));
            snprintf(rt, sizeof(rt), "Resume %s", tm);
            float ww = uk_text_w(H, 13.0f, rt);
            uk_text(fb, W, H, DESIGN_W - 64 - 22 - ww, ry + 24, 13.0f, rt, UK_SOFT);
            draw_progress(fb, W, H, 930, ry + 34, 240, 4.0f, h->position, h->duration);
        }
    }
    uk_clip_reset();
    library_unlock();
}

static void play_episode_locked(const LibItem *it, int ep_index, int start_over)
{
    if (ep_index < 0 || ep_index >= it->n_eps)
        return;
    const LibEpisode *ep = &it->eps[ep_index];
    double start = 0.0;
    if (!start_over) {
        const HistoryEntry *h = history_find(ep->path);
        if (h && !h->finished && h->position > 0.0)
            start = h->position;
    }
    play_path(ep->path, start);
}

static void show_select_episode_state(const LibItem *it, int ep_index)
{
    if (ep_index < 0 || ep_index >= it->n_eps)
        return;
    B.show_season = it->eps[ep_index].season;
    int start, count;
    show_season_range(it, B.show_season, &start, &count);
    if (ep_index >= start && ep_index < start + count)
        B.show_ep_sel = ep_index - start;
}

static void show_input(unsigned pressed)
{
    if (!(pressed & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_CROSS | PAD_SQUARE)))
        return;
    library_lock();
    Library *lib = library_get();
    if (B.detail_index < 0 || B.detail_index >= lib->count ||
        lib->items[B.detail_index].kind != LIB_SHOW) {
        library_unlock();
        return;
    }
    LibItem *it = &lib->items[B.detail_index];
    int sidx = show_season_index();
    if (sidx < 0) {
        sidx = 0;
        if (B.show_nseasons > 0)
            B.show_season = B.show_seasons[0];
    }
    int start = 0, count = 0;
    show_season_range(it, B.show_season, &start, &count);
    if (count > 0)
        B.show_ep_sel = clampi(B.show_ep_sel, 0, count - 1);
    else
        B.show_ep_sel = 0;
    int multi = B.show_nseasons > 1;

    if (pressed & PAD_UP) {
        if (B.show_focus == SHOW_EPS) {
            if (B.show_ep_sel == 0)
                B.show_focus = multi ? SHOW_SEASONS : SHOW_BTN;
            else
                B.show_ep_sel--;
        } else if (B.show_focus == SHOW_SEASONS) {
            B.show_focus = SHOW_BTN;
        }
    } else if (pressed & PAD_DOWN) {
        if (B.show_focus == SHOW_BTN) {
            B.show_focus = multi ? SHOW_SEASONS : SHOW_EPS;
        } else if (B.show_focus == SHOW_SEASONS) {
            B.show_focus = SHOW_EPS;
        } else if (B.show_ep_sel + 1 < count) {
            B.show_ep_sel++;
        }
    } else if (pressed & (PAD_LEFT | PAD_RIGHT)) {
        int dir = (pressed & PAD_RIGHT) ? 1 : -1;
        if (B.show_focus == SHOW_BTN) {
            B.show_btn = clampi(B.show_btn + dir, 0, 1);
        } else if (B.show_focus == SHOW_SEASONS && B.show_nseasons > 0) {
            int ns = clampi(sidx + dir, 0, B.show_nseasons - 1);
            if (ns != sidx) {
                B.show_season = B.show_seasons[ns];
                B.show_ep_sel = 0;
                B.show_scroll = 0.0f;
            }
        }
    } else if (pressed & PAD_SQUARE) {
        if (B.show_focus == SHOW_EPS && count > 0)
            play_episode_locked(it, start + B.show_ep_sel, 1);
        else if (it->n_eps > 0) {
            show_select_episode_state(it, 0);
            play_episode_locked(it, 0, 1);
        }
    } else if (pressed & PAD_CROSS) {
        if (B.show_focus == SHOW_BTN) {
            if (B.show_btn == 0) {
                char path[PATH_LEN] = "", label[48] = "";
                double pos = 0.0;
                if (item_resume_pos_locked(it, path, sizeof(path), &pos, label, sizeof(label))) {
                    int ei = -1;
                    for (int e = 0; e < it->n_eps; e++)
                        if (strcmp(it->eps[e].path, path) == 0) { ei = e; break; }
                    if (ei >= 0)
                        show_select_episode_state(it, ei);
                    play_path(path, pos);
                } else if (it->n_eps > 0) {
                    show_select_episode_state(it, 0);
                    play_episode_locked(it, 0, 0);
                }
            } else if (it->n_eps > 0) {
                show_select_episode_state(it, 0);
                play_episode_locked(it, 0, 1);
            }
        } else if (B.show_focus == SHOW_SEASONS) {
            B.show_focus = SHOW_EPS;
        } else if (count > 0) {
            play_episode_locked(it, start + B.show_ep_sel, 0);
        }
    }
    library_unlock();
}

/* --- Movie detail -------------------------------------------------------- */

static void open_movie(int index)
{
    library_lock();
    Library *lib = library_get();
    if (index < 0 || index >= lib->count || lib->items[index].kind != LIB_MOVIE) {
        library_unlock();
        return;
    }
    if (B.screen != SCR_SHOW && B.screen != SCR_MOVIE)
        B.return_screen = B.screen;
    B.screen = SCR_MOVIE;
    B.detail_index = index;
    B.movie_btn = 0;
    osd_log("open movie: %s", lib->items[index].title);
    library_unlock();
}

static void movie_play(int start_over)
{
    library_lock();
    Library *lib = library_get();
    if (B.detail_index >= 0 && B.detail_index < lib->count &&
        lib->items[B.detail_index].kind == LIB_MOVIE) {
        LibItem *it = &lib->items[B.detail_index];
        double start = 0.0;
        if (!start_over) {
            const HistoryEntry *h = history_find(it->movie_path);
            if (h && !h->finished && h->position > 0.0)
                start = h->position;
        }
        play_path(it->movie_path, start);
    }
    library_unlock();
}

static void movie_draw(uint32_t *fb, int W, int H)
{
    library_lock();
    Library *lib = library_get();
    if (B.detail_index < 0 || B.detail_index >= lib->count ||
        lib->items[B.detail_index].kind != LIB_MOVIE) {
        library_unlock();
        uk_text(fb, W, H, 64, 320, 28.0f, "This film is no longer in the library.", UK_CREAM);
        uk_text(fb, W, H, 64, 356, 16.0f, "Press Circle to go back.", UK_SOFT);
        return;
    }
    LibItem *it = &lib->items[B.detail_index];
    const HistoryEntry *h = history_find(it->movie_path);
    int in_progress = h && !h->finished && h->position > 0.0;
    int finished = h && h->finished;

    draw_backdrop(fb, W, H, it, 0, 0, DESIGN_W, DESIGN_H, 0);
    uk_gradient_v(fb, W, H, 0, 0, DESIGN_W, 190, UK_ESPRESSO, 190, 0);
    uk_gradient_h(fb, W, H, 0, 0, 1010, 440, UK_ESPRESSO, 236, 0);
    uk_gradient_v(fb, W, H, 0, 170, DESIGN_W, 550, UK_ESPRESSO, 20, 255);

    draw_poster(fb, W, H, it, 64, 104, 204, 306, 16.0f);

    char eyebrow[96], meta[128], overview[760], primary[64], prog[96];
    snprintf(eyebrow, sizeof(eyebrow), "FILM  •  %s", item_provider(it));
    draw_eyebrow(fb, W, H, 302, 132, eyebrow);
    uk_text_fit(fb, W, H, 302, 186, 44.0f, it->title, 660, UK_CREAM);

    if (it->year > 0)
        snprintf(meta, sizeof(meta), "%d  •  Film", it->year);
    else
        snprintf(meta, sizeof(meta), "Film  •  Local library");
    if (h && h->duration > 0.0) {
        char dur[32];
        fmt_time(h->duration, dur, sizeof(dur));
        size_t len = strlen(meta);
        snprintf(meta + len, sizeof(meta) - len, "  •  %s", dur);
    }
    uk_text(fb, W, H, 302, 220, 15.5f, meta, UK_SOFT);

    if (it->overview[0])
        snprintf(overview, sizeof(overview), "%s", it->overview);
    else
        snprintf(overview, sizeof(overview),
                 "Sit back and enjoy this film from your library. Cinnamonroll remembers where you stop, so you can pick it up anytime.");
    uk_text_wrap(fb, W, H, 302, 252, 15.5f, overview, 640, 4, 23.0f, UK_SOFT);

    if (in_progress) {
        char a[32], b[32];
        fmt_time(h->position, a, sizeof(a));
        fmt_time(h->duration, b, sizeof(b));
        if (h->duration > 0.0)
            snprintf(prog, sizeof(prog), "Watched %s of %s", a, b);
        else
            snprintf(prog, sizeof(prog), "Resume at %s", a);
        uk_text(fb, W, H, 302, 374, 14.0f, prog, UK_SOFT);
        draw_progress(fb, W, H, 302, 383, 420, 5.0f, h->position, h->duration);
    } else if (finished) {
        uk_text(fb, W, H, 302, 374, 14.0f, "Watched - ready for another look", UK_GREEN);
    }

    if (in_progress)
        snprintf(primary, sizeof(primary), "Resume");
    else if (finished)
        snprintf(primary, sizeof(primary), "Play again");
    else
        snprintf(primary, sizeof(primary), "Play");

    draw_action_button(fb, W, H, 302, 410, 236, 46, primary, 1, B.movie_btn == 0, 1);
    draw_action_button(fb, W, H, 302 + 236 + 14, 410, 190, 46, "Start over", 0, B.movie_btn == 1, 0);

    library_unlock();
}

static void movie_input(unsigned pressed)
{
    if (pressed & (PAD_LEFT | PAD_RIGHT)) {
        int dir = (pressed & PAD_RIGHT) ? 1 : -1;
        B.movie_btn = clampi(B.movie_btn + dir, 0, 1);
    } else if (pressed & PAD_CROSS) {
        movie_play(B.movie_btn == 1);
    } else if (pressed & PAD_SQUARE) {
        movie_play(B.movie_btn == 1);
    }
}

/* --- Settings ------------------------------------------------------------ */

#define SETTINGS_ROWS 7

static void settings_draw(uint32_t *fb, int W, int H)
{
    Settings *st = settings_get();
    int lib_count = 0;

    library_lock();
    lib_count = library_get()->count;
    library_unlock();

    uk_text(fb, W, H, 64, 106, 31.0f, "Settings", UK_CREAM);
    float sw = uk_text_w(H, 14.5f, "Cinnamonroll  " APP_VERSION);
    uk_text(fb, W, H, DESIGN_W - 64 - sw, 105, 14.5f, "Cinnamonroll  " APP_VERSION, UK_MUTED);

    B.settings_sel = clampi(B.settings_sel, 0, SETTINGS_ROWS - 1);
    const char *titles[SETTINGS_ROWS] = {
        "Online artwork & info",
        "TMDB API key",
        "Refresh artwork & info",
        "Rescan library",
        "Clear watch history",
        "Files (raw browser)",
        "About Cinnamonroll"
    };
    char sub[SETTINGS_ROWS][160];
    char val[SETTINGS_ROWS][48];
    snprintf(sub[0], sizeof(sub[0]), "Fetch descriptions and posters while the PS4 is online");
    snprintf(sub[1], sizeof(sub[1]), "Optional - stored only on this console, never in the app");
    snprintf(sub[2], sizeof(sub[2]), "Look up titles again; your own local artwork still wins");
    snprintf(sub[3], sizeof(sub[3]), "/data/video - refreshes shows, films and local artwork");
    snprintf(sub[4], sizeof(sub[4]), "Removes saved positions and the Continue Watching row");
    snprintf(sub[5], sizeof(sub[5]), "Folder list fallback rooted at /data/video");
    snprintf(sub[6], sizeof(sub[6]), "Local-first MKV/MP4 player - online metadata via TMDB, AniList and Jikan");

    snprintf(val[0], sizeof(val[0]), "%s", st->online ? "On" : "Off");
    snprintf(val[1], sizeof(val[1]), "%s", st->tmdb_key[0] ? "Saved" : "Not set");
    snprintf(val[2], sizeof(val[2]), "%s", online_active() ? "Fetching..." : "Refresh");
    snprintf(val[3], sizeof(val[3]), "%d title%s", lib_count, lib_count == 1 ? "" : "s");
    snprintf(val[4], sizeof(val[4]), "Clear");
    snprintf(val[5], sizeof(val[5]), "/data/video");
    snprintf(val[6], sizeof(val[6]), "%s", APP_VERSION);

    for (int i = 0; i < SETTINGS_ROWS; i++) {
        float y = 152.0f + i * 68.0f;
        int focused = B.settings_sel == i;
        uk_rrect(fb, W, H, 64, y, 1152, 62, 13, focused ? UK_PANEL_HI : UK_PANEL, focused ? 250 : 205);
        if (focused) {
            uk_rrect(fb, W, H, 64, y + 12, 4, 38, 2, UK_BERRY, 255);
            uk_rrect_line(fb, W, H, 64, y, 1152, 62, 13, 1.8f, UK_BERRY, 210);
        }
        uk_text(fb, W, H, 92, y + 26, 17.5f, titles[i], focused ? UK_CREAM : UK_SOFT);
        uk_text_fit(fb, W, H, 92, y + 46, 13.0f, sub[i], 820, UK_MUTED);

        if (i == 0) {
            float vw = uk_text_w(H, 14.5f, val[i]);
            uk_text(fb, W, H, 1090 - vw, y + 36, 14.5f, val[i], st->online ? UK_BERRY : UK_MUTED);
            float tx = 1112, ty = y + 18, tw = 48, th = 26;
            uk_rrect(fb, W, H, tx, ty, tw, th, 13, st->online ? UK_BERRY : 0xFF5B4A40u, 255);
            uk_circle(fb, W, H, st->online ? tx + tw - 13 : tx + 13, ty + th * 0.5f, 9.0f, UK_CREAM, 255);
        } else {
            float vw = uk_text_w(H, 14.5f, val[i]);
            uint32_t vc = focused ? UK_BERRY : UK_SOFT;
            if (i == 2 && online_active())
                vc = UK_GREEN;
            else if (i == 1 && st->tmdb_key[0])
                vc = focused ? UK_BERRY : UK_GREEN;
            uk_text(fb, W, H, 1180 - vw, y + 36, 14.5f, val[i], vc);
        }
    }

    char status[220];
    int online = plat_network_online();
    if (online_active())
        snprintf(status, sizeof(status), "Online - looking up artwork and descriptions in the background");
    else if (!st->online)
        snprintf(status, sizeof(status), "Online artwork is off - using local and cached artwork only");
    else if (online)
        snprintf(status, sizeof(status), "Online - metadata from TMDB, AniList and Jikan is enabled");
    else
        snprintf(status, sizeof(status), "Offline - using cached artwork and descriptions");
    uint32_t dot = online_active() ? UK_GREEN : (online && st->online) ? UK_BERRY : UK_DIM;
    uk_circle(fb, W, H, 68, 643, 4.5f, dot, 255);
    uk_text(fb, W, H, 82, 648, 13.5f, status, UK_SOFT);
}

static void settings_activate(int row)
{
    Settings *st = settings_get();

    switch (row) {
    case 0:
        st->online = !st->online;
        settings_save();
        if (st->online) {
            online_kick();
            toast("Online artwork and info turned on");
        } else {
            toast("Online artwork and info turned off");
        }
        break;
    case 1:
        open_keyboard(KB_TMDB);
        break;
    case 2:
        if (!st->online) {
            toast("Turn Online artwork & info on first");
        } else if (!plat_network_online()) {
            toast("Offline - cached artwork and descriptions kept");
        } else {
            library_mark_refresh();
            art_cache_clear();
            online_kick();
            toast("Refreshing artwork and info in the background");
        }
        break;
    case 3:
        library_scan();
        art_cache_clear();
        online_kick();
        {
            char msg[80];
            int n;
            library_lock();
            n = library_get()->count;
            library_unlock();
            snprintf(msg, sizeof(msg), "Library rescanned - %d title%s", n, n == 1 ? "" : "s");
            toast(msg);
        }
        break;
    case 4:
        history_clear();
        B.home_sel[CONT_TYPE] = 0;
        toast("Watch history cleared");
        break;
    case 5:
        open_files();
        break;
    default:
        toast("Cinnamonroll " APP_VERSION " - local-first and cozy by design");
        break;
    }
}

static void settings_input(unsigned pressed)
{
    if (pressed & PAD_UP) {
        B.settings_sel = clampi(B.settings_sel - 1, 0, SETTINGS_ROWS - 1);
    } else if (pressed & PAD_DOWN) {
        B.settings_sel = clampi(B.settings_sel + 1, 0, SETTINGS_ROWS - 1);
    } else if (pressed & PAD_CROSS) {
        settings_activate(B.settings_sel);
    }
}

/* --- Files fallback ------------------------------------------------------ */

static char g_files_error[420];

static int is_video_name(const char *name)
{
    static const char *exts[] = { ".mkv", ".mp4", ".avi", ".m4v", ".mov", ".ts", ".m2ts", ".webm",
                                  ".mpg", ".mpeg", ".vob", ".wmv", ".flv", ".ogm", ".divx" };
    const char *dot = strrchr(name, '.');
    if (!dot)
        return 0;
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        if (strcasecmp(dot, exts[i]) == 0)
            return 1;
    return 0;
}

static int files_compare(const void *a, const void *b)
{
    const FileEntry *x = a, *y = b;
    if (strcmp(x->name, "..") == 0) return -1;
    if (strcmp(y->name, "..") == 0) return 1;
    if (x->is_dir != y->is_dir)
        return y->is_dir - x->is_dir;
    return strcasecmp(x->name, y->name);
}

static void files_root_init(void)
{
    if (B.files_root[0])
        return;
    const char *env = getenv("CINNAMONROLL_LOCAL");
    snprintf(B.files_root, sizeof(B.files_root), "%s", env && *env ? env : "/data/video");
    size_t n = strlen(B.files_root);
    while (n > 1 && B.files_root[n - 1] == '/')
        B.files_root[--n] = '\0';
}

static void files_load(void)
{
    DIR *d;
    char full[1700];

    free(B.files);
    B.files = NULL;
    B.files_count = 0;
    B.files_sel = 0;
    B.files_scroll = 0.0f;
    g_files_error[0] = '\0';

    int cap = 0;
    if (strcmp(B.files_cur, B.files_root) != 0) {
        B.files = realloc(B.files, sizeof(*B.files));
        if (B.files) {
            B.files[0].is_dir = 1;
            snprintf(B.files[0].name, sizeof(B.files[0].name), "..");
            B.files_count = 1;
            cap = 1;
        }
    }

    d = opendir(B.files_cur);
    if (!d) {
        snprintf(g_files_error, sizeof(g_files_error), "Cannot open %s: %s", B.files_cur, strerror(errno));
        return;
    }
    for (struct dirent *e; (e = readdir(d)) != NULL; ) {
        char name[300];
        struct stat st;
        snprintf(name, sizeof(name), "%s", e->d_name);
        if (name[0] == '.' || strcasecmp(name, "System Volume Information") == 0 ||
            strcasecmp(name, "$RECYCLE.BIN") == 0)
            continue;
        snprintf(full, sizeof(full), "%s/%s", B.files_cur, name);
        if (stat(full, &st) != 0)
            continue;
        int is_dir = S_ISDIR(st.st_mode);
        if (!is_dir && !(S_ISREG(st.st_mode) && is_video_name(name)))
            continue;
        if (B.files_count == cap) {
            int ncap = cap ? cap * 2 : 64;
            FileEntry *grown = realloc(B.files, (size_t)ncap * sizeof(*grown));
            if (!grown)
                break;
            B.files = grown;
            cap = ncap;
        }
        B.files[B.files_count].is_dir = is_dir;
        snprintf(B.files[B.files_count].name, sizeof(B.files[0].name), "%s", name);
        B.files_count++;
    }
    closedir(d);
    if (B.files_count > 1)
        qsort(B.files, (size_t)B.files_count, sizeof(*B.files), files_compare);
}

static void open_files(void)
{
    files_root_init();
    snprintf(B.files_cur, sizeof(B.files_cur), "%s", B.files_root);
    B.screen = SCR_FILES;
    files_load();
}

static void files_go_up(void)
{
    if (strcmp(B.files_cur, B.files_root) == 0) {
        B.screen = SCR_SETTINGS;
        return;
    }
    size_t n = strlen(B.files_cur);
    while (n > 0 && B.files_cur[n - 1] != '/')
        n--;
    if (n > 0)
        n--;                                /* drop the slash too */
    if (n == 0)
        n = 1;
    B.files_cur[n] = '\0';
    if (strlen(B.files_cur) < strlen(B.files_root))
        snprintf(B.files_cur, sizeof(B.files_cur), "%s", B.files_root);
    files_load();
}

static void files_enter_selected(void)
{
    if (!B.files || B.files_sel < 0 || B.files_sel >= B.files_count)
        return;
    FileEntry *e = &B.files[B.files_sel];
    if (strcmp(e->name, "..") == 0) {
        files_go_up();
        return;
    }
    char full[1900];
    snprintf(full, sizeof(full), "%s/%s", B.files_cur, e->name);
    if (e->is_dir) {
        snprintf(B.files_cur, sizeof(B.files_cur), "%s", full);
        files_load();
        return;
    }
    double start = 0.0;
    const HistoryEntry *h = history_find(full);
    if (h && !h->finished && h->position > 0.0)
        start = h->position;
    play_path(full, start);
}

static void files_input(unsigned pressed)
{
    if (pressed & PAD_UP) {
        B.files_sel = clampi(B.files_sel - 1, 0, B.files_count > 0 ? B.files_count - 1 : 0);
    } else if (pressed & PAD_DOWN) {
        B.files_sel = clampi(B.files_sel + 1, 0, B.files_count > 0 ? B.files_count - 1 : 0);
    } else if (pressed & PAD_CROSS) {
        files_enter_selected();
    } else if (pressed & PAD_CIRCLE) {
        files_go_up();
    } else if (pressed & PAD_SQUARE) {
        files_load();
        toast("Folder refreshed");
    }
}

static void files_draw(uint32_t *fb, int W, int H, double dt)
{
    uk_text(fb, W, H, 64, 106, 31.0f, "Files", UK_CREAM);
    char count[48];
    snprintf(count, sizeof(count), "%d item%s", B.files_count, B.files_count == 1 ? "" : "s");
    float cw = uk_text_w(H, 14.5f, count);
    uk_text(fb, W, H, DESIGN_W - 64 - cw, 105, 14.5f, count, UK_MUTED);
    uk_text_fit(fb, W, H, 64, 132, 14.0f, B.files_cur, 1080, UK_MUTED);

    if (g_files_error[0]) {
        uk_text_fit(fb, W, H, 64, 240, 22.0f, g_files_error, 1100, 0xFFFFB0A8u);
        uk_text(fb, W, H, 64, 274, 15.5f, "Press Circle to go back, or Square to try again.", UK_SOFT);
        return;
    }
    if (B.files_count == 0) {
        uk_text(fb, W, H, 64, 240, 23.0f, "This folder is empty.", UK_CREAM);
        uk_text(fb, W, H, 64, 274, 15.5f, "Copy MKV or MP4 files into /data/video on the PS4.", UK_SOFT);
        return;
    }
    B.files_sel = clampi(B.files_sel, 0, B.files_count - 1);
    float maxs = B.files_count * 50.0f > 502.0f ? B.files_count * 50.0f - 502.0f : 0.0f;
    float target = B.files_sel > 3 ? (B.files_sel - 3) * 50.0f : 0.0f;
    target = clampf(target, 0.0f, maxs);
    smooth_to(&B.files_scroll, target, dt, 14.0f);

    uk_clip(W, H, 0, 154, DESIGN_W, 502);
    for (int i = 0; i < B.files_count; i++) {
        float y = 158.0f + i * 50.0f - B.files_scroll;
        if (y > 660 || y + 46 < 150)
            continue;
        FileEntry *e = &B.files[i];
        int focused = i == B.files_sel;
        uk_rrect(fb, W, H, 64, y, 1152, 46, 11, focused ? UK_PANEL_HI : UK_PANEL, focused ? 245 : 185);
        if (focused) {
            uk_rrect(fb, W, H, 64, y + 8, 4, 30, 2, UK_BERRY, 255);
            uk_rrect_line(fb, W, H, 64, y, 1152, 46, 11, 1.8f, UK_BERRY, 205);
        }
        if (e->is_dir) {
            uk_rrect(fb, W, H, 84, y + 15, 30, 22, 4, UK_CINNAMON, 255);
            uk_rrect(fb, W, H, 86, y + 10, 14, 8, 3, UK_CINNAMON, 255);
        } else {
            uk_rrect(fb, W, H, 85, y + 9, 28, 28, 7, UK_BERRY_DEEP, 255);
            uk_play_icon(fb, W, H, 100.0f, y + 23.0f, 7.5f, UK_CREAM, 255);
        }
        const char *label = strcmp(e->name, "..") == 0 ? ".. (up one folder)" : e->name;
        uk_text_fit(fb, W, H, 128, y + 29, 16.0f, label, 880, focused ? UK_CREAM : UK_SOFT);
        if (strcmp(e->name, "..") != 0) {
            const char *rt = e->is_dir ? "Folder" : "Video";
            float rw = uk_text_w(H, 13.0f, rt);
            uk_text(fb, W, H, DESIGN_W - 64 - 24 - rw, y + 28, 13.0f, rt, focused ? UK_BERRY : UK_DIM);
        }
    }
    uk_clip_reset();
}

/* --- frame loop ---------------------------------------------------------- */

static void render_frame(double dt)
{
    int W = plat_width(), H = plat_height();
    uint32_t *fb = plat_backbuffer();

    backdrop_draw(fb, W, H);
    switch (B.screen) {
    case SCR_HOME:     home_draw(fb, W, H, dt); break;
    case SCR_BROWSE:   browse_draw(fb, W, H, dt); break;
    case SCR_SEARCH:   search_draw(fb, W, H, dt); break;
    case SCR_SETTINGS: settings_draw(fb, W, H); break;
    case SCR_SHOW:     show_draw(fb, W, H, dt); break;
    case SCR_MOVIE:    movie_draw(fb, W, H); break;
    case SCR_FILES:    files_draw(fb, W, H, dt); break;
    }

    if ((int)B.screen >= SCR_HOME && (int)B.screen <= SCR_SETTINGS) {
        draw_topbar(fb, W, H, (int)B.screen);
    } else {
        uk_gradient_v(fb, W, H, 0, 0, DESIGN_W, 78, UK_ESPRESSO, 170, 0);
        uk_text(fb, W, H, 64, 41, 24.0f, "cinnamonroll", UK_BERRY);
    }

    if (KB.open) {
        kb_draw(fb, W, H);
        draw_footer_bg(fb, W, H);
        draw_footer_hints(fb, W, H, 1);
    } else {
        draw_footer_bg(fb, W, H);
        if (B.screen == SCR_SHOW || B.screen == SCR_MOVIE)
            draw_footer_hints(fb, W, H, 0);
        else if (B.screen == SCR_FILES)
            draw_footer_hints(fb, W, H, 2);
        else if (B.screen == SCR_SEARCH)
            draw_footer_hints(fb, W, H, 4);
        else if (B.screen == SCR_SETTINGS)
            draw_footer_hints(fb, W, H, 5);
        else
            draw_footer_hints(fb, W, H, 3);
    }

    draw_toast(fb, W, H);
    plat_flip();
}

static void ensure_init(void)
{
    if (B.initialized)
        return;
    memset(&B, 0, sizeof(B));
    B.initialized = 1;
    B.screen = SCR_HOME;
    B.return_screen = SCR_HOME;
    plat_video_size(1280, 720);
    settings_load();
    library_init();
    history_load();
    online_start();
    B.last_frame_us = plat_time_us();
}

int browser_pick(char *out, size_t out_size, double *start_out)
{
    unsigned prev = 0;
    double hold[4] = { 0, 0, 0, 0 }, rep[4] = { 0, 0, 0, 0 };

    ensure_init();
    PICK.ready = 0;
    prev = plat_pad();
    B.last_frame_us = plat_time_us();

    for (;;) {
        uint64_t now = plat_time_us();
        double dt = (double)(now - B.last_frame_us) / 1000000.0;
        if (dt < 0.0 || dt > 0.1)
            dt = 1.0 / 60.0;
        B.last_frame_us = now;

        unsigned pad = plat_pad();
        unsigned pressed = pad & ~prev;
        static const unsigned DIRB[4] = { PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT };
        for (int i = 0; i < 4; i++) {
            if (pad & DIRB[i]) {
                if (!(prev & DIRB[i])) {
                    hold[i] = 0.0;
                    rep[i] = 0.0;
                } else {
                    hold[i] += dt;
                    if (hold[i] > 0.40) {
                        rep[i] += dt;
                        if (rep[i] >= 0.11) {
                            pressed |= DIRB[i];
                            rep[i] = 0.0;
                        }
                    }
                }
            } else {
                hold[i] = rep[i] = 0.0;
            }
        }
        prev = pad;

        if (kb_handle(pressed)) {
            render_frame(dt);
            if (PICK.ready)
                goto picked;
            continue;
        }

        if (pressed & PAD_HOME) {
            if (B.screen != SCR_FILES)
                B.screen = SCR_HOME;
        } else if (pressed & (PAD_L1 | PAD_R1)) {
            if ((int)B.screen >= SCR_HOME && (int)B.screen <= SCR_SETTINGS) {
                int dir = (pressed & PAD_R1) ? 1 : -1;
                B.screen = (Screen)(((int)B.screen + dir + 4) % 4);
            }
        } else {
            if ((pressed & PAD_CIRCLE) &&
                (B.screen == SCR_BROWSE || B.screen == SCR_SEARCH || B.screen == SCR_SETTINGS)) {
                B.screen = SCR_HOME;
                pressed &= ~PAD_CIRCLE;
            }
            switch (B.screen) {
            case SCR_HOME:     home_input(pressed); break;
            case SCR_BROWSE:   browse_input(pressed); break;
            case SCR_SEARCH:   search_input(pressed); break;
            case SCR_SETTINGS: settings_input(pressed); break;
            case SCR_SHOW:
                if (pressed & PAD_CIRCLE) {
                    B.screen = B.return_screen >= SCR_HOME && B.return_screen <= SCR_SETTINGS
                                   ? B.return_screen : SCR_HOME;
                } else {
                    show_input(pressed);
                }
                break;
            case SCR_MOVIE:
                if (pressed & PAD_CIRCLE) {
                    B.screen = B.return_screen >= SCR_HOME && B.return_screen <= SCR_SETTINGS
                                   ? B.return_screen : SCR_HOME;
                } else {
                    movie_input(pressed);
                }
                break;
            case SCR_FILES:    files_input(pressed); break;
            }
        }

        render_frame(dt);
        if (PICK.ready)
            goto picked;
    }

picked:
    if (out && out_size > 0)
        snprintf(out, out_size, "%s", PICK.path);
    if (start_out)
        *start_out = PICK.start;
    PICK.ready = 0;
    return 1;
}

