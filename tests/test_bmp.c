#include <criterion/criterion.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bmp_helper.h"
#include "encode.h"
#include "fileio.h"
#include "image.h"
#include "utils.h"

// every existing test here is about replacing the low bit
static const EmbedMethod replace = { 0 };

/*
 * test_bmp.c
 *
 * every check in bmp_parse gets a file that fails it and, where it
 * matters, a file that sits right on the edge and has to pass, so
 * moving a check by one is caught as well as deleting it
 */

/* makes a helper bmp and fails the test straight away if that did not work */
static uint8_t *make(uint32_t width, uint32_t height, int top_down,
                     uint32_t pixel_offset, size_t trailer_size, size_t *size)
{
    uint8_t *file = bmp_make(width, height, top_down, pixel_offset, trailer_size, size);

    cr_assert_not_null(file);

    return file;
}

/* parses a buffer and expects it to be refused */
static void expect_reject(const uint8_t *file, size_t size, const char *why)
{
    Image *image = NULL;

    cr_assert_eq(bmp_parse(file, size, &image), STEG_ERR_FORMAT, "%s", why);
    cr_assert_null(image, "%s", why);
}

/* parses one helper image and checks every field bmp_parse fills in */
static void check_parse(uint32_t width, uint32_t height, int top_down, uint32_t pixel_offset)
{
    size_t size = 0;
    uint8_t *file = make(width, height, top_down, pixel_offset, 0, &size);
    Image *image = NULL;

    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK,
                 "width %u height %u top_down %d offset %u", width, height, top_down, pixel_offset);

    size_t stride = ((size_t)width * 3u + 3u) & ~(size_t)3u;

    cr_assert_eq(image->width, width);
    cr_assert_eq(image->height, height);
    cr_assert_eq(image->channels, 3);
    cr_assert_eq(image->row_stride, stride, "width %u", width);
    cr_assert_eq(image->data_size, stride * height);
    cr_assert_eq(image->top_down, top_down);
    cr_assert_eq(image->header_size, pixel_offset);
    cr_assert_eq(image->trailer_size, 0);
    cr_assert_eq(memcmp(image->header, file, pixel_offset), 0);
    cr_assert_eq(memcmp(image->data, &file[pixel_offset], image->data_size), 0);

    free_image(image);
    free(file);
}

Test(bmp, parses_every_padding_remainder)
{
    /* 101 to 104 covers all four values of width * 3 mod 4 */
    for (uint32_t width = 101; width <= 104; width++)
    {
        check_parse(width, 9, 0, 54);
        check_parse(width, 9, 1, 54);
    }
}

Test(bmp, accepts_a_v5_header_that_fills_the_gap_exactly)
{
    size_t size = 0;
    uint8_t *file = make(17, 5, 0, 138, 0, &size);
    Image *image = NULL;

    /* 14 + 124 is exactly 138, the edge of the dib size check */
    write_le32(&file[14], 124);

    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);
    cr_assert_eq(image->header_size, 138);

    free_image(image);
    free(file);
}

Test(bmp, rejects_missing_magic)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);

    file[0] = 'X';
    expect_reject(file, size, "first byte not B");

    file[0] = 'B';
    file[1] = 'X';
    expect_reject(file, size, "second byte not M");

    free(file);
}

Test(bmp, rejects_anything_but_24_bits_per_pixel)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);

    write_le16(&file[28], 32);
    expect_reject(file, size, "32 bit");

    write_le16(&file[28], 8);
    expect_reject(file, size, "8 bit");

    free(file);
}

Test(bmp, rejects_compression)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);

    /* 1 and 2 are run length encoding, 3 is bitfields */
    for (uint32_t compression = 1; compression <= 3; compression++)
    {
        write_le32(&file[30], compression);
        expect_reject(file, size, "compression set");
    }

    free(file);
}

Test(bmp, rejects_planes_other_than_one)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);

    write_le16(&file[26], 0);
    expect_reject(file, size, "zero planes");

    write_le16(&file[26], 2);
    expect_reject(file, size, "two planes");

    free(file);
}

Test(bmp, rejects_an_os2_core_header)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);

    /* the 12 byte header from os/2 keeps width and height somewhere else */
    write_le32(&file[14], 12);
    expect_reject(file, size, "12 byte core header");

    write_le32(&file[14], 39);
    expect_reject(file, size, "one byte under the smallest info header");

    free(file);
}

Test(bmp, rejects_a_dib_header_that_runs_into_the_pixels)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);

    write_le32(&file[14], 41);
    expect_reject(file, size, "dib one byte too long");

    /* big enough that adding 14 to it would wrap a 32 bit number */
    write_le32(&file[14], 0xFFFFFFFFu);
    expect_reject(file, size, "huge dib size");

    free(file);
}

Test(bmp, rejects_a_pixel_offset_inside_the_header)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);

    write_le32(&file[10], 53);
    expect_reject(file, size, "offset 53");

    write_le32(&file[10], 0);
    expect_reject(file, size, "offset 0");

    free(file);
}

Test(bmp, rejects_a_pixel_offset_past_the_end)
{
    size_t size = 0;
    uint8_t *file = make(5, 5, 0, 54, 0, &size);

    write_le32(&file[10], (uint32_t)size + 1u);
    expect_reject(file, size, "offset past the end");

    free(file);
}

/* overwrites the width and height fields and expects a format error */
static void check_bad_dimensions(uint32_t raw_width, uint32_t raw_height)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);

    write_le32(&file[18], raw_width);
    write_le32(&file[22], raw_height);

    expect_reject(file, size, "bad dimensions");

    free(file);
}

Test(bmp, rejects_bad_dimensions)
{
    check_bad_dimensions(0, 4);
    check_bad_dimensions(4, 0);

    /* negative width, only height is allowed to be negative */
    check_bad_dimensions(0xFFFFFFFCu, 4);

    /*
     * int32 min, negating it would overflow
     * in a normal build the wrapped value is also over 65535 so the cap
     * catches it anyway, deleting the check only shows up under ubsan
     */
    check_bad_dimensions(4, 0x80000000u);
}

/*
 * builds an image with enough pixel bytes behind the header for its
 * size, so the only thing that can reject it is the dimension cap
 */
static uint8_t *make_big(uint32_t width, uint32_t height, size_t *out_size)
{
    size_t small_size = 0;
    uint8_t *small = make(1, 1, 0, 54, 0, &small_size);

    size_t stride = ((size_t)width * 3u + 3u) & ~(size_t)3u;
    size_t size = 54 + stride * height;
    uint8_t *file = calloc(size, 1);

    cr_assert_not_null(file);

    memcpy(file, small, 54);
    write_le32(&file[18], width);
    write_le32(&file[22], height);

    free(small);

    *out_size = size;

    return file;
}

/* the largest allowed size has to load and one more has to be refused */
static void check_cap(uint32_t width, uint32_t height, uint32_t over_width, uint32_t over_height)
{
    size_t size = 0;
    uint8_t *file = make_big(width, height, &size);
    Image *image = NULL;

    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK, "%u by %u has to load", width, height);
    free_image(image);
    free(file);

    file = make_big(over_width, over_height, &size);
    expect_reject(file, size, "one over the cap");
    free(file);
}

Test(bmp, dimension_cap_is_65535)
{
    check_cap(65535, 1, 65536, 1);
    check_cap(1, 65535, 1, 65536);
}

Test(bmp, rejects_truncated_files)
{
    size_t size = 0;
    uint8_t *file = make(5, 5, 0, 54, 0, &size);

    /* one byte short of the pixel data the header promises */
    expect_reject(file, size - 1, "one byte short");

    /* shorter than the smallest possible header */
    expect_reject(file, 53, "shorter than 54");
    expect_reject(file, 0, "empty");

    free(file);
}

Test(bmp, keeps_trailing_bytes)
{
    size_t size = 0;
    uint8_t *file = make(103, 7, 1, 138, 140, &size);
    Image *image = NULL;

    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);
    cr_assert_eq(image->trailer_size, 140);
    cr_assert_eq(memcmp(image->trailer, &file[size - 140], 140), 0);

    uint8_t *out = NULL;
    size_t out_size = 0;

    cr_assert_eq(bmp_serialize(image, &out, &out_size), STEG_OK);
    cr_assert_eq(out_size, size, "file shrank from %zu to %zu", size, out_size);
    cr_assert_eq(memcmp(out, file, size), 0);

    free(out);
    free_image(image);
    free(file);
}

Test(bmp, encoding_only_changes_low_bits_of_pixel_bytes)
{
    size_t size = 0;

    /* v5 sized header, padded rows and a trailer, every region at once */
    uint8_t *file = make(101, 13, 0, 138, 140, &size);
    Image *image = NULL;

    write_le32(&file[14], 124);

    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);

    size_t capacity = image_usable_bytes(image) / 8;
    uint8_t *blob = malloc(capacity);

    cr_assert_not_null(blob);

    for (size_t i = 0; i < capacity; i++)
    {
        blob[i] = (uint8_t)(i * 37u + 11u);
    }

    cr_assert_eq(encode_data(image, blob, capacity, &replace), STEG_OK);

    uint8_t *out = NULL;
    size_t out_size = 0;

    cr_assert_eq(bmp_serialize(image, &out, &out_size), STEG_OK);
    cr_assert_eq(out_size, size);

    size_t pixels_end = 138 + image->data_size;
    size_t row_bytes = 101u * 3u;

    for (size_t i = 0; i < size; i++)
    {
        int is_pixel = i >= 138 && i < pixels_end && (i - 138) % image->row_stride < row_bytes;

        if (is_pixel)
        {
            cr_assert_eq(out[i] | 1u, file[i] | 1u, "pixel byte %zu changed above bit 0", i);
        }
        else
        {
            cr_assert_eq(out[i], file[i], "non pixel byte %zu changed", i);
        }
    }

    free(out);
    free(blob);
    free_image(image);
    free(file);
}

Test(bmp, load_and_save_go_through_files)
{
    size_t size = 0;
    uint8_t *file = make(33, 9, 0, 54, 20, &size);
    char path[BMP_HELPER_PATH_SIZE];
    Image *image = NULL;

    cr_assert_eq(bmp_write_temp(file, size, path), 0);
    cr_assert_eq(load_image(path, &image), STEG_OK);

    /* saving over the file it came from must still work */
    image->data[0] ^= 1u;
    cr_assert_eq(save_image(path, image), STEG_OK);

    uint8_t *saved = NULL;
    size_t saved_size = 0;

    cr_assert_eq(read_file(path, &saved, &saved_size), STEG_OK);
    unlink(path);

    file[54] ^= 1u;

    cr_assert_eq(saved_size, size);
    cr_assert_eq(memcmp(saved, file, size), 0);

    free(saved);
    free_image(image);
    free(file);
}

Test(bmp, load_reports_a_missing_file)
{
    Image *image = NULL;

    cr_assert_eq(load_image("/tmp/steg_test_this_file_does_not_exist.bmp", &image), STEG_ERR_IO);
    cr_assert_null(image);
}

/*
 * image_byte_at trusts its callers, the assert is what stops a caller
 * that forgets, so running past the end has to abort
 */
Test(bmp, byte_at_asserts_on_an_out_of_range_index, .signal = SIGABRT)
{
    size_t size = 0;
    uint8_t *file = make(4, 4, 0, 54, 0, &size);
    Image *image = NULL;

    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);

    image_byte_at(image, image_usable_bytes(image));
}
