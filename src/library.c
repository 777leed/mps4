/* Local library: scans /data/video into shows and movies, cleans release
 * names, discovers local artwork and merges cached online metadata. */
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#ifdef CINNAMON_PS4
#include <orbis/libkernel.h>
#endif
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "library.h"
#include "osd.h"
#include "plat.h"

#define ROOT_FALLBACK "/data/video"

static Library g_lib;
static Library *g_build = &g_lib;        /* library being built by library_scan() */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

Library *library_get(void) { return &g_lib; }
void library_lock(void)   { pthread_mutex_lock(&g_lock); }
void library_unlock(void) { pthread_mutex_unlock(&g_lock); }

const char *library_data_dir(void)
{
    return plat_data_dir();
}

void library_meta_path(const char *key, char *out, size_t size)
{
    snprintf(out, size, "%scache/meta/%s.txt", plat_data_dir(), key);
}

void library_art_path(const char *key, int backdrop, char *out, size_t size)
{
    snprintf(out, size, "%scache/art/%s_%s.jpg", plat_data_dir(), key, backdrop ? "b" : "p");
}

static const char *root_dir(void)
{
    const char *env = getenv("CINNAMONROLL_LOCAL");
    return env && *env ? env : ROOT_FALLBACK;
}

static int is_video_ext(const char *name)
{
    static const char *exts[] = { ".mkv", ".mp4", ".avi", ".m4v", ".mov", ".ts", ".m2ts", ".webm",
                                  ".mpg", ".mpeg", ".vob", ".wmv", ".flg", ".ogm", ".divx" };
    const char *dot = strrchr(name, '.');
    if (!dot)
        return 0;
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        if (strcasecmp(dot, exts[i]) == 0)
            return 1;
    return 0;
}

static int is_image_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0 || strcasecmp(dot, ".png") == 0);
}

static int file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static void mkdir_if_needed(const char *path)
{
    if (mkdir(path, 0777) != 0 && errno != EEXIST)
        osd_log("cannot create %s (%s)", path, strerror(errno));
}

void library_init(void)
{
    char dir[1200];

    mkdir_if_needed(plat_data_dir());
    snprintf(dir, sizeof(dir), "%scache", plat_data_dir());
    mkdir_if_needed(dir);
    snprintf(dir, sizeof(dir), "%scache/meta", plat_data_dir());
    mkdir_if_needed(dir);
    snprintf(dir, sizeof(dir), "%scache/art", plat_data_dir());
    mkdir_if_needed(dir);
    snprintf(dir,sizeof(dir),"%slabels",plat_data_dir());
    mkdir_if_needed(dir);
    library_scan();
}

static unsigned long long hash_key(int kind, const char *title)
{
    unsigned long long h = 1469598103934665603ull;
    char c0 = kind == LIB_SHOW ? 's' : 'm';

    h ^= (unsigned char)c0;
    h *= 1099511628211ull;
    h ^= '|';
    h *= 1099511628211ull;
    for (const unsigned char *p = (const unsigned char *)title; *p; p++) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c - 'A' + 'a');
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

static void make_meta_key(LibItem *it)
{
    snprintf(it->meta_key, sizeof(it->meta_key), "%016llx", hash_key(it->kind, it->title));
}


/* Display names live outside the artwork cache. Never move a media file
 * away from its subtitles, artwork, or path-based playback history. */
static void label_path(const LibItem *it,int ep,char *out,size_t size)
{
    const char *key=ep<0?it->identity:it->eps[ep].path;
    snprintf(out,size,"%slabels/%d-%016llx.txt",plat_data_dir(),ep<0?it->kind:2,hash_key(it->kind,key));
}

static void read_label(LibItem *it,int ep)
{
    char path[1400], value[240];
    label_path(it,ep,path,sizeof(path));
    FILE *f=fopen(path,"r");
    if (!f) return;
    if (fgets(value,sizeof(value),f)) {
        value[strcspn(value,"\r\n")]=0;
        if (*value) strcpy(ep<0?it->title:it->eps[ep].title,value);
    }
    fclose(f);
}

int library_rename_locked(LibItem *it,int ep,const char *name)
{
    if (ep < -1 || ep>=it->n_eps || !*name || strlen(name)>=240 || strpbrk(name,"\r\n")) return 0;
    char path[1400],tmp[1410];
    label_path(it,ep,path,sizeof(path));
    snprintf(tmp,sizeof(tmp),"%s.tmp",path);
    FILE *f=fopen(tmp,"w");
    if (!f) return 0;
    int ok=fprintf(f,"%s\n",name)>0;
    if (fclose(f) || !ok || rename(tmp,path)) { remove(tmp); return 0; }
    return 1;
}

/* Only inspect and unlink indexed video files under the configured root.
 * Some console libc builds expose lstat but return no usable file type.
 * Check each path component independently without following a final link. */
static char delete_error[128];
const char *library_delete_error(void) { return delete_error; }

static int reject_file(const char *path,const char *step,int code)
{
    if (!*delete_error) {
        if (code<0) snprintf(delete_error,sizeof(delete_error),"%s (0x%08X)",step,(unsigned)code);
        else if (code) snprintf(delete_error,sizeof(delete_error),"%s (errno %d)",step,code);
        else snprintf(delete_error,sizeof(delete_error),"%s",step);
    }
    osd_log("delete: %s [%d] %s",step,code,path);
    return 0;
}

static int check_component(char *path,int directory)
{
    struct stat st;
    if (stat(path,&st)) return reject_file(path,"Cannot inspect path",errno);
    if (directory ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode))
        return reject_file(path,"Unexpected file type",0);
#ifdef O_NOFOLLOW
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    if (fd>=0) {
        close(fd);
        return 1;
    }
    if (errno==ELOOP) return reject_file(path,"Link refused",0);
#endif
    /* Directory entries describe the link itself. Never rely on stat alone. */
    char *slash=strrchr(path,'/');
    if (!slash) return reject_file(path,"Invalid path",0);
    *slash=0;
    DIR *parent=opendir(*path?path:"/");
    *slash='/';
    if (parent) {
        struct dirent *de;
        int type=DT_UNKNOWN;
        while ((de=readdir(parent))) {
            if (!strcmp(de->d_name,slash+1)) { type=de->d_type; break; }
        }
        closedir(parent);
        if (type==(directory?DT_DIR:DT_REG)) return 1;
        if (type!=DT_UNKNOWN) return reject_file(path,"Link or unexpected file refused",0);
    }
    if (lstat(path,&st)) return reject_file(path,"Cannot verify path",errno);
    if (directory ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode)) return 1;
    return reject_file(path,"Unverified file type",0);
}

static int delete_video(const char *file)
{
    char path[1200];
    const char *root=root_dir();
    size_t n=strlen(root);
    while(n>1 && root[n-1]=='/') n--;
    if (n<=1 || *file!='/' || strncmp(file,root,n) || file[n]!='/' || !is_video_ext(file) ||
        strlen(file)>=sizeof(path) || strstr(file,"/../") || strstr(file,"/./") || strstr(file,"//"))
        return reject_file(file,"Outside library or invalid filename",0);
    strcpy(path,file);
    for (char *s=path+1;*s;s++) if (*s=='/') {
        *s=0;
        if (!check_component(path,1)) return 0;
        *s='/';
    }
    if (!check_component(path,0)) return 0;
#ifdef CINNAMON_PS4
    int rc=sceKernelUnlink(path);
    if (rc<0) return reject_file(path,"Drive refused deletion",rc);
#else
    if (unlink(path)) return reject_file(path,"Cannot delete video",errno);
#endif
    return 1;
}

int library_delete_locked(LibItem *it,int ep)
{
    delete_error[0]=0;
    if (ep < -1 || ep>=it->n_eps) return 0;
    int movie=it->kind==LIB_MOVIE;
    int first=ep<0?0:ep, end=movie?1:ep<0?it->n_eps:ep+1;
    char label[1400];
    int removed=0;
    for (int i=first;i<end;i++) {
        const char *path=movie?it->movie_path:it->eps[i].path;
        if (!delete_video(path)) continue;
        removed++;
        label_path(it,movie?-1:i,label,sizeof(label));
        remove(label);
    }
    if (!movie && removed==it->n_eps) {
        label_path(it,-1,label,sizeof(label));
        remove(label);
    }
    return removed;
}

static int is_tag_token(const char *tok)
{
    static const char *tags[] = {
        "1080p", "720p", "480p", "2160p", "1440p", "4k", "8k", "webrip", "web", "web-dl", "webdl",
        "web-rip", "bluray", "blu-ray", "bdrip", "brrip", "bdremux", "hdtv", "dvdrip", "dvd", "x264",
        "x265", "h264", "h265", "hevc", "avc", "av1", "vp9", "aac", "ac3", "eac3", "dts", "opus",
        "flac", "mp3", "10bit", "8bit", "12bit", "multi", "subs", "sub", "multi-subs", "dual",
        "audio", "proper", "repack", "remux", "internal", "hdr", "hdr10", "dv", "dolby", "vision",
        "rarbg", "yts", "yify", "nf", "amzn", "dsnp", "hmax", "atmos", "truehd", "dts-hd",
        "ma", "5.1", "7.1", "2.0", "uncensored", "censored", "batch", "complete", "extended",
        "unrated", "directors", "cut", "readnfo", "nfo", "sample", "trailer", "mkv", "mp4"
    };
    char low[64];
    size_t n = strlen(tok);
    if (n >= sizeof(low))
        n = sizeof(low) - 1;
    for (size_t i = 0; i < n; i++)
        low[i] = (char)tolower((unsigned char)tok[i]);
    low[n] = '\0';
    for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++)
        if (strcmp(low, tags[i]) == 0)
            return 1;
    size_t len = strlen(low);
    if (len == 4 && isdigit((unsigned char)low[0]) && isdigit((unsigned char)low[1]) &&
        isdigit((unsigned char)low[2]) && (low[3] == 'p' || low[3] == 'i'))
        return 1;
    if (len >= 3 && low[0] == 'x' && isdigit((unsigned char)low[1]) && isdigit((unsigned char)low[2]))
        return 1;
    if (len >= 4 && low[0] == 'h' && isdigit((unsigned char)low[1]) && isdigit((unsigned char)low[2]) &&
        isdigit((unsigned char)low[3]))
        return 1;
    return 0;
}

/* Turns a release-style name into a display title and pulls out a year. */
static void clean_title(const char *in, char *out, size_t out_size, int *year_out)
{
    char buf[1400], no_groups[1400], result[1000], token[200];
    size_t j = 0;
    int year = 0;

    if (year_out)
        *year_out = 0;
    snprintf(buf, sizeof(buf), "%s", in);
    for (char *q=buf; *q; q++) {
        if (!strncmp(q,"【",3) || !strncmp(q,"】",3)) {
            *q=(unsigned char)q[2]==0x90?'[':']';
            q[1]=q[2]=' ';
        }
    }
    if (is_video_ext(buf)) {
        char *dot = strrchr(buf, '.');
        if (dot)
            *dot = '\0';
    }
    for (char *p = buf; *p; p++)
        if (*p == '.' || *p == '_')
            *p = ' ';

    /* Drop [tags], (tags) and {tags}; remember a year inside them. */
    for (size_t i = 0; buf[i] && j + 1 < sizeof(no_groups); i++) {
        if (buf[i] == '[' || buf[i] == '(' || buf[i] == '{') {
            char close = buf[i] == '[' ? ']' : buf[i] == '(' ? ')' : '}';
            size_t k = i + 1;
            while (buf[k] && buf[k] != close)
                k++;
            for (size_t q = i + 1; q + 3 < k && q + 3 < i + 80; q++) {
                if (isdigit((unsigned char)buf[q]) && isdigit((unsigned char)buf[q + 1]) &&
                    isdigit((unsigned char)buf[q + 2]) && isdigit((unsigned char)buf[q + 3])) {
                    int y = atoi(buf + q);
                    if (y >= 1900 && y <= 2099) {
                        year = y;
                        break;
                    }
                }
            }
            i = buf[k] ? k : k - 1;
            no_groups[j++] = ' ';
            continue;
        }
        if (buf[i] == ']' || buf[i] == ')' || buf[i] == '}')
            continue;
        no_groups[j++] = buf[i];
    }
    no_groups[j] = '\0';

    result[0] = '\0';
    size_t out_len = 0;
    const char *p = no_groups;
    while (*p) {
        while (*p && isspace((unsigned char)*p))
            p++;
        size_t n = 0;
        while (*p && !isspace((unsigned char)*p) && n + 1 < sizeof(token))
            token[n++] = *p++;
        token[n] = '\0';
        if (!n)
            continue;
        int digits = n == 4;
        for (size_t k = 0; k < n && digits; k++)
            if (!isdigit((unsigned char)token[k]))
                digits = 0;
        if (digits && out_len) {
            int y = atoi(token);
            if (y >= 1900 && y <= 2099) {
                if (!year)
                    year = y;
                continue;
            }
        }
        if (out_len && (strstr(token,"720p") || strstr(token,"1080p") || strstr(token,"2160p") ||
                        !strcasecmp(token,"WEB-DL") || !strcasecmp(token,"BluRay"))) break;
        if (is_tag_token(token))
            continue;
        /* strip punctuation-only leftovers */
        int useful = 0;
        for (size_t k = 0; k < n; k++)
            if ((unsigned char)token[k]>=128 || isalnum((unsigned char)token[k]))
                useful = 1;
        if (!useful)
            continue;
        if (out_len && out_len + 1 < sizeof(result))
            result[out_len++] = ' ';
        if (out_len + n >= sizeof(result))
            n = sizeof(result) - 1 - out_len;
        memcpy(result + out_len, token, n);
        out_len += n;
    }
    result[out_len] = '\0';
    while (out_len > 0 && strchr(" -:,;.", result[out_len - 1]))
        result[--out_len] = '\0';
    while (*result == ' ' || *result == '-' || *result == ':' || *result == ',')
        memmove(result, result + 1, strlen(result));
    if (!result[0])
        snprintf(result, sizeof(result), "Untitled");
    if (year_out)
        *year_out = year;
    snprintf(out, out_size, "%s", result);
}

/* Finds S01E02, 1x02, Episode 02 style markers. start/end delimit the marker. */
static int parse_episode_marker(const char *s, int *season, int *episode, size_t *start, size_t *end)
{
    size_t len = strlen(s);

    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if ((c == 'S' || c == 's') && i + 3 < len && isdigit((unsigned char)s[i + 1])) {
            size_t k = i + 1;
            int sn = 0, en = 0, sd = 0;
            while (k < len && isdigit((unsigned char)s[k]) && sd < 3) {
                sn = sn * 10 + (s[k] - '0');
                k++; sd++;
            }
            if (k < len && (s[k] == 'E' || s[k] == 'e') && k + 1 < len && isdigit((unsigned char)s[k + 1])) {
                size_t m = k + 1;
                int ed = 0;
                while (m < len && isdigit((unsigned char)s[m]) && ed < 4) {
                    en = en * 10 + (s[m] - '0');
                    m++; ed++;
                }
                if (sd > 0 && ed > 0) {
                    *season = sn;
                    *episode = en;
                    *start = i;
                    *end = m;
                    return 1;
                }
            }
        }
        if (isdigit((unsigned char)c) && (i == 0 || !isdigit((unsigned char)s[i - 1])) && i + 2 < len) {
            size_t k = i;
            int sn = 0, sd = 0;
            while (k < len && isdigit((unsigned char)s[k]) && sd < 2) {
                sn = sn * 10 + (s[k] - '0');
                k++; sd++;
            }
            if (k < len && (s[k] == 'x' || s[k] == 'X') && k + 1 < len && isdigit((unsigned char)s[k + 1])) {
                size_t m = k + 1;
                int en = 0, ed = 0;
                while (m < len && isdigit((unsigned char)s[m]) && ed < 3) {
                    en = en * 10 + (s[m] - '0');
                    m++; ed++;
                }
                if (sd > 0 && ed > 0) {
                    *season = sn;
                    *episode = en;
                    *start = i;
                    *end = m;
                    return 1;
                }
            }
        }
        if ((c == 'E' || c == 'e') && i + 1 < len &&
            (i == 0 || !isalpha((unsigned char)s[i - 1])) && isdigit((unsigned char)s[i + 1])) {
            size_t k = i + 1;
            int en = 0, ed = 0;
            while (k < len && isdigit((unsigned char)s[k]) && ed < 4) {
                en = en * 10 + (s[k] - '0');
                k++; ed++;
            }
            if (ed > 0) {
                *season = 0;
                *episode = en;
                *start = i;
                *end = k;
                return 1;
            }
        }
        if ((c == 'E' || c == 'e') && i + 7 < len && strncasecmp(s + i, "episode", 7) == 0) {
            size_t k = i + 7;
            while (k < len && (s[k] == ' ' || s[k] == '.' || s[k] == '_' || s[k] == '-'))
                k++;
            if (k < len && isdigit((unsigned char)s[k])) {
                size_t m = k;
                int en = 0, ed = 0;
                while (m < len && isdigit((unsigned char)s[m]) && ed < 4) {
                    en = en * 10 + (s[m] - '0');
                    m++; ed++;
                }
                if (ed > 0) {
                    *season = 0;
                    *episode = en;
                    *start = i;
                    *end = m;
                    return 1;
                }
            }
        }
    }
    /* Common fansub release: Show - 02v2 [1080p], or 02.mkv. */
    for (size_t i=0;i<len;i++) {
        if (i && (i<3 || strncmp(s+i-3," - ",3))) continue;
        if (!isdigit((unsigned char)s[i])) continue;
        size_t k=i;
        while (isdigit((unsigned char)s[k])) k++;
        if (k-i>3) continue;
        int number=atoi(s+i);
        if ((s[k]=='v'||s[k]=='V') && isdigit((unsigned char)s[k+1])) k+=2;
        if (!number || (s[k] && !strchr(" ._-([",s[k]))) continue;
        *season=0; *episode=number; *start=i; *end=k;
        return 1;
    }
    return 0;
}

static int season_from_dirname(const char *name)
{
    if (strncasecmp(name, "season", 6) == 0) {
        const char *p = name + 6;
        while (*p == ' ' || *p == '.' || *p == '_' || *p == '-')
            p++;
        if (isdigit((unsigned char)*p))
            return atoi(p);
    }
    if ((name[0] == 'S' || name[0] == 's') && isdigit((unsigned char)name[1])) {
        int v = atoi(name + 1);
        if (v > 0 && v < 100)
            return v;
    }
    return 0;
}

typedef struct {
    char dir[1200];
    int  season_hint;
    int  depth;
} ScanDir;

static void episode_add(LibItem *it, const char *path, const char *title, int season, int episode)
{
    LibEpisode *grown = realloc(it->eps, (size_t)(it->n_eps + 1) * sizeof(*grown));
    if (!grown)
        return;
    it->eps = grown;
    LibEpisode *e = &it->eps[it->n_eps++];
    memset(e, 0, sizeof(*e));
    snprintf(e->path, sizeof(e->path), "%s", path);
    snprintf(e->title, sizeof(e->title), "%s", title);
    const char *dot = strrchr(path,'.');
    if (dot && dot-path < 1200) {
        const char *suffix[] = {"-thumb.jpg",".jpg",".png"};
        for (int i=0;i<3;i++) {
            snprintf(e->still,sizeof(e->still),"%.*s%s",(int)(dot-path),path,suffix[i]);
            if (file_exists(e->still)) break;
            e->still[0]=0;
        }
    }
    e->season = season;
    e->episode = episode;
}

/* Scanning uses the same stat path as Files. Deletion still requires
 * independent no-link checks on every component in delete_video(). */
static char scan_warning[120];
const char *library_scan_warning(void) { return scan_warning; }

static void scan_error(const char *path,int code)
{
    if (*scan_warning) return;
    snprintf(scan_warning,sizeof(scan_warning),"Scan incomplete (error %d). Press Square for Files or Cross to retry.",code);
    osd_log("library: cannot read %s (errno %d)",path,code);
}

static struct dirent *scan_next(DIR *d,const char *dir)
{
    errno=0;
    struct dirent *entry=readdir(d);
    if (!entry && errno) scan_error(dir,errno);
    return entry;
}

static int scan_entry(const char *dir,const struct dirent *de,char *path,struct stat *st)
{
#ifdef DT_LNK
    if (de->d_type==DT_LNK) return 0;
#endif
    int n=snprintf(path,1200,"%s/%s",dir,de->d_name);
    if (n<0 || n>=1200) { scan_error(dir,ENAMETOOLONG); return 0; }
    if (stat(path,st)!=0) { scan_error(path,errno); return 0; }
    return 1;
}

static void collect_episodes(LibItem *it, const char *dir, int season_hint, int depth)
{
    DIR *d;
    struct dirent *de;
    char full[1600];

    if (depth>5) return;
    d=opendir(dir);
    if (!d) { scan_error(dir,errno); return; }
    while ((de = scan_next(d,dir)) != NULL) {
        struct stat st;
        if (de->d_name[0] == '.')
            continue;
        if (!scan_entry(dir,de,full,&st))
            continue;
        if (S_ISDIR(st.st_mode)) {
            int hint = season_from_dirname(de->d_name);
            collect_episodes(it, full, hint ? hint : season_hint, depth + 1);
            continue;
        }
        if (!S_ISREG(st.st_mode) || !is_video_ext(de->d_name))
            continue;
        int season = 0, ep = 0;
        size_t ms = 0, me = 0;
        int has = parse_episode_marker(de->d_name, &season, &ep, &ms, &me);
        char title[240] = "", raw[240];
        if (has) {
            snprintf(raw, sizeof(raw), "%s", de->d_name + me);
            clean_title(raw, title, sizeof(title), NULL);
            if (!title[0] || strcmp(title, "Untitled") == 0 || strcasecmp(title, "episode") == 0) {
                if (ep > 0)
                    snprintf(title, sizeof(title), "Episode %d", ep);
                else
                    snprintf(title, sizeof(title), "Episode %d", it->n_eps + 1);
            }
            if (season <= 0)
                season = season_hint > 0 ? season_hint : 1;
        } else {
            season = season_hint > 0 ? season_hint : 1;
            ep = 0;
            clean_title(de->d_name, title, sizeof(title), NULL);
            if (strcmp(title, "Untitled") == 0)
                snprintf(title, sizeof(title), "Untitled");
        }
        episode_add(it, full, title, season, ep);
    }
    closedir(d);
}

static int find_named_art(const char *dir, int backdrop, char *out, size_t out_size)
{
    static const char *poster_names[] = { "poster", "folder", "cover", "thumb", "show", "movie", "poster-default" };
    static const char *back_names[] = { "backdrop", "fanart", "background", "banner", "backdrop-default" };
    const char **names = backdrop ? back_names : poster_names;
    int n_names = backdrop ? (int)(sizeof(back_names) / sizeof(back_names[0]))
                           : (int)(sizeof(poster_names) / sizeof(poster_names[0]));
    DIR *d = opendir(dir);
    int best = 999;

    out[0] = '\0';
    if (!d)
        return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!is_image_ext(de->d_name))
            continue;
        char base[300];
        snprintf(base, sizeof(base), "%s", de->d_name);
        char *dot = strrchr(base, '.');
        if (dot)
            *dot = '\0';
        for (int i = 0; i < n_names; i++) {
            if (strcasecmp(base, names[i]) == 0 && i < best) {
                best = i;
                snprintf(out, out_size, "%s/%s", dir, de->d_name);
                break;
            }
        }
    }
    closedir(d);
    return best != 999;
}

static int find_sidecar_art(const char *video_path, int backdrop, char *out, size_t out_size)
{
    char base[1400];
    static const char *suffixes_p[] = { "", "-poster", ".poster", "_poster", "-thumb", "-cover" };
    static const char *suffixes_b[] = { "-backdrop", ".backdrop", "_backdrop", "-fanart", "-background" };
    static const char *exts[] = { ".jpg", ".jpeg", ".png", ".JPG", ".PNG" };

    out[0] = '\0';
    snprintf(base, sizeof(base), "%s", video_path);
    char *dot = strrchr(base, '.');
    if (dot && is_video_ext(dot))
        *dot = '\0';
    const char **sufs = backdrop ? suffixes_b : suffixes_p;
    int n_sufs = backdrop ? (int)(sizeof(suffixes_b) / sizeof(suffixes_b[0]))
                          : (int)(sizeof(suffixes_p) / sizeof(suffixes_p[0]));
    for (int i = 0; i < n_sufs; i++) {
        for (size_t k = 0; k < sizeof(exts) / sizeof(exts[0]); k++) {
            char path[1600];
            snprintf(path, sizeof(path), "%s%s%s", base, sufs[i], exts[k]);
            if (file_exists(path)) {
                snprintf(out, out_size, "%s", path);
                return 1;
            }
        }
    }
    return 0;
}

static void load_cached_meta(LibItem *it)
{
    char path[1400], line[1200];
    FILE *f;

    make_meta_key(it);
    library_meta_path(it->meta_key, path, sizeof(path));
    f = fopen(path, "r");
    if (!f)
        return;
    it->meta_loaded = 1;
    it->meta_cached = 1;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        const char *v = eq + 1;
        if (strcmp(line, "year") == 0) {
            int y = atoi(v);
            if (y > 0)
                it->year = y;
        } else if (strcmp(line, "overview") == 0) {
            snprintf(it->overview, sizeof(it->overview), "%s", v);
        } else if (strcmp(line, "provider") == 0) {
            snprintf(it->provider, sizeof(it->provider), "%s", v);
        } else if (strcmp(line, "poster") == 0 && atoi(v) == 1) {
            library_art_path(it->meta_key, 0, it->poster_online, sizeof(it->poster_online));
        } else if (strcmp(line, "backdrop") == 0 && atoi(v) == 1) {
            library_art_path(it->meta_key, 1, it->backdrop_online, sizeof(it->backdrop_online));
        }
    }
    fclose(f);
    if (!file_exists(it->poster_online)) it->poster_online[0]=0;
    if (!file_exists(it->backdrop_online)) it->backdrop_online[0]=0;
    if ((!it->poster_online[0] && !it->poster_local[0]) ||
        (!it->backdrop_online[0] && !it->backdrop_local[0])) it->meta_cached=0;
}

static int by_item_title(const void *a, const void *b)
{
    const LibItem *x = a, *y = b;
    if (x->kind != y->kind)
        return x->kind - y->kind;
    return strcasecmp(x->title, y->title);
}

/* Compare digit runs by value without overflowing an integer. */
static int natural_path(const char *a,const char *b)
{
    const char *aa=a,*bb=b;
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a=='0') a++;
            while (*b=='0') b++;
            size_t na=strspn(a,"0123456789"),nb=strspn(b,"0123456789");
            if (na!=nb) return na<nb?-1:1;
            int diff=strncmp(a,b,na);
            if (diff) return diff;
            a+=na; b+=nb;
        } else {
            int diff=tolower((unsigned char)*a)-tolower((unsigned char)*b);
            if (diff) return diff;
            a++; b++;
        }
    }
    return *a?1:*b?-1:strcmp(aa,bb);
}

static int by_episode(const void *a, const void *b)
{
    const LibEpisode *x = a, *y = b;
    if (x->season != y->season)
        return x->season - y->season;
    if ((x->episode==0) != (y->episode==0)) return !x->episode ? 1 : -1;
    if (x->episode != y->episode)
        return x->episode - y->episode;
    return natural_path(x->path,y->path);
}

static LibItem *add_item(int kind, const char *title, int year)
{
    if (g_build->count == g_build->cap) {
        int cap = g_build->cap ? g_build->cap * 2 : 64;
        LibItem *grown = realloc(g_build->items, (size_t)cap * sizeof(*grown));
        if (!grown)
            return NULL;
        g_build->items = grown;
        g_build->cap = cap;
    }
    LibItem *it = &g_build->items[g_build->count++];
    memset(it, 0, sizeof(*it));
    it->kind = kind;
    it->year = year;
    snprintf(it->title, sizeof(it->title), "%s", title);
    snprintf(it->sort_title, sizeof(it->sort_title), "%s", title);
    return it;
}

static void remove_last_item(void)
{
    if (g_build->count > 0) {
        LibItem *it = &g_build->items[g_build->count - 1];
        free(it->eps);
        it->eps = NULL;
        it->n_eps = 0;
        g_build->count--;
    }
}

static LibItem *find_show_title(const char *title,const char *root)
{
    for (int i = 0; i < g_build->count; i++)
        if (g_build->items[i].kind == LIB_SHOW && !strcmp(g_build->items[i].folder,root) && strcasecmp(g_build->items[i].title, title) == 0)
            return &g_build->items[i];
    return NULL;
}

void library_scan(void)
{
    char root[1200];
    DIR *d;
    struct dirent *de;
    Library build;

    memset(&build, 0, sizeof(build));
    g_build = &build;
    scan_warning[0]=0;

    snprintf(root, sizeof(root), "%s", root_dir());
    size_t rn = strlen(root);
    while (rn > 1 && root[rn - 1] == '/')
        root[--rn] = '\0';
    d = opendir(root);
    if (!d) {
        scan_error(root,errno);
        g_build = &g_lib;
        return;
    }

    while ((de = scan_next(d,root)) != NULL) {
        char full[1600];
        struct stat st;
        if (de->d_name[0] == '.' || strcasecmp(de->d_name, "System Volume Information") == 0 ||
            strcasecmp(de->d_name, "$RECYCLE.BIN") == 0)
            continue;
        if (!scan_entry(root,de,full,&st))
            continue;
        if (S_ISDIR(st.st_mode)) {
            int year = 0;
            char title[240];
            clean_title(de->d_name, title, sizeof(title), &year);
            LibItem *it = add_item(LIB_SHOW, title, year);
            if (!it)
                continue;
            snprintf(it->folder, sizeof(it->folder), "%s", full);
            int hint=0;
            for (const char *p=title;*p;p++)
                if (p==title || p[-1]==' ') {
                    int sn=season_from_dirname(p);
                    if (sn>0 && sn<100) hint=sn;
                }
            collect_episodes(it, full, hint, 0);
            if (it->n_eps == 0) {
                remove_last_item();
                continue;
            }
            find_named_art(full, 0, it->poster_local, sizeof(it->poster_local));
            find_named_art(full, 1, it->backdrop_local, sizeof(it->backdrop_local));

        } else if (S_ISREG(st.st_mode) && is_video_ext(de->d_name)) {
            int season = 0, ep = 0;
            size_t ms = 0, me = 0;
            int has = parse_episode_marker(de->d_name, &season, &ep, &ms, &me);
            char show_part[240] = "", ep_title[240] = "", show_title[240];
            int is_tv = 0;
            if (has && ms > 0) {
                snprintf(show_part, sizeof(show_part), "%.*s", (int)ms, de->d_name);
                clean_title(show_part, show_title, sizeof(show_title), NULL);
                if (strlen(show_title) >= 2 && strcmp(show_title, "Untitled") != 0) {
                    is_tv = 1;
                    snprintf(ep_title, sizeof(ep_title), "%s", de->d_name + me);
                    clean_title(ep_title, ep_title, sizeof(ep_title), NULL);
                    if (!ep_title[0] || strcmp(ep_title, "Untitled") == 0) {
                        if (ep > 0)
                            snprintf(ep_title, sizeof(ep_title), "Episode %d", ep);
                        else
                            snprintf(ep_title, sizeof(ep_title), "Episode 1");
                    }
                }
            }
            if (is_tv) {
                LibItem *it = find_show_title(show_title,root);
                if (!it) {
                    it = add_item(LIB_SHOW, show_title, 0);
                    if (!it)
                        continue;
                    snprintf(it->folder, sizeof(it->folder), "%s", root);
                    find_named_art(root, 0, it->poster_local, sizeof(it->poster_local));
                    find_named_art(root, 1, it->backdrop_local, sizeof(it->backdrop_local));
                }
                episode_add(it, full, ep_title, season > 0 ? season : 1, ep > 0 ? ep : it->n_eps + 1);

            } else {
                int year = 0;
                char title[240];
                clean_title(de->d_name, title, sizeof(title), &year);
                LibItem *it = add_item(LIB_MOVIE, title, year);
                if (!it)
                    continue;
                snprintf(it->movie_path, sizeof(it->movie_path), "%s", full);
                snprintf(it->folder, sizeof(it->folder), "%s", root);
                find_sidecar_art(full, 0, it->poster_local, sizeof(it->poster_local));
                find_sidecar_art(full, 1, it->backdrop_local, sizeof(it->backdrop_local));

            }
        }
    }
    closedir(d);

    for (int i=0;i<build.count;i++) {
        LibItem *it=&build.items[i];
        const char *id=it->kind==LIB_MOVIE?it->movie_path:strcmp(it->folder,root)?it->folder:it->title;
        snprintf(it->identity,sizeof(it->identity),"%s",id);
        read_label(it,-1);
        strcpy(it->sort_title,it->title);
        if (it->n_eps>1) qsort(it->eps,it->n_eps,sizeof(LibEpisode),by_episode);
        int last=0;
        for (int j=0;j<it->n_eps;j++) {
            LibEpisode *e=&it->eps[j];
            if (!j || it->eps[j-1].season!=e->season) last=0;
            if (!e->episode) e->episode=last+1;
            last=e->episode;
            if (!strcmp(e->title,"Untitled")) snprintf(e->title,sizeof(e->title),"Episode %d",last);
            read_label(it,j);
        }
        load_cached_meta(it);
        for (int j=0;j<it->n_eps;j++) {
            LibEpisode *ep=&it->eps[j];
            if (*ep->still) continue;
            char key[96];
            snprintf(key,sizeof(key),"%s-s%de%d",it->meta_key,ep->season,ep->episode);
            library_art_path(key,0,ep->still,sizeof(ep->still));
            if (!file_exists(ep->still)) ep->still[0]=0;
        }
    }
    if (*scan_warning && !build.count) {
        free(build.items);
        g_build=&g_lib;
        return;
    }
    if (build.count>1) qsort(build.items,build.count,sizeof(LibItem),by_item_title);
    library_lock();
    for (int i = 0; i < g_lib.count; i++)
        free(g_lib.items[i].eps);
    free(g_lib.items);
    g_lib = build;
    g_build = &g_lib;
    library_unlock();
    osd_log("library: %d entries", build.count);
}

void library_store_meta_locked(int index)
{
    if (index < 0 || index >= g_lib.count)
        return;
    LibItem *it = &g_lib.items[index];
    char path[1400];
    library_meta_path(it->meta_key, path, sizeof(path));
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    int has_poster = it->poster_online[0] != '\0';
    int has_backdrop = it->backdrop_online[0] != '\0';
    int has_meta = it->overview[0] || it->provider[0] || has_poster || has_backdrop;
    if (!has_meta) {
        fprintf(f, "none=1\n");
    } else {
        fprintf(f, "year=%d\n", it->year);
        fprintf(f, "overview=%s\n", it->overview);
        fprintf(f, "provider=%s\n", it->provider);
        if (has_poster)
            fprintf(f, "poster=1\n");
        if (has_backdrop)
            fprintf(f, "backdrop=1\n");
    }
    fclose(f);
}

void library_update_meta_checked(int index, const char *expect_key, int year, const char *overview,
                                 const char *provider, const char *poster_path, const char *backdrop_path)
{
    library_lock();
    if (index >= 0 && index < g_lib.count) {
        LibItem *it = &g_lib.items[index];
        if (!expect_key || strcmp(it->meta_key, expect_key) != 0) {
            library_unlock();
            return;                             /* a rescan replaced the library under us */
        }
        if (year > 0 && it->year == 0)
            it->year = year;
        if (overview)
            snprintf(it->overview, sizeof(it->overview), "%s", overview);
        if (provider)
            snprintf(it->provider, sizeof(it->provider), "%s", provider);
        if (poster_path && *poster_path) {
            char art[1400];
            library_art_path(it->meta_key, 0, art, sizeof(art));
            if (strcmp(poster_path, art) == 0)
                snprintf(it->poster_online, sizeof(it->poster_online), "%s", poster_path);
        }
        if (backdrop_path && *backdrop_path) {
            char art[1400];
            library_art_path(it->meta_key, 1, art, sizeof(art));
            if (strcmp(backdrop_path, art) == 0)
                snprintf(it->backdrop_online, sizeof(it->backdrop_online), "%s", backdrop_path);
        }
        it->meta_loaded = 1;
        it->meta_cached = it->meta_tried;
        library_store_meta_locked(index);
    }
    library_unlock();
}

void library_mark_refresh(void)
{
    library_lock();
    for (int i = 0; i < g_lib.count; i++) {
        g_lib.items[i].meta_cached = 0;
        g_lib.items[i].meta_tried = 0;
    }
    library_unlock();
}
