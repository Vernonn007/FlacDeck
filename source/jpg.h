#ifndef JPG_H
#define JPG_H
#include <stddef.h>
/* Decodes a JPEG at 1/2, 1/4 or 1/8 size, straight from its low frequencies.
 * Covers are often 1000 to 3000 pixels wide and shown at a fraction of that, so
 * this skips most of the work. Returns RGB (free it) whose shorter side is at
 * least `want`, or NULL if the file needs the full decoder instead. */
unsigned char *jpg_small(const unsigned char *d, size_t n, int want, int *w, int *h);
#endif
