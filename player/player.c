/* The player core. Four threads:
 *
 *   demux   reads packets from the file and sorts them into two queues
 *   video   decodes video packets into a small queue of finished frames
 *   audio   decodes audio, converts to 48 kHz stereo and feeds the device
 *   main    shows each frame when the audio clock reaches its timestamp
 *
 * Audio is the master clock: sound plays at the device's own pace and the
 * picture follows it, so the two cannot drift apart.
 *
 * Seeking: the demux thread repositions the file, empties the packet queues
 * and increases P.serial. Everything in flight carries the serial it was
 * made under; a decoder that sees a new serial flushes itself, and frames or
 * sound with an old serial are thrown away. */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include "osd.h"
#include "plat.h"
#include "player.h"
#include "extsub.h"
#include "menu.h"
#include "shot.h"
#include "subfont.h"
#include "ui.h"

#define PKTQ_CAP        2048
#define PKTQ_ENOUGH     48                  /* packets per stream considered "full" */
#define PKTQ_MAX_BYTES  (48 * 1024 * 1024)
#define FRAMEQ_CAP      6
#define AUDIO_LATENCY   0.040               /* device + mixer delay, seconds (estimate) */
#define LATE_DROP       0.100               /* drop frames more than this late */
#define CUE_CAP         256                 /* subtitle lines kept ready, all tracks together */
#define MAX_TRACKS      32
#define PIC_CAP         32                  /* subtitle pictures kept ready (one track) */
#define RESUME_MARGIN   15.0                /* seconds: no continuing this close to either end */
#define NET_BUFFER      (256 * 1024)        /* read-ahead for files that come through PlayerFiles */

/* What the program told us about itself. */
static PlayerSetup g_setup;

void player_setup(const PlayerSetup *setup) { g_setup = *setup; }

const PlayerFiles *player_files(void) { return g_setup.files; }

static int is_remote(const char *path)
{
    return g_setup.files && g_setup.files->handles(path);
}

typedef struct {
    AVPacket *pkt[PKTQ_CAP];
    int       head, n;
    int64_t   bytes;
} PktQ;

typedef struct {
    AVFrame *frame;
    double   pts;
    int      serial;
} QFrame;

typedef struct {
    double start, end;                  /* stream time */
    int    stream;                      /* the subtitle track it belongs to */
    char   text[400];
} Cue;

/* A subtitle that is a picture (Blu-ray, DVD, DVB): a rectangle of colour
 * numbers on a canvas of its own, which stands for the whole film frame. */
typedef struct {
    double    start, end;               /* stream time */
    int       x, y, w, h, canvas_w, canvas_h;
    uint8_t  *index;                    /* w*h colour numbers */
    uint32_t  palette[256];             /* 0xAARRGGBB */
    uint32_t *scaled;                   /* sized for the screen on first use; sw*sh, colours times alpha */
    int       sx, sy, sw, sh, for_w, for_h;
} PicCue;

static int g_volume = 100;              /* percent, 0..200; kept between files */

/* How the picture is put on the screen; kept between files. */
enum { PICTURE_FIT, PICTURE_FILL, PICTURE_STRETCH };
static int g_picture = PICTURE_FIT;
static int g_flip_h, g_flip_v;          /* the picture as in a mirror, upside down */

/* Turns the picture in a rectangle of the buffer around, in place. */
static void flip_picture(uint32_t *fb, int W, int x, int y, int w, int h, int across, int down)
{
    if (across) {
        for (int row = 0; row < h; row++) {
            uint32_t *a = fb + (size_t)(y + row) * W + x, *b = a + w - 1;
            for (; a < b; a++, b--) {
                uint32_t t = *a;
                *a = *b;
                *b = t;
            }
        }
    }
    if (down) {
        for (int row = 0; row < h / 2; row++) {
            uint32_t *a = fb + (size_t)(y + row) * W + x, *b = fb + (size_t)(y + h - 1 - row) * W + x;
            for (int col = 0; col < w; col++) {
                uint32_t t = a[col];
                a[col] = b[col];
                b[col] = t;
            }
        }
    }
}

/* Kept from one run of the program to the next, in settings.txt. */
static int has_next, want_next, auto_next;
void player_set_next(int available) { has_next=available; }
int player_next_requested(void) { return want_next; }
static char cc_status[80]="CC off", audio_status[80]="Audio";
static int speed=100, size_index=1, height_index, sub_ms, audio_ms;
static const int rates[]={75,100,125,150};
static const char *const speeds[]={"0.75x","1x","1.25x","1.5x"};
static int g_repeat;                    /* at its end the video starts again */
static int g_fit_window;                /* the window takes the size of the video */
static int g_settings_loaded;

static void settings_path(char *out, size_t out_size)
{
    snprintf(out, out_size, "%ssettings.txt", plat_data_dir());
}

static void settings_load(void)
{
    char path[1100], line[200];
    FILE *f;

    if (g_settings_loaded)
        return;
    g_settings_loaded = 1;
    settings_path(path, sizeof(path));
    if (!(f = plat_fopen(path, "r")))
        return;
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "repeat=%d", &v) == 1)
            g_repeat = v != 0;
        else if (sscanf(line, "fit_window=%d", &v) == 1)
            g_fit_window = v != 0;
    }
    fclose(f);
}

static void settings_save(void)
{
    char path[1100];
    FILE *f;

    settings_path(path, sizeof(path));
    if (!(f = plat_fopen(path, "w")))
        return;
    fprintf(f, "repeat=%d\nfit_window=%d\n", g_repeat, g_fit_window);
    fclose(f);
}

static struct {
    AVFormatContext *fmt;
    AVCodecContext  *vdec, *adec;
    int              vidx, aidx;

    pthread_mutex_t  lock;
    pthread_cond_t   cond;
    PktQ             vq, aq;
    QFrame           fq[FRAMEQ_CAP];
    int              fq_head, fq_n;
    int              demux_eof, clean_eof, vdec_eof, adec_eof, quit;
    int              vdec_error;        /* first fatal video decode error */
    int              paused;

    /* A change of sound track is asked for through aidx_want and carried
     * out by the demux thread together with a seek. */
    int              aidx_want;

    /* Every text subtitle track is decoded all the time (it costs next to
     * nothing), so switching between them is instant and loses no line. */
    AVCodecContext  *sdec[MAX_TRACKS];  /* used by the demux thread only */
    int              sdec_stream[MAX_TRACKS], n_sdec;
    Cue              cues[CUE_CAP];
    int              cue_next;          /* ring position for the next cue */

    /* Picture subtitles are large, so only the chosen track is decoded;
     * choosing another one takes effect through a seek, like sound. */
    int              pic_stream;        /* -1 = none */
    PicCue           pics[PIC_CAP];
    int              pic_next;

    int              serial;            /* increased by every completed seek */
    int              seek_req;
    double           seek_target;       /* seconds, in stream time */
    double           seek_from;         /* position the seek started from */

    /* Audio clock: timestamp of the next sample to be queued, and when. */
    double           aclock_pts;
    uint64_t         aclock_time;
    int              aclock_valid;
} P;

/* --- packet queues (all guarded by P.lock) ------------------------------ */

static void pktq_push(PktQ *q, AVPacket *pkt)
{
    q->pkt[(q->head + q->n) % PKTQ_CAP] = pkt;
    q->n++;
    q->bytes += pkt->size;
}

/* Returns 1 with a packet, 0 at end of stream, -1 when asked to quit.
 * *serial tells which seek generation the answer belongs to. */
static int pktq_pop(PktQ *q, AVPacket **out, int *serial)
{
    int rc;

    pthread_mutex_lock(&P.lock);
    while (!P.quit && q->n == 0 && !P.demux_eof)
        pthread_cond_wait(&P.cond, &P.lock);

    *serial = P.serial;
    if (P.quit) {
        rc = -1;
    } else if (q->n > 0) {
        *out = q->pkt[q->head];
        q->head = (q->head + 1) % PKTQ_CAP;
        q->n--;
        q->bytes -= (*out)->size;
        pthread_cond_broadcast(&P.cond);
        rc = 1;
    } else {
        rc = 0;
    }
    pthread_mutex_unlock(&P.lock);
    return rc;
}

static void pktq_clear(PktQ *q)
{
    while (q->n > 0) {
        av_packet_free(&q->pkt[q->head]);
        q->head = (q->head + 1) % PKTQ_CAP;
        q->n--;
    }
    q->bytes = 0;
}

static int demux_must_wait(void)
{
    int v_ok = P.vidx < 0 || P.vq.n >= PKTQ_ENOUGH;
    int a_ok = P.aidx < 0 || P.aq.n >= PKTQ_ENOUGH;

    if (P.vq.n >= PKTQ_CAP - 1 || P.aq.n >= PKTQ_CAP - 1)
        return 1;
    if (P.vq.bytes + P.aq.bytes > PKTQ_MAX_BYTES)
        return 1;
    return v_ok && a_ok;
}

/* --- subtitles (decoded by the demux thread: it is hardly any work) ------- */

static AVCodecContext *open_decoder(AVStream *st, int threads);

/* Turns one ASS event ("ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,
 * Effect,Text") into plain text: drops {\tags}, \N becomes a line break. */
static void ass_to_text(const char *ass, char *out, size_t out_size)
{
    size_t n = 0;

    for (int commas = 0; commas < 8 && *ass; ass++)
        if (*ass == ',')
            commas++;

    while (*ass && n + 1 < out_size) {
        if (*ass == '{') {
            const char *close = strchr(ass, '}');
            if (close) {
                ass = close + 1;
                continue;
            }
        }
        if (ass[0] == '\\' && (ass[1] == 'N' || ass[1] == 'n')) {
            out[n++] = '\n';
            ass += 2;
        } else if (ass[0] == '\\' && ass[1] == 'h') {
            out[n++] = ' ';
            ass += 2;
        } else {
            out[n++] = *ass++;
        }
    }
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' '))
        n--;
    out[n] = '\0';
}

static int is_text_codec(enum AVCodecID id)
{
    const AVCodecDescriptor *d = avcodec_descriptor_get(id);
    return d && (d->props & AV_CODEC_PROP_TEXT_SUB);
}

static void pics_clear(void)            /* with P.lock held */
{
    for (int k = 0; k < PIC_CAP; k++) {
        free(P.pics[k].index);
        free(P.pics[k].scaled);
    }
    memset(P.pics, 0, sizeof(P.pics));
}

/* A picture subtitle of the chosen track. Each new one ends what was on
 * the screen before it; one without a picture only does that. */
static void decode_picture_subtitle(AVCodecContext *dec, AVPacket *pkt)
{
    AVSubtitle sub;
    int got = 0;

    pthread_mutex_lock(&P.lock);
    int wanted = P.pic_stream == pkt->stream_index;
    pthread_mutex_unlock(&P.lock);
    if (!wanted || avcodec_decode_subtitle2(dec, &sub, &got, pkt) < 0 || !got)
        return;

    double tb = av_q2d(P.fmt->streams[pkt->stream_index]->time_base);
    double start = (pkt->pts != AV_NOPTS_VALUE ? pkt->pts * tb : 0.0) + sub.start_display_time / 1000.0;
    double length = sub.end_display_time > 0 && sub.end_display_time != UINT32_MAX
                  ? (sub.end_display_time - sub.start_display_time) / 1000.0
                  : pkt->duration > 0 ? pkt->duration * tb : 60.0;      /* 60: until the next one says otherwise */

    pthread_mutex_lock(&P.lock);
    for (int k = 0; k < PIC_CAP; k++)
        if (P.pics[k].index && P.pics[k].end > start)
            P.pics[k].end = start;
    pthread_mutex_unlock(&P.lock);

    for (unsigned i = 0; i < sub.num_rects; i++) {
        const AVSubtitleRect *r = sub.rects[i];
        PicCue cue = { .start = start, .end = start + length, .x = r->x, .y = r->y, .w = r->w, .h = r->h,
                       .canvas_w = dec->width, .canvas_h = dec->height };

        if (r->type != SUBTITLE_BITMAP || !r->data[0] || !r->data[1] || r->w <= 0 || r->h <= 0 ||
            r->w > 4096 || r->h > 4096 || !(cue.index = malloc((size_t)r->w * r->h)))
            continue;
        for (int row = 0; row < r->h; row++)
            memcpy(cue.index + (size_t)row * r->w, r->data[0] + (size_t)row * r->linesize[0], (size_t)r->w);
        memcpy(cue.palette, r->data[1], (size_t)(r->nb_colors > 0 && r->nb_colors <= 256 ? r->nb_colors : 256) * 4);

        pthread_mutex_lock(&P.lock);
        free(P.pics[P.pic_next].index);
        free(P.pics[P.pic_next].scaled);
        P.pics[P.pic_next] = cue;
        P.pic_next = (P.pic_next + 1) % PIC_CAP;
        pthread_mutex_unlock(&P.lock);
    }
    avsubtitle_free(&sub);
}

/* Decodes the packet if it belongs to a subtitle track. */
static void decode_subtitle(AVPacket *pkt)
{
    AVCodecContext *dec = NULL;
    AVSubtitle sub;
    int got = 0;

    for (int k = 0; k < P.n_sdec; k++)
        if (P.sdec_stream[k] == pkt->stream_index)
            dec = P.sdec[k];
    if (!dec)
        return;
    if (!is_text_codec(dec->codec_id)) {
        decode_picture_subtitle(dec, pkt);
        return;
    }
    if (avcodec_decode_subtitle2(dec, &sub, &got, pkt) < 0 || !got)
        return;

    double tb = av_q2d(P.fmt->streams[pkt->stream_index]->time_base);
    double start = pkt->pts != AV_NOPTS_VALUE ? pkt->pts * tb : 0.0;
    double length = pkt->duration > 0 ? pkt->duration * tb
                  : sub.end_display_time > 0 && sub.end_display_time != UINT32_MAX
                  ? sub.end_display_time / 1000.0 : 4.0;
    start += sub.start_display_time / 1000.0;

    for (unsigned i = 0; i < sub.num_rects; i++) {
        Cue cue = { .start = start, .end = start + length, .stream = pkt->stream_index };
        const AVSubtitleRect *r = sub.rects[i];

        if (r->type == SUBTITLE_ASS && r->ass)
            ass_to_text(r->ass, cue.text, sizeof(cue.text));
        else if (r->type == SUBTITLE_TEXT && r->text)
            snprintf(cue.text, sizeof(cue.text), "%s", r->text);
        if (!cue.text[0])
            continue;

        pthread_mutex_lock(&P.lock);
        P.cues[P.cue_next] = cue;
        P.cue_next = (P.cue_next + 1) % CUE_CAP;
        pthread_mutex_unlock(&P.lock);
    }
    avsubtitle_free(&sub);
}

/* --- demux thread ------------------------------------------------------- */

static void *demux_thread(void *arg)
{
    (void)arg;

    for (;;) {
        pthread_mutex_lock(&P.lock);
        while (!P.quit && !P.seek_req && (P.demux_eof || demux_must_wait()))
            pthread_cond_wait(&P.cond, &P.lock);
        int quit = P.quit, seek = P.seek_req;
        int audio_want = P.aidx_want;
        double target = P.seek_target, from = P.seek_from;
        pthread_mutex_unlock(&P.lock);
        if (quit)
            break;


        if (seek) {
            /* Land on a key frame on the far side of where we came from,
             * so that every press moves the picture. */
            int64_t ts = (int64_t)(target * AV_TIME_BASE);
            int64_t rel = (int64_t)((target - from) * AV_TIME_BASE);
            int64_t lo = rel > 0 ? ts - rel + 2 : INT64_MIN;
            int64_t hi = rel < 0 ? ts - rel - 2 : INT64_MAX;
            int rc = avformat_seek_file(P.fmt, -1, lo, ts, hi, 0);
            if (rc < 0)
                osd_log("seek to %.1f s failed: %s", target, av_err2str(rc));
            else
                osd_log("seek %+.0f s to %.1f s", target - from, target);

            if (rc >= 0 && audio_want != P.aidx && audio_want >= 0 && P.aidx >= 0) {  /* the other sound track from here on */
                P.fmt->streams[P.aidx]->discard = AVDISCARD_ALL;
                P.fmt->streams[audio_want]->discard = AVDISCARD_DEFAULT;
            }

            pthread_mutex_lock(&P.lock);
            if (rc >= 0) {
                pktq_clear(&P.vq);
                pktq_clear(&P.aq);
                memset(P.cues, 0, sizeof(P.cues));
                pics_clear();
                if (audio_want >= 0 && P.aidx >= 0)
                    P.aidx = audio_want;
                P.serial++;
                P.clean_eof = 0;
                P.demux_eof = 0;
                P.vdec_eof = 0;                     /* the decoder is about to get new work */
                P.aclock_valid = 0;
            }
            if (P.seek_target == target)            /* otherwise a newer request is waiting */
                P.seek_req = 0;
            pthread_cond_broadcast(&P.cond);
            pthread_mutex_unlock(&P.lock);
            continue;
        }

        AVPacket *pkt = av_packet_alloc();
        int rc = av_read_frame(P.fmt, pkt);
        if (rc < 0) {
            if (rc != AVERROR_EOF)
                osd_log("read error: %s", av_err2str(rc));
            av_packet_free(&pkt);
            pthread_mutex_lock(&P.lock);            /* stay around: a seek may follow */
            P.clean_eof = rc==AVERROR_EOF;
            P.demux_eof = 1;
            pthread_cond_broadcast(&P.cond);
            pthread_mutex_unlock(&P.lock);
            continue;
        }

        if (pkt->stream_index != P.vidx && pkt->stream_index != P.aidx)
            decode_subtitle(pkt);

        pthread_mutex_lock(&P.lock);
        if (pkt->stream_index == P.vidx)
            pktq_push(&P.vq, pkt);
        else if (pkt->stream_index == P.aidx)
            pktq_push(&P.aq, pkt);
        else
            av_packet_free(&pkt);
        pthread_cond_broadcast(&P.cond);
        pthread_mutex_unlock(&P.lock);
    }
    return NULL;
}

/* A decoder thread has played out everything: reports it through *eof_flag
 * and sleeps until a seek gives it new work. Returns 0 to carry on, -1 to quit. */
static int wait_for_seek(int *eof_flag, int my_serial)
{
    pthread_mutex_lock(&P.lock);
    *eof_flag = 1;
    pthread_cond_broadcast(&P.cond);
    while (!P.quit && P.serial == my_serial)
        pthread_cond_wait(&P.cond, &P.lock);
    int quit = P.quit;
    if (!quit)
        *eof_flag = 0;
    pthread_mutex_unlock(&P.lock);
    return quit ? -1 : 0;
}

/* --- video decode thread ------------------------------------------------ */

/* Records a fatal video decoder error once; the display loop stops playback
 * instead of carrying on with sound and no picture. */
static void video_fail(int err)
{
    int first = 0;

    pthread_mutex_lock(&P.lock);
    if (!P.vdec_error) {
        P.vdec_error = err;
        first = 1;
    }
    pthread_cond_broadcast(&P.cond);
    pthread_mutex_unlock(&P.lock);
    if (first)
        osd_log("video decode error: %s", av_err2str(err));
}

static void *video_thread(void *arg)
{
    AVStream *st = P.fmt->streams[P.vidx];
    double tb = av_q2d(st->time_base);
    double frame_dur = st->avg_frame_rate.num > 0 ? 1.0 / av_q2d(st->avg_frame_rate) : 1.0 / 25.0;
    double next_pts = 0.0;
    AVFrame *frame = av_frame_alloc();
    int stop = 0, my_serial = 0;
    (void)arg;

    while (!stop) {
        AVPacket *pkt = NULL;
        int serial;
        int got = pktq_pop(&P.vq, &pkt, &serial);
        if (got < 0)
            break;
        if (serial != my_serial) {                  /* a seek happened: start afresh */
            avcodec_flush_buffers(P.vdec);
            my_serial = serial;
        }

        int rc = avcodec_send_packet(P.vdec, got ? pkt : NULL);   /* NULL = drain */
        av_packet_free(&pkt);
        if (rc < 0 && rc != AVERROR(EAGAIN) && rc != AVERROR_EOF && rc != AVERROR_INVALIDDATA) {
            video_fail(rc);
            stop = 1;
            break;
        }

        int drc;
        while ((drc = avcodec_receive_frame(P.vdec, frame)) == 0) {
            double pts = frame->best_effort_timestamp != AV_NOPTS_VALUE
                       ? frame->best_effort_timestamp * tb : next_pts;
            next_pts = pts + frame_dur;

            pthread_mutex_lock(&P.lock);
            while (!P.quit && P.fq_n == FRAMEQ_CAP)
                pthread_cond_wait(&P.cond, &P.lock);
            if (P.quit) {
                pthread_mutex_unlock(&P.lock);
                av_frame_unref(frame);
                stop = 1;
                break;
            }
            QFrame *slot = &P.fq[(P.fq_head + P.fq_n) % FRAMEQ_CAP];
            slot->frame = av_frame_alloc();
            av_frame_move_ref(slot->frame, frame);
            slot->pts = pts;
            slot->serial = my_serial;
            P.fq_n++;
            pthread_cond_broadcast(&P.cond);
            pthread_mutex_unlock(&P.lock);
        }
        if (!stop && drc < 0 && drc != AVERROR(EAGAIN) && drc != AVERROR_EOF &&
            drc != AVERROR_INVALIDDATA) {
            video_fail(drc);
            stop = 1;
            break;
        }

        if (!got && !stop && wait_for_seek(&P.vdec_eof, my_serial) < 0)
            break;                                  /* drained, then asked to quit */
    }

    av_frame_free(&frame);
    pthread_mutex_lock(&P.lock);
    P.vdec_eof = 1;
    pthread_cond_broadcast(&P.cond);
    pthread_mutex_unlock(&P.lock);
    return NULL;
}

/* --- audio thread ------------------------------------------------------- */

/* Sound that simply stops, or starts, in the middle of a wave is heard as a
 * click. Whenever the flow of sound breaks off (pause, jump, the end of the
 * program), one more short piece is played that leads from the last sample
 * down to silence; the first piece after a break fades in. */
typedef struct {
    int16_t last[2];            /* the last sample given to the device, left and right */
    int     fresh;              /* the next piece is the first after a break */
} Declick;

static void declick_tail(Declick *d)
{
    int16_t ramp[AUDIO_GRAIN * 2];

    d->fresh = 1;
    if (!d->last[0] && !d->last[1])
        return;
    for (int i = 0; i < AUDIO_GRAIN; i++) {
        ramp[i * 2] = (int16_t)(d->last[0] * (AUDIO_GRAIN - 1 - i) / AUDIO_GRAIN);
        ramp[i * 2 + 1] = (int16_t)(d->last[1] * (AUDIO_GRAIN - 1 - i) / AUDIO_GRAIN);
    }
    d->last[0] = d->last[1] = 0;
    plat_audio_write(ramp);
}

static void *audio_thread(void *arg)
{
    int rate=100;
    int my_idx = P.aidx;
    double tb = av_q2d(P.fmt->streams[my_idx]->time_base);
    AVFrame *frame = av_frame_alloc();
    SwrContext *swr = NULL;
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AVChannelLayout in_layout = { 0 };
    int in_rate = 0, in_fmt = -1;

    int16_t *buf = NULL;                 /* converted audio waiting to be played */
    int cap = 0, rd = 0, buffered = 0;   /* in stereo frames */
    double buf_pts = NAN;                /* timestamp of buf[rd] */
    int stop = 0, my_serial = 0;
    Declick declick = { { 0, 0 }, 1 };
    (void)arg;

    while (!stop) {
        AVPacket *pkt = NULL;
        int serial, stale = 0;
        int got = pktq_pop(&P.aq, &pkt, &serial);
        if (got < 0)
            break;
        if (serial != my_serial) {                  /* a seek happened: forget what was buffered */
            declick_tail(&declick);
            pthread_mutex_lock(&P.lock);
            int idx = P.aidx;
            rate=speed;
            pthread_mutex_unlock(&P.lock);
            if (idx != my_idx) {                    /* ...and it brought another sound track */
                AVStream *st = P.fmt->streams[idx];
                AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
                avcodec_free_context(&P.adec);
                P.adec = open_decoder(st, 1);
                my_idx = idx;
                tb = av_q2d(st->time_base);
                if (!P.adec) {
                    osd_log("cannot play this sound track - sound disabled");
                    av_packet_free(&pkt);
                    break;
                }
                osd_log("audio: %s %d Hz %d ch [%s]", avcodec_get_name(st->codecpar->codec_id),
                        st->codecpar->sample_rate, st->codecpar->ch_layout.nb_channels,
                        lang ? lang->value : "?");
            } else {
                avcodec_flush_buffers(P.adec);
            }
            swr_free(&swr);
            my_serial = serial;
            rd = buffered = 0;
            buf_pts = NAN;
        }

        int rc = avcodec_send_packet(P.adec, got ? pkt : NULL);
        av_packet_free(&pkt);
        if (rc < 0 && rc != AVERROR(EAGAIN) && rc != AVERROR_EOF && rc != AVERROR_INVALIDDATA)
            osd_log("audio decode error: %s", av_err2str(rc));

        while (!stop && !stale && avcodec_receive_frame(P.adec, frame) == 0) {
            /* (Re)create the converter when the input format changes. */
            if (!swr || frame->sample_rate != in_rate || frame->format != in_fmt ||
                av_channel_layout_compare(&frame->ch_layout, &in_layout) != 0) {
                swr_free(&swr);
                av_channel_layout_uninit(&in_layout);
                av_channel_layout_copy(&in_layout, &frame->ch_layout);
                in_rate = frame->sample_rate;
                in_fmt = frame->format;
                rc = swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, AUDIO_RATE*100/rate,
                                         &in_layout, in_fmt, in_rate, 0, NULL);
                if (rc < 0 || swr_init(swr) < 0) {
                    osd_log("cannot convert audio format - sound disabled");
                    swr_free(&swr);
                    stop = 1;
                    break;
                }
            }

            /* Make room: compact, then grow if needed. */
            int max_out = swr_get_out_samples(swr, frame->nb_samples);
            if (rd > 0) {
                memmove(buf, buf + rd * 2, (size_t)buffered * 2 * sizeof(int16_t));
                rd = 0;
            }
            if (buffered + max_out > cap) {
                cap = buffered + max_out + AUDIO_GRAIN;
                buf = av_realloc(buf, (size_t)cap * 2 * sizeof(int16_t));
            }

            if (frame->best_effort_timestamp != AV_NOPTS_VALUE)
                buf_pts = frame->best_effort_timestamp * tb - (double)buffered * rate / (100.0*AUDIO_RATE);

            uint8_t *out = (uint8_t *)(buf + buffered * 2);
            int n = swr_convert(swr, &out, max_out,
                                (const uint8_t **)frame->extended_data, frame->nb_samples);
            av_frame_unref(frame);
            if (n > 0)
                buffered += n;

            while (buffered >= AUDIO_GRAIN) {
                pthread_mutex_lock(&P.lock);
                if (P.paused && !P.quit && P.serial == my_serial) {     /* about to fall silent */
                    pthread_mutex_unlock(&P.lock);
                    declick_tail(&declick);
                    pthread_mutex_lock(&P.lock);
                }
                while (P.paused && !P.quit && P.serial == my_serial)
                    pthread_cond_wait(&P.cond, &P.lock);
                stop = P.quit;
                stale = P.serial != my_serial;      /* a seek overtook this sound */
                pthread_mutex_unlock(&P.lock);
                if (stop || stale) {
                    declick_tail(&declick);
                    break;
                }

                /* A copy: at the chosen volume (limiting instead of
                 * wrapping), and fading in after a break. */
                int16_t piece[AUDIO_GRAIN * 2];
                int volume = g_volume;
                for (int i = 0; i < AUDIO_GRAIN * 2; i++) {
                    int v = buf[rd * 2 + i] * volume / 100;
                    if (declick.fresh)
                        v = v * (i / 2 + 1) / AUDIO_GRAIN;
                    piece[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
                }
                declick.fresh = 0;
                declick.last[0] = piece[AUDIO_GRAIN * 2 - 2];
                declick.last[1] = piece[AUDIO_GRAIN * 2 - 1];
                plat_audio_write(piece);
                rd += AUDIO_GRAIN;
                buffered -= AUDIO_GRAIN;

                pthread_mutex_lock(&P.lock);
                if (!isnan(buf_pts)) {
                    buf_pts += (double)AUDIO_GRAIN * rate / (100.0*AUDIO_RATE);
                    if (P.serial == my_serial) {
                        P.aclock_pts = buf_pts;
                        P.aclock_time = plat_time_us();
                        P.aclock_valid = 1;
                    }
                }
                stop = P.quit;
                pthread_mutex_unlock(&P.lock);
                if (stop)
                    break;
            }
        }

        if (!got && !stop && !stale && wait_for_seek(&P.adec_eof, my_serial) < 0)
            break;
    }

    declick_tail(&declick);                         /* however the sound came to its end */
    av_frame_free(&frame);
    swr_free(&swr);
    av_channel_layout_uninit(&in_layout);
    av_free(buf);

    pthread_mutex_lock(&P.lock);
    P.adec_eof = 1;
    pthread_cond_broadcast(&P.cond);
    pthread_mutex_unlock(&P.lock);
    return NULL;
}

/* --- setup helpers ------------------------------------------------------ */

static AVCodecContext *open_decoder(AVStream *st, int threads)
{
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        osd_log("no decoder for codec '%s'", avcodec_get_name(st->codecpar->codec_id));
        return NULL;
    }

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(ctx, st->codecpar);
    ctx->pkt_timebase = st->time_base;
    if (threads != 1) {                             /* 0: as many as the processor has cores */
        ctx->thread_count = threads;
        ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    }

    int rc = avcodec_open2(ctx, codec, NULL);
    if (rc < 0) {
        osd_log("cannot open decoder '%s': %s", codec->name, av_err2str(rc));
        avcodec_free_context(&ctx);
        return NULL;
    }
    return ctx;
}

typedef struct {
    struct SwsContext *sws;
    int src_w, src_h, src_fmt;
    int dst_x, dst_y, dst_w, dst_h;
    int mode;                           /* the PICTURE_* it was set up for */
    int scr_w, scr_h;                   /* the window size it was set up for */
    int own_w, own_h;                   /* the video's own size on a screen of square dots */
    double aspect;                      /* shape of the whole film frame, width / height */
    int crop_x, crop_y, crop_w, crop_h; /* the part of the source that is shown */
    int clear_pending;                  /* buffers that still need black borders */
} Scaler;

static int scaler_setup(Scaler *s, const AVFrame *f, AVRational stream_sar)
{
    int W = plat_width(), H = plat_height();
    AVRational sar = f->sample_aspect_ratio;

    if (sar.num <= 0 || sar.den <= 0) sar = stream_sar;
    if (sar.num <= 0 || sar.den <= 0) sar = (AVRational){ 1, 1 };

    double aspect = (double)f->width * sar.num / ((double)f->height * sar.den);
    int dw = W, dh = (int)lrint(W / aspect);
    if (dh > H) {
        dh = H;
        dw = (int)lrint(H * aspect);
    }
    dw &= ~1;
    dh &= ~1;
    if (dw < 2) dw = 2;
    if (dh < 2) dh = 2;

    /* Fit shows the whole picture with black borders; stretch fills the
     * screen and bends the picture; fill keeps the shape and cuts off what
     * does not fit, the same amount on both sides. */
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(f->format);
    int cx = 0, cy = 0, cw = f->width, ch = f->height;
    s->mode = g_picture;
    s->scr_w = W;
    s->scr_h = H;
    s->own_w = (int)lrint(f->height * aspect);
    s->own_h = f->height;
    s->aspect = aspect;
    if (s->mode != PICTURE_FIT) {
        dw = W;
        dh = H;
    }
    if (s->mode == PICTURE_FILL && desc && !(desc->flags & (AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_HWACCEL))) {
        double screen = (double)W / H;
        int ax = 1 << desc->log2_chroma_w, ay = 1 << desc->log2_chroma_h;
        if (aspect > screen)
            cw = (int)lrint(f->width * screen / aspect);
        else
            ch = (int)lrint(f->height * aspect / screen);
        cw = cw / (2 * ax) * (2 * ax);              /* whole colour samples, and an even size */
        ch = ch / (2 * ay) * (2 * ay);
        if (cw < 16 || ch < 16) {
            cw = f->width;
            ch = f->height;
        }
        cx = (f->width - cw) / 2 / ax * ax;
        cy = (f->height - ch) / 2 / ay * ay;
    }
    s->crop_x = cx;
    s->crop_y = cy;
    s->crop_w = cw;
    s->crop_h = ch;

    sws_freeContext(s->sws);
    /* At 1:1 there is no scaling to interpolate; point is the cheapest
     * colour conversion. Otherwise keep the smooth filter. */
    s->sws = sws_getContext(cw, ch, f->format, dw, dh, AV_PIX_FMT_BGRA,
                            (cw == dw && ch == dh) ? SWS_POINT : SWS_BILINEAR,
                            NULL, NULL, NULL);
    if (!s->sws) {
        osd_log("cannot set up picture conversion for %s", av_get_pix_fmt_name(f->format));
        return -1;
    }

    /* HD material uses BT.709 colours, SD uses BT.601. */
    int cs = f->colorspace;
    if (cs == AVCOL_SPC_UNSPECIFIED)
        cs = f->height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_BT470BG;
    sws_setColorspaceDetails(s->sws, sws_getCoefficients(cs), f->color_range == AVCOL_RANGE_JPEG,
                             sws_getCoefficients(AVCOL_SPC_BT709), 1, 0, 1 << 16, 1 << 16);

    s->src_w = f->width;
    s->src_h = f->height;
    s->src_fmt = f->format;
    s->dst_w = dw;
    s->dst_h = dh;
    s->dst_x = (W - dw) / 2;
    s->dst_y = (H - dh) / 2;
    s->clear_pending = 2;
    return 0;
}

/* Fills the part of (x,y,w,h) that the video does not cover with black.
 * Full-screen 16:9 pictures cover the whole area, so this writes nothing:
 * that is the common case while a timeline overlay is shown and hidden. */
static void clear_outside_picture(uint32_t *fb, int W, int H, int x, int y, int w, int h,
                                  const Scaler *s)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0)
        return;

    int x1 = x + w, y1 = y + h;
    int dx0 = s->dst_x, dy0 = s->dst_y, dx1 = dx0 + s->dst_w, dy1 = dy0 + s->dst_h;

    if (y < dy0) {                                  /* above the picture */
        int ye = y1 < dy0 ? y1 : dy0;
        osd_fill(fb, W, H, x, y, w, ye - y, 0xFF000000u);
    }
    if (y1 > dy1) {                                 /* below the picture */
        int ys = y > dy1 ? y : dy1;
        if (ys < y1)
            osd_fill(fb, W, H, x, ys, w, y1 - ys, 0xFF000000u);
    }
    int mys = y > dy0 ? y : dy0, mye = y1 < dy1 ? y1 : dy1;
    if (mys < mye) {                                /* left and right of it */
        if (x < dx0) {
            int xe = x1 < dx0 ? x1 : dx0;
            osd_fill(fb, W, H, x, mys, xe - x, mye - mys, 0xFF000000u);
        }
        if (x1 > dx1) {
            int xs = x > dx1 ? x : dx1;
            if (xs < x1)
                osd_fill(fb, W, H, xs, mys, x1 - xs, mye - mys, 0xFF000000u);
        }
    }
}

/* Current playback position in stream time, or NAN if not known yet.
 * wall_base/wall_start describe the fallback clock used without sound. */
static double master_clock(uint64_t wall_start, double wall_base)
{
    uint64_t now = plat_time_us();
    double clock = NAN;

    if (P.aidx >= 0) {
        pthread_mutex_lock(&P.lock);
        if (P.aclock_valid) {
            double since = (double)(now - P.aclock_time) / 1e6;
            /* While audio is running, never run ahead of it by much. */
            if (!P.adec_eof && since > 0.1)
                since = 0.1;
            clock = P.aclock_pts + (since - AUDIO_LATENCY)*speed/100.0 + audio_ms/1000.0;
        } else if (P.adec_eof) {
            clock = wall_base + (double)(now - wall_start)*speed / 1e8;   /* no sound (left) */
        }
        pthread_mutex_unlock(&P.lock);
    } else {
        clock = wall_base + (double)(now - wall_start)*speed / 1e8;
    }
    return clock;
}

static void format_time(char *out, size_t out_size, double seconds)
{
    int s = seconds > 0 ? (int)seconds : 0;
    snprintf(out, out_size, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
}

/* --- drawing picture subtitles ------------------------------------------------ */

/* Makes the screen-sized copy of a subtitle picture: smooth scaling, with
 * the colours already multiplied by their transparency. The canvas is laid
 * on the screen the way the whole film frame would be, borders included, so
 * the lines sit where the disc had them whatever the picture mode is. */
static void pic_scale(PicCue *c, int W, int H, double frame_aspect, int frame_w, int frame_h)
{
    int cw = c->canvas_w > 0 ? c->canvas_w : frame_w, ch = c->canvas_h > 0 ? c->canvas_h : frame_h;
    if (cw < c->x + c->w) cw = c->x + c->w;
    if (ch < c->y + c->h) ch = c->y + c->h;

    /* A canvas the size of the film frame has the frame's shape (DVD pixels are not square). */
    double aspect = cw == frame_w && ch == frame_h ? frame_aspect : (double)cw / ch;
    double rw = W, rh = W / aspect;
    if (rh > H) {
        rh = H;
        rw = H * aspect;
    }
    double kx = rw / cw, ky = rh / ch;

    free(c->scaled);
    c->for_w = W;
    c->for_h = H;
    c->sx = (int)((W - rw) / 2 + c->x * kx);
    c->sy = (int)((H - rh) / 2 + c->y * ky);
    c->sw = (int)(c->w * kx + 0.5);
    c->sh = (int)(c->h * ky + 0.5);
    if (c->sw < 1) c->sw = 1;
    if (c->sh < 1) c->sh = 1;
    c->scaled = malloc((size_t)c->sw * c->sh * sizeof(uint32_t));
    if (!c->scaled)
        return;

    for (int oy = 0; oy < c->sh; oy++) {
        double fy = (oy + 0.5) / ky - 0.5;
        int y0 = (int)floor(fy), wy = (int)((fy - y0) * 256);
        int ya = y0 < 0 ? 0 : y0 >= c->h ? c->h - 1 : y0, yb = y0 + 1 < 0 ? 0 : y0 + 1 >= c->h ? c->h - 1 : y0 + 1;
        for (int ox = 0; ox < c->sw; ox++) {
            double fx = (ox + 0.5) / kx - 0.5;
            int x0 = (int)floor(fx), wx = (int)((fx - x0) * 256);
            int xa = x0 < 0 ? 0 : x0 >= c->w ? c->w - 1 : x0, xb = x0 + 1 < 0 ? 0 : x0 + 1 >= c->w ? c->w - 1 : x0 + 1;
            const uint32_t px[4] = { c->palette[c->index[(size_t)ya * c->w + xa]], c->palette[c->index[(size_t)ya * c->w + xb]],
                                     c->palette[c->index[(size_t)yb * c->w + xa]], c->palette[c->index[(size_t)yb * c->w + xb]] };
            const int wt[4] = { (256 - wx) * (256 - wy), wx * (256 - wy), (256 - wx) * wy, wx * wy };
            unsigned a = 0, r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; k++) {
                unsigned pa = px[k] >> 24, w = (unsigned)wt[k];
                a += pa * w;
                r += (px[k] >> 16 & 255) * pa / 255 * w;
                g += (px[k] >> 8 & 255) * pa / 255 * w;
                b += (px[k] & 255) * pa / 255 * w;
            }
            c->scaled[(size_t)oy * c->sw + ox] = (a >> 16) << 24 | (r >> 16) << 16 | (g >> 16) << 8 | (b >> 16);
        }
    }
}

/* Draws the subtitle pictures that belong to this moment. Nothing may reach
 * below `floor_y` (the overlay's top edge while it shows): a picture that
 * would is moved up. Returns a number that changes when what is drawn does. */
static unsigned draw_pics(uint32_t *fb, int W, int H, double clock, int floor_y,
                          double frame_aspect, int frame_w, int frame_h)
{
    unsigned sig = 0;

    pthread_mutex_lock(&P.lock);
    for (int k = 0; k < PIC_CAP; k++) {
        PicCue *c = &P.pics[k];
        if (!c->index || !(clock >= c->start && clock < c->end))
            continue;
        if (!c->scaled || c->for_w != W || c->for_h != H)
            pic_scale(c, W, H, frame_aspect, frame_w, frame_h);
        if (!c->scaled)
            continue;
        int top = c->sy + c->sh > floor_y && c->sy > H / 2 ? floor_y - c->sh : c->sy;
        sig = sig * 31 + (unsigned)(c->start * 1000.0) + (unsigned)top;
        if (!fb)
            continue;
        for (int row = 0; row < c->sh; row++) {
            int py = top + row;
            if (py < 0 || py >= H)
                continue;
            for (int col = 0; col < c->sw; col++) {
                int px = c->sx + col;
                uint32_t s = c->scaled[(size_t)row * c->sw + col];
                unsigned a = s >> 24;
                if (!a || px < 0 || px >= W)
                    continue;
                uint32_t *d = &fb[(size_t)py * W + px];
                unsigned keep = 255 - a;
                unsigned r = (s >> 16 & 255) + (*d >> 16 & 255) * keep / 255;
                unsigned g = (s >> 8 & 255) + (*d >> 8 & 255) * keep / 255;
                unsigned b = (s & 255) + (*d & 255) * keep / 255;
                *d = 0xFF000000u | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
            }
        }
    }
    pthread_mutex_unlock(&P.lock);
    return sig;
}

/* --- the overlay: timeline and transport controls -------------------- */

/* Design measures at 1280x720; the overlay is measured against the 1080-line
 * reference like the rest of the player. */
static int ov(int v, int R) { int s = (v * R + 540) / 1080; return s < 1 ? 1 : s; }

#define OV_INK      0xFF101012u
#define OV_RAISED   0xFF212124u
#define OV_PAPER    0xFFFAF6EFu
#define OV_SECOND   0xFFCBC8C4u
#define OV_APRICOT  0xFFF2AB79u
#define OV_MDOT     "\xC2\xB7"

/* Called after decoder shutdown. A manual Next skips the timer. */
int player_confirm_next(int season,int episode)
{
    if (!want_next || plat_leave()) return 0;
    if (!auto_next) return 1;
    const int w=plat_width(), h=plat_height(), r=ui_ref(w,h);
    if (r<240) return 0;
    int width=ov(548,r), height=ov(198,r);
    int x=w-ov(96,r)-width, y=h-ov(68,r)-height;
    int pad=ov(26,r), gap=ov(16,r), button=(width-2*pad-gap)/2;
    int play=0, last=-1;
    unsigned prev=plat_pad();
    uint64_t start=plat_time_us();
    while (!plat_leave()) {
        if (plat_width()!=w || plat_height()!=h) return 0;
        unsigned held=plat_pad(), key=held & ~prev;
        prev=held;
        if (key&PAD_CIRCLE) return 0;
        if (key&(PAD_LEFT|PAD_RIGHT)) {
            play=(key&PAD_RIGHT)!=0;
            last=-1;
        }
        if (key&PAD_CROSS) return play;
        uint64_t elapsed=plat_time_us()-start;
        if (elapsed>=5000000ULL) return 1;
        int seconds=5-(int)(elapsed/1000000ULL);
        if (seconds!=last) {
            uint32_t *fb=plat_backbuffer();
            char title[96];
            snprintf(title,sizeof(title),"Next episode in %d s",seconds);
            ui_round_box(fb,w,h,x,y,width,height,ov(20,r),OV_INK);
            ui_text(fb,w,h,x+pad,y+ov(46,r),ov(32,r),title,OV_PAPER);
            snprintf(title,sizeof(title),"Season %d   " OV_MDOT "   Episode %d",season,episode);
            ui_text(fb,w,h,x+pad,y+ov(87,r),ov(25,r),title,OV_APRICOT);
            for (int i=0;i<2;i++) {
                const char *label=i?"Play now":"Cancel";
                int bx=x+pad+i*(button+gap), by=y+ov(115,r), font=ov(26,r);
                ui_round_box(fb,w,h,bx,by,button,ov(57,r),ov(12,r),i==play?OV_PAPER:OV_RAISED);
                ui_text(fb,w,h,bx+(button-ui_text_width(font,label))/2,by+ov(38,r),
                        font,label,i==play?OV_INK:OV_PAPER);
            }
            plat_flip();
            last=seconds;
        }
        plat_sleep_us(10000);
    }
    return 0;
}

static int overlay_reduced_motion(void)
{
    static int cached = -1;
    if (cached < 0) {
        const char *env = getenv("CINNAMONROLL_REDUCED_MOTION");
        cached = env && *env && strcmp(env, "0") != 0 ? 1 : 0;
    }
    return cached;
}

static int overlay_height(int W, int H) { return ov(192, ui_ref(W, H)); }

/* The thin timeline when the strip is at rest; used for mouse clicks and for
 * the bottom hover strip. */
static void overlay_bar(int W, int H, int *x, int *y, int *w, int *h)
{
    int R = ui_ref(W, H), mx = ov(96, R);

    *x = mx;
    *y = H - ov(94, R);
    *w = W - 2 * mx;
    *h = ov(24, R);
}

static void strip_blend_px(uint32_t *d, uint32_t col, int alpha)
{
    if (alpha <= 0)
        return;
    if (alpha >= 255) {
        *d = 0xFF000000u | (col & 0x00FFFFFFu);
        return;
    }
    unsigned ia = (unsigned)(255 - alpha);
    unsigned dr = (*d >> 16) & 255, dg = (*d >> 8) & 255, db = *d & 255;
    unsigned sr = (col >> 16) & 255, sg = (col >> 8) & 255, sb = col & 255;
    unsigned r = (dr * ia + sr * (unsigned)alpha) / 255;
    unsigned g = (dg * ia + sg * (unsigned)alpha) / 255;
    unsigned b = (db * ia + sb * (unsigned)alpha) / 255;
    *d = 0xFF000000u | r << 16 | g << 8 | b;
}

static void strip_fill(uint32_t *buf, int W, int H, int x, int y, int w, int h,
                       uint32_t col, int alpha)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0 || alpha <= 0)
        return;
    for (int py = y; py < y + h; py++) {
        uint32_t *row = buf + (size_t)py * W + x;
        for (int px = 0; px < w; px++)
            strip_blend_px(&row[px], col, alpha);
    }
}

/* Title on the strip: the file's own name without its folder and extension. */
static void video_title(const char *path, char *out, int out_size)
{
    const char *base = path ? path : "";

    for (const char *p = base; *p; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    snprintf(out, (size_t)out_size, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot && dot != out)
        *dot = '\0';
}

/* The shallow bottom strip: fade, title, elapsed, apricot timeline, duration.
 * It is drawn onto a copy of the picture region first so `alpha` fades only
 * the strip, never the picture or subtitles. Captions move above the strip. */
static void draw_overlay(uint32_t *fb, int W, int H, double position, double duration,
                         const char *title, int control, int alpha)
{
    static uint32_t *buf;
    static size_t buf_cap;

    if (alpha <= 0)
        return;
    int R = ui_ref(W, H), hh = overlay_height(W, H);
    int y0 = H - hh;
    if (y0 < 0) { hh += y0; y0 = 0; }
    if (hh <= 0 || y0 + hh > H)
        return;

    size_t need = (size_t)W * (size_t)hh;
    if (need > buf_cap) {
        uint32_t *grown = realloc(buf, need * sizeof(*buf));
        if (!grown)
            return;
        buf = grown;
        buf_cap = need;
    }
    for (int row = 0; row < hh; row++)
        memcpy(buf + (size_t)row * W, fb + (size_t)(y0 + row) * W, (size_t)W * sizeof(*buf));

    /* The shallow fade: nothing at the strip's top, warm ink at its foot. */
    for (int row = 0; row < hh; row++) {
        double t = (double)(row + 1) / hh;
        int a = (int)(205.0 * t * t * (3.0 - 2.0 * t));
        uint32_t *d = buf + (size_t)row * W;
        for (int x = 0; x < W; x++)
            strip_blend_px(&d[x], OV_INK, a);
    }

    int mx = ov(96, R), tx0 = mx, tw = W - 2 * mx;
    if (tw < 1) { tx0 = 0; tw = W; }
    int font_t = ov(32, R), font_m = ov(27, R);
    char fitted[400];
    const char *tip="Up  Seek";
    int tip_w=control>=0 && duration>0 ? ui_text_width(font_m,tip) : 0;
    if (tip_w>0) ui_text(buf,W,hh,W-mx-tip_w,hh-ov(129,R),font_m,tip,OV_SECOND);
    ui_fit(font_t, title ? title : "", tw-tip_w-ov(control==-2?152:24,R), fitted, sizeof(fitted));
    ui_text(buf, W, hh, tx0, hh - ov(129, R), font_t, fitted, OV_PAPER);

    int ty = hh - ov(94, R), th = ov(4, R);
    if (th < 2) th = 2;
    strip_fill(buf, W, hh, tx0, ty, tw, th, OV_PAPER, 40);
    if (!(position > 0))
        position = 0;
    if (duration > 0) {
        double part = position / duration;
        if (part > 1) part = 1;
        int fw = (int)((double)tw * part + 0.5);
        if (fw > 0)
            strip_fill(buf, W, hh, tx0, ty, fw, th, OV_APRICOT, 255);
    }

    char a[32], b[32];
    format_time(a, sizeof(a), position);
    int base = hh - ov(42, R);
    ui_text(buf, W, hh, tx0, base, font_m, a, OV_PAPER);
    if (duration > 0) {
        format_time(b, sizeof(b), duration);
        int bw = ui_text_width(font_m, b);
        ui_text(buf, W, hh, W - mx - bw, base, font_m, b, OV_SECOND);
    }

    /* The same bottom row serves the running peek and the paused controls. */
    if (control==-2) {
        /* The title already shows scrub controls. */
    } else if (control<0) {
        const char *hint="Cross  Pause & controls";
        int width=ui_text_width(font_m,hint);
        if (width<tw/2) ui_text(buf,W,hh,(W-width)/2,base,font_m,hint,OV_PAPER);
    } else {
        int count=has_next?7:6;
        const char *actions[]={"Play","CC","Audio",speeds[(speed-75)/25],"Settings",has_next?"Next":"Exit","Exit"};
        int cell=tw*3/(4*count), x=(W-count*cell)/2;
        for (int i=0;i<count;i++,x+=cell) {
            int font=ov(25,R);
            ui_fit(font,actions[i],cell-ov(22,R),fitted,sizeof(fitted));
            int len=ui_text_width(font,fitted);
            if (i==control)
                ui_round_box(buf,W,hh,x+ov(4,R),base-ov(32,R),cell-ov(8,R),ov(46,R),ov(10,R),OV_PAPER);
            ui_text(buf,W,hh,x+(cell-len)/2,base,font,fitted,i==control?OV_INK:OV_PAPER);
        }
    }

    /* Fade the finished strip over the picture. */
    for (int row = 0; row < hh; row++) {
        const uint32_t *s = buf + (size_t)row * W;
        uint32_t *d = fb + (size_t)(y0 + row) * W;
        if (alpha >= 255) {
            memcpy(d, s, (size_t)W * sizeof(*d));
        } else {
            unsigned ia = (unsigned)(255 - alpha);
            for (int x = 0; x < W; x++) {
                uint32_t v = d[x], o = s[x];
                unsigned r = (((v >> 16) & 255) * ia + ((o >> 16) & 255) * (unsigned)alpha) / 255;
                unsigned g = (((v >> 8) & 255) * ia + ((o >> 8) & 255) * (unsigned)alpha) / 255;
                unsigned bl = ((v & 255) * ia + (o & 255) * (unsigned)alpha) / 255;
                d[x] = 0xFF000000u | r << 16 | g << 8 | bl;
            }
        }
    }
}


/* One compact message in the top-left, replaced in place. */
static void draw_flash(uint32_t *fb, int W, int H, const char *text)
{
    int R = ui_ref(W, H), mx = ov(96, R), y = ov(84, R), h = ov(48, R), font = ov(24, R);
    int max_w = W - 2 * mx - ov(32, R);
    char fitted[300];

    if (!text || !text[0] || max_w < 1)
        return;
    ui_fit(font, text, max_w, fitted, sizeof(fitted));
    int tw = ui_text_width(font, fitted), w = tw + ov(32, R);
    osd_fill(fb, W, H, mx, y, w, h, OV_RAISED);
    ui_text(fb, W, H, mx + ov(16, R), y + h / 2 + font * 7 / 20, font, fitted, OV_PAPER);
}

static void log_to_screen(void *avcl, int level, const char *fmt, va_list ap)
{
    static int shown;
    char line[200];
    (void)avcl;

    if (level > AV_LOG_ERROR || shown >= 30)
        return;
    vsnprintf(line, sizeof(line), fmt, ap);
    line[strcspn(line, "\r\n")] = '\0';
    if (line[0]) {
        shown++;
        osd_log("ffmpeg: %s", line);
    }
}

/* Text subtitles, and the three kinds of picture subtitles. */
static int is_usable_subtitle(const AVStream *st)
{
    enum AVCodecID id = st->codecpar->codec_id;
    int picture = id == AV_CODEC_ID_HDMV_PGS_SUBTITLE || id == AV_CODEC_ID_DVD_SUBTITLE ||
                  id == AV_CODEC_ID_DVB_SUBTITLE;
    return (is_text_codec(id) || picture) && avcodec_find_decoder(id);
}

/* --- input: local files and files that come through PlayerFiles ------------ */

typedef struct {
    int      local;                     /* 1: plain file opened here, 0: PlayerFiles */
    int      fd;
    void    *handle;
    int64_t  size;
} Input;

static int input_read(void *opaque, uint8_t *buf, int size)
{
    Input *in = opaque;

    if (in->local) {
        for (;;) {
            ssize_t n = read(in->fd, buf, (size_t)size);
            if (n >= 0)
                return n == 0 ? AVERROR_EOF : (int)n;
            if (errno != EINTR)
                return AVERROR(errno);
        }
    }
    int n = g_setup.files->read(in->handle, buf, size);
    if (n == 0)
        return AVERROR_EOF;
    return n < 0 ? AVERROR(EIO) : n;
}

static int64_t input_seek(void *opaque, int64_t offset, int whence)
{
    Input *in = opaque;

    if (whence & AVSEEK_SIZE)
        return in->local ? in->size : g_setup.files->size(in->handle);
    if (in->local) {
        off_t pos = lseek(in->fd, (off_t)offset, whence & ~AVSEEK_FORCE);
        return pos < 0 ? AVERROR(errno) : (int64_t)pos;
    }
    int64_t pos = g_setup.files->seek(in->handle, offset, whence & ~AVSEEK_FORCE);
    return pos < 0 ? AVERROR(EIO) : pos;
}

/* Opens path for demuxing. Local files use a small AVIO layer of our own
 * that takes the file size from lseek(). The OpenOrbis v0.5.4 headers define
 * a 128-byte struct stat with st_size at offset 80, while the PS4 kernel
 * fills the 120-byte OrbisKernelStat (st_size at 72, st_blocks at 80).
 * fstat() therefore reports st_blocks as the file size, which is far too
 * small when the file size is used; MP4 files with the moov atom at the end
 * then fail with "moov atom not found". lseek() is not affected.
 * *net is the Input to pass to close_input(). */
static int open_input(const char *path, void **net)
{
    *net = NULL;
    Input *in = calloc(1, sizeof(*in));
    if (!in)
        return AVERROR(ENOMEM);
    in->fd = -1;

    int remote = is_remote(path);
    if (remote) {
        char err[200] = "";
        in->handle = g_setup.files->open(path, err, sizeof(err));
        if (!in->handle) {
            osd_log("%s", err);
            free(in);
            return AVERROR(EIO);
        }
    } else {
        in->local = 1;
        in->fd = open(path, O_RDONLY);
        if (in->fd < 0) {
            int e = errno;
            osd_log("cannot open %s: %s", path, strerror(e));
            free(in);
            return AVERROR(e);
        }
        off_t end = lseek(in->fd, 0, SEEK_END);
        if (end < 0) {
            int e = errno;
            osd_log("cannot size %s: %s", path, strerror(e));
            close(in->fd);
            free(in);
            return AVERROR(e);
        }
        in->size = end;
        if (lseek(in->fd, 0, SEEK_SET) < 0) {
            int e = errno;
            osd_log("cannot rewind %s: %s", path, strerror(e));
            close(in->fd);
            free(in);
            return AVERROR(e);
        }
        struct stat st;
        if (fstat(in->fd, &st) == 0)
            osd_log("input: %s (%lld bytes; fstat says %lld)",
                    path, (long long)in->size, (long long)st.st_size);
        else
            osd_log("input: %s (%lld bytes)", path, (long long)in->size);
    }

    uint8_t *buffer = av_malloc(NET_BUFFER);
    if (!buffer) {
        if (in->local)
            close(in->fd);
        else
            g_setup.files->close(in->handle);
        free(in);
        return AVERROR(ENOMEM);
    }
    AVIOContext *io = avio_alloc_context(buffer, NET_BUFFER, 0, in, input_read, NULL, input_seek);
    if (!io) {
        av_freep(&buffer);
        if (in->local)
            close(in->fd);
        else
            g_setup.files->close(in->handle);
        free(in);
        return AVERROR(ENOMEM);
    }
    P.fmt = avformat_alloc_context();
    if (!P.fmt) {
        av_freep(&io->buffer);
        avio_context_free(&io);
        if (in->local)
            close(in->fd);
        else
            g_setup.files->close(in->handle);
        free(in);
        return AVERROR(ENOMEM);
    }
    P.fmt->pb = io;

    char shown[1024];
    if (remote)
        g_setup.files->display_name(path, shown, sizeof(shown));    /* the name helps format detection */
    else
        snprintf(shown, sizeof(shown), "%s", path);
    int rc = avformat_open_input(&P.fmt, shown, NULL, NULL);
    if (rc < 0) {                                       /* P.fmt was freed, the I/O part is ours */
        av_freep(&io->buffer);
        avio_context_free(&io);
        if (in->local)
            close(in->fd);
        else
            g_setup.files->close(in->handle);
        free(in);
        return rc;
    }
    *net = in;
    return 0;
}

static void close_input(void *net)
{
    Input *in = net;
    AVIOContext *io = (in && P.fmt) ? P.fmt->pb : NULL;

    avformat_close_input(&P.fmt);
    if (io) {
        av_freep(&io->buffer);
        avio_context_free(&io);
    }
    if (in) {
        if (in->local)
            close(in->fd);
        else
            g_setup.files->close(in->handle);
        free(in);
    }
}

/* --- track names ------------------------------------------------------------ */

static const char *language_name(const char *code)
{
    static const char *const known[][2] = {
        { "eng", "English" }, { "hun", "Hungarian" }, { "ger", "German" }, { "deu", "German" },
        { "fre", "French" }, { "fra", "French" }, { "spa", "Spanish" }, { "ita", "Italian" },
        { "dut", "Dutch" }, { "nld", "Dutch" }, { "pol", "Polish" }, { "por", "Portuguese" },
        { "rus", "Russian" }, { "ukr", "Ukrainian" }, { "cze", "Czech" }, { "ces", "Czech" },
        { "slo", "Slovak" }, { "slk", "Slovak" }, { "rum", "Romanian" }, { "ron", "Romanian" },
        { "swe", "Swedish" }, { "nor", "Norwegian" }, { "dan", "Danish" }, { "fin", "Finnish" },
        { "gre", "Greek" }, { "ell", "Greek" }, { "tur", "Turkish" }, { "jpn", "Japanese" },
        { "chi", "Chinese" }, { "zho", "Chinese" }, { "kor", "Korean" }, { "vie", "Vietnamese" },
        { "hrv", "Croatian" }, { "srp", "Serbian" }, { "slv", "Slovenian" }, { "bul", "Bulgarian" },
    };
    static const char *const two[][2] = {       /* DVD subtitle files use two letters */
        { "en", "eng" }, { "hu", "hun" }, { "de", "ger" }, { "fr", "fre" }, { "es", "spa" }, { "it", "ita" },
        { "nl", "dut" }, { "pl", "pol" }, { "pt", "por" }, { "ru", "rus" }, { "cs", "cze" }, { "sk", "slo" },
        { "ro", "rum" }, { "sv", "swe" }, { "no", "nor" }, { "da", "dan" }, { "fi", "fin" }, { "el", "gre" },
        { "tr", "tur" }, { "ja", "jpn" }, { "zh", "chi" }, { "ko", "kor" }, { "uk", "ukr" }, { "hr", "hrv" },
    };
    for (size_t i = 0; i < sizeof(two) / sizeof(two[0]); i++)
        if (strcmp(code, two[i][0]) == 0)
            code = two[i][1];
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++)
        if (strcmp(code, known[i][0]) == 0)
            return known[i][1];
    return code;
}

/* A track as a person would name it: "English · AC3 5.1", "Hungarian · Forced". */
static void track_name(int stream, char *out, size_t out_size)
{
    AVStream *st = P.fmt->streams[stream];
    AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
    AVDictionaryEntry *title = av_dict_get(st->metadata, "title", NULL, 0);
    const char *name = lang && strcmp(lang->value, "und") != 0 ? language_name(lang->value) : NULL;
    char detail[80] = "";

    if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
        int ch = st->codecpar->ch_layout.nb_channels;
        char codec[32];
        snprintf(codec, sizeof(codec), "%s", avcodec_get_name(st->codecpar->codec_id));
        for (char *c = codec; *c; c++)
            if (*c >= 'a' && *c <= 'z')
                *c -= 32;
        snprintf(detail, sizeof(detail), "%s %s", codec,
                 ch == 1 ? "mono" : ch == 2 ? "stereo" : ch == 6 ? "5.1" : ch == 8 ? "7.1" : "multichannel");
    } else if (title) {
        snprintf(detail, sizeof(detail), "%s", title->value);
    }
    if (name && detail[0])
        snprintf(out, out_size, "%s \xC2\xB7 %s", name, detail);
    else
        snprintf(out, out_size, "%s", name ? name : detail[0] ? detail : "Unnamed");
}

/* --- the pause menu ------------------------------------------------------------ */

typedef struct {
    int       *sub_sel;                 /* -1 = off, 0 = the subtitle file if there is one, then the tracks */
    int        have_ext, n_subs, n_audio;
    const int *sub_tracks, *audio_tracks;
    int        audio_now;               /* the sound track in use (stream index) */
    int        audio_pick;              /* out: the sound track asked for, -1 = no change */
    int        own_w, own_h;            /* the video's own size, for "Fit window" */
    const AVFrame *shot;                /* the picture on screen, for a screenshot; NULL: none */
    AVRational shot_sar;
    const char *shot_name;              /* the video's name */
    int rate_changed;
    double     shot_pos;                /* seconds from the video's start */
    int        rewind, leave;           /* out */
} PauseMenu;

/* Saves the picture on screen as a file and says in `note` (shown to the
 * user) what became of it. Returns 0 if it was saved. */
static int take_shot(const AVFrame *f, AVRational sar, const char *video, double pos, char *note, int note_size)
{
    char saved[1400];
    if (f && shot_save(f, sar, g_flip_h, g_flip_v, video, pos, saved, sizeof(saved)) == 0) {
        snprintf(note, (size_t)note_size, "%s", saved);
        return 0;
    }
    snprintf(note, (size_t)note_size, "%s", f ? "It could not be saved" : "There is no picture yet");
    return -1;
}

/* Stops the film, shows the menu over `frame` (the screen as it is; NULL:
 * black) and starts the film again. Returns how long that took, in
 * microseconds: the clocks stood still meanwhile. */
/* Keep one clean paused frame. Redraw the control row only on input. */
/* Render thread only. Keep about six minutes of recently displayed frames.
 * Never open another decoder or seek during D-pad navigation. */
#define SHOTS 36
static struct { double time; uint32_t pixels[90][160]; } shots[SHOTS];
static int shot_count, shot_head;
static double scrub_target;
static void remember_frame(const uint32_t *fb,int w,int h,double t)
{
    if (!(t>=0) || w<160 || h<90) return;
    if (shot_count && fabs(t-shots[(shot_head+SHOTS-1)%SHOTS].time)<9.95) return;
    shots[shot_head].time=t;
    for(int y=0;y<90;y++) {
        const uint32_t *row=fb+(size_t)(y*h/90)*w;
        for(int x=0;x<160;x++) shots[shot_head].pixels[y][x]=row[x*w/160];
    }
    shot_head=(shot_head+1)%SHOTS;
    if (shot_count<SHOTS) shot_count++;
}
static void preview_frame(uint32_t *fb,int w,int h,double t)
{
    double nearest=5.1;
    int pick=-1;
    for(int i=0;i<shot_count;i++) {
        double d=fabs(t-shots[i].time);
        if (d<nearest) { nearest=d; pick=i; }
    }
    if (pick<0 || w<320 || h<240) return;
    /* Omit black transitions and keep the preview inside the seek strip. */
    int visible=0;
    for (int y=0;y<90;y+=3) for (int x=0;x<160;x+=4) {
        uint32_t p=shots[pick].pixels[y][x];
        if ((p&255)>28 || ((p>>8)&255)>28 || ((p>>16)&255)>28) visible++;
    }
    if (visible<60) return;
    int r=ui_ref(w,h), width=ov(128,r), height=ov(72,r);
    int left=w-ov(96,r)-width, top=h-ov(179,r);
    if (left<0 || top<0 || top+height>h) return;
    for (int y=0;y<height;y++) {
        uint32_t *row=fb+(size_t)(top+y)*w+left;
        for (int x=0;x<width;x++) row[x]=shots[pick].pixels[y*90/height][x*160/width];
    }
}

static int timeline_pick(int W,int H,const uint32_t *pixels,
                         const char *title,double position,double duration,int selected)
{
    unsigned prev=plat_pad();
    int dirty=1, scrub=0;
    double cursor=position;
    while (!plat_leave()) {
        if (plat_width()!=W || plat_height()!=H) return 0;
        if (dirty) {
            uint32_t *fb=plat_backbuffer();
            memcpy(fb,pixels,(size_t)W*H*sizeof(*fb));
            draw_overlay(fb,W,H,scrub?cursor:position,duration,
                         scrub?"Seek    /    Left or Right  10 s     Cross  Confirm     Circle  Cancel":title,
                         scrub?-2:selected,255);
            if (scrub) preview_frame(fb,W,H,cursor);
            plat_flip();
            dirty=0;
        }
        plat_sleep_us(10000);
        unsigned pad=plat_pad(), key=pad & ~prev;
        prev=pad;
        if (scrub) {
            if (!key) continue;
            if (key & (PAD_CIRCLE|PAD_DOWN)) scrub=0;
            else if (key & PAD_CROSS) { scrub_target=cursor; return 0; }
            else if (key & (PAD_LEFT|PAD_RIGHT)) {
                cursor+=(key&PAD_RIGHT)?10:-10;
                if (cursor>duration-5) cursor=duration-5;
                if (cursor<0) cursor=0;
            }
            dirty=1;
            continue;
        }
        if ((key & PAD_UP) && duration>0 && position>=0) {
            cursor=position; scrub=dirty=1; continue;
        }
        if (key & PAD_CIRCLE) return 0;
        if (key & PAD_CROSS) return selected;
        if (key & PAD_OPTIONS) return 1;
        if (key & PAD_SQUARE) return 2;
        if (key & (PAD_LEFT|PAD_RIGHT)) {
            int count=has_next?7:6;
            selected=(selected+((key&PAD_RIGHT)?1:count-1))%count;
            dirty=1;
        }
    }
    return 0;
}

static uint64_t pause_menu(PauseMenu *m, const uint32_t *frame, double duration)
{
    enum { CONTINUE, SUBTITLES, AUDIO, SIZE, HEIGHT, SUB_SYNC, AUDIO_SYNC, INFO, PICTURE_MODE, FIT_WINDOW, REPEAT, REWIND, HELP, EXIT, MAIN_COUNT };
    static const char *const PICTURE[] = { "Fit: the whole picture", "Fill: no borders, edges cut off",
                                           "Stretch: no borders, shape changed" };
    int W = plat_width(), H = plat_height(), sel = 0;
    uint64_t t0 = plat_time_us();
    uint32_t *still = malloc((size_t)W * H * sizeof(*still));
    const Still behind = { still, W, H };       /* the window may change size while the menu is open */
    char labels[MAX_TRACKS + 2][160];
    const char *items[MAX_TRACKS + 2];
    const int back_to_top = (g_setup.menu & PLAYER_MENU_CONTINUE) != 0;

    /* The lines this program has, in their order. */
    int line[MAIN_COUNT], lines = 0;
    if (g_setup.menu & PLAYER_MENU_CONTINUE)   line[lines++] = CONTINUE;
    line[lines++] = SUBTITLES;
    line[lines++] = AUDIO;
    line[lines++] = PICTURE_MODE;
    line[lines++] = SIZE;
    line[lines++] = HEIGHT;
    line[lines++] = SUB_SYNC;
    line[lines++] = AUDIO_SYNC;
    line[lines++] = INFO;
    if (g_setup.menu & PLAYER_MENU_FIT_WINDOW) line[lines++] = FIT_WINDOW;
    line[lines++] = REPEAT;
    if (g_setup.menu & PLAYER_MENU_REWIND)     line[lines++] = REWIND;
    if (g_setup.help_count > 0)                line[lines++] = HELP;
    if (g_setup.menu & PLAYER_MENU_EXIT)       line[lines++] = EXIT;

    m->audio_pick = -1;
    m->rewind = m->leave = 0;
    if (!still)
        return 0;
    if (frame) {
        memcpy(still, frame, (size_t)W * H * sizeof(*still));
        ui_dim(still, W, H, 0, 0, W, H, 38);
    } else {
        for (size_t i = 0; i < (size_t)W * H; i++)
            still[i] = 0xFF000000u;
    }

    pthread_mutex_lock(&P.lock);
    P.paused = 1;
    pthread_cond_broadcast(&P.cond);
    pthread_mutex_unlock(&P.lock);

    char title[320];
    video_title(m->shot_name,title,sizeof(title));
    int control=0;
    for (;;) {
        char track[160]="";
        int sub=*m->sub_sel;
        if (sub>=m->have_ext) track_name(m->sub_tracks[sub-m->have_ext],track,sizeof(track));
        snprintf(cc_status,sizeof(cc_status),"CC  %.67s",sub<0?"Off":sub<m->have_ext?"File":track);
        int stream=m->audio_pick>=0?m->audio_pick:m->audio_now;
        if (stream>=0) track_name(stream,track,sizeof(track));
        snprintf(audio_status,sizeof(audio_status),"Audio  %.66s",stream<0?"Off":track);
        control=timeline_pick(W,H,still,title,m->shot_pos,duration,control);
        if (!control || plat_leave()) break;
        if (control>=5) { want_next=has_next && control==5; m->leave=1; break; }
        if (control==3) {
            int choice=menu_pick(&behind,"Speed (changes pitch)",speeds,4,(speed-75)/25);
            if (choice>=0 && rates[choice]!=speed) {
                pthread_mutex_lock(&P.lock);
                speed=rates[choice];
                pthread_mutex_unlock(&P.lock);
                m->rate_changed=1;
                break;
            }
            continue;
        }
        const char *const names[MAIN_COUNT] = {
            [SIZE]="Text size", [HEIGHT]="Subtitle position", [SUB_SYNC]="Subtitle timing",
            [AUDIO_SYNC]="Audio timing", [INFO]="File info",
            [CONTINUE] = "Continue", [SUBTITLES] = "Subtitles", [AUDIO] = "Audio", [PICTURE_MODE] = "Picture",
            [FIT_WINDOW] = g_fit_window ? "Fit window: yes" : "Fit window: no",
            [REPEAT] = g_repeat ? "Repeat: yes" : "Repeat: no",
            [REWIND] = "Rewind", [HELP] = "Help", [EXIT] = "Exit" };
        const char *main_items[MAIN_COUNT];
        for (int i = 0; i < lines; i++)
            main_items[i] = names[line[i]];
        int n=0, cur=0, pick=0;
        if (control==4) {
            pick=menu_pick(&behind,"Settings",main_items,lines,sel);
            if (pick<0) continue;
        } else {
            int wanted=control==1 ? SUBTITLES : AUDIO;
            while (pick<lines && line[pick]!=wanted) pick++;
            if (pick==lines) continue;
        }

        if (plat_leave()) {                         /* the window was closed, or another video was chosen */
            m->leave = 1;
            break;
        }
        if (pick < 0 || line[pick] == CONTINUE)     /* circle, or Continue: on with the film */
            break;
        if (control==4) sel = pick;
        int what = line[pick], chosen = 0;
        if (what==SIZE || what==HEIGHT) {
            const char *const sizes[]={"Small","Medium","Large"};
            const char *const heights[]={"Default","Raised","High"};
            int *index=what==SIZE?&size_index:&height_index;
            int v=menu_pick(&behind,names[what],what==SIZE?sizes:heights,3,*index);
            if (v>=0) { *index=v; subfont_size(28+size_index*6); chosen=1; }
        } else if (what==SUB_SYNC || what==AUDIO_SYNC) {
            int *delay=what==SUB_SYNC?&sub_ms:&audio_ms;
            int unit=what==SUB_SYNC?200:50;
            for (int i=0;i<=20;i++) {
                snprintf(labels[i],sizeof(labels[i]),"%+d ms",(i-10)*unit);
                items[i]=labels[i];
            }
            int v=menu_pick(&behind,names[what],items,21,*delay/unit+10);
            if (v>=0) { *delay=(v-10)*unit; chosen=1; }
        } else if (what==INFO) {
            AVCodecParameters *video=P.fmt->streams[P.vidx]->codecpar;
            snprintf(labels[0],sizeof(labels[0]),"%d x %d   %s",video->width,video->height,avcodec_get_name(video->codec_id));
            const char *const details[]={labels[0],audio_status,cc_status,P.fmt->iformat->name};
            menu_pick(&behind,"File info",details,4,0);
        } else if (what == SUBTITLES) {
            snprintf(labels[n++], sizeof(labels[0]), "No subtitle");
            if (m->have_ext)
                snprintf(labels[n++], sizeof(labels[0]), "Subtitle file");
            for (int i = 0; i < m->n_subs; i++)
                track_name(m->sub_tracks[i], labels[n++], sizeof(labels[0]));
            for (int i = 0; i < n; i++)
                items[i] = labels[i];
            pick = menu_pick(&behind, "Subtitles", items, n, *m->sub_sel + 1);
            if (pick >= 0) {
                *m->sub_sel = pick - 1;
                chosen = 1;
            }
        } else if (what == AUDIO) {
            int now_stream = m->audio_pick >= 0 ? m->audio_pick : m->audio_now;
            for (int i = 0; i < m->n_audio; i++) {
                track_name(m->audio_tracks[i], labels[n], sizeof(labels[0]));
                if (m->audio_tracks[i] == now_stream)
                    cur = n;
                n++;
            }
            if (n == 0)
                snprintf(labels[n++], sizeof(labels[0]), "No audio in this file");
            for (int i = 0; i < n; i++)
                items[i] = labels[i];
            pick = menu_pick(&behind, "Audio", items, n, cur);
            if (pick >= 0) {
                if (m->n_audio > 0 && m->audio_now >= 0)
                    m->audio_pick = m->audio_tracks[pick] != m->audio_now ? m->audio_tracks[pick] : -1;
                chosen = 1;
            }
        } else if (what == PICTURE_MODE) {          /* the film shows it once it runs again */
            int at = 1 + g_picture;
            for (;;) {                              /* a shape is chosen and done; the others are done here */
                const char *const picture_items[6] = {
                    "Screenshot", PICTURE[0], PICTURE[1], PICTURE[2],
                    g_flip_h ? "Flip horizontally: yes" : "Flip horizontally: no",
                    g_flip_v ? "Flip vertically: yes" : "Flip vertically: no" };
                pick = menu_pick(&behind, "Picture", picture_items, 6, at);
                if (pick < 0)
                    break;
                at = pick;
                if (pick >= 1 && pick <= 3) {
                    g_picture = pick - 1;
                    chosen = 1;
                    break;
                }
                if (pick == 0) {                    /* the flips chosen here are in it already */
                    char said[1400], folder[80];
                    const char *left[2] = { "Not saved", "Folder" }, *right[2] = { said, folder };
                    int rows = 1;
                    if (take_shot(m->shot, m->shot_sar, m->shot_name, m->shot_pos, said, sizeof(said)) == 0) {
                        char *name = said;          /* the file's name and its folder, a line each */
                        for (char *c = said; *c; c++)
                            if (*c == '/' || *c == '\\')
                                name = c + 1;
                        size_t len = (size_t)(name - said), room = sizeof(folder) - 4;
                        const char *from = said + (len > room ? len - room : 0);
                        while (((unsigned char)*from & 0xC0) == 0x80)
                            from++;                 /* a long one loses its beginning, at a whole letter */
                        snprintf(folder, sizeof(folder), "%s%.*s", len > room ? "..." : "",
                                 (int)(name - from), from);
                        left[0] = "Saved as";
                        right[0] = name;
                        rows = 2;
                    }
                    menu_table(&behind, "Screenshot", left, right, rows);
                    if (plat_leave())
                        break;
                } else if (pick == 4) {
                    g_flip_h = !g_flip_h;
                } else {
                    g_flip_v = !g_flip_v;
                }
            }
        } else if (what == FIT_WINDOW) {            /* switched on: the window takes the video's size now */
            g_fit_window = !g_fit_window;
            settings_save();
            if (g_fit_window && m->own_w > 0)
                plat_fit_window(m->own_w, m->own_h);
        } else if (what == REPEAT) {
            g_repeat = !g_repeat;
            settings_save();
        } else if (what == REWIND) {                /* from the start, and on with the film */
            m->rewind = 1;
            break;
        } else if (what == HELP) {
            menu_table(&behind, "Help", g_setup.help_keys, g_setup.help_does, g_setup.help_count);
        } else {                                    /* Exit */
            m->leave = 1;
            break;
        }
        if (chosen) control=0;
        if (chosen && back_to_top)                  /* one more press of cross and the film goes on */
            sel = 0;
        if (plat_leave()) {
            m->leave = 1;
            break;
        }
    }
    free(still);

    uint64_t t1 = plat_time_us();
    pthread_mutex_lock(&P.lock);
    P.paused = 0;
    P.aclock_time = t1;                             /* the audio clock stood still meanwhile */
    pthread_cond_broadcast(&P.cond);
    pthread_mutex_unlock(&P.lock);
    return t1 - t0;
}

/* --- continuing where the last video was left ----------------------------- */

/* One file, one video: only the video played last is remembered. The first
 * line is the position in seconds, the second the video's location. */
static const char *resume_file(void)
{
    static char path[1100];
    snprintf(path, sizeof(path), "%sresume.txt", plat_data_dir());
    return path;
}

/* The position stored for this video, or 0 if it is not the one stored. */
static double resume_read(const char *name)
{
    char line[1100];
    double seconds = 0.0;
    FILE *f = plat_fopen(resume_file(), "r");

    if (!f)
        return 0.0;
    if (fgets(line, sizeof(line), f))
        seconds = atof(line);
    if (!fgets(line, sizeof(line), f))
        seconds = 0.0;
    fclose(f);
    line[strcspn(line, "\r\n")] = '\0';
    return strcmp(line, name) == 0 && seconds > 0.0 ? seconds : 0.0;
}

static void resume_write(const char *name, double seconds)
{
    FILE *f = plat_fopen(resume_file(), "w");

    if (!f)
        return;
    fprintf(f, "%.1f\n%s\n", seconds, name);
    fclose(f);
}

/* --- main entry --------------------------------------------------------- */

int player_run_from(const char *path, double max_seconds, double start_seconds, PlayerStats *stats)
{
    shot_count=shot_head=0;
    scrub_target=-1;
    speed=100; want_next=auto_next=0; sub_ms=audio_ms=0;
    pthread_t demux_t, video_t, audio_t;
    Scaler scaler = { 0 };
    PlayerStats st = { 0 };
    void *net = NULL;
    int rc;

    settings_load();
    memset(&P, 0, sizeof(P));
    P.pic_stream = -1;
    pthread_mutex_init(&P.lock, NULL);
    pthread_cond_init(&P.cond, NULL);
    av_log_set_callback(log_to_screen);

    if (stats)
        *stats = st;

    rc = open_input(path, &net);
    if (rc < 0) {
        osd_log("cannot open file: %s", av_err2str(rc));
        return -1;
    }
    osd_log("container: %s", P.fmt->iformat ? P.fmt->iformat->name : "?");
    rc = avformat_find_stream_info(P.fmt, NULL);
    if (rc < 0) {
        osd_log("cannot read stream info: %s", av_err2str(rc));
        close_input(net);
        return -1;
    }

    P.vidx = av_find_best_stream(P.fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (P.vidx >= 0 && (P.fmt->streams[P.vidx]->disposition & AV_DISPOSITION_ATTACHED_PIC))
        P.vidx = -1;                                /* only cover art */
    P.aidx = av_find_best_stream(P.fmt, AVMEDIA_TYPE_AUDIO, -1, P.vidx, NULL, 0);

    if (P.vidx < 0) {
        osd_log("no video stream in this file");
        close_input(net);
        return -1;
    }

    AVStream *vst = P.fmt->streams[P.vidx];

    /* A machine with fixed screen modes picks the one for this video now,
     * before anything of it is drawn; larger videos get more decoder threads. */
    int big = vst->codecpar->width > 1280 || vst->codecpar->height > 720;
    plat_video_size(vst->codecpar->width, vst->codecpar->height);

    P.vdec = open_decoder(vst, big ? g_setup.video_threads_hd : g_setup.video_threads);
    if (!P.vdec) {
        close_input(net);
        return -1;
    }
    const char *pix = av_get_pix_fmt_name(vst->codecpar->format);
    osd_log("video: %s via %s %dx%d %.3f fps %s", avcodec_get_name(vst->codecpar->codec_id),
            P.vdec->codec ? P.vdec->codec->name : "?",
            vst->codecpar->width, vst->codecpar->height, av_q2d(vst->avg_frame_rate),
            pix ? pix : "?");

    if (P.aidx >= 0) {
        AVStream *ast = P.fmt->streams[P.aidx];
        P.adec = open_decoder(ast, 1);
        if (P.adec) {
            AVDictionaryEntry *lang = av_dict_get(ast->metadata, "language", NULL, 0);
            osd_log("audio: %s %d Hz %d ch [%s]", avcodec_get_name(ast->codecpar->codec_id),
                    ast->codecpar->sample_rate, ast->codecpar->ch_layout.nb_channels,
                    lang ? lang->value : "?");
        } else {
            osd_log("playing without sound");
            P.aidx = -1;
        }
    } else {
        osd_log("no audio stream");
    }

    /* Ignore every stream we do not play, so the demuxer skips them cheaply. */
    for (unsigned i = 0; i < P.fmt->nb_streams; i++)
        if ((int)i != P.vidx && (int)i != P.aidx)
            P.fmt->streams[i]->discard = AVDISCARD_ALL;

    /* The tracks the user can switch between. Subtitles start switched off. */
    int audio_tracks[MAX_TRACKS], sub_tracks[MAX_TRACKS], n_audio = 0, n_subs = 0;
    for (unsigned i = 0; i < P.fmt->nb_streams; i++) {
        AVStream *t = P.fmt->streams[i];
        if (t->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && n_audio < MAX_TRACKS &&
            avcodec_find_decoder(t->codecpar->codec_id))
            audio_tracks[n_audio++] = (int)i;
        if (t->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE && n_subs < MAX_TRACKS && is_usable_subtitle(t))
            sub_tracks[n_subs++] = (int)i;
    }
    for (int i = 0; i < n_subs; i++) {
        AVStream *t = P.fmt->streams[sub_tracks[i]];
        AVCodecContext *dec = open_decoder(t, 1);
        if (dec) {
            t->discard = AVDISCARD_DEFAULT;
            P.sdec[P.n_sdec] = dec;
            P.sdec_stream[P.n_sdec++] = sub_tracks[i];
        }
    }
    osd_log("%d audio track(s), %d subtitle track(s)", n_audio, n_subs);
    P.aidx_want = P.aidx;

    /* A subtitle file beside the video comes first and is switched on:
     * whoever put it there wants it. The tracks inside the file follow. */
    ExtSub ext_sub;
    int have_ext = extsub_load(path, &ext_sub) == 0;
    int sub_total = n_subs + have_ext;
    int sub_sel = have_ext ? 0 : -1;                /* 0 = the file if there is one, then sub_tracks; -1 = off */

    /* The video that was left last time continues where it was; the start
     * and the last moments of a film are not worth going back to. */
    char resume_name[1100];
    if (is_remote(path))                            /* never with the password of a share */
        g_setup.files->display_name(path, resume_name, sizeof(resume_name));
    else
        snprintf(resume_name, sizeof(resume_name), "%s", path);
    double file_start = P.fmt->start_time != AV_NOPTS_VALUE ? (double)P.fmt->start_time / AV_TIME_BASE : 0.0;
    double file_length = P.fmt->duration > 0 ? (double)P.fmt->duration / AV_TIME_BASE : 0.0;
    double resume_at = max_seconds > 0 ? 0.0
                     : start_seconds >= 0.0 ? start_seconds : resume_read(resume_name);
    if (resume_at < RESUME_MARGIN || (file_length > 0 && resume_at > file_length - RESUME_MARGIN))
        resume_at = 0.0;
    if (resume_at > 0.0) {                          /* the demux thread starts with this jump */
        P.seek_target = file_start + resume_at;
        P.seek_from = P.seek_target + 1.0;          /* "backwards": land before the place, not after it */
        P.seek_req = 1;
        osd_log("continuing at %.0f s", resume_at);
    }

    pthread_create(&demux_t, NULL, demux_thread, NULL);
    pthread_create(&video_t, NULL, video_thread, NULL);
    if (P.aidx >= 0)
        pthread_create(&audio_t, NULL, audio_thread, NULL);

    /* --- display loop --- */
    static int show_stats;                          /* triangle toggles; kept between files */
    uint64_t wall_start = 0, last_stat = 0, pause_start = 0, bar_until = 0;
    float ctl_alpha = 0.0f, ctl_from = 0.0f;        /* control strip opacity, 100 ms in / 140 ms out */
    uint64_t ctl_start = 0;
    int ctl_target = 0;
    uint64_t startup_at = plat_time_us();           /* watchdog: must see a picture soon */
    double wall_base = NAN, last_diff = 0.0, convert_total = 0.0, convert_max = 0.0;
    double overlay_total = 0.0, overlay_max = 0.0, overlay_last = 0.0;
    int overlay_frames = 0;
    double origin = P.fmt->start_time != AV_NOPTS_VALUE ? (double)P.fmt->start_time / AV_TIME_BASE : NAN;
    double duration = P.fmt->duration > 0 ? (double)P.fmt->duration / AV_TIME_BASE : 0.0;
    double pos = NAN;                               /* last known position, stream time */
    double seek_goal = 0.0;
    int seeking = 0, shown_serial = -1;
    int consecutive_drops = 0, shown_this_sec = 0, fps_now = 0;
    char stat_line[160] = "";
    int failed = 0, paused = 0;
    unsigned pad_prev = plat_pad();                 /* ignore buttons still held from the menu */
    char note[300] = "", sub_text[900] = "";
    AVFrame *shown = NULL;                          /* the picture on screen, kept for a screenshot */

    uint64_t note_until = 0, repeat_at = 0, resume_saved = 0;
    int ended = 0;                                  /* played to the end, not stopped */
    int rewind = 0;                                 /* back to the start, asked for by Home or by "Repeat" */
    int restarts = 0;                               /* in a row without a picture: a video that cannot start again */
    int fitted = 0;                                 /* the window was given the video's size once */
    int hovering = 0;                               /* the pointer moved into the bottom strip and is still there */
    int borders_dirty = 0;                          /* frames whose black borders may hold old OSD pixels */

    if (resume_at > 0.0) {                          /* say so, and show where that is */
        char at[32];
        format_time(at, sizeof(at), resume_at);
        snprintf(note, sizeof(note), "Continuing from %s", at);
        note_until = plat_time_us() + 3000000;
        seeking = 1;
        seek_goal = file_start + resume_at;
    }
    unsigned overlay_sig = 0;                       /* what was drawn over the last picture */
    uint64_t menu_wanted = 0;                       /* when pause was requested; 0 = not */
    PauseMenu menu = { .sub_sel = &sub_sel, .have_ext = have_ext, .n_subs = n_subs, .n_audio = n_audio,
                       .sub_tracks = sub_tracks, .audio_tracks = audio_tracks, .audio_pick = -1,
                       .shot_sar = vst->sample_aspect_ratio, .shot_name = resume_name };

    for (;;) {
        QFrame qf = { 0 };
        int have, done, clean_end, serial_now, seek_pending;
        uint64_t now = plat_time_us();

        /* Buttons (the keys they stand for are in plat.h): circle pauses and
         * opens the menu, left/right and L1/R1 jump, up/down is the volume,
         * square and OPTIONS change tracks, triangle shows the diagnostics
         * line. Every button brings the overlay up for a few seconds. */
        unsigned pad = plat_pad();
        if (plat_leave())                           /* the window was closed or another video chosen: */
            break;                                  /* leave, remembering the place */

        pthread_mutex_lock(&P.lock);
        int verr = P.vdec_error;
        pthread_mutex_unlock(&P.lock);
        if (verr) {                                 /* do not keep playing sound over no picture */
            osd_log("stopping playback: video decoder failed (%s)", av_err2str(verr));
            failed = 1;
            break;
        }

        /* The mouse: a click on the position bar jumps to that place of
         * the video, a right click pauses and opens the menu. The overlay
         * is up while the pointer is in the bottom strip of the window,
         * from just above the position bar's place down to the edge: from
         * the moment it moves there until it moves away. Moving it
         * anywhere else leaves the picture alone. */
        int mouse_x = 0, mouse_y = 0, bar_x, bar_y, bar_w, bar_h;
        unsigned mouse = plat_mouse(&mouse_x, &mouse_y);
        double jump_to = NAN;
        if (scrub_target>=0) {
            jump_to=origin+scrub_target;
            scrub_target=-1;
        }
        overlay_bar(plat_width(), plat_height(), &bar_x, &bar_y, &bar_w, &bar_h);
        int on_bar = mouse_x >= bar_x && mouse_x < bar_x + bar_w &&
                     mouse_y >= bar_y - bar_h / 2 && mouse_y < bar_y + bar_h + bar_h / 2;
        int in_strip = mouse_x >= 0 && mouse_x < plat_width() &&
                       mouse_y >= bar_y - bar_h / 2 && mouse_y < plat_height();
        if (mouse & (MOUSE_MOVED | MOUSE_CLICKED)) {
            if (hovering && !in_strip)
                bar_until = 0;                      /* moved away: down at once */
            hovering = in_strip;
        }
        if (hovering && bar_until < now + 250000)
            bar_until = now + 250000;               /* stays up as long as the pointer is there */
        if ((mouse & MOUSE_RIGHT) && !menu_wanted)
            menu_wanted = now;                      /* opens over the next picture */
        if ((mouse & MOUSE_CLICKED) && on_bar && duration > 0 && !isnan(origin))
            jump_to = origin + duration * (mouse_x - bar_x) / bar_w;
        unsigned pressed = pad & ~pad_prev;
        double step = 0.0;
        const unsigned repeating = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT;

        if (pressed & repeating) {                  /* holding an arrow repeats it */
            repeat_at = now + 400000;
        } else if ((pad & repeating) && now >= repeat_at) {
            pressed |= pad & repeating;
            repeat_at = now + ((pad & (PAD_LEFT | PAD_RIGHT)) ? 250000 : 80000);
        }
        pad_prev = pad;

        if (pressed & PAD_CIRCLE)
            bar_until = now < bar_until ? 0 : now + 3000000;
        if ((pressed & PAD_CROSS) && !menu_wanted)
            menu_wanted = now;                      /* opens over the next picture */
        if (pressed & PAD_TRIANGLE)
            show_stats = !show_stats;
        if (pressed & (PAD_FLIP_H | PAD_FLIP_V)) {  /* the picture in a mirror, or upside down */
            if (pressed & PAD_FLIP_H) g_flip_h = !g_flip_h;
            if (pressed & PAD_FLIP_V) g_flip_v = !g_flip_v;
            snprintf(note, sizeof(note), "Flipped: %s", g_flip_h && g_flip_v ? "horizontally and vertically"
                     : g_flip_h ? "horizontally" : g_flip_v ? "vertically" : "no");
            note_until = now + 1500000;
        }
        if (pressed & PAD_SHOT) {                   /* the picture on screen, as a file */
            char said[1400];
            const char *name = said;                /* the folder is always the same one: the name is enough */
            take_shot(shown, vst->sample_aspect_ratio, resume_name, pos - file_start, said, sizeof(said));
            for (const char *c = said; *c; c++)
                if (*c == '/' || *c == '\\')
                    name = c + 1;
            snprintf(note, sizeof(note), "Screenshot: %.250s", name);
            note_until = now + 3000000;
        }

        /* Square: next sound track. It takes effect through a seek to where we are. */
        int audio_switch = -1;
        if ((pressed & PAD_SQUARE) && !isnan(pos)) {
            int cur = 0;
            pthread_mutex_lock(&P.lock);
            for (int i = 0; i < n_audio; i++)
                if (audio_tracks[i] == P.aidx_want)
                    cur = i;
            pthread_mutex_unlock(&P.lock);
            if (n_audio > 1 && P.aidx >= 0) {
                cur = (cur + 1) % n_audio;
                audio_switch = audio_tracks[cur];
            }
        }
        if (menu.audio_pick >= 0) {                 /* chosen in the pause menu */
            audio_switch = menu.audio_pick;
            menu.audio_pick = -1;
        }
        if (audio_switch >= 0) {                    /* one compact label, replaced in place */
            char tn[140];
            track_name(audio_switch, tn, sizeof(tn));
            snprintf(note, sizeof(note), "Audio " OV_MDOT " %.150s", tn);
            note_until = now + 1500000;
        }

        /* OPTIONS: next subtitle track, then off. */
        if (pressed & PAD_OPTIONS) {
            sub_sel = sub_sel + 1 < sub_total ? sub_sel + 1 : -1;
            if (sub_sel < 0) {
                snprintf(note, sizeof(note), "Subtitles " OV_MDOT " Off");
            } else if (have_ext && sub_sel == 0) {
                snprintf(note, sizeof(note), "Subtitles " OV_MDOT " Subtitle file");
            } else {
                int si = sub_sel - have_ext;
                if (si >= 0 && si < n_subs) {
                    char tn[140];
                    track_name(sub_tracks[si], tn, sizeof(tn));
                    snprintf(note, sizeof(note), "Subtitles " OV_MDOT " %.130s", tn);
                } else {
                    snprintf(note, sizeof(note), "Subtitles " OV_MDOT " Off");
                }
            }
            note_until = now + 1500000;
        }
        if (pressed & PAD_RIGHT) step += 10.0;
        if (pressed & PAD_LEFT)  step -= 10.0;
        const int louder = (pressed & PAD_UP) || (mouse & MOUSE_WHEEL_UP);
        if (louder || (pressed & PAD_DOWN) || (mouse & MOUSE_WHEEL_DOWN)) {
            g_volume += louder ? 5 : -5;            /* volume; above 100% boosts quiet films */
            if (g_volume > 200) g_volume = 200;
            if (g_volume < 0)   g_volume = 0;
            snprintf(note, sizeof(note), "Volume %d%%", g_volume);
            note_until = now + 1500000;
        }
        if (pressed & PAD_R1)    step += 600.0;
        if (pressed & PAD_L1)    step -= 600.0;
        if (menu.rewind) {                          /* chosen in the pause menu */
            rewind = 1;
            menu.rewind = 0;
        }
        int from_start = rewind || (pressed & PAD_HOME);
        rewind = 0;
        if (from_start) {
            step = 0.0;
            jump_to = origin;
        }

        /* No picture arrives (the end of the file, a slow disk or share): the menu
         * does not wait for one for ever. */
        if (menu_wanted && now - menu_wanted > 700000) {
            menu_wanted = 0;
            menu.audio_now = P.aidx_want;
            menu.shot = shown;
            menu.shot_pos = pos - file_start;
            wall_start += pause_menu(&menu, NULL, duration);
            if (menu.leave)
                break;
            pad_prev = plat_pad();
            plat_mouse(&mouse_x, &mouse_y);         /* the clicks in the menu were the menu's */
            hovering = 0;
            scaler.clear_pending = 2;
            continue;
        }

        /* A picture subtitle track was chosen or left: tell the demux thread,
         * and read the file again from here so its lines are there at once. */
        int pic_want = sub_sel >= have_ext &&
                       !is_text_codec(P.fmt->streams[sub_tracks[sub_sel - have_ext]]->codecpar->codec_id)
                     ? sub_tracks[sub_sel - have_ext] : -1;
        int pic_switch = 0;
        if (pic_want != P.pic_stream && !isnan(pos)) {
            pthread_mutex_lock(&P.lock);
            P.pic_stream = pic_want;
            pthread_mutex_unlock(&P.lock);
            pic_switch = pic_want >= 0;
        }

        int rate_change=menu.rate_changed;
        menu.rate_changed=0;
        int toggle_pause = 0;
        if ((step != 0.0 || !isnan(jump_to) || audio_switch >= 0 || pic_switch || rate_change) && !isnan(pos)) {
            double base = seeking ? seek_goal : pos;
            double target = isnan(jump_to) ? base + step : jump_to;
            if (duration > 0 && target > origin + duration - 5.0)
                target = origin + duration - 5.0;
            if (target < origin)
                target = origin;

            if (fabs(target - base) > 0.5 || from_start || audio_switch >= 0 || pic_switch || rate_change) {   /* not already at that end of the file */
                pthread_mutex_lock(&P.lock);
                P.seek_target = target;
                P.seek_from = base;
                P.seek_req = 1;
                if (audio_switch >= 0)
                    P.aidx_want = audio_switch;
                pthread_cond_broadcast(&P.cond);
                pthread_mutex_unlock(&P.lock);
                seeking = 1;
                seek_goal = target;
            }
            if (step != 0.0 || !isnan(jump_to) || from_start)
                bar_until = now + 3000000;
            if (paused)
                toggle_pause = 1;                   /* jumping continues playback */
        }
        if (toggle_pause) {
            paused = !paused;
            pthread_mutex_lock(&P.lock);
            P.paused = paused;
            if (!paused)
                P.aclock_time = now;                /* the audio clock stood still meanwhile */
            pthread_cond_broadcast(&P.cond);
            pthread_mutex_unlock(&P.lock);
            if (paused)
                pause_start = now;
            else
                wall_start += now - pause_start;
        }
        if (paused) {
            plat_sleep_us(20000);
            continue;
        }

        pthread_mutex_lock(&P.lock);
        have = P.fq_n > 0;
        if (have)
            qf = P.fq[P.fq_head];
        serial_now = P.serial;
        seek_pending = P.seek_req;
        clean_end = P.clean_eof;
        done = P.vdec_eof && P.fq_n == 0 && !P.seek_req;
        pthread_mutex_unlock(&P.lock);

        if (!have) {
            if (done && st.frames_shown == 0) {
                osd_log("video decoder produced no picture - stopping");
                failed = 1;
                break;
            }
            if (done && g_repeat && !isnan(pos) && restarts < 3) {     /* "Repeat": once more from the start */
                rewind = 1;
                restarts++;
                continue;
            }
            if (done) {
                ended = 1;
                if (has_next && clean_end && !g_repeat && !failed && !plat_leave()) want_next=auto_next=1;
                break;
            }
            if (st.frames_shown == 0 && now - startup_at > 15000000) {
                osd_log("video decoder produced no picture in 15 s - stopping");
                failed = 1;
                break;
            }
            plat_sleep_us(2000);
            continue;
        }

        int stale = qf.serial != serial_now;        /* decoded before the last seek */
        if (!stale && qf.serial != shown_serial) {  /* first picture, or first after a seek */
            shown_serial = qf.serial;
            wall_base = qf.pts;
            wall_start = now;
            consecutive_drops = 0;
            if (isnan(origin))
                origin = qf.pts;
            if (isnan(pos))
                pos = qf.pts;
            if (!seek_pending)
                seeking = 0;
        }

        double clock = NAN, diff = 0.0;
        if (!stale) {
            clock = master_clock(wall_start, wall_base);
            if (isnan(clock)) {                     /* audio has not (re)started yet */
                plat_sleep_us(2000);
                continue;
            }
            pos = clock;
            if (max_seconds > 0 && clock - origin > max_seconds)
                break;

            diff = qf.pts - clock;                  /* > 0: frame is early */
            if (diff > 0.008) {
                double wait = diff - 0.004;
                plat_sleep_us(wait > 0.010 ? 10000 : (unsigned)(wait * 1e6));
                continue;
            }
        }

        /* Take the frame out of the queue. */
        pthread_mutex_lock(&P.lock);
        P.fq_head = (P.fq_head + 1) % FRAMEQ_CAP;
        P.fq_n--;
        int more = P.fq_n > 0;
        pthread_cond_broadcast(&P.cond);
        pthread_mutex_unlock(&P.lock);

        if (stale) {
            av_frame_free(&qf.frame);
            continue;
        }

        /* Far behind: skip showing it so the picture can catch up. */
        if (diff < -LATE_DROP && more && consecutive_drops < 10) {
            consecutive_drops++;
            st.frames_dropped++;
            av_frame_free(&qf.frame);
            continue;
        }
        consecutive_drops = 0;

        AVFrame *f = qf.frame;
        if (!scaler.sws || f->width != scaler.src_w || f->height != scaler.src_h ||
            f->format != scaler.src_fmt || scaler.mode != g_picture ||
            scaler.scr_w != plat_width() || scaler.scr_h != plat_height()) {    /* also: the window was resized */
            if (scaler_setup(&scaler, f, vst->sample_aspect_ratio) < 0) {
                av_frame_free(&qf.frame);
                failed = 1;
                break;
            }
            osd_log("picture: %dx%d %s -> %dx%d on %dx%d", f->width, f->height,
                    av_get_pix_fmt_name(f->format), scaler.dst_w, scaler.dst_h,
                    plat_width(), plat_height());
            menu.own_w = scaler.own_w;
            menu.own_h = scaler.own_h;
            if (g_fit_window && !fitted)            /* "Fit window": once per video; after that the window is the user's */
                plat_fit_window(scaler.own_w, scaler.own_h);
            fitted = 1;
        }
        restarts = 0;

        /* Subtitle lines that belong to this moment. */
        sub_text[0] = '\0';
        if (have_ext && sub_sel == 0) {             /* the file counts from the start of the video */
            double t = clock - sub_ms/1000.0 - (isnan(origin) ? 0.0 : origin);
            for (int k = 0; k < ext_sub.count; k++) {
                const ExtCue *cue = &ext_sub.cues[k];
                if (t >= cue->start && t < cue->end &&
                    strlen(sub_text) + strlen(cue->text) + 2 < sizeof(sub_text)) {
                    if (sub_text[0])
                        strcat(sub_text, "\n");
                    strcat(sub_text, cue->text);
                }
            }
        }
        pthread_mutex_lock(&P.lock);
        for (int k = 0; k < CUE_CAP; k++) {
            const Cue *cue = &P.cues[(P.cue_next + k) % CUE_CAP];       /* oldest first */
            if (sub_sel >= have_ext && cue->stream == sub_tracks[sub_sel - have_ext] &&
                cue->text[0] && clock-sub_ms/1000.0 >= cue->start && clock-sub_ms/1000.0 < cue->end &&
                strlen(sub_text) + strlen(cue->text) + 2 < sizeof(sub_text)) {
                if (sub_text[0])
                    strcat(sub_text, "\n");
                strcat(sub_text, cue->text);
            }
        }
        pthread_mutex_unlock(&P.lock);

        /* Control strip opacity: 100 ms in, 140 ms out, cubic ease-out from
         * the current value; zero duration under reduced motion. */
        int note_on = now < note_until && note[0] != '\0';
        int bar_target = now < bar_until;
        if (bar_target != ctl_target) {
            ctl_from = ctl_alpha;
            ctl_target = bar_target;
            ctl_start = now;
        }
        int reduced = overlay_reduced_motion();
        float cu = reduced ? 1.0f : (float)(now - ctl_start) / (ctl_target ? 100000.0f : 140000.0f);
        if (cu < 0.0f) cu = 0.0f;
        if (cu > 1.0f) cu = 1.0f;
        float ce = 1.0f - (1.0f - cu) * (1.0f - cu) * (1.0f - cu);
        ctl_alpha = ctl_target ? ctl_from + (1.0f - ctl_from) * ce : ctl_from * (1.0f - ce);
        if (cu >= 1.0f)
            ctl_alpha = ctl_target ? 1.0f : 0.0f;
        int bar_on = ctl_alpha > 0.002f;
        int bar_visible = bar_target || bar_on;

        /* Things drawn over the picture may reach into the black borders,
         * where no new picture would cover them: wipe when they change. */
        unsigned sig = (unsigned)bar_visible | (unsigned)note_on << 1 | (unsigned)show_stats << 2;
        for (const char *c = note_on ? note : ""; *c; c++)
            sig = sig * 31 + (unsigned char)*c;
        for (const char *c = sub_text; *c; c++)
            sig = sig * 31 + (unsigned char)*c;
        sig = sig * 31 + (unsigned)(sub_sel + 1) * 64 + (unsigned)P.aidx_want;
        sig = sig * 31 + (unsigned)(ctl_alpha * 255.0f + 0.5f);
        sig = sig * 31 + draw_pics(NULL, plat_width(), plat_height(), clock-sub_ms/1000.0, plat_height(),
                                   scaler.aspect, scaler.src_w, scaler.src_h);
        if (sig != overlay_sig || menu_wanted) {
            overlay_sig = sig;
            if (menu_wanted)
                scaler.clear_pending = 2;           /* the pause menu is about to cover both buffers */
            else
                borders_dirty = 2;                  /* only old overlay pixels in black borders need wiping */
        }

        uint32_t *fb = plat_backbuffer();
        int W = plat_width(), H = plat_height();
        if (scaler.clear_pending > 0) {
            for (size_t i = 0; i < (size_t)W * H; i++)
                fb[i] = 0xFF000000u;
            scaler.clear_pending--;
            borders_dirty = 0;
        } else if (borders_dirty > 0) {
            clear_outside_picture(fb, W, H, 0, 0, W, H, &scaler);
            borders_dirty--;
        }
        if (bar_visible)                            /* black under the translucent strip, outside the picture */
            clear_outside_picture(fb, W, H, 0, 0, W, H, &scaler);

        uint64_t t0 = plat_time_us();
        uint8_t *dst[4] = { (uint8_t *)(fb + (size_t)scaler.dst_y * W + scaler.dst_x), NULL, NULL, NULL };
        int dst_stride[4] = { W * 4, 0, 0, 0 };
        const uint8_t *src[4] = { f->data[0], f->data[1], f->data[2], f->data[3] };
        if (scaler.crop_x || scaler.crop_y) {       /* start each plane at the corner of the part shown */
            const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(f->format);
            for (int c = 0; desc && c < desc->nb_components; c++) {
                int pl = desc->comp[c].plane, chroma = pl == 1 || pl == 2;
                if (desc->comp[c].offset == 0 && f->data[pl])
                    src[pl] = f->data[pl]
                            + (size_t)(scaler.crop_y >> (chroma ? desc->log2_chroma_h : 0)) * f->linesize[pl]
                            + (size_t)(scaler.crop_x >> (chroma ? desc->log2_chroma_w : 0)) * desc->comp[c].step;
            }
        }
        sws_scale(scaler.sws, src, f->linesize, 0, scaler.crop_h, dst, dst_stride);
        if (g_flip_h || g_flip_v)                   /* before anything is drawn over the picture */
            flip_picture(fb, W, scaler.dst_x, scaler.dst_y, scaler.dst_w, scaler.dst_h, g_flip_h, g_flip_v);
        double conv_ms = (double)(plat_time_us() - t0) / 1000.0;
        convert_total += conv_ms;
        if (conv_ms > convert_max)
            convert_max = conv_ms;
        av_frame_free(&shown);
        shown = qf.frame;
        qf.frame = NULL;

        st.frames_shown++;
        shown_this_sec++;
        last_diff = diff;
        if (st.frames_shown > 48 && fabs(diff) * 1000.0 > st.max_abs_av_diff_ms)
            st.max_abs_av_diff_ms = fabs(diff) * 1000.0;

        if (!seeking) remember_frame(fb,W,H,qf.pts-file_start);
        /* Diagnostics line, refreshed once a second. */
        if (now - last_stat >= 1000000) {
            fps_now = shown_this_sec;
            shown_this_sec = 0;
            last_stat = now;
            int secs = (int)(clock - origin);
            snprintf(stat_line, sizeof(stat_line),
                     " %02d:%02d:%02d  %d fps  dropped %d  convert %.1f ms  overlay %.1f ms  a/v %+.0f ms ",
                     secs / 3600, secs / 60 % 60, secs % 60, fps_now, st.frames_dropped,
                     conv_ms, overlay_last, last_diff * 1000.0);
        }
        int floor_y = (menu_wanted || bar_visible) ? H-overlay_height(W,H)-H/60 : H;
        int text_bottom = (floor_y < H ? floor_y : H-H/20) - height_index*H/20;
        if (height_index) floor_y=text_bottom;
        if (menu_wanted) {
            menu_wanted = 0;
            if (sub_text[0])
                subfont_draw(fb,W,H,sub_text,text_bottom);
            draw_pics(fb,W,H,clock-sub_ms/1000.0,floor_y,scaler.aspect,scaler.src_w,scaler.src_h);
            menu.audio_now = P.aidx_want;
            menu.shot = shown;
            menu.shot_pos = pos - file_start;
            wall_start += pause_menu(&menu, fb, duration);
            if (menu.leave)
                break;
            pad_prev = plat_pad();
            plat_mouse(&mouse_x, &mouse_y);         /* the clicks in the menu were the menu's */
            hovering = 0;
            bar_until = 0;
            ctl_alpha = ctl_from = 0.0f;
            ctl_target = 0;
            scaler.clear_pending = 2;
            overlay_sig = ~0u;
            continue;
        }

        draw_pics(fb,W,H,clock-sub_ms/1000.0,floor_y,scaler.aspect,scaler.src_w,scaler.src_h);
        double overlay_ms = 0.0;
        if (bar_on) {
            char title[320];
            video_title(resume_name, title, sizeof(title));
            uint64_t ov0 = plat_time_us();
            draw_overlay(fb, W, H, (seeking ? seek_goal : clock) - origin, duration, title, -1,
                         (int)(ctl_alpha * 255.0f + 0.5f));
            overlay_ms = (double)(plat_time_us() - ov0) / 1000.0;
            overlay_total += overlay_ms;
            if (overlay_ms > overlay_max)
                overlay_max = overlay_ms;
            overlay_frames++;
        }
        overlay_last = overlay_ms;
        if (show_stats)
            osd_text(fb, W, H, W / 20, H / 20, stat_line, 0xFFFFFFFFu, 0xFF000000u);
        if (note_on)
            draw_flash(fb, W, H, note);
        if (sub_text[0])
            subfont_draw(fb, W, H, sub_text, text_bottom);

        plat_flip();
        st.seconds_played = clock - origin;

        if (now - resume_saved > 15000000 && !isnan(pos) && max_seconds <= 0) {    /* also survives a closed application */
            resume_saved = now;
            resume_write(resume_name, pos - file_start);
        }
    }

    double final_at = isnan(pos) ? st.seconds_played : (seeking ? seek_goal : pos) - file_start;
    if (final_at < 0.0)
        final_at = 0.0;
    if (file_length > 0.0 && final_at > file_length)
        final_at = file_length;
    st.duration_seconds = file_length;
    st.final_position = final_at;
    st.reached_end = ended || (file_length > 0.0 && final_at > file_length - RESUME_MARGIN);

    if (max_seconds <= 0 && !failed) {
        double at = final_at;
        if (st.reached_end)
            at = 0.0;                               /* seen to the end: next time from the start */
        resume_write(resume_name, at);
    }

    /* --- shutdown --- */
    pthread_mutex_lock(&P.lock);
    P.quit = 1;
    pthread_cond_broadcast(&P.cond);
    pthread_mutex_unlock(&P.lock);

    pthread_join(demux_t, NULL);
    pthread_join(video_t, NULL);
    if (P.aidx >= 0)
        pthread_join(audio_t, NULL);

    while (P.fq_n > 0) {
        av_frame_free(&P.fq[P.fq_head].frame);
        P.fq_head = (P.fq_head + 1) % FRAMEQ_CAP;
        P.fq_n--;
    }
    av_frame_free(&shown);
    pktq_clear(&P.vq);
    pktq_clear(&P.aq);
    sws_freeContext(scaler.sws);
    avcodec_free_context(&P.vdec);
    avcodec_free_context(&P.adec);
    for (int k = 0; k < P.n_sdec; k++)
        avcodec_free_context(&P.sdec[k]);
    pics_clear();
    if (have_ext)
        extsub_free(&ext_sub);
    close_input(net);
    pthread_mutex_destroy(&P.lock);
    pthread_cond_destroy(&P.cond);

    if (st.frames_shown > 0)
        st.avg_convert_ms = convert_total / st.frames_shown;
    st.max_convert_ms = convert_max;
    if (overlay_frames > 0) {
        st.avg_overlay_ms = overlay_total / overlay_frames;
        st.max_overlay_ms = overlay_max;
    }
    if (stats)
        *stats = st;
    return failed ? -1 : 0;
}

int player_run(const char *path, double max_seconds, PlayerStats *stats)
{
    return player_run_from(path, max_seconds, -1.0, stats);
}
