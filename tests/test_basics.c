#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bmp_helper.h"
#include "decode.h"
#include "encode.h"
#include "fileio.h"
#include "format.h"
#include "image.h"
#include "utils.h"

/*
 * test_basics.c
 *
 * pins down how the code behaves today so the parser fixes that
 * come next cannot quietly break something that already worked
 *
 * load_bmp only takes a path for now, so images go through a temp
 * file until the parser can take a buffer directly
 */

/* writes a buffer to a temp file, loads it as a bmp, then deletes the file */
static StegStatus load_from_buffer(const uint8_t *data, size_t size, Image **out_image)
{
    char path[BMP_HELPER_PATH_SIZE];

    cr_assert_eq(bmp_write_temp(data, size, path), 0, "could not write temp file");

    StegStatus status = load_bmp(path, out_image);

    unlink(path);

    return status;
}

/* utils */

Test(utils, crc32_known_answer)
{
    /* the check value every crc32 ieee implementation has to give */
    const uint8_t input[] = "123456789";

    cr_assert_eq(crc32_compute(input, 9), 0xCBF43926u);
}

Test(utils, crc32_of_nothing_is_zero)
{
    cr_assert_eq(crc32_compute(NULL, 0), 0u);
}

Test(utils, little_endian_byte_order)
{
    uint8_t buffer[8];

    write_le16(buffer, 0x1122);
    cr_assert_eq(buffer[0], 0x22);
    cr_assert_eq(buffer[1], 0x11);
    cr_assert_eq(read_le16(buffer), 0x1122);

    write_le32(buffer, 0x11223344u);
    cr_assert_eq(buffer[0], 0x44);
    cr_assert_eq(buffer[3], 0x11);
    cr_assert_eq(read_le32(buffer), 0x11223344u);

    write_le64(buffer, 0x0102030405060708u);
    cr_assert_eq(buffer[0], 0x08);
    cr_assert_eq(buffer[7], 0x01);
    cr_assert_eq(read_le64(buffer), 0x0102030405060708u);
}

Test(utils, get_bit_counts_from_the_left)
{
    cr_assert_eq(get_bit(0x80, 0), 1);
    cr_assert_eq(get_bit(0x80, 7), 0);
    cr_assert_eq(get_bit(0x01, 7), 1);
    cr_assert_eq(get_bit(0x01, 0), 0);
}

Test(utils, set_lsb_only_touches_the_low_bit)
{
    cr_assert_eq(set_lsb(0xB4, 1), 0xB5);
    cr_assert_eq(set_lsb(0xB5, 0), 0xB4);
    cr_assert_eq(set_lsb(0xB5, 1), 0xB5);

    /* anything above bit zero in the new bit is ignored */
    cr_assert_eq(set_lsb(0x00, 0xFE), 0x00);
}

/* bmp loading */

/* loads one helper image and checks every field load_bmp fills in */
static void check_load(uint32_t width, uint32_t height, int top_down, uint32_t pixel_offset)
{
    size_t size = 0;
    uint8_t *file = bmp_make(width, height, top_down, pixel_offset, 0, &size);

    cr_assert_not_null(file);

    Image *image = NULL;

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_OK,
                 "width %u height %u top_down %d offset %u", width, height, top_down, pixel_offset);

    size_t stride = ((size_t)width * 3u + 3u) & ~(size_t)3u;

    cr_assert_eq(image->width, width);
    cr_assert_eq(image->height, height);
    cr_assert_eq(image->channels, 3);
    cr_assert_eq(image->row_stride, stride, "width %u", width);
    cr_assert_eq(image->data_size, stride * height);
    cr_assert_eq(image->top_down, top_down);
    cr_assert_eq(image->header_size, pixel_offset);
    cr_assert_eq(memcmp(image->header, file, pixel_offset), 0);
    cr_assert_eq(memcmp(image->data, &file[pixel_offset], image->data_size), 0);

    free_image(image);
    free(file);
}

Test(bmp, loads_every_padding_remainder)
{
    /* 101 to 104 covers all four values of width * 3 mod 4 */
    for (uint32_t width = 101; width <= 104; width++)
    {
        check_load(width, 9, 0, 54);
        check_load(width, 9, 1, 54);
    }
}

Test(bmp, keeps_a_larger_header)
{
    check_load(17, 5, 0, 138);
}

Test(bmp, rejects_missing_magic)
{
    size_t size = 0;
    uint8_t *file = bmp_make(4, 4, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    file[0] = 'X';

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_ERR_FORMAT);
    cr_assert_null(image);

    free(file);
}

Test(bmp, rejects_32_bits_per_pixel)
{
    size_t size = 0;
    uint8_t *file = bmp_make(4, 4, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    write_le16(&file[28], 32);

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_ERR_FORMAT);
    cr_assert_null(image);

    free(file);
}

/* overwrites the width and height fields and expects a format error */
static void check_bad_dimensions(uint32_t raw_width, uint32_t raw_height)
{
    size_t size = 0;
    uint8_t *file = bmp_make(4, 4, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    write_le32(&file[18], raw_width);
    write_le32(&file[22], raw_height);

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_ERR_FORMAT,
                 "width 0x%08x height 0x%08x", raw_width, raw_height);

    free(file);
}

Test(bmp, rejects_bad_dimensions)
{
    check_bad_dimensions(0, 4);
    check_bad_dimensions(4, 0);

    /* negative width, only height is allowed to be negative */
    check_bad_dimensions(0xFFFFFFFCu, 4);

    /* int32 min, negating it would overflow */
    check_bad_dimensions(4, 0x80000000u);

    check_bad_dimensions(65536, 1);
    check_bad_dimensions(1, 65536);
}

Test(bmp, rejects_truncated_pixels)
{
    size_t size = 0;
    uint8_t *file = bmp_make(5, 5, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    /* one byte short of the pixel data the header promises */
    cr_assert_eq(load_from_buffer(file, size - 1, &image), STEG_ERR_FORMAT);

    /* shorter than the smallest possible header */
    cr_assert_eq(load_from_buffer(file, 53, &image), STEG_ERR_FORMAT);

    free(file);
}

Test(bmp, rejects_pixel_offset_past_the_end)
{
    size_t size = 0;
    uint8_t *file = bmp_make(5, 5, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    write_le32(&file[10], (uint32_t)size + 1u);

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_ERR_FORMAT);

    free(file);
}

Test(bmp, save_writes_back_the_same_bytes)
{
    size_t size = 0;
    uint8_t *file = bmp_make(103, 7, 1, 138, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_OK);

    char path[BMP_HELPER_PATH_SIZE];

    cr_assert_eq(bmp_write_temp(file, 0, path), 0);
    cr_assert_eq(save_bmp(path, image), STEG_OK);

    uint8_t *saved = NULL;
    size_t saved_size = 0;

    cr_assert_eq(read_file(path, &saved, &saved_size), STEG_OK);
    unlink(path);

    cr_assert_eq(saved_size, size);
    cr_assert_eq(memcmp(saved, file, size), 0);

    free(saved);
    free_image(image);
    free(file);
}

/* encode and decode */

Test(stego, round_trip_through_a_saved_file)
{
    const char *message = "the quick brown fox jumps over the lazy dog";
    size_t message_size = strlen(message);

    FormatHeader header;
    memset(&header, 0, sizeof(header));

    header.version = FORMAT_VERSION;
    header.payload_type = PAYLOAD_TEXT;
    header.name_length = 10;
    memcpy(header.name, "secret.txt", 10);

    uint8_t *blob = NULL;
    size_t blob_size = 0;

    cr_assert_eq(format_serialize(&header, (const uint8_t *)message, message_size,
                                  &blob, &blob_size), STEG_OK);

    size_t size = 0;
    uint8_t *file = bmp_make(103, 37, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_OK);
    cr_assert_eq(encode_data(image, blob, blob_size), STEG_OK);

    char path[BMP_HELPER_PATH_SIZE];

    cr_assert_eq(bmp_write_temp(file, 0, path), 0);
    cr_assert_eq(save_bmp(path, image), STEG_OK);
    free_image(image);
    image = NULL;

    cr_assert_eq(load_bmp(path, &image), STEG_OK);
    unlink(path);

    uint8_t fixed[FORMAT_HEADER_SIZE];
    FormatHeader parsed;

    cr_assert_eq(decode_bytes(image, 0, FORMAT_HEADER_SIZE, fixed), STEG_OK);
    cr_assert_eq(format_parse_header(fixed, sizeof(fixed), image_usable_bytes(image) / 8,
                                     &parsed), STEG_OK);

    cr_assert_eq(parsed.payload_type, PAYLOAD_TEXT);
    cr_assert_eq(parsed.payload_length, message_size);
    cr_assert_eq(parsed.name_length, 10);

    uint8_t name[10];
    uint8_t recovered[64];

    cr_assert_eq(decode_bytes(image, FORMAT_HEADER_SIZE, 10, name), STEG_OK);
    cr_assert_eq(memcmp(name, "secret.txt", 10), 0);

    cr_assert_eq(decode_bytes(image, FORMAT_HEADER_SIZE + 10, message_size, recovered), STEG_OK);
    cr_assert_eq(memcmp(recovered, message, message_size), 0);
    cr_assert_eq(crc32_compute(recovered, message_size), parsed.crc);

    free_image(image);
    free(blob);
    free(file);
}

Test(stego, changes_only_low_bits_and_skips_padding)
{
    size_t size = 0;

    /* width 101 leaves one padding byte at the end of every row */
    uint8_t *file = bmp_make(101, 11, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_OK);

    /* fill the whole capacity with ones so every low bit is forced to 1 */
    size_t capacity = image_usable_bytes(image) / 8;
    uint8_t *blob = malloc(capacity);

    cr_assert_not_null(blob);
    memset(blob, 0xFF, capacity);

    cr_assert_eq(encode_data(image, blob, capacity), STEG_OK);

    const uint8_t *before = &file[54];
    size_t row_bytes = 101u * 3u;

    for (size_t i = 0; i < image->data_size; i++)
    {
        int delta = (int)image->data[i] - (int)before[i];

        cr_assert(delta >= -1 && delta <= 1, "byte %zu moved by %d", i, delta);

        if (i % image->row_stride >= row_bytes)
        {
            cr_assert_eq(image->data[i], before[i], "padding byte %zu changed", i);
        }
    }

    free(blob);
    free_image(image);
    free(file);
}

Test(stego, capacity_is_exact)
{
    size_t size = 0;
    uint8_t *file = bmp_make(10, 10, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_OK);

    size_t capacity = image_usable_bytes(image) / 8;
    uint8_t *blob = calloc(capacity + 1, 1);

    cr_assert_not_null(blob);

    /* one over must fail and must not touch a single pixel */
    cr_assert_eq(encode_data(image, blob, capacity + 1), STEG_ERR_CAPACITY);
    cr_assert_eq(memcmp(image->data, &file[54], image->data_size), 0);

    cr_assert_eq(encode_data(image, blob, capacity), STEG_OK);

    free(blob);
    free_image(image);
    free(file);
}

Test(stego, decode_refuses_to_read_past_the_end)
{
    size_t size = 0;
    uint8_t *file = bmp_make(10, 10, 0, 54, 0, &size);
    cr_assert_not_null(file);
    Image *image = NULL;
    uint8_t out[2];

    cr_assert_eq(load_from_buffer(file, size, &image), STEG_OK);

    size_t capacity = image_usable_bytes(image) / 8;

    cr_assert_eq(decode_bytes(image, capacity - 1, 1, out), STEG_OK);
    cr_assert_eq(decode_bytes(image, capacity - 1, 2, out), STEG_ERR_FORMAT);
    cr_assert_eq(decode_bytes(image, capacity + 1, 0, out), STEG_ERR_FORMAT);

    free_image(image);
    free(file);
}

/* payload header */

/* builds a valid fixed header for a payload of the given length */
static void make_header(uint8_t *buffer, uint64_t length)
{
    FormatHeader header;
    memset(&header, 0, sizeof(header));

    header.version = FORMAT_VERSION;
    header.payload_type = PAYLOAD_RAW;

    uint8_t *blob = NULL;
    size_t blob_size = 0;

    cr_assert_eq(format_serialize(&header, NULL, 0, &blob, &blob_size), STEG_OK);
    cr_assert_eq(blob_size, FORMAT_HEADER_SIZE);

    memcpy(buffer, blob, FORMAT_HEADER_SIZE);
    write_le64(&buffer[8], length);

    free(blob);
}

Test(format, header_round_trip)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];
    FormatHeader parsed;

    make_header(buffer, 0);

    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_OK);
    cr_assert_eq(parsed.version, FORMAT_VERSION);
    cr_assert_eq(parsed.payload_length, 0);
    cr_assert_eq(parsed.name_length, 0);

    /* crc32 of an empty payload */
    cr_assert_eq(parsed.crc, 0u);
}

Test(format, length_limit_is_inclusive)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];
    FormatHeader parsed;

    make_header(buffer, 100);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_OK);

    make_header(buffer, 101);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_ERR_FORMAT);
}

Test(format, rejects_bad_fixed_fields)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];
    FormatHeader parsed;

    make_header(buffer, 0);
    buffer[0] = 'X';
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    buffer[4] = 2;
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    buffer[7] = 1;
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    write_le16(&buffer[20], FORMAT_MAX_NAME + 1);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    cr_assert_eq(format_parse_header(buffer, FORMAT_HEADER_SIZE - 1, 100, &parsed), STEG_ERR_FORMAT);
}
