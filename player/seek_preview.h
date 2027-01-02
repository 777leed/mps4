/* The paused player owns this worker. It opens a separate local file handle,
 * so browsing never advances playback or invalidates audio/subtitle queues. */
enum { PRE_W=640, PRE_H=360 };
typedef struct {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    const char *path;
    int stream, stop, valid;
    unsigned request, ready;
    double target;
    uint32_t pixels[PRE_W*PRE_H];
} SeekPreview;

static int preview_stale(SeekPreview *p,unsigned id)
{
    pthread_mutex_lock(&p->lock);
    int stale=p->stop || p->request!=id;
    pthread_mutex_unlock(&p->lock);
    return stale;
}

static int preview_decode(SeekPreview *p,unsigned id,double target,
                          AVFormatContext *fmt,AVCodecContext *dec,AVPacket *pkt,
                          AVFrame *frame,uint32_t *out)
{
    AVStream *st=fmt->streams[p->stream];
    int64_t start=fmt->start_time==AV_NOPTS_VALUE?0:fmt->start_time;
    int64_t ts=av_rescale_q(start+(int64_t)(target*AV_TIME_BASE),AV_TIME_BASE_Q,st->time_base);
    if (av_seek_frame(fmt,p->stream,ts,AVSEEK_FLAG_BACKWARD)<0) return 0;
    avcodec_flush_buffers(dec);
    int draining=0;
    /* Decode forward from the preceding keyframe. Check the generation
     * between packets and frames so rapid inputs discard obsolete work. */
    while (!preview_stale(p,id)) {
        int rc=avcodec_receive_frame(dec,frame);
        if (rc==AVERROR(EAGAIN)) {
            if (draining) return 0;
            rc=av_read_frame(fmt,pkt);
            if (rc==AVERROR_EOF) {
                draining=1;
                rc=avcodec_send_packet(dec,NULL);
            } else if (rc<0) return 0;
            else {
                if (pkt->stream_index==p->stream) rc=avcodec_send_packet(dec,pkt);
                av_packet_unref(pkt);
            }
            if (rc<0 && rc!=AVERROR_INVALIDDATA) return 0;
            continue;
        }
        if (rc<0) return 0;
        int64_t pts=frame->best_effort_timestamp;
        if (pts!=AV_NOPTS_VALUE && pts<ts) { av_frame_unref(frame); continue; }
        if (frame->width<=0 || frame->height<=0) return 0;
        AVRational sar=av_guess_sample_aspect_ratio(fmt,st,frame);
        double ratio=(double)frame->width/frame->height;
        if (sar.num>0 && sar.den>0) ratio*=av_q2d(sar);
        int w=PRE_W,h=PRE_H;
        if (ratio>(double)w/h) h=(int)(w/ratio+0.5);
        else w=(int)(h*ratio+0.5);
        if (w<2 || h<2) return 0;
        struct SwsContext *scale=sws_getContext(frame->width,frame->height,frame->format,
                         w,h,AV_PIX_FMT_BGRA,SWS_FAST_BILINEAR,NULL,NULL,NULL);
        if (!scale) return 0;
        for (int i=0;i<PRE_W*PRE_H;i++) out[i]=0xff000000u;
        uint8_t *dst[4]={(uint8_t *)(out+(PRE_H-h)/2*PRE_W+(PRE_W-w)/2)};
        int stride[4]={PRE_W*4};
        int rows=sws_scale(scale,(const uint8_t *const *)frame->data,frame->linesize,
                           0,frame->height,dst,stride);
        sws_freeContext(scale);
        av_frame_unref(frame);
        return rows==h;
    }
    return 0;
}

static void *preview_worker(void *arg)
{
    SeekPreview *p=arg;
    AVFormatContext *fmt=NULL;
    AVCodecContext *dec=NULL;
    AVPacket *pkt=av_packet_alloc();
    AVFrame *frame=av_frame_alloc();
    uint32_t *out=av_malloc(sizeof(p->pixels)+64);
    void *input=NULL;
    if (out && pkt && frame && open_media(p->path,&input,&fmt)>=0) {
        fmt->probesize=2*1024*1024;
        fmt->max_analyze_duration=AV_TIME_BASE;
        if (avformat_find_stream_info(fmt,NULL)>=0 && p->stream>=0 &&
            (unsigned)p->stream<fmt->nb_streams) {
            AVStream *st=fmt->streams[p->stream];
            const AVCodec *codec=avcodec_find_decoder(st->codecpar->codec_id);
            if (codec) dec=avcodec_alloc_context3(codec);
            if (dec) {
                dec->thread_count=1;
                dec->pkt_timebase=st->time_base;
                if (avcodec_parameters_to_context(dec,st->codecpar)<0 ||
                    avcodec_open2(dec,codec,NULL)<0) avcodec_free_context(&dec);
            }
        }
    }
    if (!dec) osd_log("seek preview unavailable for this video");
    unsigned seen=0;
    for (;;) {
        pthread_mutex_lock(&p->lock);
        while (!p->stop && seen==p->request) pthread_cond_wait(&p->cond,&p->lock);
        int stop=p->stop;
        seen=p->request;
        double target=p->target;
        pthread_mutex_unlock(&p->lock);
        if (stop) break;
        int valid=dec && preview_decode(p,seen,target,fmt,dec,pkt,frame,out);
        pthread_mutex_lock(&p->lock);
        if (!p->stop && p->request==seen) {
            if (valid) memcpy(p->pixels,out,sizeof(p->pixels));
            p->valid=valid;
            p->ready=seen;
        }
        pthread_mutex_unlock(&p->lock);
    }
    av_free(out);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&dec);
    if (input) close_media(input,&fmt);
    return NULL;
}

static SeekPreview *preview_start(const char *path,int stream)
{
    if (!path || is_remote(path)) return NULL;
    SeekPreview *p=calloc(1,sizeof(*p));
    if (!p) return NULL;
    p->path=path;
    p->stream=stream;
    if (pthread_mutex_init(&p->lock,NULL)) { free(p); return NULL; }
    if (pthread_cond_init(&p->cond,NULL)) { pthread_mutex_destroy(&p->lock); free(p); return NULL; }
    if (!pthread_create(&p->thread,NULL,preview_worker,p)) return p;
    pthread_cond_destroy(&p->cond);
    pthread_mutex_destroy(&p->lock);
    free(p);
    return NULL;
}

static void preview_request(SeekPreview *p,double target)
{
    if (!p) return;
    pthread_mutex_lock(&p->lock);
    p->target=target;
    p->request++;
    pthread_cond_signal(&p->cond);
    pthread_mutex_unlock(&p->lock);
}

static void preview_stop(SeekPreview *p)
{
    if (!p) return;
    pthread_mutex_lock(&p->lock);
    p->stop=1;
    pthread_cond_signal(&p->cond);
    pthread_mutex_unlock(&p->lock);
    pthread_join(p->thread,NULL);
    pthread_cond_destroy(&p->cond);
    pthread_mutex_destroy(&p->lock);
    free(p);
}
