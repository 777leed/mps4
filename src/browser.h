#ifndef BROWSER_H
#define BROWSER_H

#include <stddef.h>

/* Shows Cinnamonroll's library until the user picks something to play.
 * Writes the file path to out and the position (seconds) to start from to
 * start_out. Returns 1. All screen state is kept between calls, so after a
 * film or episode the same page is shown again, refreshed. */
int browser_pick(char *out, size_t out_size, double *start_out);

#endif
