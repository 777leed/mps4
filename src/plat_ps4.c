/* PS4 back end: sceVideoOut frame buffers, sceAudioOut, the controller and
 * the system's on-screen keyboard. */
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <wchar.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>
#include <orbis/AudioOut.h>
#include <orbis/ImeDialog.h>
#include <orbis/Sysmodule.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/Http.h>
#include <orbis/Ssl.h>
#include <orbis/Net.h>
#include <orbis/NetCtl.h>

#include "console.h"
#include "osd.h"
#include "plat.h"

#define NUM_BUFFERS   2
#define BUFFER_STRIDE 0x800000          /* 8 MB each: enough for 1920x1080x4 */
#define VIDEO_MEM     (BUFFER_STRIDE * NUM_BUFFERS)

static int               g_video, g_audio = -1, g_pad = -1, g_user;
static int               g_w, g_h;
static OrbisKernelEqueue g_flip_queue;
static void             *g_buffers[NUM_BUFFERS];
static void             *g_stage;           /* cached frame drawn by the CPU, copied on flip */
static int               g_back;            /* index of the buffer being drawn */
static int64_t           g_flip_id;

/* FFmpeg starts its worker threads with the default stack size. Give every
 * thread a known, generous stack instead of relying on the system default.
 * (The linker redirects pthread_create here via --wrap.) */
int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg)
{
    pthread_attr_t own;
    int rc;

    if (attr)
        return __real_pthread_create(thread, attr, fn, arg);

    pthread_attr_init(&own);
    pthread_attr_setstacksize(&own, 2 * 1024 * 1024);
    rc = __real_pthread_create(thread, &own, fn, arg);
    pthread_attr_destroy(&own);
    return rc;
}

static int register_buffers(int w, int h)
{
    OrbisVideoOutBufferAttribute attr;

    /* 0x80000000 = A8R8G8B8 sRGB, 1 = linear layout. */
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, w, h, w);
    return sceVideoOutRegisterBuffers(g_video, 0, g_buffers, NUM_BUFFERS, &attr);
}

static int g_set = -1;                  /* handle of the registered buffer set */

/* Switches the screen buffers to w x h (1280x720 or 1920x1080).
 * Returns 0 if the screen now has that size; on failure the old size stays. */
static int set_mode(int w, int h)
{
    int old_w = g_w, old_h = g_h, rc;

    if (w == g_w && h == g_h)
        return 0;

    /* Drop the current buffers and register the same memory at the new size. */
    if (g_set >= 0)
        sceVideoOutUnregisterBuffers(g_video, g_set);
    rc = register_buffers(w, h);

    if (rc < 0) {
        /* Second attempt: reopen the video output completely. */
        osd_log("re-registering buffers failed (0x%08X), reopening video out", (unsigned)rc);
        sceVideoOutClose(g_video);
        g_video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, 0);
        sceVideoOutAddFlipEvent(g_flip_queue, g_video, 0);
        rc = register_buffers(w, h);
        if (rc < 0) {
            osd_log("cannot switch to %dx%d (0x%08X), staying at %dx%d", w, h, (unsigned)rc, old_w, old_h);
            g_set = register_buffers(old_w, old_h);
            sceVideoOutSetFlipRate(g_video, 0);
            return -1;
        }
        sceVideoOutSetFlipRate(g_video, 0);
    }

    g_set = rc;
    g_w = w;
    g_h = h;
    g_back = 0;
    memset(g_buffers[0], 0, VIDEO_MEM);
    if (g_stage)
        memset(g_stage, 0, (size_t)w * h * 4);
    return 0;
}

int plat_init(void)
{
    off_t phys = 0;
    void *mem = NULL;
    int rc;

    sceUserServiceInitialize(NULL);

    /* Controller of the user who started the application. */
    if (scePadInit() == 0 && sceUserServiceGetInitialUser(&g_user) == 0)
        g_pad = scePadOpen(g_user, 0, 0, NULL);
    if (g_pad < 0)
        osd_log("cannot open the controller (0x%08X)", (unsigned)g_pad);

    g_video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, 0);
    if (g_video < 0)
        return -1;

    if (sceKernelCreateEqueue(&g_flip_queue, "player flip queue") < 0)
        return -1;
    sceVideoOutAddFlipEvent(g_flip_queue, g_video, 0);

    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), VIDEO_MEM, 0x200000, 3, &phys) < 0)
        return -1;
    if (sceKernelMapDirectMemory(&mem, VIDEO_MEM, 0x33, 0, phys, 0x200000) < 0)
        return -1;
    for (int i = 0; i < NUM_BUFFERS; i++)
        g_buffers[i] = (char *)mem + (size_t)i * BUFFER_STRIDE;
    memset(mem, 0, VIDEO_MEM);

    /* Drawing happens in ordinary cached memory: reading pixels back from the
     * video buffers is very slow, which made blending the translucent overlay
     * gradient take ~60 ms a frame. The finished picture is copied to the
     * video buffer once per flip. */
    g_stage = malloc((size_t)1920 * 1080 * 4);
    if (!g_stage)
        return -1;
    memset(g_stage, 0, (size_t)1920 * 1080 * 4);

    /* 720p buffers mean less work per frame; the console scales to the TV.
     * Fall back to 1080p (known to work) if they are refused. */
    g_w = 1280; g_h = 720;
    rc = register_buffers(g_w, g_h);
    if (rc < 0) {
        int first = rc;
        g_w = 1920; g_h = 1080;
        rc = register_buffers(g_w, g_h);
        if (rc < 0)
            return -1;
        osd_log("720p buffers refused (0x%08X), using 1080p", (unsigned)first);
    }
    g_set = rc;
    sceVideoOutSetFlipRate(g_video, 0);

    /* Audio is optional: without it the player runs on the wall clock. */
    if (sceAudioOutInit() != 0)
        osd_log("sceAudioOutInit reported an error (may already be initialised)");
    g_audio = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0,
                              AUDIO_GRAIN, AUDIO_RATE, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    if (g_audio <= 0)
        osd_log("sceAudioOutOpen failed (0x%08X)", (unsigned)g_audio);

    return 0;
}

int plat_width(void)  { return g_w; }
int plat_height(void) { return g_h; }

/* Sources larger than 720p get the 1080p screen; everything else, the menu
 * included, stays at 720p, which is less work per frame. */
void plat_video_size(int w, int h)
{
    int big = w > 1280 || h > 720;

    int w0 = g_w, h0 = g_h;

    if (set_mode(big ? 1920 : 1280, big ? 1080 : 720) == 0 && (g_w != w0 || g_h != h0))
        osd_log("screen set to %dx%d", g_w, g_h);
}

/* --- what a console does not have ------------------------------------------ */

double      plat_scale(void)                            { return 1.0; }
void        plat_shutdown(void)                         { }
int         plat_quit(void)                             { return 0; }
void        plat_fit_window(int w, int h)               { (void)w; (void)h; }
void        plat_title(const char *text)                { (void)text; }
void        plat_open_dialog(void)                      { }
int         plat_dialog_ready(void)                     { return 0; }
int         plat_dialog_result(char *out, int out_size) { (void)out; (void)out_size; return 0; }
FILE       *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
const char *plat_data_dir(void)                         { return CONFIG_DIR "/"; }

const char *plat_shots_dir(void)
{
    mkdir(SHOTS_DIR, 0777);                             /* there already: fine */
    return SHOTS_DIR "/";
}

unsigned plat_mouse(int *x, int *y)
{
    *x = *y = -1;
    return 0;
}

uint32_t *plat_backbuffer(void)
{
    return (uint32_t *)g_stage;
}

void plat_flip(void)
{
    int64_t id = ++g_flip_id;

    memcpy(g_buffers[g_back], g_stage, (size_t)g_w * g_h * 4);
    sceVideoOutSubmitFlip(g_video, g_back, ORBIS_VIDEO_OUT_FLIP_VSYNC, id);
    for (;;) {
        OrbisVideoOutFlipStatus status;
        OrbisKernelEvent evt;
        int count;

        sceVideoOutGetFlipStatus(g_video, &status);
        if (status.flipArg == id)
            break;
        if (sceKernelWaitEqueue(g_flip_queue, &evt, 1, &count, 0) != 0)
            break;
    }
    g_back = (g_back + 1) % NUM_BUFFERS;
}

void plat_audio_write(const int16_t *pcm)
{
    if (g_audio <= 0 || sceAudioOutOutput(g_audio, pcm) < 0)
        sceKernelUsleep((unsigned)((uint64_t)AUDIO_GRAIN * 1000000 / AUDIO_RATE));   /* keep real-time pace */
}

unsigned plat_pad(void)
{
    static const struct { unsigned sce, own; } map[] = {
        { ORBIS_PAD_BUTTON_UP, PAD_UP },             { ORBIS_PAD_BUTTON_DOWN, PAD_DOWN },
        { ORBIS_PAD_BUTTON_LEFT, PAD_LEFT },         { ORBIS_PAD_BUTTON_RIGHT, PAD_RIGHT },
        { ORBIS_PAD_BUTTON_CROSS, PAD_CROSS },       { ORBIS_PAD_BUTTON_CIRCLE, PAD_CIRCLE },
        { ORBIS_PAD_BUTTON_TRIANGLE, PAD_TRIANGLE }, { ORBIS_PAD_BUTTON_SQUARE, PAD_SQUARE },
        { ORBIS_PAD_BUTTON_L1, PAD_L1 },             { ORBIS_PAD_BUTTON_R1, PAD_R1 },
        { ORBIS_PAD_BUTTON_OPTIONS, PAD_OPTIONS },
    };
    OrbisPadData data;
    unsigned out = 0;

    if (g_pad < 0 || scePadReadState(g_pad, &data) != 0 || !data.connected)
        return 0;
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (data.buttons & map[i].sce)
            out |= map[i].own;
    return out;
}

/* --- on-screen keyboard (the system's IME dialog; text is UTF-16) -------- */

_Static_assert(sizeof(wchar_t) == 2, "the IME dialog takes UTF-16 text");

#define IME_OPTION_PASSWORD 0x00000004u
#define IME_MAX_CHARS       255

static void utf8_to_utf16(const char *in, wchar_t *out, int out_cap)
{
    const unsigned char *p = (const unsigned char *)in;
    int n = 0;

    while (*p && n < out_cap - 1) {
        unsigned c = *p++, cp = c;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra)
            cp = c & (0x3F >> extra);
        for (; extra > 0 && (*p & 0xC0) == 0x80; extra--)
            cp = (cp << 6) | (*p++ & 0x3F);
        out[n++] = cp < 0x10000 ? (wchar_t)cp : (wchar_t)'?';
    }
    out[n] = 0;
}

static void utf16_to_utf8(const wchar_t *in, char *out, int out_cap)
{
    int n = 0;

    for (; *in && n < out_cap - 4; in++) {
        unsigned cp = (unsigned short)*in;
        if (cp < 0x80) {
            out[n++] = (char)cp;
        } else if (cp < 0x800) {
            out[n++] = (char)(0xC0 | (cp >> 6));
            out[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            out[n++] = (char)(0xE0 | (cp >> 12));
            out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[n] = '\0';
}

int plat_keyboard(const char *title, char *buf, int buf_size, int password, void (*redraw)(void))
{
    static int module = 1;                          /* 1 = not tried yet */
    static wchar_t text[IME_MAX_CHARS + 1], wtitle[64];
    OrbisImeDialogSetting param;
    OrbisDialogResult result;
    int rc, max_chars = buf_size - 1 < IME_MAX_CHARS ? buf_size - 1 : IME_MAX_CHARS;

    if (module == 1) {
        module = sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG);
        if (module != 0)
            osd_log("system keyboard not available (0x%08X), using the built-in one", (unsigned)module);
    }
    if (module != 0)
        return -1;

    utf8_to_utf16(buf, text, max_chars + 1);
    utf8_to_utf16(title, wtitle, 64);

    memset(&param, 0, sizeof(param));
    param.userId = (uint32_t)g_user;
    param.type = ORBIS_TYPE_BASIC_LATIN;
    param.enterLabel = ORBIS_BUTTON_LABEL_DEFAULT;
    param.option = password ? IME_OPTION_PASSWORD : 0;
    param.maxTextLength = (uint32_t)max_chars;
    param.inputTextBuffer = text;
    param.posx = 960.0f;                            /* centre of the dialog, in 1920x1080 units */
    param.posy = 540.0f;
    param.horizontalAlignment = ORBIS_H_CENTER;
    param.verticalAlignment = ORBIS_V_CENTER;
    param.title = wtitle;

    rc = sceImeDialogInit(&param, NULL);
    if (rc < 0) {
        osd_log("system keyboard failed to open (0x%08X), using the built-in one", (unsigned)rc);
        module = rc;
        return -1;
    }

    for (;;) {
        OrbisDialogStatus status = sceImeDialogGetStatus();
        if (status == ORBIS_DIALOG_STATUS_STOPPED)
            break;
        if (status == ORBIS_DIALOG_STATUS_NONE) {   /* it never came up */
            sceImeDialogTerm();
            osd_log("system keyboard did not start, using the built-in one");
            module = -1;
            return -1;
        }
        redraw();                                   /* keep the screen alive behind the dialog */
    }

    memset(&result, 0, sizeof(result));
    sceImeDialogGetResult(&result);
    sceImeDialogTerm();
    if (result.endstatus != ORBIS_DIALOG_OK)
        return 0;
    utf16_to_utf8(text, buf, buf_size);
    return 1;
}

uint64_t plat_time_us(void)
{
    return sceKernelGetProcessTime();
}

void plat_sleep_us(unsigned us)
{
    sceKernelUsleep(us);
}

/* --- network: optional metadata and artwork only ------------------------- */

#define NET_SSL_POOL (0x100000)

static pthread_mutex_t g_http_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_net_mem = -1, g_ssl_ctx = -1, g_http_ctx = -1;

/* Homebrew is often run with an unset clock or older CA bundle; metadata and
 * artwork are public read-only data, so accept the console's TLS result. */
static int ssl_accept(int ssl_id, unsigned verify_err, void *const certs[], int cert_num, void *arg)
{
    (void)ssl_id; (void)verify_err; (void)certs; (void)cert_num; (void)arg;
    return 1;
}

static int http_ensure(void)
{
    int ret;

    if (g_http_ctx >= 0)
        return 0;

    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL);

    ret = sceNetInit();
    (void)ret;
    g_net_mem = sceNetPoolCreate("cinnamonroll_net", 256 * 1024, 0);
    if (g_net_mem < 0) {
        osd_log("network unavailable: sceNetPoolCreate 0x%08X", (unsigned)g_net_mem);
        g_net_mem = -1;
        return -1;
    }
    g_ssl_ctx = sceSslInit(NET_SSL_POOL);
    if (g_ssl_ctx < 0) {
        osd_log("network unavailable: sceSslInit 0x%08X", (unsigned)g_ssl_ctx);
        g_ssl_ctx = -1;
        return -1;
    }
    g_http_ctx = sceHttpInit(g_net_mem, g_ssl_ctx, 1024 * 1024);
    if (g_http_ctx < 0) {
        osd_log("network unavailable: sceHttpInit 0x%08X", (unsigned)g_http_ctx);
        g_http_ctx = -1;
        return -1;
    }
    return 0;
}

int plat_network_online(void)
{
    static int inited;
    OrbisNetCtlInfo info;

    if (!inited) {
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL);
        inited = sceNetCtlInit() == 0 ? 1 : -1;
    }
    if (inited < 0)
        return 0;
    memset(&info, 0, sizeof(info));
    if (sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_LINK, &info) == 0 && info.link)
        return 1;
    memset(&info, 0, sizeof(info));
    if (sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS, &info) == 0 && info.ip_address[0] &&
        strcmp(info.ip_address, "0.0.0.0") != 0)
        return 1;
    return 0;
}

/* These two OpenOrbis declarations omit arguments. Use typed aliases. */
extern int update_redirect(int id,int enable) __asm__("sceHttpSetAutoRedirect");
extern int update_header_size(int id,size_t bytes) __asm__("sceHttpSetResponseHeaderMaxSize");

static int trusted_url(const char *url)
{
    static const char *hosts[]={"https://api.github.com/","https://github.com/",
        "https://release-assets.githubusercontent.com/","https://objects.githubusercontent.com/"};
    for (int i=0;i<4;i++) if (!strncmp(url,hosts[i],strlen(hosts[i]))) return 1;
    return 0;
}

static int redirect_target(int req,char *out,size_t cap)
{
    char *h=NULL;
    size_t len=0;
    if (sceHttpGetAllResponseHeaders(req,&h,&len)<0 || !h) return 0;
    const char *end=h+len;
    while (h<end) {
        char *nl=memchr(h,'\n',(size_t)(end-h));
        const char *stop=nl?nl:end;
        if (stop-h>=9 && !strncasecmp(h,"location:",9)) {
            h+=9;
            while (h<stop && (*h==' ' || *h=='\t')) h++;
            while (stop>h && (stop[-1]=='\r' || stop[-1]==' ' || !stop[-1])) stop--;
            if (stop<=h || (size_t)(stop-h)>=cap) return 0;
            memcpy(out,h,stop-h);
            out[stop-h]=0;
            return trusted_url(out);
        }
        if (!nl) break;
        h=nl+1;
    }
    return 0;
}

static int request_once(const char *url, const char *content_type, const void *body, size_t body_len,
                      const char *authorization, char **data, size_t *len, size_t max_len, int timeout_ms, char *error, char *next)
{
    const char *step="init";
    int result=-1;
    int tpl = -1, conn = -1, req = -1, rc, status = 0;
    char *buf = NULL;
    size_t used = 0, cap = 0;
    unsigned timeout_us = (unsigned)(timeout_ms > 0 ? timeout_ms : 5000) * 1000u;

    *data = NULL;
    *len = 0;
    pthread_mutex_lock(&g_http_lock);
    if (http_ensure() < 0)
        goto fail;

    step="template";
    tpl = sceHttpCreateTemplate(g_http_ctx, "Cinnamonroll/0.2 (PS4)", ORBIS_HTTP_VERSION_1_1, 1);
    if (tpl < 0)
        goto fail;
    if (error) {
        step="redirect policy";
        result=update_redirect(tpl,0);
        if (result<0) goto fail;
    } else if (!trusted_url(url)) sceHttpsSetSslCallback(tpl,ssl_accept,NULL);
    sceHttpSetConnectTimeOut(tpl, timeout_us);
    sceHttpSetRecvTimeOut(tpl, timeout_us);
    sceHttpSetSendTimeOut(tpl, timeout_us);
    sceHttpSetResolveTimeOut(tpl, timeout_us);

    step="connect";
    conn = sceHttpCreateConnectionWithURL(tpl, url, 1);
    if (conn < 0)
        goto fail;
    step="request";
    if (body && body_len > 0) {
        req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_POST, url, (uint64_t)body_len);
        if (req >= 0)
            sceHttpAddRequestHeader(req, "Content-Type", content_type ? content_type : "application/json", 0);
    } else {
        req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_GET, url, 0);
    }
    if (req < 0)
        goto fail;
    if (authorization && *authorization)
        sceHttpAddRequestHeader(req, "Authorization", authorization, 0);
    if (error) {
        update_header_size(req,32768);
        sceHttpAddRequestHeader(req,"Accept-Encoding","identity",0);
        if (!strncmp(url,"https://api.github.com/",23))
            sceHttpAddRequestHeader(req,"Accept","application/vnd.github+json",0);
    }
    step="send";
    result=rc = sceHttpSendRequest(req, body, body_len);
    if (rc < 0)
        goto fail;
    step="status";
    result=sceHttpGetStatusCode(req,&status);
    if (result<0 || status<200 || status>=300) {
        if (error && (status==301 || status==302 || status==303 || status==307 || status==308))
            redirect_target(req,next,4096);
        goto fail;
    }
    step="size limit";

    for (;;) {
        int n;
        if (used + 16384 > cap) {
            size_t ncap = cap ? cap * 2 : 65536;
            char *grown;
            if (ncap > max_len + 1)
                ncap = max_len + 1;
            if (used + 16384 > ncap) {
                if (ncap <= used)
                    goto fail;
            }
            grown = realloc(buf, ncap);
            if (!grown) { step="memory"; goto fail; }
            buf = grown;
            cap = ncap;
        }
        if (used >= max_len)
            goto fail;
        size_t room = cap - used - 1;
        if (room > 16384)
            room = 16384;
        if (room > max_len - used)
            room = max_len - used;
        if (room == 0)
            goto fail;
        n = sceHttpReadData(req, buf + used, (uint32_t)room);
        if (n < 0) { step="read"; result=n; goto fail; }
        if (n == 0)
            break;
        used += (size_t)n;
    }
    if (buf)
        buf[used] = '\0';
    *data = buf;
    *len = used;
    buf = NULL;
    sceHttpDeleteRequest(req);
    sceHttpDeleteConnection(conn);
    sceHttpDeleteTemplate(tpl);
    pthread_mutex_unlock(&g_http_lock);
    return 0;

fail:
    if (error) {
        if (status>=300) snprintf(error,64,"HTTP %d",status);
        else {
            if (tpl<0) result=tpl;
            else if (conn<0 && !strcmp(step,"connect")) result=conn;
            else if (req<0 && !strcmp(step,"request")) result=req;
            snprintf(error,64,"%s 0x%08X",step,(unsigned)result);
        }
        if (!*next) osd_log("update: %s",error);
    }
    free(buf);
    if (req >= 0)
        sceHttpDeleteRequest(req);
    if (conn >= 0)
        sceHttpDeleteConnection(conn);
    if (tpl >= 0)
        sceHttpDeleteTemplate(tpl);
    pthread_mutex_unlock(&g_http_lock);
    return -1;
}

int plat_http_request(const char *url,const char *content_type,const void *body,size_t body_len,
                      const char *authorization,char **data,size_t *len,size_t max_len,int timeout_ms)
{
    return request_once(url,content_type,body,body_len,authorization,data,len,max_len,timeout_ms,NULL,NULL);
}

int plat_update_get(const char *url,char **data,size_t *len,size_t limit,char *error)
{
    char links[2][4096];
    *data=NULL; *len=0;
    strcpy(error,"Invalid update URL");
    for (int i=0;i<5 && trusted_url(url);i++) {
        char *next=links[i%2];
        next[0]=0;
        if (!request_once(url,NULL,NULL,0,NULL,data,len,limit,30000,error,next)) return 0;
        if (!*next) return -1;
        url=next;
    }
    strcpy(error,"Redirect refused");
    return -1;
}
