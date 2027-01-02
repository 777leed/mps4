/* cinnamon's library screens: Home, Browse, Search, title pages,
 * Settings and the raw Files fallback. Drawn in a 1280x720 design space with
 * uikit and artwork, following DESIGN.md. Every frame goes into the staging
 * buffer, so rounded cards, gradients and artwork blits are affordable. */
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
#include "update.h"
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
#define MDOT        "\xC2\xB7"
#define LQUOTE      "\xE2\x80\x98"
#define RQUOTE      "\xE2\x80\x99"
#define ON_PAPER_SOFT 0xFF565256u

typedef enum {
    SCR_HOME = 0, SCR_BROWSE, SCR_SEARCH, SCR_FAVORITES, SCR_SETTINGS, SCR_SHOW, SCR_MOVIE, SCR_FILES
} Screen;


enum { HERO_TYPE = 0, CONT_TYPE = 1, SHOWS_TYPE = 2, MOVIES_TYPE = 3 };
enum { KB_SEARCH = 0, KB_TMDB = 1, KB_NAME = 2 };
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

/* One tweened property, driven by plat_time_us() with cubic ease-out. */
typedef struct {
    float from, to, cur, dur;
    uint64_t start_us;
    int active;
    int init;
} Tween;

typedef struct {
    int      initialized;
    Screen   screen, return_screen;
    int      tab;
    int      home_row;
    int      home_hero_btn;
    int      home_sel[4];
    int      featured, pending, has_feature;
    uint64_t pending_at;

    int      browse_chip, browse_chip_focus;
    int      browse_sel;

    char     search[160];
    int      search_focus;
    int      search_sel;
    char     search_saved[160];
    int      search_saved_focus;

    int      detail_index;
    char     detail_key[PATH_LEN+8];
    int      show_focus, show_btn, show_season, show_ep_sel;
    int      show_seasons[MAX_SEASONS];
    int      show_nseasons;
    int      movie_btn;

    int      settings_sel;

    char     files_root[PATH_LEN];
    char     files_cur[PATH_LEN];
    Screen   files_return;
    FileEntry *files;
    int      files_count, files_sel;

    char     toast[220];
    double   toast_until;
    uint64_t last_frame_us;
    int      online_was_active;
    int      repeat_input;
} BState;

static BState B;

/* Motion state: each animated property has exactly one owner. */
static struct {
    int    reduced;
    int    inited;
    uint64_t focus_token, old_token;
    Tween  lift, old_lift;
    Tween  home_scroll;
    Tween  home_row_scroll[4];
    Tween  browse_scroll;
    Tween  search_scroll;
    Tween  show_scroll;
    Tween  files_scroll;
    Tween  detail_copy;
    Tween  back_settle;
    Tween  show_chips;
} M;

/* --- forward declarations ------------------------------------------------ */
static void render_frame(double dt);
static void open_show(int index);
static void open_movie(int index);
static void open_files(void);
static void open_keyboard(int target);
static void settings_activate(int row);
static void play_path(const char *path, double start);

/* --- motion helpers ------------------------------------------------------ */

static int motion_reduced(void)
{
    if (M.reduced < 0) {
        const char *env = getenv("CINNAMONROLL_REDUCED_MOTION");
        M.reduced = (env && *env && strcmp(env, "0") != 0) ? 1 : 0;
    }
    return M.reduced;
}

static float tween_ease(float u)
{
    float inv = 1.0f - u;
    return 1.0f - inv * inv * inv;
}

static void tween_set(Tween *t, float value, uint64_t now)
{
    t->from = t->to = t->cur = value;
    t->dur = 0.0f;
    t->start_us = now;
    t->active = 0;
    t->init = 1;
}

static float tween_tick(Tween *t, uint64_t now);

static void tween_to(Tween *t, float target, float dur_ms, uint64_t now)
{
    if (!t->init) {
        /* First use: initialise in place without entrance motion. */
        tween_set(t, target, now);
        return;
    }
    if (t->active)
        tween_tick(t, now);
    if (fabsf(t->cur - target) < 0.01f) {
        tween_set(t, target, now);
        return;
    }
    if (motion_reduced() || dur_ms <= 0.0f) {
        tween_set(t, target, now);
        return;
    }
    if (t->active && fabsf(t->to - target) < 0.01f)
        return;                             /* already heading there; let it finish */
    t->from = t->cur;
    t->to = target;
    t->dur = dur_ms / 1000.0f;
    t->start_us = now;
    t->active = 1;
}

static float tween_tick(Tween *t, uint64_t now)
{
    if (!t->active)
        return t->cur;
    float elapsed = (float)(now - t->start_us) / 1000000.0f;
    float u = t->dur > 0.0f ? elapsed / t->dur : 1.0f;
    if (u < 0.0f)
        u = 0.0f;
    if (u >= 1.0f) {
        t->cur = t->to;
        t->active = 0;
        return t->cur;
    }
    t->cur = t->from + (t->to - t->from) * tween_ease(u);
    return t->cur;
}

static uint64_t focus_make(int a, int b, int c, int d)
{
    uint64_t h = 1469598103934665603ull;
    int vals[4] = { a, b, c, d };
    for (int i = 0; i < 4; i++) {
        h ^= (uint64_t)(vals[i] + 4096);
        h *= 1099511628211ull;
    }
    return h;
}

/* Called once per frame by the active screen. Returns the focused lift. */
static float focus_apply(uint64_t token, uint64_t now)
{
    if (!M.inited) {
        M.inited = 1;
        M.focus_token = token;
        M.old_token = 0;
        tween_set(&M.lift, motion_reduced() ? 0.0f : -3.0f, now);
        tween_set(&M.old_lift, 0.0f, now);
        return tween_tick(&M.lift, now);
    }
    if (token != M.focus_token) {
        M.old_token = M.focus_token;
        float prev = tween_tick(&M.lift, now);
        M.old_lift.from = M.old_lift.cur = prev;
        M.old_lift.to = 0.0f;
        M.old_lift.dur = 0.075f;
        M.old_lift.start_us = now;
        M.old_lift.active = motion_reduced() ? 0 : 1;
        if (!M.old_lift.active)
            M.old_lift.cur = 0.0f;
        M.focus_token = token;
        if (B.repeat_input || motion_reduced()) {
            /* Repeated directions do not restart lifts. */
            tween_set(&M.lift, motion_reduced() ? 0.0f : -3.0f, now);
        } else {
            M.lift.from = 0.0f;
            M.lift.cur = 0.0f;
            M.lift.to = -3.0f;
            M.lift.dur = 0.090f;
            M.lift.start_us = now;
            M.lift.active = 1;
        }
    }
    return tween_tick(&M.lift, now);
}

static float focus_card_lift(uint64_t token, float cur_lift, uint64_t now)
{
    if (token == M.focus_token)
        return cur_lift;
    if (token == M.old_token && M.old_token != 0)
        return tween_tick(&M.old_lift, now);
    return 0.0f;
}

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

static void fmt_minutes(double sec, char *out, size_t size)
{
    long mins = (long)((sec + 30.0) / 60.0);
    if (mins < 1)
        mins = 1;
    if (mins >= 60)
        snprintf(out, size, "%ld hr %ld min", mins / 60, mins % 60);
    else
        snprintf(out, size, "%ld min", mins);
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

static void item_identity(const LibItem *it, char *out, size_t size)
{
    const char *src = it->identity;
    if (!src || !*src)
        src = it->title;
    snprintf(out, size, "%d:%s", it->kind, src ? src : "");
}

static void draw_poster(uint32_t *fb, int W, int H, const LibItem *it,
                        float x, float y, float w, float h, float radius)
{
    const char *p = item_poster(it);

    if (p && art_draw_path(fb, W, H, p, x, y, w, h, radius))
        return;
    art_draw_generated(fb, W, H, item_key(it), it->title, it->kind, 0, x, y, w, h, radius);
}

static int draw_backdrop(uint32_t *fb, int W, int H, const LibItem *it,
                          float x, float y, float w, float h, float radius)
{
    const char *p = item_backdrop(it);

    if (p && art_draw_path(fb, W, H, p, x, y, w, h, radius))
        return 1;
    art_draw_generated(fb, W, H, item_key(it), it->title, it->kind, 1, x, y, w, h, radius);
    return 0;
}

/* Home/detail hero: backdrop first, then poster-only over a quiet generated
 * backdrop, then generated art alone. Never stretches a poster full-screen. */
/* Indexed stills are preferred; check sidecars once per loaded episode. */
static int episode_art(uint32_t *fb,int W,int H,const LibEpisode *ep,
                       float x,float y,float w,float h,float r)
{
    if (!ep || !ep->still[0]) return 0;
    return art_draw_path(fb,W,H,ep->still,x,y,w,h,r);
}

static void draw_hero_art(uint32_t *fb, int W, int H, const LibItem *it, float y)
{
    const char *bp = item_backdrop(it);
    if (bp && art_draw_path(fb, W, H, bp, 0, y, DESIGN_W, 600, 0))
        return;

    art_draw_generated(fb, W, H, item_key(it), it->title, it->kind, 1,
                       0, y, DESIGN_W, 600, 0);
    const char *pp = item_poster(it);
    if (pp) {
        float pw = 184.0f, ph = 276.0f, px = DESIGN_W - 64.0f - pw, py = y + 84.0f;
        if (art_draw_path(fb, W, H, pp, px, py, pw, ph, UK_R_ART)) {
            uk_rrect_line(fb, W, H, px, py, pw, ph, UK_R_ART, 1.0f, UK_PAPER, UK_EDGE_A);
        }
    }
}

static void draw_hero_fades(uint32_t *fb, int W, int H, float y)
{
    /* Top fade, left scrim held bright-safe through x 500, bottom floor. */
    uk_gradient_v(fb, W, H, 0, y, DESIGN_W, 148, UK_INK, 220, 0);
    uk_gradient_h(fb, W, H, 0, y, 500, 600, UK_INK, 215, 175);
    uk_gradient_h(fb, W, H, 500, y, 360, 600, UK_INK, 175, 0);
    uk_gradient_v(fb, W, H, 0, y + 225, DESIGN_W, 375, UK_INK, 0, 255);
}

/* --- shared controls ----------------------------------------------------- */

/* 2 px ink separator outside the art, 3 px paper ring outside that. */
static void draw_ring(uint32_t *fb, int W, int H, float x, float y, float w, float h, float r)
{
    uk_rrect_line(fb, W, H, x - 5.0f, y - 5.0f, w + 10.0f, h + 10.0f, r + 5.0f,
                  3.0f, UK_APRICOT, 255);
    uk_rrect_line(fb, W, H, x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, r + 2.0f,
                  2.0f, UK_INK, 255);
}

static float action_width(int H, const char *label)
{
    float w = uk_text_w(H, UK_T_ACTION, label) + 64.0f;
    return w < 132.0f ? 132.0f : w;
}

static void draw_action_button(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                               const char *label, int focused)
{
    float r = 12.0f;
    if (focused) {
        uk_rrect(fb, W, H, x, y, w, h, r, UK_PAPER, 255);
    } else {
        uk_rrect(fb, W, H, x, y, w, h, r, UK_GLASS, UK_GLASS_A);
        uk_rrect_line(fb, W, H, x, y, w, h, r, 1.0f, UK_PAPER, UK_EDGE_A);
    }
    uint32_t fg = focused ? UK_INK : UK_PAPER;
    float tw = uk_text_w(H, UK_T_ACTION, label);
    int play = !strncmp(label, "Play", 4) || !strncmp(label, "Resume", 6);
    float tx = x + (w - tw) * 0.5f + (play ? 10 : 0);
    if (play) uk_play_icon(fb, W, H, tx - 16, y + h/2, 8, fg, 255);
    uk_text(fb, W, H, tx, y + h * 0.5f + 7.0f, UK_T_ACTION, label, fg);
}

static float chip_width(int H, const char *label)
{
    float w = uk_text_w(H, UK_T_META, label) + 32.0f;
    return w < 72.0f ? 72.0f : w;
}

static void draw_chip(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                      const char *label, int selected, int focused)
{
    float r = 12.0f;
    uint32_t fg;
    if (focused) {
        uk_rrect(fb, W, H, x, y, w, h, r, UK_PAPER, 255);
        fg = UK_INK;
    } else {
        uk_rrect(fb, W, H, x, y, w, h, r, UK_GLASS, UK_GLASS_A);
        uk_rrect_line(fb, W, H, x, y, w, h, r, 1.0f, UK_PAPER, UK_EDGE_A);
        fg = selected ? UK_PAPER : UK_SECONDARY;
        if (selected)
            uk_rrect(fb, W, H, x + (w - 16.0f) * 0.5f, y + h - 5.0f, 16.0f, 3.0f, 1.5f,
                     UK_APRICOT, 255);
    }
    float tw = uk_text_w(H, UK_T_META, label);
    uk_text(fb, W, H, x + (w - tw) * 0.5f, y + h * 0.5f + 5.5f, UK_T_META, label, fg);
}

static void draw_progress_col(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                              double pos, double dur, uint32_t track, int track_a, uint32_t fill)
{
    float f = dur > 0.0 ? (float)(pos / dur) : 0.0f;
    f = clampf(f, 0.0f, 1.0f);
    float r = h * 0.5f;
    uk_rrect(fb, W, H, x, y, w, h, r, track, track_a);
    if (f > 0.002f)
        uk_rrect(fb, W, H, x, y, w * f, h, r, fill, 255);
}

static void draw_progress(uint32_t *fb, int W, int H, float x, float y, float w, float h,
                          double pos, double dur)
{
    draw_progress_col(fb, W, H, x, y, w, h, pos, dur, UK_INK, 170, UK_APRICOT);
}

static void draw_gear(uint32_t *fb,int W,int H,int active)
{
    uint32_t col=active ? 0xFFD4884Au : UK_PAPER;
    for (int i=0;i<8;i++) {
        float a=i*0.78539816f;
        uk_circle(fb,W,H,1206+8*cosf(a),44+8*sinf(a),2.25f,col,255);
    }
    uk_circle(fb,W,H,1206,44,8,col,255);
    uk_circle(fb,W,H,1206,44,4,UK_INK,255);
}

static void draw_topbar(uint32_t *fb, int W, int H, int active_tab)
{
    static const char *tabs[] = { "Home", "Browse", "Search", "Favorites" };
    float solid = 0.0f;

    if (B.screen == SCR_HOME) {
        solid = 0;
    } else if (active_tab >= 0 || B.screen == SCR_FILES) {
        solid = 1.0f;
    }

    if (solid > 0.0f) {
        int a = (int)(255.0f * solid + 0.5f);
        uk_rect(fb, W, H, 0, 0, DESIGN_W, 64, UK_INK, a);
        uk_gradient_v(fb, W, H, 0, 64, DESIGN_W, 48, UK_INK, a, 0);
    }

    if (active_tab>=0) draw_gear(fb,W,H,active_tab==SCR_SETTINGS);
    float start=64;
    uk_text(fb,W,H,start,52,24,"cinnamon",UK_PAPER);
    /* Repaint just the dot of the i in the wordmark. */
    float ix=start+uk_text_w(H,24,"c");
    uk_clip(W,H,ix,28,uk_text_w(H,24,"i"),10);
    uk_text(fb,W,H,ix,52,24,"i",0xFFD4884Au);
    uk_clip_reset();
    if (active_tab<0) return;
    float width=0, widths[4];
    for (int i=0;i<4;i++) {
        widths[i]=uk_text_w(H,16,tabs[i]);
        width+=widths[i];
    }
    float x=(DESIGN_W-width-3*56)*0.5f;
    static Tween tab_x,tab_w;
    uint64_t now=plat_time_us();
    for (int i=0;i<4;i++) {
        if (i==active_tab) {
            tween_to(&tab_x,x,155,now);
            tween_to(&tab_w,widths[i],155,now);
        }
        uk_text(fb,W,H,x,50,16,tabs[i],i==active_tab?UK_PAPER:UK_SECONDARY);
        x+=widths[i]+56;
    }
    if (active_tab<4)
        uk_rrect(fb,W,H,tween_tick(&tab_x,now),57,tween_tick(&tab_w,now),2,1,UK_PAPER,255);
}

static void draw_footer_hints(uint32_t *fb, int W, int H, int kind)
{
    int buttons[6], n=0;
    const char *labels[6];
#define HINT(key, label) do { buttons[n]=UK_BTN_##key; labels[n++]=(label); } while (0)
    if (kind>=3) HINT(L1,"Previous tab");
    if (kind==1) {
        HINT(CROSS,"Type"); HINT(SQUARE,"Delete"); HINT(TRIANGLE,"Clear");
        HINT(OPTIONS,"Done"); HINT(CIRCLE,"Cancel");
    } else if (kind==2) {
        HINT(CROSS,"Open"); HINT(SQUARE,"Refresh");
        HINT(CIRCLE,strcmp(B.files_cur,B.files_root) ? "Up":"Back");
    } else if (kind==6) {
        HINT(CROSS,"Rescan"); HINT(SQUARE,"Files");
    } else {
        HINT(CROSS,"Select");
        if (kind==0) HINT(OPTIONS,"Manage");
        if (kind==0 || kind==3) HINT(SQUARE,"Play");
        if (kind==4) HINT(SQUARE,"Edit");
        if (kind==0 || B.screen==SCR_BROWSE || B.screen==SCR_FAVORITES) HINT(TRIANGLE,"Favorite");
        if (kind!=3 || B.screen==SCR_BROWSE || B.screen==SCR_FAVORITES) HINT(CIRCLE,"Back");
    }
    if (kind>=3) HINT(R1,"Next tab");
#undef HINT
    float widths[6], total=0;
    for (int i=0;i<n;i++) {
        int shoulder=buttons[i]==UK_BTN_L1 || buttons[i]==UK_BTN_R1;
        widths[i]=uk_text_w(H,UK_T_META,labels[i])+8+(shoulder?24.65f:17);
        total+=widths[i];
    }
    uk_rect(fb,W,H,64,660,1152,1,UK_PAPER,30);
    float left=64;
    for (int i=0;i<n;i++) {
        float x=left;
        uk_hint(fb,W,H,&x,buttons[i],labels[i]);
        left+=widths[i]+(1152-total)/(n-1);
    }
}

static void draw_toast(uint32_t *fb, int W, int H)
{
    if (now_seconds() >= B.toast_until || !B.toast[0])
        return;
    float tw = uk_text_w(H, UK_T_META, B.toast);
    if (tw > 1000.0f)
        tw = 1000.0f;
    float w = tw + 48.0f, x = (DESIGN_W - w) * 0.5f, y = 604.0f;
    uk_rrect(fb, W, H, x, y, w, 36.0f, UK_R_SHEET, UK_RAISED, 250);
    uk_rrect_line(fb, W, H, x, y, w, 36.0f, UK_R_SHEET, 1.0f, UK_PAPER, UK_EDGE_A);
    uk_text_fit(fb, W, H, x + 24.0f, y + 23.0f, UK_T_META, B.toast, w - 48.0f, UK_PAPER);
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

/* Most recent in-progress history for a show or film, with duration and the
 * episode coordinates needed by the Home context line. */
static int item_resume_locked(const LibItem *it, char *path, size_t path_size,
                              double *pos, double *dur, int *ep_index)
{
    int found = 0, best_ep = -1;
    long long best_last = -1;
    double best_pos = 0.0, best_dur = 0.0;

    if (path && path_size > 0)
        path[0] = '\0';
    if (pos)
        *pos = 0.0;
    if (dur)
        *dur = 0.0;
    if (ep_index)
        *ep_index = -1;

    if (it->kind == LIB_MOVIE) {
        const HistoryEntry *h = history_find(it->movie_path);
        if (h && !h->finished && h->position > 0.0) {
            if (path) snprintf(path, path_size, "%s", it->movie_path);
            if (pos) *pos = h->position;
            if (dur) *dur = h->duration;
            return 1;
        }
        return 0;
    }
    for (int e = 0; e < it->n_eps; e++) {
        const HistoryEntry *h = history_find(it->eps[e].path);
        if (h && !h->finished && h->position > 0.0 && (!found || h->last > best_last)) {
            found = 1;
            best_last = h->last;
            best_pos = h->position;
            best_dur = h->duration;
            best_ep = e;
        }
    }
    if (found) {
        if (path) snprintf(path, path_size, "%s", it->eps[best_ep].path);
        if (pos) *pos = best_pos;
        if (dur) *dur = best_dur;
        if (ep_index) *ep_index = best_ep;
    }
    return found;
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

/* --- keyboard fallback state (drawing is in the frame section) ----------- */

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

static float home_shelf_step(int type)
{
    if (type == HERO_TYPE)
        return 0.0f;
    return type == CONT_TYPE ? 300.0f : 332.0f;
}

static int item_season_count_locked(const LibItem *it)
{
    int n = 0, last = -1;
    for (int e = 0; e < it->n_eps; e++) {
        if (it->eps[e].season != last) {
            n++;
            last = it->eps[e].season;
        }
    }
    return n;
}

/* Horizontal target: only move when the selection needs room. The viewport
 * accounts for the ring on the right and the focus margin on the left. */
#define CONT_WIDTH 276.0f
static float home_row_target(int type, int sel, int count, float cur)
{
    if (count <= 0)
        return 0.0f;
    float cw = type == CONT_TYPE ? CONT_WIDTH : 132.0f;
    float pitch = cw + 16.0f;
    float total = count * cw + (count - 1) * 16.0f;
    float avail = 1147.0f;
    float maxs = total > avail ? total - avail : 0.0f;
    float left = sel * pitch, right = left + cw;
    float off = cur;
    if (right > off + avail)
        off = right - avail;
    if (left < off)
        off = left;
    return clampf(off, 0.0f, maxs);
}

static uint64_t home_focus_token(int row_type, int sel)
{
    return focus_make(1, row_type, sel, 0);
}

static void play_hero_locked(int hero_idx)
{
    Library *lib = library_get();
    if (hero_idx < 0 || hero_idx >= lib->count)
        return;
    LibItem *it = &lib->items[hero_idx];
    char path[PATH_LEN] = "";
    double pos = 0.0, dur = 0.0;
    int ep = -1;
    if (item_resume_locked(it, path, sizeof(path), &pos, &dur, &ep)) {
        (void)dur;
        play_path(path, pos);
    } else if (it->kind == LIB_SHOW) {
        if (it->n_eps > 0)
            play_path(it->eps[0].path, 0.0);
    } else {
        play_path(it->movie_path, 0.0);
    }
}

static void build_hero_copy_locked(const LibItem *hi, char *context, size_t context_size,
                                   char *meta, size_t meta_size, char *primary, size_t primary_size,
                                   int *two_line, int *has_resume, char *rpath, size_t rpath_size,
                                   double *rpos, int *rep)
{
    char pos_text[32], dur_text[32];
    double rdur = 0.0;
    int has = item_resume_locked(hi, rpath, rpath_size, rpos, &rdur, rep);

    *has_resume = has;
    *two_line = uk_text_w(720, UK_T_HERO, hi->title) > 600.0f;
    if (has && hi->kind == LIB_SHOW && rep && *rep >= 0 && *rep < hi->n_eps) {
        snprintf(context, context_size, "Season %d " MDOT " Episode %d",
                 hi->eps[*rep].season, hi->eps[*rep].episode);
    } else {
        snprintf(context, context_size, "%s", hi->kind == LIB_SHOW ? "Series" : "Film");
    }

    meta[0] = '\0';
    if (has) {
        int wrote = 0;
        if (hi->year > 0) {
            int n = snprintf(meta, meta_size, "%d", hi->year);
            wrote = n > 0 ? n : 0;
        }
        if (rdur > 0.0) {
            fmt_minutes(rdur, dur_text, sizeof(dur_text));
            if (wrote > 0)
                snprintf(meta + wrote, meta_size - (size_t)wrote, " " MDOT " %s", dur_text);
            else
                snprintf(meta, meta_size, "%s", dur_text);
        }
        if (!meta[0] && hi->kind == LIB_SHOW) {
            int seasons = item_season_count_locked(hi);
            snprintf(meta, meta_size, "%d season%s " MDOT " %d episode%s", seasons,
                     seasons == 1 ? "" : "s", hi->n_eps, hi->n_eps == 1 ? "" : "s");
        }
    } else if (hi->kind == LIB_SHOW) {
        int seasons = item_season_count_locked(hi);
        if (hi->year > 0)
            snprintf(meta, meta_size, "%d " MDOT " %d season%s " MDOT " %d episode%s", hi->year,
                     seasons, seasons == 1 ? "" : "s", hi->n_eps, hi->n_eps == 1 ? "" : "s");
        else
            snprintf(meta, meta_size, "%d season%s " MDOT " %d episode%s", seasons,
                     seasons == 1 ? "" : "s", hi->n_eps, hi->n_eps == 1 ? "" : "s");
    } else {
        if (hi->year > 0)
            snprintf(meta, meta_size, "%d", hi->year);
    }

    if (has) {
        fmt_time(*rpos, pos_text, sizeof(pos_text));
        snprintf(primary, primary_size, "Resume  %s", pos_text);
    } else {
        snprintf(primary, primary_size, "Play");
    }
}

static const char *hero_overview_text(const LibItem *hi)
{
    return hi->overview[0] ? hi->overview : NULL;
}

static void home_draw_empty(uint32_t *fb, int W, int H, uint64_t now)
{
    focus_apply(focus_make(90, 0, 0, 0), now);
    uk_text(fb, W, H, 64, 326, UK_T_PAGE, *library_scan_warning() ? "Library scan failed" : "Your library is empty", UK_PAPER);
    uk_text(fb, W, H, 64, 364, UK_T_BODY, *library_scan_warning() ? library_scan_warning() : "Add a film or series folder to /data/video.", UK_SECONDARY);
}

static void draw_continue_card(uint32_t *fb, int W, int H, const ContCard *c, const LibItem *it,
                               float x, float y, float lift, int focused, double now_s)
{
    (void)now_s;
    float w = CONT_WIDTH, h = 156.0f, iy = y + lift;
    int image = (it->kind==LIB_SHOW && c->ep>=0 && c->ep<it->n_eps &&
                 episode_art(fb,W,H,&it->eps[c->ep],x,iy,w,h,UK_R_ART)) || draw_backdrop(fb, W, H, it, x, iy, w, h, UK_R_ART);
    if (image) {
        uk_gradient_v(fb, W, H, x, iy + 34, w, h - 34 - UK_R_ART, UK_INK, 0, 244);
        uk_rect(fb, W, H, x, iy + h - UK_R_ART, w, UK_R_ART, UK_INK, 244);
    } else {
        uk_rrect_line(fb, W, H, x, iy, w, h, UK_R_ART, 1, UK_PAPER, 44);
        uk_text(fb, W, H, x + 20, iy + 36, UK_T_META,
                it->kind == LIB_SHOW ? "Series" : "Film", UK_APRICOT);
    }

    char title[240], sub[96], tm[32];
    snprintf(title, sizeof(title), "%s", it->title);
    fmt_time(c->pos, tm, sizeof(tm));
    if (it->kind == LIB_SHOW && c->ep >= 0 && c->ep < it->n_eps) {
        const LibEpisode *e = &it->eps[c->ep];
        snprintf(sub, sizeof(sub), "S%d E%d " MDOT " %s", e->season, e->episode, tm);
    } else {
        snprintf(sub, sizeof(sub), "%s watched", tm);
    }
    uk_text_fit(fb, W, H, x + 20, iy + 92, 20, title, w - 40, UK_PAPER);
    uk_text_fit(fb, W, H, x + 20, iy + 118, 16, sub, w - 40, UK_SECONDARY);
    draw_progress(fb, W, H, x + 20, iy + 136, w - 40, 4, c->pos, c->dur);
    if (focused)
        draw_ring(fb, W, H, x, iy, w, h, UK_R_ART);
}

static void draw_poster_card_home(uint32_t *fb, int W, int H, const LibItem *it,
                                  float x, float y, float lift, int focused)
{
    float w = 132.0f, h = 198.0f, iy = y + lift;
    draw_poster(fb, W, H, it, x, iy, w, h, UK_R_ART);
    if (focused)
        draw_ring(fb, W, H, x, iy, w, h, UK_R_ART);
}

static void home_draw(uint32_t *fb, int W, int H)
{
    uint64_t now = plat_time_us();
    library_lock();
    Library *lib = library_get();
    int total = lib->count;
    if (total == 0) {
        library_unlock();
        home_draw_empty(fb, W, H, now);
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

    float head[4] = { 395.0f, 395.0f, 395.0f, 395.0f };
    float y = 395.0f;
    for (int r = 0; r < nrows; r++) {
        int type = rows[r];
        head[type] = y;
        y += home_shelf_step(type);
    }
    float max_scroll = nrows > 0 ? head[rows[nrows - 1]] - 395.0f : 0.0f;
    float scroll_target = B.home_row == 0 ? 0.0f : head[rows[B.home_row]] - 395.0f;
    scroll_target = clampf(scroll_target, 0.0f, max_scroll);
    tween_to(&M.home_scroll, scroll_target, 175.0f, now);
    float scroll = tween_tick(&M.home_scroll, now);
    float settle = tween_tick(&M.back_settle, now);

    for (int t = CONT_TYPE; t <= MOVIES_TYPE; t++) {
        int count = home_type_count_locked(t, ncont, lib, nshows, nmovies);
        if (count > 0) {
            float cur = tween_tick(&M.home_row_scroll[t], now);
            float target = home_row_target(t, B.home_sel[t], count, cur);
            if (!M.home_row_scroll[t].init) {
                tween_to(&M.home_row_scroll[t], target, 0.0f, now);
            } else if (fabsf(cur - target) > 0.1f) {
                tween_to(&M.home_row_scroll[t], target, B.repeat_input ? 85.0f : 135.0f, now);
            }
        }
    }

    int wanted=ncont && cont[0].item>=0 ? cont[0].item : 0;
    int active=rows[B.home_row];
    if (active==CONT_TYPE) wanted=cont[B.home_sel[active]].item;
    if (active==SHOWS_TYPE || active==MOVIES_TYPE) {
        int kind=active==SHOWS_TYPE?LIB_SHOW:LIB_MOVIE, left=B.home_sel[active];
        for (int i=0;i<total;i++) if (lib->items[i].kind==kind && left--==0) { wanted=i; break; }
    }
    wanted=clampi(wanted,0,total-1);
    if (!B.has_feature || B.featured>=total) {
        B.has_feature=1; B.featured=B.pending=wanted; B.pending_at=now;
    }
    if (active!=HERO_TYPE && wanted!=B.pending) {
        B.pending=wanted; B.pending_at=now;
    }
    if (B.pending>=0 && B.pending<total &&
        (active==HERO_TYPE || motion_reduced() || now-B.pending_at>=220000))
        B.featured=B.pending;
    int hero_idx=B.featured;
    LibItem *hi = &lib->items[hero_idx];

    uint64_t token;
    if (B.home_row == 0) {
        token = focus_make(1, 0, B.home_hero_btn, 0);
    } else {
        int rt = rows[B.home_row];
        token = home_focus_token(rt, B.home_sel[rt]);
    }
    float cur_lift = focus_apply(token, now);

    /* Backdrop, fades and copy move together; header stays fixed. */
    float hy = 0;
    draw_hero_art(fb, W, H, hi, hy);
    draw_hero_fades(fb, W, H, hy);

    char context[96], meta[160], primary[80], rpath[PATH_LEN] = "";
    int two_line = 0, has_resume = 0, rep = -1;
    double rpos = 0.0;
    build_hero_copy_locked(hi, context, sizeof(context), meta, sizeof(meta), primary,
                           sizeof(primary), &two_line, &has_resume, rpath, sizeof(rpath), &rpos, &rep);
    (void)has_resume;

    float cob = hy + settle;
    uk_clip(W, H, 0, 64, DESIGN_W, 596);
    uk_text(fb, W, H, 64, 125.0f + cob, 16, context, UK_APRICOT);
    uk_text_wrap(fb, W, H, 64, 181.0f + cob, UK_T_HERO, hi->title, 600.0f, 2, 56.0f, UK_PAPER);

    float meta_base = two_line ? 265.0f : 211.0f;
    if (meta[0])
        uk_text_fit(fb, W, H, 64, meta_base + cob, 16, meta, 560.0f, UK_SECONDARY);

    const char *overview = hero_overview_text(hi);
    if (!two_line && overview)
        uk_text_wrap(fb, W, H, 64, 239.0f + cob, UK_T_BODY, overview, 560.0f, 2, 24.0f, UK_SECONDARY);

    float aw1 = action_width(H, primary), aw2 = action_width(H, "Details");
    float ay = 292.0f + cob;
    draw_action_button(fb, W, H, 64, ay, aw1, 44.0f, primary,
                       B.home_row == 0 && B.home_hero_btn == 0);
    draw_action_button(fb, W, H, 64 + aw1 + 16.0f, ay, aw2, 44.0f, "Details",
                       B.home_row == 0 && B.home_hero_btn == 1);
    uk_clip_reset();

    /* Shelves */
    for (int r = 1; r < nrows; r++) {
        int type = rows[r];
        int count = home_type_count_locked(type, ncont, lib, nshows, nmovies);
        int focused_row = B.home_row == r;
        int shown_row=B.home_row>0?B.home_row:1;
        if (r!=shown_row) continue;
        float heading=395.0f+clampf(head[type]-scroll-395.0f,-10,10);
        float art_y = heading + 24.0f;
        if (art_y > 664.0f || heading + 280.0f < 64.0f)
            continue;

        uk_clip(W, H, 54, 344, 1172, 314);
        uk_text(fb, W, H, 64, heading, 23.0f,
                type == CONT_TYPE ? "Continue Watching" : type == SHOWS_TYPE ? "Shows" : "Movies",
                UK_PAPER);

        if (nrows>2) {
            char shelf[48];
            snprintf(shelf,sizeof(shelf),"%d / %d",r,nrows-1);
            uk_text(fb,W,H,1216-uk_text_w(H,16,shelf),heading,16,shelf,UK_SECONDARY);
        }
        float off = tween_tick(&M.home_row_scroll[type], now);
        float target = home_row_target(type, B.home_sel[type], count, off);
        if (fabsf(off - target) > 0.1f) {
            tween_to(&M.home_row_scroll[type], target, B.repeat_input ? 85.0f : 135.0f, now);
            off = tween_tick(&M.home_row_scroll[type], now);
        }

        if (type == CONT_TYPE) {
            for (int pass = 0; pass < 2; pass++) {
                for (int i = 0; i < ncont; i++) {
                    int is_sel = focused_row && i == B.home_sel[type];
                    if ((pass == 0) == is_sel)
                        continue;
                    float x = 64.0f + i * (CONT_WIDTH + 16.0f) - off;
                    if (x > 1224.0f || x + CONT_WIDTH < 48.0f)
                        continue;
                    int fi = cont[i].item;
                    if (fi < 0 || fi >= lib->count)
                        continue;
                    uint64_t ct = home_focus_token(type, i);
                    float lift = focus_card_lift(ct, cur_lift, now);
                    draw_continue_card(fb, W, H, &cont[i], &lib->items[fi], x, art_y, lift,
                                       is_sel, now_seconds());
                    if (focused_row && !is_sel) uk_rrect(fb,W,H,x,art_y+lift,CONT_WIDTH,156,UK_R_ART,UK_INK,48);
                }
            }
        } else {
            int kind = type == SHOWS_TYPE ? LIB_SHOW : LIB_MOVIE;
            int sel = B.home_sel[type];
            /* Draw non-selected first, the selected card last. */
            for (int pass = 0; pass < 2; pass++) {
                int nth = 0;
                for (int k = 0; k < total; k++) {
                    LibItem *it = &lib->items[k];
                    if (it->kind != kind)
                        continue;
                    int is_sel = focused_row && nth == sel;
                    if ((pass == 0) == is_sel) {
                        nth++;
                        continue;
                    }
                    float x = 64.0f + nth * 148.0f - off;
                    if (x <= 1224.0f && x + 132.0f >= 48.0f) {
                        uint64_t ct = home_focus_token(type, nth);
                        float lift = focus_card_lift(ct, cur_lift, now);
                        draw_poster_card_home(fb, W, H, it, x, art_y, lift, is_sel);
                        if (focused_row && !is_sel) uk_rrect(fb,W,H,x,art_y+lift,132,198,UK_R_ART,UK_INK,48);
                    }
                    nth++;
                }
            }
        }
        uk_clip_reset();
    }

    library_unlock();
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
            B.has_feature=0;
        library_scan();
            online_kick();
            art_cache_clear();
            toast(*library_scan_warning() ? "Scan incomplete. Check log.txt" : "Library rescanned");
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
    if (B.home_row < 0) B.home_row = 0;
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
            int hero_idx = clampi(B.featured,0,lib->count-1);
            if (type == CONT_TYPE && ncont > 0) {
                int si = clampi(B.home_sel[CONT_TYPE], 0, ncont - 1);
                play_path(cont[si].path, cont[si].pos);
            } else {
                play_hero_locked(hero_idx);
            }
        } else if (type == SHOWS_TYPE) {
            int si = 0, nth = 0;
            for (int k = 0; k < lib->count; k++) {
                if (lib->items[k].kind == LIB_SHOW) {
                    if (nth == B.home_sel[SHOWS_TYPE]) { si = k; break; }
                    nth++;
                }
            }
            play_hero_locked(si);
        } else if (type == MOVIES_TYPE) {
            int si = 0, nth = 0;
            for (int k = 0; k < lib->count; k++) {
                if (lib->items[k].kind == LIB_MOVIE) {
                    if (nth == B.home_sel[MOVIES_TYPE]) { si = k; break; }
                    nth++;
                }
            }
            play_hero_locked(si);
        }
        library_unlock();
        return;
    } else if (pressed & PAD_CROSS) {
        int hero_idx = clampi(B.featured,0,lib->count-1);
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
        } else if (type == SHOWS_TYPE || type == MOVIES_TYPE) {
            int want = type == SHOWS_TYPE ? LIB_SHOW : LIB_MOVIE;
            int si = -1, nth = 0;
            for (int k = 0; k < lib->count; k++) {
                if (lib->items[k].kind == want) {
                    if (nth == B.home_sel[type]) { si = k; break; }
                    nth++;
                }
            }
            library_unlock();
            if (si >= 0) {
                if (want == LIB_SHOW) open_show(si); else open_movie(si);
            }
            return;
        }
    }
    library_unlock();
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

/* Durable favorites use the original path, independent of metadata refreshes. */
#define FAV_LIMIT 1024
static char favorites[FAV_LIMIT][PATH_LEN+8];
static int favorite_count;
static int favorite_index(const LibItem *it)
{
    char key[PATH_LEN+8];
    item_identity(it,key,sizeof(key));
    for (int i=0;i<favorite_count;i++) if (!strcmp(key,favorites[i])) return i;
    return -1;
}

static void load_favorites(void)
{
    char path[1400], line[PATH_LEN+16];
    snprintf(path,sizeof(path),"%sfavorites.txt",plat_data_dir());
    FILE *f=fopen(path,"r");
    favorite_count=0;
    if (!f) return;
    while (favorite_count<FAV_LIMIT && fgets(line,sizeof(line),f)) {
        line[strcspn(line,"\r\n")]=0;
        if (*line && strlen(line)<sizeof(favorites[0])) strcpy(favorites[favorite_count++],line);
    }
    fclose(f);
}

static void toggle_favorite(int idx)
{
    char key[PATH_LEN+8], path[1400], temp[1420];
    library_lock();
    Library *lib=library_get();
    if (idx<0 || idx>=lib->count) { library_unlock(); return; }
    int old=favorite_index(&lib->items[idx]);
    item_identity(&lib->items[idx],key,sizeof(key));
    library_unlock();
    if (strpbrk(key,"\r\n") || (old<0 && favorite_count>=FAV_LIMIT)) {
        toast("Cannot add this favorite"); return;
    }
    snprintf(path,sizeof(path),"%sfavorites.txt",plat_data_dir());
    snprintf(temp,sizeof(temp),"%s.tmp",path);
    FILE *f=fopen(temp,"w");
    if (!f) { toast("Cannot save favorites"); return; }
    for (int i=0;i<favorite_count;i++) if (i!=old) fprintf(f,"%s\n",favorites[i]);
    if (old<0) fprintf(f,"%s\n",key);
    int failed=ferror(f);
    if (fclose(f) || failed || rename(temp,path)) {
        remove(temp); toast("Cannot save favorites"); return;
    }
    load_favorites();
    toast(old<0?"Added to favorites":"Removed from favorites");
}

static int build_filtered_locked(int filter, int *out, int max)
{
    const Library *lib = library_get();
    int n = 0;
    for (int i = 0; i < lib->count && n < max; i++) {
        int kind = lib->items[i].kind;
        if (B.screen==SCR_FAVORITES && favorite_index(&lib->items[i])<0) continue;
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

static void draw_empty_library(uint32_t *fb, int W, int H)
{
    uk_text(fb, W, H, 64, 300, UK_T_PAGE, *library_scan_warning() ? "Library scan failed" : "Your library is empty", UK_PAPER);
    uk_text(fb, W, H, 64, 340, UK_T_BODY, *library_scan_warning() ? library_scan_warning() : "Add a film or series folder to /data/video.", UK_SECONDARY);
}

/* --- Browse -------------------------------------------------------------- */

#define GRID_COLS 8
#define GRID_CX 64.0f
#define GRID_CY 208.0f
#define GRID_CW 130.0f
#define GRID_CH 195.0f
#define GRID_GX 16.0f
#define GRID_GY 24.0f
#define GRID_CLIP_Y 188.0f
#define GRID_CLIP_H 468.0f

static float grid_scroll_target(int sel, int count)
{
    if (count <= 0)
        return 0.0f;
    int rows = (count + GRID_COLS - 1) / GRID_COLS;
    float total = rows * GRID_CH + (rows > 0 ? (rows - 1) * GRID_GY : 0.0f);
    float maxs = total > 443.0f ? total - 443.0f : 0.0f;
    float target = (float)(sel / GRID_COLS) * (GRID_CH + GRID_GY);
    return clampf(target, 0.0f, maxs);
}

static void browse_draw(uint32_t *fb, int W, int H)
{
    static const char *chips[] = { "All", "Series", "Films" };
    uint64_t now = plat_time_us();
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

    float settle = tween_tick(&M.back_settle, now);
    uk_text(fb, W, H, 64, 116 + settle, UK_T_PAGE, B.screen==SCR_FAVORITES?"Favorites":"Browse", UK_PAPER);
    char count_text[64];
    snprintf(count_text, sizeof(count_text), "%d title%s", n, n == 1 ? "" : "s");
    float cw = uk_text_w(H, UK_T_META, count_text);
    uk_text(fb, W, H, DESIGN_W - 64 - cw, 116 + settle, UK_T_META, count_text, UK_QUIET);

    float cx = GRID_CX;
    for (int i = 0; i < 3; i++) {
        float w = chip_width(H, chips[i]);
        draw_chip(fb, W, H, cx, 140.0f + settle, w, 32.0f, chips[i], i == B.browse_chip,
                  B.browse_chip_focus && i == B.browse_chip);
        cx += w + 16.0f;
    }

    if (total == 0) {
        draw_empty_library(fb, W, H);
        focus_apply(focus_make(2, 200, 0, 0), now);
        return;
    }

    uint64_t token = B.browse_chip_focus ? focus_make(2, 100, B.browse_chip, 0)
                                         : focus_make(2, B.browse_sel, 0, 0);
    float cur_lift = focus_apply(token, now);

    if (n == 0) {
        const char *msg = B.screen==SCR_FAVORITES ? "No favorites here. Press Triangle on a title in Browse." : B.browse_chip == 1 ? "No series in your library." : "No films in your library.";
        uk_text(fb, W, H, 64, 300, UK_T_PAGE, msg, UK_PAPER);
        uk_text(fb, W, H, 64, 340, UK_T_BODY, "Choose another filter above.", UK_SECONDARY);
        return;
    }

    float target = grid_scroll_target(B.browse_sel, n);
    tween_to(&M.browse_scroll, target, 175.0f, now);
    float scroll = tween_tick(&M.browse_scroll, now);

    library_lock();
    lib = library_get();
    uk_clip(W, H, 0, GRID_CLIP_Y, DESIGN_W, GRID_CLIP_H);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            int is_sel = !B.browse_chip_focus && i == B.browse_sel;
            if ((pass == 0) == is_sel)
                continue;
            int col = i % GRID_COLS, row = i / GRID_COLS;
            float x = GRID_CX + col * (GRID_CW + GRID_GX);
            float y = GRID_CY + row * (GRID_CH + GRID_GY) - scroll + settle;
            int idx = list[i];
            if (idx < 0 || idx >= lib->count)
                continue;
            uint64_t ct = focus_make(2, i, 0, 0);
            float lift = focus_card_lift(ct, cur_lift, now);
            if (y + lift > 660.0f || y + lift + GRID_CH < 180.0f)
                continue;
            draw_poster(fb, W, H, &lib->items[idx], x, y + lift, GRID_CW, GRID_CH, UK_R_ART);
            if (!is_sel && !B.browse_chip_focus) uk_rrect(fb,W,H,x,y+lift,GRID_CW,GRID_CH,UK_R_ART,UK_INK,42);
            if (is_sel)
                draw_ring(fb, W, H, x, y + lift, GRID_CW, GRID_CH, UK_R_ART);
        }
    }
    uk_clip_reset();
    library_unlock();
}

static void browse_input(unsigned pressed)
{
    if ((pressed & PAD_TRIANGLE) && !B.browse_chip_focus) {
        int ids[MAX_LIST];
        library_lock();
        int count=build_filtered_locked(B.browse_chip,ids,MAX_LIST);
        library_unlock();
        if (B.browse_sel>=0 && B.browse_sel<count) toggle_favorite(ids[B.browse_sel]);
        return;
    }
    if (!(pressed & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_CROSS | PAD_SQUARE)))
        return;
    int list[MAX_LIST];
    library_lock();
    int n = build_filtered_locked(B.browse_chip, list, MAX_LIST);
    int total = library_get()->count;
    library_unlock();
    if (total == 0) {
        if (pressed & PAD_CROSS) {
            B.has_feature=0;
        library_scan();
            online_kick();
            art_cache_clear();
            toast(*library_scan_warning() ? "Scan incomplete. Check log.txt" : "Library rescanned");
        } else if (pressed & PAD_SQUARE) {
            open_files();
        }
        return;
    }
    if (n > 0)
        B.browse_sel = clampi(B.browse_sel, 0, n - 1);
    else
        B.browse_sel = 0;

    if (pressed & PAD_UP) {
        if (!B.browse_chip_focus) {
            if (B.browse_sel < GRID_COLS)
                B.browse_chip_focus = 1;
            else
                B.browse_sel -= GRID_COLS;
        }
    } else if (pressed & PAD_DOWN) {
        if (B.browse_chip_focus) {
            if (n > 0)
                B.browse_chip_focus = 0;
        } else if ((B.browse_sel/GRID_COLS+1)*GRID_COLS < n) {
            B.browse_sel = clampi(B.browse_sel+GRID_COLS,0,n-1);
        }
    } else if (pressed & (PAD_LEFT | PAD_RIGHT)) {
        int dir = (pressed & PAD_RIGHT) ? 1 : -1;
        if (B.browse_chip_focus) {
            int next = (B.browse_chip + dir + 3) % 3;
            if (next != B.browse_chip) {
                B.browse_chip = next;
                B.browse_sel = 0;
                tween_set(&M.browse_scroll, 0.0f, plat_time_us());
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

#define SEARCH_COLS GRID_COLS
#define SEARCH_CX GRID_CX
#define SEARCH_CY GRID_CY
#define SEARCH_CW GRID_CW
#define SEARCH_CH GRID_CH
#define SEARCH_GX GRID_GX
#define SEARCH_GY GRID_GY
#define SEARCH_CLIP_Y GRID_CLIP_Y
#define SEARCH_CLIP_H GRID_CLIP_H

static float search_scroll_target(int sel, int count)
{
    if (count <= 0)
        return 0.0f;
    int rows = (count + SEARCH_COLS - 1) / SEARCH_COLS;
    float total = rows * SEARCH_CH + (rows > 0 ? (rows - 1) * SEARCH_GY : 0.0f);
    float maxs = total > 443.0f ? total - 443.0f : 0.0f;
    float target = (float)(sel / SEARCH_COLS) * (SEARCH_CH + SEARCH_GY);
    return clampf(target, 0.0f, maxs);
}

static void search_draw(uint32_t *fb, int W, int H)
{
    uint64_t now = plat_time_us();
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

    float settle = tween_tick(&M.back_settle, now);
    uk_text(fb, W, H, 64, 116 + settle, UK_T_PAGE, "Search", UK_PAPER);
    char count_text[80];
    if (B.search[0])
        snprintf(count_text, sizeof(count_text), "%d result%s", n, n == 1 ? "" : "s");
    else
        snprintf(count_text, sizeof(count_text), "%d title%s", total, total == 1 ? "" : "s");
    float cw = uk_text_w(H, UK_T_META, count_text);
    uk_text(fb, W, H, DESIGN_W - 64 - cw, 116 + settle, UK_T_META, count_text, UK_QUIET);

    /* Query line: text, one caret and a single edit hint. */
    int field_focus = B.search_focus == 0;
    float qx = 64.0f, qb = 162.0f + settle;
    float qend;
    if (B.search[0]) {
        qend = uk_text_fit(fb, W, H, qx, qb, UK_T_HEADING, B.search, 960.0f, UK_PAPER);
    } else {
        const char *ph = "Search your library";
        qend = uk_text(fb, W, H, qx, qb, UK_T_HEADING, ph, UK_SECONDARY);
    }
    if (field_focus) {
        int blink = (int)(now_seconds() * 2.0) % 2 == 0;
        if (blink || B.search[0])
            uk_rrect(fb, W, H, qend + 3.0f, qb - 20.0f, 2.0f, 24.0f, 1.0f, UK_APRICOT,
                     blink ? 255 : 90);
    }
    uk_rrect(fb, W, H, 64.0f, 180.0f + settle, 1152.0f, field_focus ? 2.0f : 1.0f, 1.0f,
             UK_PAPER, field_focus ? 255 : 40);



    uint64_t token = field_focus ? focus_make(3, 0, 0, 0) : focus_make(3, 1, B.search_sel, 0);
    float cur_lift = focus_apply(token, now);

    if (total == 0) {
        draw_empty_library(fb, W, H);
        return;
    }
    if (n == 0) {
        char q[180], heading[300];
        ui_fit(uk_font(H, UK_T_PAGE), B.search, uk_px(H, 820.0f), q, sizeof(q));
        snprintf(heading, sizeof(heading), "No matches for " LQUOTE "%s" RQUOTE, q);
        uk_text_fit(fb, W, H, 64, 290, UK_T_PAGE, heading, 1100.0f, UK_PAPER);
        uk_text(fb, W, H, 64, 330, UK_T_BODY, "Square edits the query.", UK_SECONDARY);
        return;
    }

    float target = search_scroll_target(B.search_sel, n);
    tween_to(&M.search_scroll, target, 175.0f, now);
    float scroll = tween_tick(&M.search_scroll, now);

    library_lock();
    lib = library_get();
    uk_clip(W, H, 0, SEARCH_CLIP_Y, DESIGN_W, SEARCH_CLIP_H);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            int is_sel = B.search_focus == 1 && i == B.search_sel;
            if ((pass == 0) == is_sel)
                continue;
            int col = i % SEARCH_COLS, row = i / SEARCH_COLS;
            float x = SEARCH_CX + col * (SEARCH_CW + SEARCH_GX);
            float y = SEARCH_CY + row * (SEARCH_CH + SEARCH_GY) - scroll + settle;
            int idx = list[i];
            if (idx < 0 || idx >= lib->count)
                continue;
            uint64_t ct = focus_make(3, 1, i, 0);
            float lift = focus_card_lift(ct, cur_lift, now);
            if (y + lift > 660.0f || y + lift + SEARCH_CH < 188.0f)
                continue;
            draw_poster(fb, W, H, &lib->items[idx], x, y + lift, SEARCH_CW, SEARCH_CH, UK_R_ART);
            if (!is_sel && B.search_focus==1) uk_rrect(fb,W,H,x,y+lift,SEARCH_CW,SEARCH_CH,UK_R_ART,UK_INK,42);
            if (is_sel)
                draw_ring(fb, W, H, x, y + lift, SEARCH_CW, SEARCH_CH, UK_R_ART);
        }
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
    int total = library_get()->count;
    library_unlock();
    if (total == 0) {
        if (pressed & PAD_CROSS) {
            B.has_feature=0;
        library_scan();
            online_kick();
            art_cache_clear();
            toast(*library_scan_warning() ? "Scan incomplete. Check log.txt" : "Library rescanned");
        } else if (pressed & PAD_SQUARE) {
            open_files();
        }
        return;
    }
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
        else if (B.search_focus == 1 && (B.search_sel/SEARCH_COLS+1)*SEARCH_COLS < n)
            B.search_sel=clampi(B.search_sel+SEARCH_COLS,0,n-1);
    } else if (pressed & (PAD_LEFT | PAD_RIGHT)) {
        if (B.search_focus == 1 && n > 0) {
            int dir = (pressed & PAD_RIGHT) ? 1 : -1;
            B.search_sel = clampi(B.search_sel + dir, 0, n - 1);
        }
    } else if (pressed & PAD_SQUARE) {
        open_keyboard(KB_SEARCH);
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

/* Finds the current detail item by stable identity; nearest valid neighbor
 * if the scan reordered or removed it. Called with the library lock held. */
static int detail_resolve_locked(int want_kind)
{
    Library *lib = library_get();
    if (lib->count <= 0)
        return -1;
    if (B.detail_index >= 0 && B.detail_index < lib->count &&
        lib->items[B.detail_index].kind == want_kind) {
        char id[PATH_LEN+8];
        item_identity(&lib->items[B.detail_index], id, sizeof(id));
        if (!B.detail_key[0] || strcmp(id, B.detail_key) == 0)
            return B.detail_index;
    }
    if (B.detail_key[0]) {
        for (int i = 0; i < lib->count; i++) {
            if (lib->items[i].kind != want_kind)
                continue;
            char id[PATH_LEN+8];
            item_identity(&lib->items[i], id, sizeof(id));
            if (strcmp(id, B.detail_key) == 0) {
                B.detail_index = i;
                return i;
            }
        }
    }
    int at = clampi(B.detail_index, 0, lib->count - 1);
    for (int d = 0; d < lib->count; d++) {
        int a = at - d, b = at + d;
        if (a >= 0 && a < lib->count && lib->items[a].kind == want_kind) {
            B.detail_index = a;
            item_identity(&lib->items[a], B.detail_key, sizeof(B.detail_key));
            return a;
        }
        if (b >= 0 && b < lib->count && lib->items[b].kind == want_kind) {
            B.detail_index = b;
            item_identity(&lib->items[b], B.detail_key, sizeof(B.detail_key));
            return b;
        }
    }
    return -1;
}

static void detail_copy_enter(uint64_t now)
{
    tween_set(&M.detail_copy, 8.0f, now);
    tween_to(&M.detail_copy, 0.0f, 160.0f, now);
}

static void open_show(int index)
{
    uint64_t now = plat_time_us();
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
    item_identity(&lib->items[index], B.detail_key, sizeof(B.detail_key));
    B.show_btn = 0;
    B.show_focus = SHOW_EPS;
    tween_set(&M.show_scroll, 0.0f, now);
    tween_set(&M.show_chips, 0.0f, now);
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
    detail_copy_enter(now);
    osd_log("open show: %s", it->title);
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

static void show_draw(uint32_t *fb, int W, int H)
{
    uint64_t now = plat_time_us();
    library_lock();
    Library *lib = library_get();
    int idx = detail_resolve_locked(LIB_SHOW);
    if (idx < 0) {
        library_unlock();
        uk_text(fb, W, H, 64, 310, UK_T_PAGE, "This series is no longer in the library.", UK_PAPER);
        uk_text(fb, W, H, 64, 348, UK_T_BODY, "Press Circle to go back.", UK_SECONDARY);
        return;
    }
    LibItem *it = &lib->items[idx];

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

    float scroll = tween_tick(&M.show_scroll, now);
    draw_hero_art(fb, W, H, it, 0.0f);
    draw_hero_fades(fb, W, H, 0.0f);

    char context[48], meta[160], primary[80], rpath[PATH_LEN] = "";
    double rpos = 0.0, rdur = 0.0;
    int rep = -1;
    int has_resume = item_resume_locked(it, rpath, sizeof(rpath), &rpos, &rdur, &rep);
    (void)rdur;
    int two_line = uk_text_w(H, UK_T_HERO, it->title) > 600.0f;
    snprintf(context, sizeof(context), "Series");
    int seasons = B.show_nseasons;
    if (it->year > 0)
        snprintf(meta, sizeof(meta), "%d " MDOT " %d season%s " MDOT " %d episode%s", it->year,
                 seasons, seasons == 1 ? "" : "s", it->n_eps, it->n_eps == 1 ? "" : "s");
    else
        snprintf(meta, sizeof(meta), "%d season%s " MDOT " %d episode%s", seasons,
                 seasons == 1 ? "" : "s", it->n_eps, it->n_eps == 1 ? "" : "s");
    if (has_resume) {
        char tm[32];
        fmt_time(rpos, tm, sizeof(tm));
        snprintf(primary, sizeof(primary), "Resume  %s", tm);
    } else {
        snprintf(primary, sizeof(primary), "Play");
    }

    float dy = tween_tick(&M.detail_copy, now);
    uk_text(fb, W, H, 64, 102.0f + dy, 18, context, UK_APRICOT);
    uk_text_wrap(fb, W, H, 64, 165.0f + dy, UK_T_HERO, it->title, 600.0f, 2, 56.0f, UK_PAPER);
    uk_text_fit(fb, W, H, 64, (two_line ? 254.0f : 198.0f) + dy, 18, meta, 560.0f, UK_SECONDARY);
    if (!two_line && it->overview[0])
        uk_text_wrap(fb, W, H, 64, 228.0f + dy, UK_T_BODY, it->overview, 560.0f, 2, 24.0f,
                     UK_SECONDARY);

    int nbtn = has_resume ? 2 : 1;
    B.show_btn = clampi(B.show_btn, 0, nbtn - 1);
    float aw1 = action_width(H, primary);
    float aw2 = has_resume ? action_width(H, "Start over") : 0.0f;
    float bx = 64.0f, by = 276.0f + dy;
    draw_action_button(fb, W, H, bx, by, aw1, 48.0f, primary,
                       B.show_focus == SHOW_BTN && B.show_btn == 0);
    if (has_resume) {
        draw_action_button(fb, W, H, bx + aw1 + 16.0f, by, aw2, 48.0f, "Start over",
                           B.show_focus == SHOW_BTN && B.show_btn == 1);
    }

    /* Season chips, left aligned under the actions; selected stays visible. */
    float chip_y = 342.0f, chip_h = 32.0f;
    if (B.show_nseasons > 0) {
        float sw[MAX_SEASONS], sx0[MAX_SEASONS], total = 0.0f;
        for (int i = 0; i < B.show_nseasons; i++) {
            char label[40];
            snprintf(label, sizeof(label), "Season %d", B.show_seasons[i]);
            sw[i] = chip_width(H, label);
            sx0[i] = total;
            total += sw[i] + (i ? 12.0f : 0.0f);
        }
        float avail = 1000.0f;
        float maxoff = total > avail ? total - avail : 0.0f;
        float cur = tween_tick(&M.show_chips, now);
        float off = cur;
        if (sidx >= 0 && sidx < B.show_nseasons) {
            float l = sx0[sidx], r = l + sw[sidx];
            if (r > off + avail)
                off = r - avail;
            if (l < off)
                off = l;
        }
        off = clampf(off, 0.0f, maxoff);
        if (fabsf(cur - off) > 0.1f)
            tween_to(&M.show_chips, off, 175.0f, now);
        off = tween_tick(&M.show_chips, now);

        uk_clip(W, H, 64, chip_y - 4.0f, avail + 4.0f, chip_h + 12.0f);
        for (int i = 0; i < B.show_nseasons; i++) {
            float x = 64.0f + sx0[i] - off;
            if (x > 64.0f + avail + 8.0f || x + sw[i] < 56.0f)
                continue;
            char label[40];
            snprintf(label, sizeof(label), "Season %d", B.show_seasons[i]);
            draw_chip(fb, W, H, x, chip_y, sw[i], chip_h, label, i == sidx,
                      B.show_focus == SHOW_SEASONS && i == sidx);
        }
        uk_clip_reset();
        char epcount[64];
        snprintf(epcount, sizeof(epcount), "%d episode%s", count, count == 1 ? "" : "s");
        float ew = uk_text_w(H, UK_T_META, epcount);
        uk_text(fb, W, H, DESIGN_W - 64.0f - ew, chip_y + 21.0f, UK_T_META, epcount, UK_QUIET);
    }

    /* Episode list on solid ink, active row inverted. */
    uk_gradient_v(fb, W, H, 0, 360.0f, DESIGN_W, 32.0f, UK_INK, 0, 255);
    uk_rect(fb, W, H, 0, 392.0f, DESIGN_W, DESIGN_H - 392.0f, UK_INK, 255);
    float list_top = 392.0f, row_h = 52.0f, step = 56.0f, clip_h = 264.0f;
    float total_h = count > 0 ? count * step - (step - row_h) : 0.0f;
    float max_scroll = total_h > clip_h ? total_h - clip_h : 0.0f;
    float target = B.show_ep_sel > 0 ? (B.show_ep_sel - 1) * step : 0.0f;
    target = clampf(target, 0.0f, max_scroll);
    tween_to(&M.show_scroll, target, 175.0f, now);
    scroll = tween_tick(&M.show_scroll, now);

    uk_clip(W, H, 0, 388.0f, DESIGN_W, 268.0f);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < count; i++) {
            int focused = B.show_focus == SHOW_EPS && i == B.show_ep_sel;
            if ((pass == 0) == focused)
                continue;
            float ry = list_top + i * step - scroll;
            if (ry > 660.0f || ry + row_h < 388.0f)
                continue;
            const LibEpisode *ep = &it->eps[start + i];
            const HistoryEntry *h = history_find(ep->path);
            if (focused)
                uk_rrect(fb, W, H, 64, ry, 1152, row_h, UK_R_SHEET, UK_PAPER, 255);
            else
                uk_rect(fb, W, H, 64, ry + row_h, 1152, 1.0f, UK_PAPER, 18);

            uint32_t c_num = focused ? ON_PAPER_SOFT : UK_QUIET;
            uint32_t c_title = focused ? UK_INK : UK_PAPER;
            uint32_t c_meta = focused ? ON_PAPER_SOFT : UK_QUIET;
            char num[40];
            snprintf(num, sizeof(num), "S%d E%d", ep->season, ep->episode);
            int has_still=episode_art(fb,W,H,ep,78,ry+5,70,40,5);
            uk_text(fb, W, H, has_still?162:88, ry + 32.0f, UK_T_META, num, c_num);
            uk_text_fit(fb, W, H, has_still?258:184, ry + 33.0f, UK_T_BODY, ep->title, 660.0f, c_title);

            if (h && h->finished) {
                const char *wt = "Watched";
                float ww = uk_text_w(H, UK_T_META, wt);
                uk_text(fb, W, H, 1192.0f - ww, ry + 32.0f, UK_T_META, wt, c_meta);
            } else if (h && h->position > 0.0) {
                char tm[32];
                fmt_time(h->position, tm, sizeof(tm));
                float ww = uk_text_w(H, UK_T_META, tm);
                uk_text(fb, W, H, 1192.0f - ww, ry + 32.0f, UK_T_META, tm, c_meta);
                float bx0 = 1000.0f, bw = 192.0f;
                draw_progress_col(fb, W, H, bx0, ry + 38.0f, bw, 3.0f, h->position, h->duration,
                                  focused ? UK_INK : UK_PAPER, focused ? 48 : 32,
                                  focused ? UK_BERRY_DEEP : UK_APRICOT);
            }
        }
    }
    uk_clip_reset();
    library_unlock();
}

static void show_input(unsigned pressed)
{
    if (!(pressed & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_CROSS | PAD_SQUARE)))
        return;
    uint64_t now = plat_time_us();
    library_lock();
    int idx = detail_resolve_locked(LIB_SHOW);
    if (idx < 0) {
        library_unlock();
        return;
    }
    LibItem *it = &library_get()->items[idx];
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

    char tmp_path[PATH_LEN] = "";
    double tmp_pos = 0.0, tmp_dur = 0.0;
    int tmp_ep = -1;
    int has_resume = item_resume_locked(it, tmp_path, sizeof(tmp_path), &tmp_pos, &tmp_dur, &tmp_ep);
    (void)tmp_dur;
    int nbtn = has_resume ? 2 : 1;
    B.show_btn = clampi(B.show_btn, 0, nbtn - 1);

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
            B.show_btn = clampi(B.show_btn + dir, 0, nbtn - 1);
        } else if (B.show_focus == SHOW_SEASONS && B.show_nseasons > 0) {
            int ns = clampi(sidx + dir, 0, B.show_nseasons - 1);
            if (ns != sidx) {
                B.show_season = B.show_seasons[ns];
                B.show_ep_sel = 0;
                tween_set(&M.show_scroll, 0.0f, now);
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
                char path[PATH_LEN] = "";
                double pos = 0.0, dur = 0.0;
                int ei = -1;
                if (item_resume_locked(it, path, sizeof(path), &pos, &dur, &ei)) {
                    (void)dur;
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
    uint64_t now = plat_time_us();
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
    item_identity(&lib->items[index], B.detail_key, sizeof(B.detail_key));
    B.movie_btn = 0;
    detail_copy_enter(now);
    osd_log("open movie: %s", lib->items[index].title);
    library_unlock();
}

static void movie_play(int start_over)
{
    library_lock();
    int idx = detail_resolve_locked(LIB_MOVIE);
    if (idx >= 0) {
        LibItem *it = &library_get()->items[idx];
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
    uint64_t now = plat_time_us();
    library_lock();
    Library *lib = library_get();
    int idx = detail_resolve_locked(LIB_MOVIE);
    if (idx < 0) {
        library_unlock();
        uk_text(fb, W, H, 64, 310, UK_T_PAGE, "This film is no longer in the library.", UK_PAPER);
        uk_text(fb, W, H, 64, 348, UK_T_BODY, "Press Circle to go back.", UK_SECONDARY);
        return;
    }
    LibItem *it = &lib->items[idx];
    const HistoryEntry *h = history_find(it->movie_path);
    int in_progress = h && !h->finished && h->position > 0.0;
    (void)h;

    draw_hero_art(fb, W, H, it, 0.0f);
    draw_hero_fades(fb, W, H, 0.0f);

    float dy = tween_tick(&M.detail_copy, now);

    int two_line = uk_text_w(H, UK_T_HERO, it->title) > 600.0f;
    uk_text(fb, W, H, 64, 102.0f + dy, UK_T_META, "Film", UK_SECONDARY);
    uk_text_wrap(fb, W, H, 64, 165.0f + dy, UK_T_HERO, it->title, 600.0f, 2, 56.0f, UK_PAPER);

    char meta[160], primary[80];
    meta[0] = '\0';
    int wrote = 0;
    if (it->year > 0) {
        int n = snprintf(meta, sizeof(meta), "%d", it->year);
        wrote = n > 0 ? n : 0;
    }
    if (h && h->duration > 0.0) {
        char dm[32];
        fmt_minutes(h->duration, dm, sizeof(dm));
        if (wrote > 0)
            snprintf(meta + wrote, sizeof(meta) - (size_t)wrote, " " MDOT " %s", dm);
        else
            snprintf(meta, sizeof(meta), "%s", dm);
    }
    uk_text_fit(fb, W, H, 64, (two_line ? 254.0f : 198.0f) + dy, 18, meta, 560.0f, UK_SECONDARY);

    if (in_progress) {
        char tm[32];
        fmt_time(h->position, tm, sizeof(tm));
        snprintf(primary, sizeof(primary), "Resume  %s", tm);
    } else {
        snprintf(primary, sizeof(primary), "Play");
    }

    int nbtn = in_progress ? 2 : 1;
    B.movie_btn = clampi(B.movie_btn, 0, nbtn - 1);
    float aw1 = action_width(H, primary);
    float aw2 = in_progress ? action_width(H, "Start over") : 0.0f;
    float bx = 64.0f, by = 276.0f + dy;
    draw_action_button(fb, W, H, bx, by, aw1, 48.0f, primary, B.movie_btn == 0);
    if (in_progress) {
        draw_action_button(fb, W, H, bx + aw1 + 16.0f, by, aw2, 48.0f, "Start over",
                           B.movie_btn == 1);
    }

    if (it->overview[0])
        uk_text_wrap(fb, W, H, 64, 364.0f + dy, UK_T_BODY, it->overview, 600.0f, 5, 26.0f,
                     UK_SECONDARY);
    library_unlock();
}

static void movie_input(unsigned pressed)
{
    if (!(pressed & (PAD_LEFT | PAD_RIGHT | PAD_CROSS | PAD_SQUARE)))
        return;
    int in_progress = 0;
    library_lock();
    int idx = detail_resolve_locked(LIB_MOVIE);
    if (idx >= 0) {
        LibItem *it = &library_get()->items[idx];
        const HistoryEntry *h = history_find(it->movie_path);
        in_progress = h && !h->finished && h->position > 0.0;
    }
    library_unlock();
    if (idx < 0)
        return;
    int nbtn = in_progress ? 2 : 1;
    B.movie_btn = clampi(B.movie_btn, 0, nbtn - 1);

    if (pressed & (PAD_LEFT | PAD_RIGHT)) {
        int dir = (pressed & PAD_RIGHT) ? 1 : -1;
        B.movie_btn = clampi(B.movie_btn + dir, 0, nbtn - 1);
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

    float settle = tween_tick(&M.back_settle, plat_time_us());
    uk_text(fb, W, H, 64, 116 + settle, UK_T_PAGE, "Settings", UK_PAPER);
    const char *ver = "cinnamon  " APP_VERSION;
    float sw = uk_text_w(H, UK_T_META, ver);
    uk_text(fb, W, H, DESIGN_W - 64 - sw, 116 + settle, UK_T_META, ver, UK_QUIET);

    B.settings_sel = clampi(B.settings_sel, 0, SETTINGS_ROWS - 1);
    const char *titles[SETTINGS_ROWS] = {
        "Online artwork & info",
        "TMDB API key",
        "Refresh artwork & info",
        "Rescan library",
        "Clear watch history",
        "Files (raw browser)",
        "Software update"
    };
    char sub[SETTINGS_ROWS][180];
    char val[SETTINGS_ROWS][48];
    snprintf(sub[0], sizeof(sub[0]), "Fetch descriptions and posters while the PS4 is online.");
    snprintf(sub[1], sizeof(sub[1]), "Optional. Stored only on this console, never in the app.");
    snprintf(sub[2], sizeof(sub[2]), "Look up titles again; your own local artwork still wins.");
    snprintf(sub[3], sizeof(sub[3]), "/data/video - refreshes shows, films and local artwork.");
    snprintf(sub[4], sizeof(sub[4]), "Removes saved positions and the Continue Watching shelf.");
    snprintf(sub[5], sizeof(sub[5]), "Folder list fallback rooted at /data/video.");


    snprintf(val[0], sizeof(val[0]), "%s", st->online ? "On" : "Off");
    snprintf(val[1], sizeof(val[1]), "%s",
             st->tmdb_key[0] ? "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"
                              "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"
                            : "Not set");
    snprintf(val[2], sizeof(val[2]), "%s", online_active() ? "Fetching..." : "Refresh");
    snprintf(val[3], sizeof(val[3]), "%d title%s", lib_count, lib_count == 1 ? "" : "s");
    snprintf(val[4], sizeof(val[4]), "Clear");
    snprintf(val[5], sizeof(val[5]), "/data/video");
    update_status(val[6],sub[6]);

    for (int i = 0; i < SETTINGS_ROWS; i++) {
        float y = 154.0f + i * 58.0f;
        int focused = B.settings_sel == i;
        if (focused) {
            uk_rrect(fb, W, H, 64, y, 1152, 52, UK_R_SHEET, UK_PAPER, 255);
        } else {
            uk_rect(fb, W, H, 84, y + 54, 1112, 1.0f, UK_PAPER, 18);
        }
        uint32_t tc = focused ? UK_INK : UK_PAPER;
        uint32_t vc = focused ? UK_INK : UK_QUIET;
        uk_text(fb, W, H, 88, y + 33, UK_T_BODY, titles[i], tc);
        float vw = uk_text_w(H, UK_T_BODY, val[i]);
        uk_text(fb, W, H, 1192 - vw, y + 33, UK_T_BODY, val[i], vc);
    }

    /* Reserved second line for the selected setting's explanation. */
    uk_text_fit(fb, W, H, 64, 596, UK_T_META, sub[B.settings_sel], 1152, UK_SECONDARY);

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
    uint32_t dot = online_active() ? UK_APRICOT : (online && st->online) ? UK_APRICOT : UK_QUIET;
    uk_circle(fb, W, H, 68, 624, 3.5f, dot, 255);
    uk_text_fit(fb, W, H, 82, 630, UK_T_META, status, 1100, UK_QUIET);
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
        B.has_feature=0;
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
            toast(*library_scan_warning() ? "Scan incomplete. Check log.txt" : msg);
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
        update_activate();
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
    tween_set(&M.files_scroll, 0.0f, plat_time_us());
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
    if (B.screen != SCR_FILES)
        B.files_return = B.screen;
    snprintf(B.files_cur, sizeof(B.files_cur), "%s", B.files_root);
    B.screen = SCR_FILES;
    files_load();
}

static void files_go_up(void)
{
    if (strcmp(B.files_cur, B.files_root) == 0) {
        B.screen = (B.files_return >= SCR_HOME && B.files_return <= SCR_SETTINGS)
                       ? B.files_return : SCR_HOME;
        return;
    }
    size_t n = strlen(B.files_cur);
    while (n > 0 && B.files_cur[n - 1] != '/')
        n--;
    if (n > 0)
        n--;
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

static void files_draw(uint32_t *fb, int W, int H)
{
    uint64_t now = plat_time_us();
    uk_text(fb, W, H, 64, 106, UK_T_PAGE, "Files", UK_PAPER);
    char count[48];
    snprintf(count, sizeof(count), "%d item%s", B.files_count, B.files_count == 1 ? "" : "s");
    float cw = uk_text_w(H, UK_T_META, count);
    uk_text(fb, W, H, DESIGN_W - 64 - cw, 106, UK_T_META, count, UK_QUIET);
    uk_text_fit(fb, W, H, 64, 140, UK_T_META, B.files_cur, 1152, UK_QUIET);

    if (g_files_error[0]) {
        uk_text(fb, W, H, 64, 260, UK_T_HEADING, "This folder cannot be opened.", UK_ERROR);
        uk_text_wrap(fb, W, H, 64, 296, UK_T_BODY, g_files_error, 1100, 2, 24, UK_SECONDARY);
        uk_text(fb, W, H, 64, 358, UK_T_META, "Press Circle to go back, or Square to try again.", UK_QUIET);
        return;
    }
    if (B.files_count == 0) {
        uk_text(fb, W, H, 64, 260, UK_T_HEADING, "This folder is empty.", UK_PAPER);
        uk_text(fb, W, H, 64, 298, UK_T_BODY, *library_scan_warning() ? library_scan_warning() : "Add a film or series folder to /data/video.", UK_SECONDARY);
        uk_text(fb, W, H, 64, 330, UK_T_META, "Press Circle to go back, or Square to refresh.", UK_QUIET);
        return;
    }
    B.files_sel = clampi(B.files_sel, 0, B.files_count - 1);
    float row_h = 48.0f, step = 56.0f, list_top = 168.0f, clip_h = 492.0f;
    float total_h = B.files_count * step - (step - row_h);
    float maxs = total_h > clip_h ? total_h - clip_h : 0.0f;
    float target = B.files_sel > 3 ? (B.files_sel - 3) * step : 0.0f;
    target = clampf(target, 0.0f, maxs);
    tween_to(&M.files_scroll, target, 175.0f, now);
    float scroll = tween_tick(&M.files_scroll, now);
    focus_apply(focus_make(7, B.files_sel, 0, 0), now);

    uk_clip(W, H, 0, 164.0f, DESIGN_W, 492.0f);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < B.files_count; i++) {
            int focused = i == B.files_sel;
            if ((pass == 0) == focused)
                continue;
            float y = list_top + i * step - scroll;
            if (y > 660.0f || y + row_h < 164.0f)
                continue;
            FileEntry *e = &B.files[i];
            if (focused)
                uk_rrect(fb, W, H, 64, y, 1152, row_h, UK_R_SHEET, UK_PAPER, 255);
            else
                uk_rect(fb, W, H, 64, y + row_h, 1152, 1.0f, UK_PAPER, 18);
            uint32_t fc = focused ? UK_INK : UK_PAPER;
            uint32_t vc = focused ? ON_PAPER_SOFT : UK_QUIET;
            uk_text_fit(fb, W, H, 88, y + 31, UK_T_BODY, e->name, 940, fc);
            const char *rt = e->is_dir ? "Folder" : "Video";
            float rw = uk_text_w(H, UK_T_META, rt);
            uk_text(fb, W, H, 1192 - rw, y + 31, UK_T_META, rt, vc);
        }
    }
    uk_clip_reset();
}

/* --- fallback on-screen keyboard ----------------------------------------- */

static void kb_set_buffer(char *dst, const char *src, size_t size)
{
    if (dst && size > 0)
        snprintf(dst, size, "%s", src ? src : "");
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
    uk_rect(fb, W, H, 0, 0, DESIGN_W, DESIGN_H, UK_INK, 200);
    float px = 154.0f, py = 96.0f, pw = 972.0f, ph = 476.0f;

    uk_rrect(fb, W, H, px + 4, py + 6, pw, ph, UK_R_SHEET, 0xFF000000u, 90);
    uk_rrect(fb, W, H, px, py, pw, ph, UK_R_SHEET, UK_RAISED, 255);
    uk_rrect_line(fb, W, H, px, py, pw, ph, UK_R_SHEET, 1.0f, UK_PAPER, UK_EDGE_A);
    uk_text(fb, W, H, px + 40, py + 46, UK_T_HEADING, KB.title, UK_PAPER);

    float fx = px + 40, fy = py + 62, fw = pw - 80, fh = 48;
    uk_rrect(fb, W, H, fx, fy, fw, fh, UK_R_ART, UK_INK, 255);
    uk_rrect_line(fb, W, H, fx, fy, fw, fh, UK_R_ART, 1.0f, UK_PAPER, 50);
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
        tx = uk_text_fit(fb, W, H, tx, fy + 31, UK_T_ACTION, shown, fw - 44, UK_PAPER);
    } else if (!KB.password) {
        const char *ph = "Type here...";
        uk_text(fb, W, H, tx, fy + 31, UK_T_ACTION, ph, UK_SECONDARY);
        tx += uk_text_w(H, UK_T_ACTION, ph);
    }
    if (blink || shown[0])
        uk_rrect(fb, W, H, tx + 2, fy + 12, 2, 24, 1, UK_APRICOT, blink ? 255 : 80);

    float key_w = 72.0f, key_h = 44.0f, gap = 10.0f;
    float gx = (DESIGN_W - (10 * key_w + 9 * gap)) * 0.5f;
    float gy = py + 144.0f;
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
            if (focused)
                uk_rrect(fb, W, H, x, y, key_w, key_h, UK_R_ART, UK_PAPER, 255);
            else
                uk_rrect(fb, W, H, x, y, key_w, key_h, UK_R_ART, UK_GLASS, 255);
            float tw = uk_text_w(H, UK_T_BODY, label);
            uk_text(fb, W, H, x + (key_w - tw) * 0.5f, y + 28.5f, UK_T_BODY, label,
                    focused ? UK_INK : UK_PAPER);
        }
    }

    float aw = 192.0f, agap = 12.0f, ah = 44.0f;
    float ax0 = (DESIGN_W - (4 * aw + 3 * agap)) * 0.5f;
    float ay = gy + 4 * 54.0f + 4.0f;
    for (int i = 0; i < 4; i++) {
        float x = ax0 + i * (aw + agap);
        int focused = KB.row == 4 && KB.col == i;
        int active = (i == 0 && KB.caps);
        if (focused)
            uk_rrect(fb, W, H, x, ay, aw, ah, UK_R_ART, UK_PAPER, 255);
        else
            uk_rrect(fb, W, H, x, ay, aw, ah, UK_R_ART, UK_GLASS, 255);
        if (active && !focused)
            uk_rrect(fb, W, H, x + (aw - 16.0f) * 0.5f, ay + ah - 5.0f, 16.0f, 3.0f, 1.5f,
                     UK_APRICOT, 255);
        uint32_t fg = focused ? UK_INK : (active ? UK_PAPER : UK_SECONDARY);
        float tw = uk_text_w(H, UK_T_BODY, KB_ACTIONS[i]);
        uk_text(fb, W, H, x + (aw - tw) * 0.5f, ay + ah * 0.5f + 6.0f, UK_T_BODY, KB_ACTIONS[i], fg);
    }
}

static void commit_tmdb_key(const char *value)
{
    Settings *st = settings_get();
    snprintf(st->tmdb_key, sizeof(st->tmdb_key), "%s", value);
    settings_save();
    library_mark_refresh();
    online_kick();
    toast(st->tmdb_key[0] ? "TMDB key saved - refreshing artwork" : "TMDB key cleared");
}

static void commit_search_query(const char *value)
{
    snprintf(B.search, sizeof(B.search), "%s", value);
    B.search_sel = 0;
    tween_set(&M.search_scroll, 0.0f, plat_time_us());
    B.search_focus = 1;
}

static void leave_detail(void);

static struct {
    int mode, row, ep, count, index, episode;
    char title[240], episode_name[240], key[PATH_LEN+8];
} manage;

static LibItem *managed_locked(void)
{
    Library *lib=library_get();
    if (manage.index<0 || manage.index>=lib->count) return NULL;
    LibItem *it=&lib->items[manage.index];
    char key[PATH_LEN+8];
    item_identity(it,key,sizeof(key));
    return strcmp(key,manage.key)==0?it:NULL;
}

static void manage_open(void)
{
    memset(&manage,0,sizeof(manage));
    manage.index=B.detail_index;
    snprintf(manage.key,sizeof(manage.key),"%s",B.detail_key);
    library_lock();
    LibItem *it=managed_locked();
    if (it) {
        manage.ep=-1;
        manage.count=it->kind==LIB_MOVIE?1:it->n_eps;
        strcpy(manage.title,it->title);
        if (it->kind==LIB_SHOW && B.show_focus==SHOW_EPS) {
            int start=0,n=0;
            show_season_range(it,B.show_season,&start,&n);
            if (B.show_ep_sel>=0 && B.show_ep_sel<n) {
                manage.ep=start+B.show_ep_sel;
                strcpy(manage.episode_name,it->eps[manage.ep].title);
            }
        }
        manage.mode=1;
    }
    library_unlock();
}

static void refresh_managed(void)
{
    library_lock();
    LibItem *it=managed_locked();
    if (it) {
        it->meta_cached=it->meta_tried=0;
        if (manage.ep>=0 && manage.ep<it->n_eps)
            it->refresh_episode=manage.ep+1;
    }
    library_unlock();
    art_cache_clear();
    online_kick();
}

static void commit_label(char *name)
{
    while (isspace((unsigned char)*name)) name++;
    size_t n=strlen(name);
    while (n && isspace((unsigned char)name[n-1])) name[--n]=0;
    library_lock();
    LibItem *it=managed_locked();
    int ok=it && library_rename_locked(it,manage.episode?manage.ep:-1,name);
    if (ok) {
        strcpy(manage.episode?it->eps[manage.ep].title:it->title,name);
        if (!manage.episode) {
            /* Rebuild the lookup key before accepting background results. */
            it->meta_key[0]=0;
        }
    }
    library_unlock();
    if (!ok) { toast("Cannot save name. Use 1 to 239 bytes."); return; }
    library_scan();
    B.has_feature=0;
    library_lock();
    manage.index=detail_resolve_locked(B.screen==SCR_SHOW?LIB_SHOW:LIB_MOVIE);
    library_unlock();
    refresh_managed();
    toast("Name saved");
}

static void manage_input(unsigned key)
{
    if (key&PAD_CIRCLE) { manage.mode=0; return; }
    if (manage.mode==2) {
        if (key&PAD_LEFT) manage.row=0;
        else if (key&PAD_RIGHT) manage.row=1;
        else if (key&PAD_CROSS) {
            manage.mode=0;
            if (!manage.row) return;
            library_lock();
            LibItem *it=managed_locked();
            int removed=it?library_delete_locked(it,manage.episode?manage.ep:-1):0;
            char reason[160];
            snprintf(reason,sizeof(reason),"%s",it && *library_delete_error()?library_delete_error():"Selection changed. Reopen the title.");
            library_unlock();
            if (!removed) {
                toast(reason);
                B.toast_until=now_seconds()+7;
                return;
            }
            leave_detail();
            B.has_feature=0;
            library_scan();
            art_cache_clear();
            online_kick();
            int expected=manage.episode?1:manage.count;
            if (removed==expected) toast("Deleted from drive");
            else {
                char msg[220];
                snprintf(msg,sizeof(msg),"Deleted %d of %d. %s",removed,expected,reason);
                toast(msg);
                B.toast_until=now_seconds()+7;
            }
        }
        return;
    }
    int last=manage.ep>=0?4:2;
    if (key&PAD_UP) manage.row=clampi(manage.row-1,0,last);
    else if (key&PAD_DOWN) manage.row=clampi(manage.row+1,0,last);
    else if (key&PAD_CROSS) {
        manage.mode=0;
        int action=manage.ep>=0?manage.row:(int[]){0,2,4}[manage.row];
        manage.episode=action==1 || action==3;
        if (action<2) open_keyboard(KB_NAME);
        else if (action==2) { refresh_managed(); toast(settings_get()->online?"Artwork refresh requested":"Online artwork is off"); }
        else { manage.mode=2; manage.row=0; }
    }
}

static void manage_draw(uint32_t *fb,int W,int H)
{
    int film=B.screen==SCR_MOVIE;
    uk_rect(fb,W,H,0,0,1280,720,UK_INK,180);
    uk_rrect(fb,W,H,340,160,600,400,18,UK_RAISED,255);
    if (manage.mode==2) {
        char line[120];
        int n=manage.episode?1:manage.count;
        snprintf(line,sizeof(line),"Permanently delete %d video%s from the drive?",n,n==1?"":"s");
        uk_text(fb,W,H,378,229,24,line,UK_PAPER);
        uk_text_fit(fb,W,H,378,292,21,manage.episode?manage.episode_name:manage.title,510,UK_APRICOT);
        uk_text(fb,W,H,378,350,18,"Subtitles and artwork will stay on disk.",UK_SECONDARY);
        uk_text(fb,W,H,378,382,18,"This cannot be undone.",UK_ERROR);
        draw_action_button(fb,W,H,378,450,245,52,"Cancel",!manage.row);
        draw_action_button(fb,W,H,651,450,245,52,"Delete",manage.row);
        return;
    }
    const char *rows[]={film?"Rename movie":"Rename series","Rename episode","Refresh artwork",
                        "Delete episode",film?"Delete movie":"Delete series"};
    uk_text_fit(fb,W,H,378,212,23,manage.title,520,UK_PAPER);
    if (manage.ep>=0) uk_text_fit(fb,W,H,378,243,17,manage.episode_name,520,UK_SECONDARY);
    for (int i=0;i<(manage.ep>=0?5:3);i++) {
        int k=manage.ep>=0?i:i*2, y=263+i*55;
        if (i==manage.row) uk_rrect(fb,W,H,366,y,548,48,10,UK_PAPER,255);
        uk_text(fb,W,H,384,y+31,18,rows[k],i==manage.row?UK_INK:k>=3?UK_ERROR:UK_PAPER);
    }
}

static void kb_apply_and_close(int accept)
{
    if (accept) {
        if (KB.target==KB_NAME) commit_label(KB.buf);
        else if (KB.target == KB_SEARCH)
            commit_search_query(KB.buf);
        else if (KB.target == KB_TMDB)
            commit_tmdb_key(KB.buf);
    } else if (KB.target == KB_SEARCH) {
        /* Cancel restores the previous query and focus. */
        snprintf(B.search, sizeof(B.search), "%s", B.search_saved);
        B.search_sel = 0;
        tween_set(&M.search_scroll, 0.0f, plat_time_us());
        B.search_focus = B.search_saved_focus;
    }
    KB.open = 0;
}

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

static void render_frame(double dt);

static void redraw_once(void)
{
    render_frame(0.0);
}

static void open_keyboard(int target)
{
    const char *title = target == KB_SEARCH ? "Search your library" : "TMDB API key";
    char old[256];
    if (target==KB_NAME) {
        title=manage.episode?"Rename episode":"Rename title";
        strcpy(old,manage.episode?manage.episode_name:manage.title);
    } else if (target == KB_SEARCH) {
        snprintf(old, sizeof(old), "%s", B.search);
        snprintf(B.search_saved, sizeof(B.search_saved), "%s", B.search);
        B.search_saved_focus = B.search_focus;
    } else {
        snprintf(old, sizeof(old), "%s", settings_get()->tmdb_key);
    }

    char edit[256];
    snprintf(edit, sizeof(edit), "%s", old);
    int rc = plat_keyboard(title, edit, sizeof(edit), target == KB_TMDB ? 1 : 0, redraw_once);
    if (rc == 1) {
        if (target==KB_NAME) commit_label(edit);
        else if (target == KB_SEARCH)
            commit_search_query(edit);
        else
            commit_tmdb_key(edit);
    } else if (rc < 0) {
        kb_open_fallback(target, title, old, target == KB_TMDB ? 1 : 0);
    } else if (target == KB_SEARCH) {
        /* System keyboard cancelled: restore the exact previous state. */
        snprintf(B.search, sizeof(B.search), "%s", B.search_saved);
        B.search_focus = B.search_saved_focus;
    }
}

/* --- frame loop ---------------------------------------------------------- */

static void leave_detail(void)
{
    uint64_t now = plat_time_us();
    B.screen = B.return_screen >= SCR_HOME && B.return_screen <= SCR_SETTINGS
                   ? B.return_screen : SCR_HOME;
    tween_set(&M.back_settle, -6.0f, now);
    tween_to(&M.back_settle, 0.0f, 120.0f, now);
}

static void render_frame(double dt)
{
    (void)dt;
    int W = plat_width(), H = plat_height();
    uint32_t *fb = plat_backbuffer();

    backdrop_draw(fb, W, H);
    switch (B.screen) {
    case SCR_HOME:     home_draw(fb, W, H); break;
    case SCR_FAVORITES:
    case SCR_BROWSE:   browse_draw(fb, W, H); break;
    case SCR_SEARCH:   search_draw(fb, W, H); break;
    case SCR_SETTINGS: settings_draw(fb, W, H); break;
    case SCR_SHOW:     show_draw(fb, W, H); break;
    case SCR_MOVIE:    movie_draw(fb, W, H); break;
    case SCR_FILES:    files_draw(fb, W, H); break;
    }

    if ((int)B.screen >= SCR_HOME && (int)B.screen <= SCR_SETTINGS)
        draw_topbar(fb, W, H, (int)B.screen);
    else
        draw_topbar(fb, W, H, -1);

    if (manage.mode) manage_draw(fb,W,H);
    else if (KB.open) {
        kb_draw(fb, W, H);
        draw_footer_hints(fb, W, H, 1);
    } else {
        int kind;
        if (B.screen == SCR_SHOW || B.screen == SCR_MOVIE)
            kind = 0;
        else if (B.screen == SCR_FILES)
            kind = 2;
        else if (B.screen == SCR_SETTINGS)
            kind = 5;
        else if (B.screen == SCR_HOME || B.screen == SCR_FAVORITES || B.screen == SCR_BROWSE || B.screen == SCR_SEARCH) {
            int empty;
            library_lock();
            empty = library_get()->count == 0;
            library_unlock();
            if (empty)
                kind = 6;
            else
                kind = B.screen == SCR_SEARCH ? 4 : 3;
        } else {
            kind = 3;
        }
        draw_footer_hints(fb, W, H, kind);
    }

    draw_toast(fb, W, H);
    plat_flip();
}

static void ensure_init(void)
{
    if (B.initialized)
        return;
    memset(&B, 0, sizeof(B));
    memset(&M, 0, sizeof(M));
    M.reduced = -1;
    B.initialized = 1;
    B.screen = SCR_HOME;
    B.return_screen = SCR_HOME;
    B.files_return = SCR_SETTINGS;
    B.detail_index = -1;
    int pw = 1280, ph = 720;
    const char *size_env = getenv("PLAYER_SIZE");
    if (size_env)
        sscanf(size_env, "%dx%d", &pw, &ph);
    plat_video_size(pw, ph);
    settings_load();
    library_init();
    load_favorites();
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
        B.repeat_input = 0;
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
                            B.repeat_input = 1;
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

        if (manage.mode) {
            manage_input(pressed);
        } else if ((pressed&PAD_OPTIONS) && (B.screen==SCR_SHOW || B.screen==SCR_MOVIE)) {
            manage_open();
        } else if (pressed & PAD_HOME) {
            if (B.screen != SCR_FILES)
                B.screen = SCR_HOME;
        } else if (pressed & (PAD_L1 | PAD_R1)) {
            if ((int)B.screen >= SCR_HOME && (int)B.screen <= SCR_SETTINGS) {
                int dir = (pressed & PAD_R1) ? 1 : -1;
                B.screen = (Screen)(((int)B.screen + dir + 5) % 5);
                tween_set(&M.back_settle, 9.0f, now);
                tween_to(&M.back_settle, 0.0f, 155, now);
            }
        } else {
            if ((pressed & PAD_CIRCLE) &&
                (B.screen == SCR_BROWSE || B.screen == SCR_SEARCH || B.screen == SCR_FAVORITES || B.screen == SCR_SETTINGS)) {
                B.screen = SCR_HOME;
                pressed &= ~PAD_CIRCLE;
            }
            if ((pressed & PAD_TRIANGLE) && (B.screen==SCR_SHOW || B.screen==SCR_MOVIE))
                toggle_favorite(B.detail_index);
            switch (B.screen) {
            case SCR_HOME:     home_input(pressed); break;
            case SCR_FAVORITES:
            case SCR_BROWSE:   browse_input(pressed); break;
            case SCR_SEARCH:   search_input(pressed); break;
            case SCR_SETTINGS: settings_input(pressed); break;
            case SCR_SHOW:
                if (pressed & PAD_CIRCLE)
                    leave_detail();
                else
                    show_input(pressed);
                break;
            case SCR_MOVIE:
                if (pressed & PAD_CIRCLE)
                    leave_detail();
                else
                    movie_input(pressed);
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

/* Friendly error surface used by main after a failed playback attempt.
 * missing != 0 also offers the rescan route from DESIGN.md. */
void browser_notice(const char *title, const char *detail, int missing)
{
    ensure_init();
    int W = plat_width(), H = plat_height();
    unsigned prev = plat_pad();

    for (;;) {
        uint32_t *fb = plat_backbuffer();
        backdrop_draw(fb, W, H);
        draw_topbar(fb,W,H,-1);

        uk_text(fb, W, H, 64, 320, UK_T_PAGE,
                title && *title ? title : "Couldn\xE2\x80\x99t play this file.", UK_ERROR);
        if (detail && *detail)
            uk_text_wrap(fb, W, H, 64, 362, UK_T_BODY, detail, 820, 3, 26, UK_SECONDARY);

        float x = 64.0f;
        if (missing) {
            uk_hint(fb, W, H, &x, UK_BTN_CROSS, "Rescan");
            uk_hint(fb, W, H, &x, UK_BTN_SQUARE, "Files");
            uk_hint(fb, W, H, &x, UK_BTN_CIRCLE, "Back");
        } else {
            uk_hint(fb, W, H, &x, UK_BTN_CIRCLE, "Back");
        }
        plat_flip();

        unsigned pad = plat_pad();
        unsigned pressed = pad & ~prev;
        prev = pad;
        if (missing && (pressed & PAD_CROSS)) {
            B.has_feature=0;
        library_scan();
            online_kick();
            art_cache_clear();
            toast(*library_scan_warning() ? "Scan incomplete. Check log.txt" : "Library rescanned");
            return;
        }
        if (missing && (pressed & PAD_SQUARE)) {
            open_files();
            return;
        }
        if (pressed & PAD_CIRCLE)
            return;
        if (plat_leave())
            return;
    }
}
