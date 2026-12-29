/* Screenshots: one frame of the video as a PNG file. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libswscale/swscale.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

#include "osd.h"
#include "plat.h"
#include "shot.h"

static void to_file(void *file, void *data, int size)
{
    fwrite(data, 1, (size_t)size, file);
}

/* "<folder><video's name without ending> 0-04-12.png", then "... (2).png"
 * and so on until the name is free. Returns 0, or -1 if none is. */
static int free_name(const char *video, double pos, char *out, int out_size)
{
    char stem[128];
    const char *base = video;
    for (const char *c = video; *c; c++)
        if (*c == '/' || *c == '\\')
            base = c + 1;
    snprintf(stem, sizeof(stem), "%s", base);
    for (size_t n = strlen(stem); n > 0 && (stem[n] & 0xC0) == 0x80; n--)
        stem[n - 1] = '\0';                         /* no half letter where the name was cut */
    char *dot = strrchr(stem, '.');
    if (dot && dot != stem)
        *dot = '\0';
    for (char *c = stem; *c; c++)                   /* letters no file name may have on some system */
        if (strchr("<>:\"/\\|?*", *c) || (unsigned char)*c < 32)
            *c = '_';
    if (!stem[0])
        snprintf(stem, sizeof(stem), "video");

    int s = pos > 0 ? (int)pos : 0;
    for (int k = 1; k < 1000; k++) {
        char extra[16] = "";
        if (k > 1)
            snprintf(extra, sizeof(extra), " (%d)", k);
        snprintf(out, (size_t)out_size, "%s%s %d-%02d-%02d%s.png", plat_shots_dir(), stem,
                 s / 3600, s / 60 % 60, s % 60, extra);
        FILE *there = plat_fopen(out, "rb");
        if (!there)
            return 0;
        fclose(there);
    }
    return -1;
}

int shot_save(const AVFrame *f, AVRational stream_sar, int flip_h, int flip_v,
              const char *video, double pos, char *saved, int saved_size)
{
    if (!f || f->width < 2 || f->height < 2)
        return -1;

    AVRational sar = f->sample_aspect_ratio;
    if (sar.num <= 0 || sar.den <= 0) sar = stream_sar;
    if (sar.num <= 0 || sar.den <= 0) sar = (AVRational){ 1, 1 };
    int w = (int)lrint((double)f->width * sar.num / sar.den), h = f->height;
    if (w < 2 || w > 16384)
        w = f->width;

    int result = -1, stride = w * 3;
    uint8_t *rgb = malloc((size_t)stride * h);
    struct SwsContext *sws = sws_getContext(f->width, f->height, f->format, w, h, AV_PIX_FMT_RGB24,
                                            SWS_BICUBIC, NULL, NULL, NULL);
    if (!rgb || !sws) {
        osd_log("screenshot: no memory or no conversion");
        goto done;
    }
    int cs = f->colorspace;                         /* the colours the picture on screen has */
    if (cs == AVCOL_SPC_UNSPECIFIED)
        cs = f->height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_BT470BG;
    sws_setColorspaceDetails(sws, sws_getCoefficients(cs), f->color_range == AVCOL_RANGE_JPEG,
                             sws_getCoefficients(AVCOL_SPC_BT709), 1, 0, 1 << 16, 1 << 16);
    uint8_t *dst[4] = { rgb, NULL, NULL, NULL };
    int dst_stride[4] = { stride, 0, 0, 0 };
    sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, dst_stride);

    if (flip_h)
        for (int y = 0; y < h; y++) {
            uint8_t *row = rgb + (size_t)y * stride;
            for (int a = 0, b = w - 1; a < b; a++, b--)
                for (int c = 0; c < 3; c++) {
                    uint8_t t = row[a * 3 + c];
                    row[a * 3 + c] = row[b * 3 + c];
                    row[b * 3 + c] = t;
                }
        }

    if (free_name(video, pos, saved, saved_size) < 0) {
        osd_log("screenshot: no free file name in %s", plat_shots_dir());
        goto done;
    }
    FILE *file = plat_fopen(saved, "wb");
    if (!file) {
        osd_log("screenshot: cannot write %s", saved);
        goto done;
    }
    /* Upside down is a matter of the order the rows are written in. */
    int ok = stbi_write_png_to_func(to_file, file, w, h, 3, flip_v ? rgb + (size_t)(h - 1) * stride : rgb,
                                    flip_v ? -stride : stride);
    ok = ok && !ferror(file);
    if (fclose(file) != 0)
        ok = 0;
    if (!ok) {
        osd_log("screenshot: writing %s failed", saved);
        remove(saved);
        goto done;
    }
    osd_log("screenshot: %s (%dx%d)", saved, w, h);
    result = 0;
done:
    sws_freeContext(sws);
    free(rgb);
    return result;
}
