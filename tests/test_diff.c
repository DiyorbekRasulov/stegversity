#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>

#include "bmp_helper.h"
#include "diff.h"
#include "format.h"
#include "steg.h"

/*
 * test_diff.c
 *
 * diff is checked against a count worked out here independently, by
 * comparing the low bit of every pixel byte before and after
 */

static Image *parse_or_fail(const uint8_t *data, size_t size)
{
    Image *image = NULL;

    cr_assert_eq(bmp_parse(data, size, &image), STEG_OK);

    return image;
}

Test(diff, identical_images_show_no_change)
{
    size_t size = 0;
    uint8_t *file = bmp_make(21, 9, 0, 54, 10, &size);

    cr_assert_not_null(file);

    Image *a = parse_or_fail(file, size);
    Image *b = parse_or_fail(file, size);
    Image *map = NULL;
    DiffStats stats;

    cr_assert_eq(steg_diff(a, b, &stats, &map), STEG_OK);
    cr_assert_eq(stats.pixel_bytes, 21u * 3u * 9u);
    cr_assert_eq(stats.bytes_changed, 0);
    cr_assert_eq(stats.max_delta, 0);
    cr_assert_eq(stats.padding_changed, 0);
    cr_assert_eq(stats.trailer_changed, 0);
    cr_assert_eq(stats.has_header, 0);

    /* the map is laid out like the original and completely black */
    cr_assert_not_null(map);
    cr_assert_eq(map->data_size, a->data_size);
    cr_assert_eq(map->trailer_size, a->trailer_size);
    cr_assert_eq(memcmp(map->header, a->header, a->header_size), 0);

    for (size_t i = 0; i < map->data_size; i++)
    {
        cr_assert_eq(map->data[i], 0, "map byte %zu", i);
    }

    free_image(map);
    free_image(b);
    free_image(a);
    free(file);
}

Test(diff, counts_match_an_independent_count)
{
    size_t size = 0;

    /* width 101 so every row has a padding byte the diff has to skip */
    uint8_t *file = bmp_make(101, 30, 1, 54, 0, &size);
    uint8_t payload[700];

    cr_assert_not_null(file);

    for (size_t i = 0; i < sizeof(payload); i++)
    {
        payload[i] = (uint8_t)(i * 97u + 31u);
    }

    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(steg_encode(file, size, payload, sizeof(payload), PAYLOAD_FILE, "p.bin",
                             &encoded, &encoded_size), STEG_OK);

    Image *a = parse_or_fail(file, size);
    Image *b = parse_or_fail(encoded, encoded_size);
    Image *map = NULL;
    DiffStats stats;

    cr_assert_eq(steg_diff(a, b, &stats, &map), STEG_OK);

    size_t expected = 0;

    for (size_t i = 0; i < a->data_size; i++)
    {
        if (a->data[i] != b->data[i])
        {
            expected++;
        }

        /* changed bytes are 255 in the map and everything else is 0 */
        cr_assert_eq(map->data[i], a->data[i] != b->data[i] ? 255 : 0, "map byte %zu", i);
    }

    cr_assert_eq(stats.bytes_changed, expected);
    cr_assert_eq(stats.max_delta, 1);
    cr_assert_eq(stats.padding_changed, 0);
    cr_assert_eq(stats.has_header, 1);
    cr_assert_eq(stats.bits_written, (FORMAT_HEADER_SIZE + 5u + sizeof(payload)) * 8u);

    /* it can never change more bytes than it wrote bits */
    cr_assert_leq(stats.bytes_changed, stats.bits_written);

    free_image(map);
    free_image(b);
    free_image(a);
    free(encoded);
    free(file);
}

Test(diff, reports_padding_trailer_and_big_changes)
{
    size_t size = 0;
    uint8_t *file = bmp_make(5, 4, 0, 54, 6, &size);

    cr_assert_not_null(file);

    Image *a = parse_or_fail(file, size);
    Image *b = parse_or_fail(file, size);
    DiffStats stats;

    /* 5 pixels is 15 bytes, so byte 15 of each 16 byte row is padding */
    b->data[15] ^= 1u;
    b->data[0] = (uint8_t)(b->data[0] + 40u);
    /* first, middle and last trailer bytes so an off by one in the loop shows */
    b->trailer[0] ^= 0xFFu;
    b->trailer[2] ^= 0xFFu;
    b->trailer[5] ^= 0xFFu;

    cr_assert_eq(steg_diff(a, b, &stats, NULL), STEG_OK);
    cr_assert_eq(stats.padding_changed, 1);
    cr_assert_eq(stats.bytes_changed, 1);
    cr_assert_eq(stats.max_delta, 40);
    cr_assert_eq(stats.trailer_changed, 3);

    free_image(b);
    free_image(a);
    free(file);
}

Test(diff, a_missing_trailer_counts_as_changed)
{
    size_t size_a = 0;
    size_t size_b = 0;
    uint8_t *with = bmp_make(5, 4, 0, 54, 6, &size_a);
    uint8_t *without = bmp_make(5, 4, 0, 54, 0, &size_b);

    cr_assert_not_null(with);
    cr_assert_not_null(without);

    /* the helper writes the file size into the header, make them match */
    memcpy(&without[2], &with[2], 4);

    Image *a = parse_or_fail(with, size_a);
    Image *b = parse_or_fail(without, size_b);
    DiffStats stats;

    cr_assert_eq(steg_diff(a, b, &stats, NULL), STEG_OK);
    cr_assert_eq(stats.trailer_changed, 6);

    free_image(b);
    free_image(a);
    free(without);
    free(with);
}

Test(diff, refuses_images_that_are_not_copies)
{
    size_t size_a = 0;
    size_t size_b = 0;
    uint8_t *small = bmp_make(5, 4, 0, 54, 0, &size_a);
    uint8_t *large = bmp_make(6, 4, 0, 54, 0, &size_b);

    cr_assert_not_null(small);
    cr_assert_not_null(large);

    Image *a = parse_or_fail(small, size_a);
    Image *b = parse_or_fail(large, size_b);
    Image *c = parse_or_fail(small, size_a);
    Image *map = NULL;
    DiffStats stats;

    cr_assert_eq(steg_diff(a, b, &stats, &map), STEG_ERR_FORMAT);
    cr_assert_null(map);

    /* same size but one header byte different, here the resolution */
    c->header[38] ^= 1u;
    cr_assert_eq(steg_diff(a, c, &stats, &map), STEG_ERR_FORMAT);
    cr_assert_null(map);

    free_image(c);
    free_image(b);
    free_image(a);
    free(large);
    free(small);
}

/*
 * lsb matching can step 0x80 down to 0x7f, which differs in every bit
 * but is still one step, diff has to count it as one changed byte with
 * a delta of 1 and mark it on the map like any other change
 */
Test(diff, a_matching_step_across_a_bit_boundary_is_one_change)
{
    size_t size = 0;
    uint8_t *file = bmp_make(8, 4, 0, 54, 0, &size);

    cr_assert_not_null(file);

    Image *a = parse_or_fail(file, size);
    Image *b = parse_or_fail(file, size);
    Image *map = NULL;
    DiffStats stats;

    a->data[5] = 0x80;
    b->data[5] = 0x7F;

    cr_assert_eq(steg_diff(a, b, &stats, &map), STEG_OK);
    cr_assert_eq(stats.bytes_changed, 1);
    cr_assert_eq(stats.max_delta, 1);
    cr_assert_eq(map->data[5], 255);

    free_image(map);
    free_image(b);
    free_image(a);
    free(file);
}
