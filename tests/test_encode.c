#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>

#include "bmp_helper.h"
#include "decode.h"
#include "encode.h"
#include "format.h"
#include "image.h"
#include "utils.h"

// every existing test here is about replacing the low bit
static const EmbedMethod replace = { 0 };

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

    cr_assert_eq(encode_data(image, blob, blob_size, &replace), STEG_OK);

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

    cr_assert_eq(encode_data(image, blob, capacity, &replace), STEG_OK);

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
    cr_assert_eq(encode_data(image, blob, capacity + 1, &replace), STEG_ERR_CAPACITY);
    cr_assert_eq(memcmp(image->data, &file[54], image->data_size), 0);

    cr_assert_eq(encode_data(image, blob, capacity, &replace), STEG_OK);

    free(blob);
    free_image(image);
    free(file);
}

Test(encode, empty_payload_changes_nothing)
{
    uint8_t *file = NULL;
    Image *image = make_image(10, 10, &file);
    uint8_t unused = 0;

    cr_assert_eq(encode_data(image, &unused, 0, &replace), STEG_OK);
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

    cr_assert_eq(encode_data(image, blob, blob_size, &replace), STEG_OK);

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

/* ---- lsb matching ---- */

static EmbedMethod matching(uint8_t seed)
{
    EmbedMethod method;

    method.match = 1;

    for (size_t i = 0; i < sizeof(method.key); i++)
    {
        method.key[i] = (uint8_t)(seed + i * 11u);
    }

    return method;
}

Test(encode, matching_sets_the_parity_and_moves_by_at_most_one)
{
    EmbedMethod method = matching(1);

    for (unsigned int value = 0; value < 256; value++)
    {
        for (uint8_t bit = 0; bit < 2; bit++)
        {
            for (uint64_t sample = 0; sample < 16; sample++)
            {
                uint8_t out = embed_bit((uint8_t)value, bit, &method, sample);
                int delta = (int)out - (int)value;

                cr_assert_eq(out & 1u, bit, "value %u bit %u", value, bit);
                cr_assert(delta >= -1 && delta <= 1, "value %u went to %u", value, out);

                // a byte that already holds the bit is left alone
                if ((value & 1u) == bit)
                {
                    cr_assert_eq(out, value);
                }
            }
        }
    }
}

Test(encode, matching_steps_inwards_at_0_and_255)
{
    EmbedMethod method = matching(1);

    for (uint64_t sample = 0; sample < 64; sample++)
    {
        cr_assert_eq(embed_bit(0, 1, &method, sample), 1);
        cr_assert_eq(embed_bit(255, 0, &method, sample), 254);
        cr_assert_eq(embed_bit(0, 0, &method, sample), 0);
        cr_assert_eq(embed_bit(255, 1, &method, sample), 255);
    }
}

Test(encode, replacing_never_crosses_a_pair)
{
    for (unsigned int value = 0; value < 256; value++)
    {
        cr_assert_eq(embed_bit((uint8_t)value, 0, &replace, 0), value & 0xFEu);
        cr_assert_eq(embed_bit((uint8_t)value, 1, &replace, 0), value | 1u);
    }
}

#ifdef HAVE_SODIUM

/* the steps have to go both ways about equally, otherwise matching has an asymmetry of its own */
Test(encode, matching_steps_up_and_down_about_equally)
{
    EmbedMethod method = matching(7);
    size_t up = 0;

    for (uint64_t sample = 0; sample < 10000; sample++)
    {
        up += embed_bit(100, 1, &method, sample) == 101;
    }

    /* 10000 fair coins land within 5000 +- 300 far beyond 99.9% of the time, and the key is fixed */
    cr_assert(up > 4700 && up < 5300, "%zu of 10000 steps went up", up);
}

Test(encode, matching_steps_depend_on_the_key)
{
    EmbedMethod a = matching(7);
    EmbedMethod again = matching(7);
    EmbedMethod b = matching(8);
    size_t same = 0;

    for (uint64_t sample = 0; sample < 1000; sample++)
    {
        uint8_t x = embed_bit(100, 1, &a, sample);

        cr_assert_eq(x, embed_bit(100, 1, &again, sample));
        same += x == embed_bit(100, 1, &b, sample);
    }

    // two unrelated keys agree on about half the coins
    cr_assert(same > 400 && same < 600, "%zu of 1000 steps matched under another key", same);
}

/* 0x80 holding a 1 can step down to 0x7f, one step that changes every bit */
Test(encode, a_step_down_from_0x80_flips_every_bit)
{
    EmbedMethod method = matching(7);
    int found = 0;

    for (uint64_t sample = 0; sample < 64 && !found; sample++)
    {
        found = embed_bit(0x80, 1, &method, sample) == 0x7F;
    }

    cr_assert(found);
}

Test(encode, matched_image_decodes_and_moves_each_byte_by_at_most_one)
{
    uint8_t *file = NULL;
    Image *image = make_image(101, 13, &file);
    size_t samples = image_usable_bytes(image);
    size_t capacity = samples / 8;
    uint8_t *before = malloc(samples);
    uint8_t *blob = malloc(capacity);
    uint8_t *back = malloc(capacity);
    EmbedMethod method = matching(3);
    size_t crossed = 0;

    cr_assert(before != NULL && blob != NULL && back != NULL);

    for (size_t i = 0; i < samples; i++)
    {
        before[i] = *image_byte_at(image, i);
    }

    for (size_t i = 0; i < capacity; i++)
    {
        blob[i] = (uint8_t)(i * 37u + 11u);
    }

    cr_assert_eq(encode_data(image, blob, capacity, &method), STEG_OK);
    cr_assert_eq(decode_bytes(image, 0, capacity, back), STEG_OK);
    cr_assert_eq(memcmp(back, blob, capacity), 0);

    for (size_t i = 0; i < samples; i++)
    {
        int delta = (int)*image_byte_at(image, i) - (int)before[i];

        cr_assert(delta >= -1 && delta <= 1, "sample %zu moved by %d", i, delta);

        /* a change above bit 0 is the step into the next pair that replacing never makes */
        crossed += ((*image_byte_at(image, i) ^ before[i]) & 0xFEu) != 0;
    }

    cr_assert_gt(crossed, 0);

    free(back);
    free(blob);
    free(before);
    free_image(image);
    free(file);
}

#endif

/*
 * the cursor the encoder and decoder walk with has to land on exactly
 * the byte image_byte_at gives, from any starting point, widths 5 and 7
 * leave 1 and 3 padding bytes per row and width 4 leaves none
 */
Test(encode, cursor_walks_the_same_bytes_as_byte_at)
{
    const uint32_t widths[] = { 4, 5, 7 };

    for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); w++)
    {
        uint8_t *file = NULL;
        Image *image = make_image(widths[w], 6, &file);
        size_t usable = image_usable_bytes(image);

        for (size_t start = 0; start < usable; start++)
        {
            ImageCursor cursor;

            image_cursor_start(&cursor, image, start);

            for (size_t index = start; index < usable; index++)
            {
                cr_assert_eq(image_cursor_next(&cursor), image_byte_at(image, index),
                             "width %u, start %zu, index %zu", widths[w], start, index);
            }
        }

        free_image(image);
        free(file);
    }
}
