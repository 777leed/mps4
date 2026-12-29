/* Screenshots: one frame of the video as a PNG file. */
#ifndef SHOT_H
#define SHOT_H

#include <libavutil/frame.h>
#include <libavutil/rational.h>

/* Saves `f` in the video's own size (with square dots), without subtitles
 * or anything else drawn over it, flipped as the picture on screen is. The
 * file goes to plat_shots_dir() and is named after the video and `pos`
 * (seconds from its start); a file that is there already is never replaced.
 * `video` is the video's path or name. Returns 0 and the file's whole path
 * in `saved`, or -1. */
int shot_save(const AVFrame *f, AVRational stream_sar, int flip_h, int flip_v,
              const char *video, double pos, char *saved, int saved_size);

#endif
