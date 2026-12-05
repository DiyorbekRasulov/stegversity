#include <stdlib.h>
#include <string.h>

#include "decode.h"
#include "diff.h"
#include "format.h"

/*
 * diff.c
 *
 * about half of the bits the encoder writes change nothing, because
 * the low bit of that carrier byte already matched the payload bit,
 * so bytes_changed comes out near bits_written / 2 for random data
 */

/* reads the steg header out of the encoded image if there is one */
static void count_bits_written(const Image *encoded, DiffStats *stats)
{
    size_t total = image_usable_bytes(encoded) / 8;
    uint8_t fixed[FORMAT_HEADER_SIZE];
    FormatHeader header;

    if (total < FORMAT_HEADER_SIZE ||
        decode_bytes(encoded, 0, FORMAT_HEADER_SIZE, fixed) != STEG_OK ||
        format_parse_header(fixed, sizeof(fixed), total, &header) != STEG_OK)
    {
        return;
    }

    /* the parser already checked header, name and payload fit in total, so this cannot overflow */
    size_t bytes = (size_t)FORMAT_HEADER_SIZE + header.name_length + (size_t)header.payload_length;

    stats->has_header = 1;
    stats->bits_written = bytes * 8;
}

/* an empty image laid out exactly like the original */
static StegStatus make_blank_copy(const Image *original, Image **out_map)
{
    StegStatus status = STEG_OK;
    Image *map = calloc(1, sizeof(Image));

    if (map == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    *map = *original;

    /*
     * the copy above shares the original's buffers, so they are replaced,
     * a png map has no alpha so every change shows, even on a pixel the
     * original keeps transparent
     */
    map->header = NULL;
    map->data = calloc(original->data_size, 1);
    map->trailer = NULL;
    map->alpha = NULL;
    map->visible = NULL;
    map->visible_count = 0;

    if (map->data == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    // a png keeps no header bytes of its own
    if (original->header_size > 0)
    {
        map->header = malloc(original->header_size);

        if (map->header == NULL)
        {
            status = STEG_ERR_MEMORY;
            goto cleanup;
        }

        memcpy(map->header, original->header, original->header_size);
    }

    if (original->trailer_size > 0)
    {
        map->trailer = malloc(original->trailer_size);

        if (map->trailer == NULL)
        {
            status = STEG_ERR_MEMORY;
            goto cleanup;
        }

        memcpy(map->trailer, original->trailer, original->trailer_size);
    }

    *out_map = map;

    return STEG_OK;

cleanup:
    free_image(map);

    return status;
}

StegStatus steg_diff(const Image *original,
                     const Image *encoded,
                     DiffStats *stats,
                     Image **out_map)
{
    if (original == NULL || encoded == NULL || stats == NULL)
    {
        return STEG_ERR_USAGE;
    }

    memset(stats, 0, sizeof(*stats));

    if (out_map != NULL)
    {
        *out_map = NULL;
    }

    /*
     * the encoder only ever changes pixel bytes, so a different format,
     * size, header or alpha channel means these are not the same picture
     * and comparing them byte by byte would be meaningless
     */
    size_t pixels = (size_t)original->width * original->height;

    if (original->format != encoded->format ||
        original->width != encoded->width || original->height != encoded->height ||
        original->header_size != encoded->header_size ||
        (original->header_size > 0 &&
         memcmp(original->header, encoded->header, original->header_size) != 0) ||
        (original->alpha == NULL) != (encoded->alpha == NULL) ||
        (original->alpha != NULL && memcmp(original->alpha, encoded->alpha, pixels) != 0))
    {
        return STEG_ERR_FORMAT;
    }

    Image *map = NULL;

    if (out_map != NULL)
    {
        StegStatus status = make_blank_copy(original, &map);

        if (status != STEG_OK)
        {
            return status;
        }
    }

    size_t row_bytes = (size_t)original->width * (size_t)original->channels;

    stats->pixel_bytes = image_usable_bytes(original);

    for (size_t i = 0; i < original->data_size; i++)
    {
        uint8_t before = original->data[i];
        uint8_t after = encoded->data[i];

        if (before == after)
        {
            continue;
        }

        /* bytes past the end of the row are padding, not colour */
        if (i % original->row_stride >= row_bytes)
        {
            stats->padding_changed++;
            continue;
        }

        unsigned int delta = before > after ? (unsigned int)(before - after) : (unsigned int)(after - before);

        if (delta > stats->max_delta)
        {
            stats->max_delta = delta;
        }

        stats->bytes_changed++;

        if (map != NULL)
        {
            map->data[i] = 255;
        }
    }

    /* a missing or extra trailer byte counts as changed too */
    size_t shorter = original->trailer_size;
    size_t longer = encoded->trailer_size;

    if (shorter > longer)
    {
        shorter = encoded->trailer_size;
        longer = original->trailer_size;
    }

    stats->trailer_changed = longer - shorter;

    for (size_t i = 0; i < shorter; i++)
    {
        if (original->trailer[i] != encoded->trailer[i])
        {
            stats->trailer_changed++;
        }
    }

    count_bits_written(encoded, stats);

    if (out_map != NULL)
    {
        *out_map = map;
    }

    return STEG_OK;
}
