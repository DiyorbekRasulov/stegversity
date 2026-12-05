#ifndef DIFF_H
#define DIFF_H

#include <stddef.h>
#include <stdint.h>

#include "image.h"
#include "status.h"

/*
 * diff.h
 *
 * compares a carrier with the encoded copy of it, byte by byte, so you
 * can see what the encoder actually touched and how much
 */

typedef struct
{
    // pixel bytes the encoder is allowed to touch, padding not included
    size_t pixel_bytes;

    // pixel bytes that are different in the encoded image
    size_t bytes_changed;

    // the biggest difference between any two matching pixel bytes
    unsigned int max_delta;

    // row padding bytes that differ, the encoder should never touch these
    size_t padding_changed;

    // bytes after the pixel array that differ, including any length difference
    size_t trailer_changed;

    // whether the encoded image starts with a valid steg header
    int has_header;

    // bits the encoder wrote, header and name and payload, if has_header is set
    size_t bits_written;

} DiffStats;

/*
 * compares original and encoded and fills in stats
 *
 * both images have to be the same size with identical headers, since
 * the encoder never changes either, anything else is STEG_ERR_FORMAT
 *
 * if out_map is not null it gets a new image the same size as the
 * original, black everywhere except bytes that changed, which are 255
 * in their own channel, so a pixel where only the blue byte changed
 * shows pure blue and pixels with more than one changed byte show the
 * mixed colour, the caller frees it with free_image
 */
StegStatus steg_diff(const Image *original,
                     const Image *encoded,
                     DiffStats *stats,
                     Image **out_map);

#endif
