#include <criterion/criterion.h>
#include <png.h>
#include <stdlib.h>
#include <string.h>

#include "detect.h"
#include "diff.h"
#include "fileio.h"
#include "image.h"
#include "steg.h"
#include "utils.h"

/*
 * test_png.c
 *
 * the png carrier, against fixtures written by pillow
 * (tests/fixtures/make_fixtures.py) and against files built here with
 * libpng and then broken on purpose
 *
 * make test runs from the top of the repo, so the paths are relative
 * to that
 */

static uint8_t *read_fixture(const char *path, size_t *size)
{
    uint8_t *data = NULL;

    cr_assert_eq(read_file(path, &data, size), STEG_OK,
                 "could not read %s, run make test from the top of the repo", path);

    return data;
}

static Image *parse_fixture(const char *path)
{
    size_t size = 0;
    uint8_t *data = read_fixture(path, &size);
    Image *image = NULL;

    cr_assert_eq(image_parse(data, size, &image), STEG_OK, "%s", path);
    free(data);

    return image;
}

/* writes an rgba png of solid colour with the given alpha everywhere, through libpng */
static uint8_t *make_rgba_png(uint32_t width, uint32_t height, uint8_t alpha, size_t *out_size)
{
    size_t pixels = (size_t)width * height;
    uint8_t *rows = malloc(pixels * 4u);
    png_image png;
    png_alloc_size_t size = 0;

    cr_assert_not_null(rows);

    for (size_t i = 0; i < pixels; i++)
    {
        rows[i * 4u] = (uint8_t)i;
        rows[i * 4u + 1u] = (uint8_t)(i * 3u);
        rows[i * 4u + 2u] = (uint8_t)(i * 7u);
        rows[i * 4u + 3u] = alpha;
    }

    memset(&png, 0, sizeof(png));
    png.version = PNG_IMAGE_VERSION;
    png.width = width;
    png.height = height;
    png.format = PNG_FORMAT_RGBA;

    cr_assert(png_image_write_get_memory_size(png, size, 0, rows, 0, NULL));

    uint8_t *buffer = malloc(size);

    cr_assert_not_null(buffer);
    cr_assert(png_image_write_to_memory(&png, buffer, &size, 0, rows, 0, NULL));

    free(rows);
    *out_size = (size_t)size;

    return buffer;
}

Test(png, rgb_matches_the_same_picture_saved_as_bmp)
{
    // make_fixtures.py saved the same 61 by 40 gradient as normal.bmp and rgb.png
    Image *png = parse_fixture("tests/fixtures/rgb.png");
    Image *bmp = parse_fixture("tests/fixtures/normal.bmp");
    Image *converted = NULL;

    cr_assert_eq(png->format, IMAGE_PNG);
    cr_assert_eq(png->width, 61);
    cr_assert_eq(png->height, 40);
    cr_assert_null(png->alpha);
    cr_assert_null(png->visible);
    cr_assert_eq(image_usable_bytes(png), 61u * 40u * 3u);

    cr_assert_eq(image_convert(bmp, IMAGE_PNG, &converted), STEG_OK);
    cr_assert_eq(memcmp(converted->data, png->data, png->data_size), 0);

    free_image(converted);
    free_image(bmp);
    free_image(png);
}

Test(png, transparent_pixels_hold_no_samples)
{
    Image *image = parse_fixture("tests/fixtures/rgba.png");

    // 48 by 32 with the left 8 columns at alpha 0
    cr_assert_not_null(image->alpha);
    cr_assert_not_null(image->visible);
    cr_assert_eq(image->visible_count, 40u * 32u);
    cr_assert_eq(image_usable_bytes(image), 40u * 32u * 3u);

    /* sample 0 is the red of the first visible pixel, column 8 of the top row */
    cr_assert_eq(image_byte_at(image, 0), &image->data[8u * 3u]);

    free_image(image);
}

Test(png, rgba_round_trip_leaves_transparency_alone)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/rgba.png", &size);
    Image *before = NULL;

    cr_assert_eq(image_parse(file, size, &before), STEG_OK);

    size_t capacity = steg_capacity(before, 0, 0);
    uint8_t *payload = malloc(capacity);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    StegPayload out;
    Image *after = NULL;

    cr_assert_not_null(payload);

    for (size_t i = 0; i < capacity; i++)
    {
        payload[i] = (uint8_t)(i * 13u + 1u);
    }

    cr_assert_eq(steg_encode(file, size, payload, capacity, PAYLOAD_RAW, NULL, &encoded, &encoded_size),
                 STEG_OK);
    cr_assert(png_has_magic(encoded, encoded_size));
    cr_assert_eq(steg_decode(encoded, encoded_size, &out), STEG_OK);
    cr_assert_eq(out.size, capacity);
    cr_assert_eq(memcmp(out.data, payload, capacity), 0);

    cr_assert_eq(image_parse(encoded, encoded_size, &after), STEG_OK);

    size_t pixels = (size_t)before->width * before->height;

    cr_assert_eq(memcmp(after->alpha, before->alpha, pixels), 0);

    for (size_t i = 0; i < pixels; i++)
    {
        for (size_t c = 0; c < 3; c++)
        {
            int delta = (int)after->data[i * 3u + c] - (int)before->data[i * 3u + c];

            cr_assert(delta >= -1 && delta <= 1, "pixel %zu moved by %d", i, delta);

            /* a fully transparent pixel keeps its colour exactly, even though it is not black */
            if (before->alpha[i] == 0)
            {
                cr_assert_eq(delta, 0, "transparent pixel %zu changed", i);
            }
        }
    }

    steg_free_payload(&out);
    free_image(after);
    free_image(before);
    free(encoded);
    free(payload);
    free(file);
}

Test(png, palette_input_comes_out_as_rgb_and_round_trips)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/palette.png", &size);
    Image *image = NULL;
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    StegPayload out;

    cr_assert_eq(image_parse(file, size, &image), STEG_OK);
    cr_assert_eq(image->channels, 3);
    cr_assert_null(image->alpha);
    cr_assert_eq(image_usable_bytes(image), 40u * 30u * 3u);

    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"from a palette", 14, PAYLOAD_TEXT, NULL,
                             &encoded, &encoded_size), STEG_OK);
    cr_assert_eq(steg_decode(encoded, encoded_size, &out), STEG_OK);
    cr_assert_eq(out.size, 14);
    cr_assert_eq(memcmp(out.data, "from a palette", 14), 0);

    steg_free_payload(&out);
    free(encoded);
    free_image(image);
    free(file);
}

Test(png, sixteen_bit_is_refused)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/gray16.png", &size);
    Image *image = NULL;

    cr_assert(png_is_sixteen_bit(file, size));
    cr_assert_eq(image_parse(file, size, &image), STEG_ERR_FORMAT);
    cr_assert_null(image);

    free(file);
}

Test(png, every_truncation_before_the_end_chunk_is_refused)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/rgb.png", &size);

    // the last 12 bytes are the IEND chunk, everything before it is needed
    for (size_t cut = 0; cut < size - 12u; cut++)
    {
        Image *image = NULL;

        cr_assert_neq(image_parse(file, cut, &image), STEG_OK, "parsed with only %zu bytes", cut);
        cr_assert_null(image);
    }

    free(file);
}

// png stores its numbers big endian, the opposite of everything else in this project
static uint32_t read_be32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) | ((uint32_t)bytes[2] << 8) | bytes[3];
}

static void write_be32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)(value >> 24);
    bytes[1] = (uint8_t)(value >> 16);
    bytes[2] = (uint8_t)(value >> 8);
    bytes[3] = (uint8_t)value;
}

/* the offset of the first byte of the first chunk named type */
static size_t find_chunk(const uint8_t *file, size_t size, const char *type)
{
    size_t at = 8;

    while (at + 12u <= size)
    {
        size_t length = read_be32(&file[at]);

        if (memcmp(&file[at + 4u], type, 4) == 0)
        {
            return at;
        }

        at += 12u + length;
    }

    cr_assert_fail("no %s chunk", type);

    return 0;
}

Test(png, a_wrong_crc_is_refused)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/rgb.png", &size);
    size_t idat = find_chunk(file, size, "IDAT");
    size_t ihdr = find_chunk(file, size, "IHDR");
    Image *image = NULL;

    // a compressed data byte, which the chunk crc no longer matches
    file[idat + 8u + 10u] ^= 0x01u;
    cr_assert_eq(image_parse(file, size, &image), STEG_ERR_FORMAT);
    file[idat + 8u + 10u] ^= 0x01u;

    /* the header chunk's own crc */
    file[ihdr + 8u + 13u] ^= 0x01u;
    cr_assert_eq(image_parse(file, size, &image), STEG_ERR_FORMAT);
    file[ihdr + 8u + 13u] ^= 0x01u;

    cr_assert_eq(image_parse(file, size, &image), STEG_OK);

    free_image(image);
    free(file);
}

/* sets the IHDR width and height and fixes its crc so only the size is wrong */
static void declare_size(uint8_t *file, size_t size, uint32_t width, uint32_t height)
{
    size_t ihdr = find_chunk(file, size, "IHDR");

    write_be32(&file[ihdr + 8u], width);
    write_be32(&file[ihdr + 12u], height);
    write_be32(&file[ihdr + 8u + 13u], crc32_compute(&file[ihdr + 4u], 4u + 13u));
}

/*
 * a 1.7 kb file claiming 65535 by 65535 would decode to 12 gb, and one
 * claiming 70000 columns is over the per side cap, both have to be
 * refused from the header alone, an attempt to allocate would come
 * back as out of memory instead
 */
Test(png, declared_sizes_over_the_cap_are_refused_before_decoding)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/rgb.png", &size);
    Image *image = NULL;

    declare_size(file, size, 65535, 65535);
    cr_assert_eq(image_parse(file, size, &image), STEG_ERR_FORMAT);

    declare_size(file, size, 70000, 1);
    cr_assert_eq(image_parse(file, size, &image), STEG_ERR_FORMAT);

    /* 4096 by 4096 rgba is exactly 64 mb, one more row is over */
    declare_size(file, size, 4096, 4097);
    cr_assert_eq(image_parse(file, size, &image), STEG_ERR_FORMAT);

    cr_assert_null(image);

    free(file);
}

/*
 * the shape of what the fuzzer found, a text chunk declaring 2 gb in a
 * 1 kb file, libpng would refuse it too once it ran out of bytes, so
 * this only shows it is refused, that it is refused before libpng
 * allocates is what make fuzz checks with its 2 gb memory cap
 */
Test(png, a_chunk_longer_than_the_file_is_refused)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/rgba.png", &size);
    size_t text = find_chunk(file, size, "tEXt");
    Image *image = NULL;

    write_be32(&file[text], 0x7E000023u);
    cr_assert_eq(image_parse(file, size, &image), STEG_ERR_FORMAT);
    cr_assert_not(png_is_sixteen_bit(file, size));
    cr_assert_null(image);

    free(file);
}

Test(png, written_files_drop_the_text_chunk)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/rgba.png", &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_not_null(memmem(file, size, "tEXt", 4));
    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"x", 1, PAYLOAD_TEXT, NULL,
                             &encoded, &encoded_size), STEG_OK);
    cr_assert_null(memmem(encoded, encoded_size, "tEXt", 4));
    cr_assert_null(memmem(encoded, encoded_size, "written by make_fixtures.py", 27));

    free(encoded);
    free(file);
}

Test(png, a_fully_transparent_image_holds_nothing)
{
    size_t size = 0;
    uint8_t *file = make_rgba_png(20, 10, 0, &size);
    Image *image = NULL;
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(image_parse(file, size, &image), STEG_OK);
    cr_assert_eq(image_usable_bytes(image), 0);
    cr_assert_eq(steg_capacity(image, 0, 0), 0);
    cr_assert_eq(steg_encode(file, size, NULL, 0, PAYLOAD_RAW, NULL, &encoded, &encoded_size),
                 STEG_ERR_CAPACITY);

    free_image(image);
    free(file);
}

Test(png, half_transparent_pixels_still_hold_samples)
{
    size_t size = 0;
    uint8_t *file = make_rgba_png(20, 10, 1, &size);
    Image *image = NULL;

    cr_assert_eq(image_parse(file, size, &image), STEG_OK);
    cr_assert_not_null(image->alpha);
    cr_assert_null(image->visible);
    cr_assert_eq(image_usable_bytes(image), 20u * 10u * 3u);

    free_image(image);
    free(file);
}

Test(png, converting_to_bmp_drops_alpha_and_keeps_every_pixel)
{
    Image *png = parse_fixture("tests/fixtures/rgba.png");
    Image *bmp = NULL;
    Image *back = NULL;
    uint8_t *bytes = NULL;
    size_t size = 0;

    cr_assert_eq(image_convert(png, IMAGE_BMP, &bmp), STEG_OK);
    cr_assert_eq(image_serialize(bmp, &bytes, &size), STEG_OK);

    /* a fresh 54 byte header, padded rows, nothing after */
    cr_assert_eq(size, 54u + 48u * 3u * 32u);
    cr_assert_eq(image_parse(bytes, size, &back), STEG_OK);
    cr_assert_eq(back->format, IMAGE_BMP);
    cr_assert_eq(image_usable_bytes(back), 48u * 32u * 3u);

    // back to png, the colours of every pixel, transparent or not, survive both trips
    Image *again = NULL;

    cr_assert_eq(image_convert(back, IMAGE_PNG, &again), STEG_OK);
    cr_assert_eq(memcmp(again->data, png->data, png->data_size), 0);
    cr_assert_null(again->alpha);

    free_image(again);
    free_image(back);
    free(bytes);
    free_image(bmp);
    free_image(png);
}

Test(png, detect_and_diff_take_png)
{
    size_t size = 0;
    uint8_t *file = read_fixture("tests/fixtures/rgba.png", &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    Image *original = NULL;
    Image *stego = NULL;
    Image *bmp = parse_fixture("tests/fixtures/normal.bmp");
    Image *map = NULL;
    DetectReport report;
    DiffStats stats;

    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"found me", 8, PAYLOAD_TEXT, NULL,
                             &encoded, &encoded_size), STEG_OK);
    cr_assert_eq(image_parse(file, size, &original), STEG_OK);
    cr_assert_eq(image_parse(encoded, encoded_size, &stego), STEG_OK);

    cr_assert_eq(steg_detect(stego, &report, NULL), STEG_OK);
    cr_assert(report.signature.header_valid);
    cr_assert_eq(report.samples, 40u * 32u * 3u);

    cr_assert_eq(steg_diff(original, stego, &stats, &map), STEG_OK);
    cr_assert_eq(stats.bits_written, (22u + 8u) * 8u);
    cr_assert_eq(stats.max_delta, 1);
    cr_assert_eq(stats.pixel_bytes, 40u * 32u * 3u);
    cr_assert_eq(map->format, IMAGE_PNG);
    cr_assert_null(map->alpha);

    /* a bmp and a png are never copies of each other */
    cr_assert_eq(steg_diff(original, bmp, &stats, NULL), STEG_ERR_FORMAT);

    free_image(map);
    free_image(bmp);
    free_image(stego);
    free_image(original);
    free(encoded);
    free(file);
}
