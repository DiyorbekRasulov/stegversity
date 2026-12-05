#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>

#include "fileio.h"
#include "image.h"
#include "steg.h"

/*
 * test_fixtures.c
 *
 * the three bmps in tests/fixtures were written by pillow and by
 * tests/fixtures/make_fixtures.py, not by this project, so passing
 * here means the parser agrees with somebody else's idea of a bmp
 *
 * make test runs from the top of the repo, so the paths are relative
 * to that
 */

typedef struct
{
    const char *path;
    uint32_t width;
    uint32_t height;
    int top_down;
    size_t header_size;
    size_t trailer_size;

} Fixture;

static const Fixture fixtures[] = {
    { "tests/fixtures/normal.bmp", 61, 40, 0, 54, 0 },
    { "tests/fixtures/top_down.bmp", 40, 30, 1, 54, 0 },

    /* 14 byte file header plus the 124 byte v5 header, then a 588 byte srgb profile */
    { "tests/fixtures/v5_icc.bmp", 33, 20, 0, 138, 588 },
};

#define FIXTURE_COUNT (sizeof(fixtures) / sizeof(fixtures[0]))

static uint8_t *read_fixture(const Fixture *fixture, size_t *size)
{
    uint8_t *data = NULL;

    cr_assert_eq(read_file(fixture->path, &data, size), STEG_OK,
                 "could not read %s, run make test from the top of the repo", fixture->path);

    return data;
}

Test(fixtures, parse_like_pillow_does)
{
    for (size_t i = 0; i < FIXTURE_COUNT; i++)
    {
        const Fixture *fixture = &fixtures[i];
        size_t size = 0;
        uint8_t *data = read_fixture(fixture, &size);
        Image *image = NULL;

        cr_assert_eq(bmp_parse(data, size, &image), STEG_OK, "%s", fixture->path);
        cr_assert_eq(image->width, fixture->width, "%s", fixture->path);
        cr_assert_eq(image->height, fixture->height, "%s", fixture->path);
        cr_assert_eq(image->top_down, fixture->top_down, "%s", fixture->path);
        cr_assert_eq(image->header_size, fixture->header_size, "%s", fixture->path);
        cr_assert_eq(image->trailer_size, fixture->trailer_size, "%s", fixture->path);

        /*
         * make_fixtures.py paints pixel x 1 y 0 as red 37, green 0, blue 0
         * and pillow reads it back that way, so finding blue green red
         * 0 0 37 in the row where this image keeps y 0 means the parser
         * found the pixels and the orientation where pillow did
         */
        size_t row = fixture->top_down ? 0 : (size_t)fixture->height - 1;
        const uint8_t *pixel = &image->data[row * image->row_stride + 3];

        cr_assert_eq(pixel[0], 0, "%s blue", fixture->path);
        cr_assert_eq(pixel[1], 0, "%s green", fixture->path);
        cr_assert_eq(pixel[2], 37, "%s red", fixture->path);

        free_image(image);
        free(data);
    }
}

Test(fixtures, round_trip_and_only_pixel_low_bits_change)
{
    for (size_t i = 0; i < FIXTURE_COUNT; i++)
    {
        const Fixture *fixture = &fixtures[i];
        size_t size = 0;
        uint8_t *data = read_fixture(fixture, &size);
        Image *image = NULL;

        cr_assert_eq(bmp_parse(data, size, &image), STEG_OK);

        /* fill the carrier right up so every pixel byte is in play */
        size_t capacity = steg_capacity(image, 0, 0);
        uint8_t *payload = malloc(capacity + 1);

        cr_assert_not_null(payload);

        for (size_t j = 0; j < capacity; j++)
        {
            payload[j] = (uint8_t)(j * 151u + 7u);
        }

        uint8_t *encoded = NULL;
        size_t encoded_size = 0;

        cr_assert_eq(steg_encode(data, size, payload, capacity, PAYLOAD_RAW, NULL,
                                 &encoded, &encoded_size), STEG_OK, "%s", fixture->path);
        cr_assert_eq(encoded_size, size, "%s changed size", fixture->path);

        size_t pixels_end = image->header_size + image->data_size;
        size_t row_bytes = (size_t)image->width * 3u;

        for (size_t j = 0; j < size; j++)
        {
            int is_pixel = j >= image->header_size && j < pixels_end &&
                           (j - image->header_size) % image->row_stride < row_bytes;

            if (is_pixel)
            {
                cr_assert_eq(encoded[j] | 1u, data[j] | 1u, "%s byte %zu", fixture->path, j);
            }
            else
            {
                cr_assert_eq(encoded[j], data[j], "%s non pixel byte %zu", fixture->path, j);
            }
        }

        StegPayload out;

        cr_assert_eq(steg_decode(encoded, encoded_size, &out), STEG_OK, "%s", fixture->path);
        cr_assert_eq(out.size, capacity);
        cr_assert_eq(memcmp(out.data, payload, capacity), 0, "%s", fixture->path);

        steg_free_payload(&out);
        free(encoded);
        free(payload);
        free_image(image);
        free(data);
    }
}

Test(fixtures, clean_fixtures_hold_nothing)
{
    for (size_t i = 0; i < FIXTURE_COUNT; i++)
    {
        size_t size = 0;
        uint8_t *data = read_fixture(&fixtures[i], &size);
        StegPayload out;

        cr_assert_eq(steg_decode(data, size, &out), STEG_ERR_FORMAT, "%s", fixtures[i].path);

        free(data);
    }
}
