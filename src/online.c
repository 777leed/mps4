#include <ctype.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "console.h"
#include "json.h"
#include "library.h"
#include "online.h"
#include "osd.h"
#include "plat.h"
#include "settings.h"

#define JSON_MAX   (1600u * 1024u)
#define IMAGE_MAX  (8u * 1024u * 1024u)

typedef struct {
    int  found, tmdb_id;
    int  year;
    char overview[700];
    char provider[24];
    char poster_url[700];
    char backdrop_url[700];
} Match;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_running, g_again, g_started;

/* --- small text helpers -------------------------------------------------- */

static void url_encode(const char *in, char *out, size_t out_size)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;

    for (const unsigned char *p = (const unsigned char *)in; *p && n + 4 < out_size; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out[n++] = (char)c;
        } else {
            out[n++] = '%';
            out[n++] = hex[c >> 4];
            out[n++] = hex[c & 15];
        }
    }
    out[n] = '\0';
}

static void json_escape(const char *in, char *out, size_t out_size)
{
    size_t n = 0;

    for (const unsigned char *p = (const unsigned char *)in; *p && n + 8 < out_size; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = (char)c;
        } else if (c == '\n') {
            out[n++] = '\\'; out[n++] = 'n';
        } else if (c == '\r') {
            out[n++] = '\\'; out[n++] = 'r';
        } else if (c == '\t') {
            out[n++] = '\\'; out[n++] = 't';
        } else if (c < 0x20) {
            n += (size_t)snprintf(out + n, out_size - n, "\\u%04x", c);
        } else {
            out[n++] = (char)c;
        }
    }
    out[n] = '\0';
}

/* Turns an API description (often HTML or with entities) into clean text. */
static void clean_text(const char *in, char *out, size_t out_size)
{
    size_t n = 0;
    int space = 1;

    if (!in || out_size < 2) {
        if (out_size)
            out[0] = '\0';
        return;
    }
    for (const char *p = in; *p && n + 8 < out_size; ) {
        if (*p == '<') {
            const char *close = strchr(p + 1, '>');
            if (close) {
                p = close + 1;
                if (!space && n + 1 < out_size)
                    out[n++] = ' ';
                space = 1;
                continue;
            }
        }
        if (*p == '&') {
            static const struct { const char *name; const char *val; } ents[] = {
                { "&amp;", "&" }, { "&quot;", "\"" }, { "&#039;", "'" }, { "&apos;", "'" },
                { "&lt;", "<" }, { "&gt;", ">" }, { "&nbsp;", " " }, { "&mdash;", "-" },
                { "&ndash;", "-" }, { "&hellip;", "..." }, { "&rsquo;", "'" }, { "&lsquo;", "'" },
                { "&ldquo;", "\"" }, { "&rdquo;", "\"" }, { "&#x27;", "'" }
            };
            int handled = 0;
            for (size_t e = 0; e < sizeof(ents) / sizeof(ents[0]); e++) {
                size_t l = strlen(ents[e].name);
                if (strncmp(p, ents[e].name, l) == 0) {
                    p += l;
                    if (!space) {
                        for (const char *v = ents[e].val; *v && n + 1 < out_size; v++)
                            out[n++] = *v;
                    }
                    handled = 1;
                    break;
                }
            }
            if (handled)
                continue;
        }
        unsigned char c = (unsigned char)*p++;
        if (c == '\r' || c == '\n' || c == '\t') {
            if (!space && n + 1 < out_size)
                out[n++] = ' ';
            space = 1;
        } else if (c == ' ') {
            if (!space && n + 1 < out_size)
                out[n++] = ' ';
            space = 1;
        } else {
            if (n + 1 < out_size) {
                out[n++] = (char)c;
                space = 0;
            }
        }
    }
    while (n > 0 && out[n - 1] == ' ')
        n--;
    /* never leave half a UTF-8 sequence at the end */
    while (n > 0 && ((unsigned char)out[n - 1] & 0xC0) == 0x80)
        n--;
    if (n > 0 && (unsigned char)out[n - 1] >= 0xC0)
        n--;
    out[n] = '\0';
}

/* --- HTTP ----------------------------------------------------------------- */

static int http_get(const char *url, const char *auth, char **data, size_t *len,
                    size_t max_len, int timeout_ms, int *reachable)
{
    size_t got = 0;
    int rc = plat_http_request(url, NULL, NULL, 0, auth, data, &got, max_len, timeout_ms);
    if (rc != 0 || !*data)
        return 0;
    *len = got;
    if (reachable)
        *reachable = 1;
    return 1;
}

static int http_post_json(const char *url, const char *body, char **data, size_t *len,
                          size_t max_len, int timeout_ms, int *reachable)
{
    size_t got = 0;
    int rc = plat_http_request(url, "application/json", body, strlen(body), NULL,
                               data, &got, max_len, timeout_ms);
    if (rc != 0 || !*data)
        return 0;
    *len = got;
    if (reachable)
        *reachable = 1;
    return 1;
}

static int download_image(const char *url, const char *key, int backdrop, const char *auth,
                          int *reachable, char *out_path, size_t out_size)
{
    char *data = NULL;
    size_t len = 0;
    char path[1400], tmp[1500];

    out_path[0] = '\0';
    if (!url || !*url)
        return 0;
    if (!http_get(url, auth, &data, &len, IMAGE_MAX, 9000, reachable))
        return 0;
    if (len == 0) {
        free(data);
        return 0;
    }
    library_art_path(key, backdrop, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = plat_fopen(tmp, "wb");
    if (!f) {
        free(data);
        return 0;
    }
    size_t wrote = fwrite(data, 1, len, f);
    fclose(f);
    free(data);
    if (wrote != len) {
        remove(tmp);
        return 0;
    }
    remove(path);
    if (rename(tmp, path) != 0) {
        remove(tmp);
        return 0;
    }
    snprintf(out_path, out_size, "%s", path);
    return 1;
}

/* --- TMDB ---------------------------------------------------------------- */

static int tmdb_url(const char *endpoint, const char *query, int year, int year_is_tv,
                    char *url, size_t url_size, char *auth, size_t auth_size)
{
    Settings *st = settings_get();
    char q[900], key[900];

    if (!st->tmdb_key[0])
        return 0;
    url_encode(query, q, sizeof(q));
    snprintf(url, url_size, "https://api.themoviedb.org/3/search/%s?query=%s", endpoint, q);
    if (year > 1880) {
        size_t at = strlen(url);
        snprintf(url + at, url_size - at, year_is_tv ? "&first_air_date_year=%d" : "&year=%d", year);
    }
    auth[0] = '\0';
    if (settings_tmdb_is_bearer(st->tmdb_key)) {
        snprintf(auth, auth_size, "Bearer %s", st->tmdb_key);
    } else {
        url_encode(st->tmdb_key, key, sizeof(key));
        size_t at = strlen(url);
        snprintf(url + at, url_size - at, "&api_key=%s", key);
    }
    return 1;
}

/* Match any provider spelling. A loose search result alone isn't evidence
 * that a shortened query refers to the same work. */
static int same_name(const char *a,const char *b)
{
    if (!a || !b || !*b) return 0;
    for (;;) {
        while (*a && (unsigned char)*a<128 && !isalnum((unsigned char)*a)) a++;
        while (*b && (unsigned char)*b<128 && !isalnum((unsigned char)*b)) b++;
        if (tolower((unsigned char)*a)!=tolower((unsigned char)*b)) return 0;
        if (!*a) return 1;
        a++; b++;
    }
}

static int tmdb_lookup(int kind, const char *title, int want_year, int *reachable, Match *m)
{
    char url[1600], auth[400], *data = NULL;
    size_t len = 0;
    int ok = 0;

    if (!tmdb_url(kind == LIB_SHOW ? "tv" : "movie", title, want_year, kind == LIB_SHOW,
                  url, sizeof(url), auth, sizeof(auth)))
        return 0;
    if (!http_get(url, auth[0] ? auth : NULL, &data, &len, JSON_MAX, 7000, reachable))
        return 0;
    Json *root = json_parse(data, len);
    free(data);
    if (!root)
        return 0;
    const Json *results = json_get(root, "results");
    for (int i=0;i<10 && !ok;i++) {
        const Json *item=json_at(results,i);
        if (!item) break;
        const char *name = json_string(json_get(item, kind == LIB_SHOW ? "name" : "title"));
        if (!name)
            name = json_string(json_get(item, kind == LIB_SHOW ? "original_name" : "original_title"));
        const char *date = json_string(json_get(item, kind == LIB_SHOW ? "first_air_date" : "release_date"));
        const char *overview = json_string(json_get(item, "overview"));
        const char *poster = json_string(json_get(item, "poster_path"));
        const char *backdrop = json_string(json_get(item, "backdrop_path"));
        if (same_name(title,name) || same_name(title,json_string(json_get(item,
                kind==LIB_SHOW?"original_name":"original_title")))) {
            m->found = 1;
            m->tmdb_id=json_int(json_get(item,"id"),0);
            m->year = date ? atoi(date) : 0;
            clean_text(overview, m->overview, sizeof(m->overview));
            snprintf(m->provider, sizeof(m->provider), "TMDB");
            if (poster && poster[0] == '/')
                snprintf(m->poster_url, sizeof(m->poster_url),
                         "https://image.tmdb.org/t/p/w500%s", poster);
            if (backdrop && backdrop[0] == '/')
                snprintf(m->backdrop_url, sizeof(m->backdrop_url),
                         "https://image.tmdb.org/t/p/w1280%s", backdrop);
            ok = 1;
        }
    }
    json_free(root);
    return ok;
}

/* --- AniList ------------------------------------------------------------- */

static int anilist_lookup(const char *title, int *reachable, Match *m)
{
    char escaped[1200], body[2200], *data = NULL;
    size_t len = 0;

    json_escape(title, escaped, sizeof(escaped));
    snprintf(body, sizeof(body),
             "{\"query\":\"query($s:String){Media(search:$s,type:ANIME){title{english romaji native} "
             "startDate{year} description(asHtml:false) coverImage{extraLarge large} bannerImage}}\","
             "\"variables\":{\"s\":\"%s\"}}", escaped);
    if (!http_post_json("https://graphql.anilist.co", body, &data, &len, JSON_MAX, 9000, reachable))
        return 0;
    Json *root = json_parse(data, len);
    free(data);
    if (!root)
        return 0;
    const Json *data_obj = json_get(root, "data");
    const Json *media = json_get(data_obj, "Media");
    if (media) {
        const Json *tobj = json_get(media, "title");
        const char *name = json_string(json_get(tobj, "english"));
        if (!name || !*name)
            name = json_string(json_get(tobj, "romaji"));
        const Json *sd = json_get(media, "startDate");
        int yr = json_int(json_get(sd, "year"), 0);
        const char *desc = json_string(json_get(media, "description"));
        const Json *cover = json_get(media, "coverImage");
        const char *poster = json_string(json_get(cover, "extraLarge"));
        if (!poster || !*poster)
            poster = json_string(json_get(cover, "large"));
        const char *banner = json_string(json_get(media, "bannerImage"));
        if (same_name(title,name) || same_name(title,json_string(json_get(tobj,"romaji"))) ||
            same_name(title,json_string(json_get(tobj,"native")))) {
            m->found = 1;
            m->year = yr;
            clean_text(desc, m->overview, sizeof(m->overview));
            snprintf(m->provider, sizeof(m->provider), "AniList");
            if (poster)
                snprintf(m->poster_url, sizeof(m->poster_url), "%s", poster);
            if (banner)
                snprintf(m->backdrop_url, sizeof(m->backdrop_url), "%s", banner);
        }
    }
    json_free(root);
    return m->found;
}

/* --- Jikan (MyAnimeList) ------------------------------------------------- */

static uint64_t g_last_jikan;

static void jikan_pace(void)
{
    uint64_t now = plat_time_us();
    if (g_last_jikan && now - g_last_jikan < 1100000ull)
        plat_sleep_us((unsigned)((1100000ull - (now - g_last_jikan)) / 1000ull));
    g_last_jikan = plat_time_us();
}

static int jikan_lookup(const char *title, int *reachable, Match *m)
{
    char q[900], url[1300], *data = NULL;
    size_t len = 0;

    url_encode(title, q, sizeof(q));
    snprintf(url, sizeof(url), "https://api.jikan.moe/v4/anime?q=%s&limit=1&sfw=true", q);
    jikan_pace();
    if (!http_get(url, NULL, &data, &len, JSON_MAX, 9000, reachable))
        return 0;
    Json *root = json_parse(data, len);
    free(data);
    if (!root)
        return 0;
    const Json *data_arr = json_get(root, "data");
    const Json *item = json_at(data_arr, 0);
    if (item) {
        const char *name = json_string(json_get(item, "title_english"));
        if (!name || !*name)
            name = json_string(json_get(item, "title"));
        int yr = json_int(json_get(item, "year"), 0);
        if (yr <= 0) {
            const Json *aired = json_get(json_get(item, "aired"), "prop");
            yr = json_int(json_get(json_get(aired, "from"), "year"), 0);
        }
        const char *syn = json_string(json_get(item, "synopsis"));
        const Json *images = json_get(item, "images");
        const Json *jpg = json_get(images, "jpg");
        const char *poster = json_string(json_get(jpg, "large_image_url"));
        if (!poster || !*poster)
            poster = json_string(json_get(jpg, "image_url"));
        const Json *trailer = json_get(item, "trailer");
        const Json *timages = json_get(trailer, "images");
        const char *banner = json_string(json_get(timages, "maximum_image_url"));
        if (same_name(title,name) || same_name(title,json_string(json_get(item,"title"))) ||
            same_name(title,json_string(json_get(item,"title_japanese")))) {
            m->found = 1;
            m->year = yr;
            clean_text(syn, m->overview, sizeof(m->overview));
            snprintf(m->provider, sizeof(m->provider), "Jikan");
            if (poster)
                snprintf(m->poster_url, sizeof(m->poster_url), "%s", poster);
            if (banner)
                snprintf(m->backdrop_url, sizeof(m->backdrop_url), "%s", banner);
        }
    }
    json_free(root);
    return m->found;
}

/* --- one title, then the whole library ----------------------------------- */

/* Only request an episode still when the user manages that row. */
static void refresh_still(int index,const char *key,int id,int season,int number)
{
    char auth[400]="",url[900],*data=NULL,art[1400],cache[96];
    size_t len=0;
    const char *token=settings_get()->tmdb_key;
    if (!id || !*token || number<1) return;
    snprintf(url,sizeof(url),"https://api.themoviedb.org/3/tv/%d/season/%d/episode/%d",id,season,number);
    if (settings_tmdb_is_bearer(token)) snprintf(auth,sizeof(auth),"Bearer %s",token);
    else {
        char encoded[780];
        url_encode(token,encoded,sizeof(encoded));
        size_t n=strlen(url);
        snprintf(url+n,sizeof(url)-n,"?api_key=%s",encoded);
    }
    if (!http_get(url,*auth?auth:NULL,&data,&len,JSON_MAX,7000,NULL)) return;
    Json *root=json_parse(data,len);
    free(data);
    if (!root) return;
    const char *path=json_string(json_get(root,"still_path"));
    url[0]=0;
    if (path && path[0]=='/') snprintf(url,sizeof(url),"https://image.tmdb.org/t/p/w500%s",path);
    json_free(root);
    snprintf(cache,sizeof(cache),"%s-s%de%d",key,season,number);
    if (!download_image(url,cache,0,NULL,NULL,art,sizeof(art))) return;
    library_lock();
    Library *lib=library_get();
    if (index>=0 && index<lib->count && !strcmp(lib->items[index].meta_key,key)) {
        LibItem *it=&lib->items[index];
        for (int i=0;i<it->n_eps;i++) {
            LibEpisode *ep=&it->eps[i];
            if (ep->season==season && ep->episode==number && !ep->still[0] && strlen(art)<sizeof(ep->still))
                strcpy(ep->still,art);
        }
    }
    library_unlock();
}

static void process_item(int index, int kind, const char *title, int year, const char *key,int season,int number)
{
    Match m={0};
    int reachable=0;
    char query[240];
    snprintf(query,sizeof(query),"%s",title);
    /* Bound the work on the single metadata thread. Prefer a season-free
     * title before falling back to progressively shorter word prefixes. */
    for (int pass=0; pass<4 && *query; pass++) {
        for (int provider=0; provider<4; provider++) {
            Match candidate={0};
            if (provider==0 && (!year || pass)) continue;
            int ok=provider<2 ? tmdb_lookup(kind,query,provider?0:year,&reachable,&candidate) :
                provider==2 ? anilist_lookup(query,&reachable,&candidate) :
                              jikan_lookup(query,&reachable,&candidate);
            if (!ok) continue;
            if (!m.found) m=candidate;
            if (candidate.tmdb_id) m.tmdb_id=candidate.tmdb_id;
            if (m.year && candidate.year && abs(m.year-candidate.year)>1) continue;
            if (!m.poster_url[0]) strcpy(m.poster_url,candidate.poster_url);
            if (!m.backdrop_url[0]) strcpy(m.backdrop_url,candidate.backdrop_url);
            if (m.poster_url[0] && m.backdrop_url[0]) break;
        }
        if (m.poster_url[0] && m.backdrop_url[0]) break;
        char *cut=NULL;
        for (char *p=query+1; *p; p++) {
            if (p[-1]==' ' && ((!strncasecmp(p,"season ",7) && isdigit((unsigned char)p[7])) ||
                (tolower((unsigned char)*p)=='s' && isdigit((unsigned char)p[1])) ||
                (isdigit((unsigned char)*p) && strstr(p," Season")))) { cut=p-1; break; }
            if (!strncmp(p,"第",strlen("第")) && strstr(p,"期")) { cut=p; break; }
        }
        if (!cut) {
            cut=strrchr(query,' ');
            if (!cut || cut-query<5) break;
        }
        while (cut>query && strchr(" -,:",cut[-1])) cut--;
        *cut=0;
    }

    if (m.found) {
        char poster_path[1400] = "", backdrop_path[1400] = "";
        int got_poster = download_image(m.poster_url, key, 0, NULL, &reachable,
                                        poster_path, sizeof(poster_path));
        int got_backdrop = download_image(m.backdrop_url, key, 1, NULL, &reachable,
                                          backdrop_path, sizeof(backdrop_path));
        library_update_meta_checked(index, key, m.year, m.overview, m.provider,
                                    poster_path, backdrop_path);
        if (number) refresh_still(index,key,m.tmdb_id,season,number);
        osd_log("online: %s -> %s%s%s", title, m.provider,
                got_poster ? ", poster" : "", got_backdrop ? ", backdrop" : "");
        return;
    }
    if (reachable) {
        library_update_meta_checked(index, key, 0, NULL, NULL, NULL, NULL);
        osd_log("online: no match for %s", title);
    }
}

static void process_pass(void)
{
    for (;;) {
        int index = -1, kind = 0, year = 0, season=0, number=0;
        char title[240] = "", key[32] = "";
        int count;
        Settings *st = settings_get();

        if (!st->online || !plat_network_online())
            return;
        library_lock();
        count = library_get()->count;
        for (int i = 0; i < count; i++) {
            LibItem *it = &library_get()->items[i];
            if (!it->refresh_episode && (it->meta_cached || it->meta_tried))
                continue;
            index = i;
            kind = it->kind;
            year = it->year;
            snprintf(title, sizeof(title), "%s", it->title);
            snprintf(key, sizeof(key), "%s", it->meta_key);
            if (it->refresh_episode>0 && it->refresh_episode<=it->n_eps) {
                LibEpisode *ep=&it->eps[it->refresh_episode-1];
                season=ep->season;
                number=ep->episode;
                it->refresh_episode=0;
            }
            it->meta_tried = 1;
            break;
        }
        library_unlock();
        if (index < 0)
            return;
        process_item(index, kind, title, year, key, season, number);
    }
}

static void *worker_main(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_lock);
        g_again = 0;
        pthread_mutex_unlock(&g_lock);

        process_pass();

        pthread_mutex_lock(&g_lock);
        if (g_again) {
            pthread_mutex_unlock(&g_lock);
            continue;
        }
        g_running = 0;
        pthread_mutex_unlock(&g_lock);
        break;
    }
    return NULL;
}

void online_kick(void)
{
    static int logged_offline;
    Settings *st = settings_get();

    pthread_mutex_lock(&g_lock);
    g_again = 1;
    if (!st->online) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (g_running) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (!plat_network_online()) {
        if (!logged_offline) {
            osd_log("online metadata: console is offline, using local cache only");
            logged_offline = 1;
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }
    logged_offline = 0;
    pthread_t th;
    if (pthread_create(&th, NULL, worker_main, NULL) == 0) {
        g_running = 1;
        pthread_detach(th);
        osd_log("online metadata: looking up artwork and descriptions in the background");
    } else {
        osd_log("online metadata: could not start background thread");
    }
    pthread_mutex_unlock(&g_lock);
}

void online_start(void)
{
    if (g_started)
        return;
    g_started = 1;
    online_kick();
}

int online_active(void)
{
    int active;
    pthread_mutex_lock(&g_lock);
    active = g_running;
    pthread_mutex_unlock(&g_lock);
    return active;
}
