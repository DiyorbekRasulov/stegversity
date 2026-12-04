#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>

#include "bmp_helper.h"
#include "decode.h"
#include "encode.h"
#include "format.h"
#include "image.h"
#include "utils.h"

/*
 * test_encode.c
 *
 * the lsb encoder and decoder, run against images built in memory
 */

/* builds a helper bmp and parses it, failing the test if either step does */
static Image *make_image(uint32_t width, uint32_t height, uint8_t **out_file)
{
    size_t size = 0;
    uint8_t *file = bmp_make(width, height, 0, 54, 0, &size);
    Image *image = NULL;

    cr_assert_not_null(file);
    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);

    *out_file = file;

    return image;
}

Test(encode, round_trip_with_header_and_name)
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

    uint8_t *file = NULL;
    Image *image = make_image(103, 37, &file);

    cr_assert_eq(encode_data(image, blob, blob_size), STEG_OK);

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

Test(encode, changes_only_low_bits_and_skips_padding)
{
    uint8_t *file = NULL;

    /* width 101 leaves one padding byte at the end of every row */
    Image *image = make_image(101, 11, &file);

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
        else
        {
            /* usable bytes mod 8 at the very end are never written */
            size_t pixel_index = (i / image->row_stride) * row_bytes + i % image->row_stride;

            if (pixel_index < capacity * 8)
            {
                cr_assert_eq(image->data[i] & 1u, 1u, "pixel byte %zu missed its bit", i);
            }
        }
    }

    free(blob);
    free_image(image);
    free(file);
}

Test(encode, capacity_is_exact)
{
    uint8_t *file = NULL;
    Image *image = make_image(10, 10, &file);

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

Test(encode, empty_payload_changes_nothing)
{
    uint8_t *file = NULL;
    Image *image = make_image(10, 10, &file);
    uint8_t unused = 0;

    cr_assert_eq(encode_data(image, &unused, 0), STEG_OK);
    cr_assert_eq(memcmp(image->data, &file[54], image->data_size), 0);

    free_image(image);
    free(file);
}

Test(encode, decode_refuses_to_read_past_the_end)
{
    uint8_t *file = NULL;
    Image *image = make_image(10, 10, &file);
    uint8_t out[2];

    size_t capacity = image_usable_bytes(image) / 8;

    cr_assert_eq(decode_bytes(image, capacity - 1, 1, out), STEG_OK);
    cr_assert_eq(decode_bytes(image, capacity - 1, 2, out), STEG_ERR_FORMAT);
    cr_assert_eq(decode_bytes(image, capacity + 1, 0, out), STEG_ERR_FORMAT);

    free_image(image);
    free(file);
}

Test(encode, crc_catches_one_flipped_payload_bit)
{
    const uint8_t payload[] = "attack at dawn";
    size_t payload_size = sizeof(payload) - 1;

    FormatHeader header;
    memset(&header, 0, sizeof(header));
    header.version = FORMAT_VERSION;

    uint8_t *blob = NULL;
    size_t blob_size = 0;

    cr_assert_eq(format_serialize(&header, payload, payload_size, &blob, &blob_size), STEG_OK);

    uint8_t *file = NULL;
    Image *image = make_image(20, 20, &file);

    cr_assert_eq(encode_data(image, blob, blob_size), STEG_OK);

    /* flip the hidden bit in the carrier byte that holds payload bit 5 */
    image->data[FORMAT_HEADER_SIZE * 8 + 5] ^= 1u;

    uint8_t fixed[FORMAT_HEADER_SIZE];
    uint8_t recovered[32];
    FormatHeader parsed;

    cr_assert_eq(decode_bytes(image, 0, FORMAT_HEADER_SIZE, fixed), STEG_OK);
    cr_assert_eq(format_parse_header(fixed, sizeof(fixed), image_usable_bytes(image) / 8,
                                     &parsed), STEG_OK);
    cr_assert_eq(decode_bytes(image, FORMAT_HEADER_SIZE, payload_size, recovered), STEG_OK);

    cr_assert_neq(memcmp(recovered, payload, payload_size), 0);
    cr_assert_neq(crc32_compute(recovered, payload_size), parsed.crc);

    free_image(image);
    free(blob);
    free(file);
}
