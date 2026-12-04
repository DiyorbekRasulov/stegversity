#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>

#include "bmp_helper.h"
#include "format.h"
#include "steg.h"

/*
 * test_steg.c
 *
 * the layer the cli and the web page call, tested on buffers the
 * same way they use it
 */

/* makes a carrier and fails the test straight away if that did not work */
static uint8_t *make_carrier(uint32_t width, uint32_t height, size_t *size)
{
    uint8_t *file = bmp_make(width, height, 0, 54, 0, size);

    cr_assert_not_null(file);

    return file;
}

/* payload capacity of a carrier straight from its buffer */
static size_t capacity_of(const uint8_t *file, size_t size, size_t name_length, int encrypted)
{
    Image *image = NULL;

    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);

    size_t capacity = steg_capacity(image, name_length, encrypted);

    free_image(image);

    return capacity;
}

Test(steg, capacity_is_the_exact_formula)
{
    size_t size = 0;
    uint8_t *file = make_carrier(10, 10, &size);

    /* 300 usable bytes hold 37 bytes, minus the 22 byte header */
    cr_assert_eq(capacity_of(file, size, 0, 0), 37 - 22);
    cr_assert_eq(capacity_of(file, size, 5, 0), 37 - 22 - 5);
    cr_assert_eq(capacity_of(file, size, 15, 0), 0);
    cr_assert_eq(capacity_of(file, size, 16, 0), 0, "must not wrap below zero");

    free(file);

    file = make_carrier(40, 40, &size);

    /* 4800 usable bytes hold 600, encryption takes another 56 */
    cr_assert_eq(capacity_of(file, size, 0, 1), 600 - 22 - STEG_CRYPTO_OVERHEAD);

    free(file);
}

/* encodes and decodes a payload, checking everything that comes back */
static void round_trip(const uint8_t *payload, size_t payload_size, uint8_t type, const char *name)
{
    size_t size = 0;
    uint8_t *file = make_carrier(64, 48, &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(steg_encode(file, size, payload, payload_size, type, name,
                             &encoded, &encoded_size), STEG_OK);
    cr_assert_eq(encoded_size, size);

    StegPayload out;

    cr_assert_eq(steg_decode(encoded, encoded_size, &out), STEG_OK);
    cr_assert_eq(out.payload_type, type);
    cr_assert_eq(out.size, payload_size);
    cr_assert_not_null(out.data);

    if (payload_size > 0)
    {
        cr_assert_eq(memcmp(out.data, payload, payload_size), 0);
    }

    if (name == NULL)
    {
        cr_assert_eq(out.name_length, 0);
        cr_assert_str_eq(out.name, "");
    }
    else
    {
        cr_assert_str_eq(out.name, name);
    }

    steg_free_payload(&out);
    free(encoded);
    free(file);
}

Test(steg, round_trips_text_files_and_raw_bytes)
{
    const uint8_t bytes[] = { 0, 1, 2, 0xFF, 0x80, 0x0A };

    round_trip((const uint8_t *)"hello", 5, PAYLOAD_TEXT, NULL);
    round_trip(bytes, sizeof(bytes), PAYLOAD_FILE, "data.bin");
    round_trip(bytes, sizeof(bytes), PAYLOAD_RAW, NULL);
    round_trip(NULL, 0, PAYLOAD_TEXT, NULL);
}

Test(steg, encode_leaves_the_carrier_buffer_alone)
{
    size_t size = 0;
    uint8_t *file = make_carrier(20, 20, &size);
    uint8_t *copy = malloc(size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_not_null(copy);
    memcpy(copy, file, size);

    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"abc", 3, PAYLOAD_TEXT, NULL,
                             &encoded, &encoded_size), STEG_OK);
    cr_assert_eq(memcmp(file, copy, size), 0);

    free(encoded);
    free(copy);
    free(file);
}

Test(steg, exactly_at_capacity_fits_and_one_more_does_not)
{
    size_t size = 0;
    uint8_t *file = make_carrier(50, 30, &size);
    size_t capacity = capacity_of(file, size, 4, 0);
    uint8_t *payload = calloc(capacity + 1, 1);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_not_null(payload);

    cr_assert_eq(steg_encode(file, size, payload, capacity + 1, PAYLOAD_FILE, "a.gz",
                             &encoded, &encoded_size), STEG_ERR_CAPACITY);
    cr_assert_null(encoded);

    cr_assert_eq(steg_encode(file, size, payload, capacity, PAYLOAD_FILE, "a.gz",
                             &encoded, &encoded_size), STEG_OK);

    free(encoded);
    free(payload);
    free(file);
}

Test(steg, header_alone_has_to_fit)
{
    size_t size = 0;

    /* 48 usable bytes hold 6, not enough for the 22 byte header */
    uint8_t *file = make_carrier(4, 4, &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(steg_encode(file, size, NULL, 0, PAYLOAD_TEXT, NULL, &encoded, &encoded_size),
                 STEG_ERR_CAPACITY);

    StegPayload out;

    cr_assert_eq(steg_decode(file, size, &out), STEG_ERR_FORMAT);

    free(file);
}

Test(steg, rejects_bad_arguments)
{
    size_t size = 0;
    uint8_t *file = make_carrier(20, 20, &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    char long_name[FORMAT_MAX_NAME + 2];

    memset(long_name, 'a', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';

    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"x", 1, 3, NULL,
                             &encoded, &encoded_size), STEG_ERR_USAGE);
    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"x", 1, PAYLOAD_FILE, long_name,
                             &encoded, &encoded_size), STEG_ERR_USAGE);
    cr_assert_eq(steg_encode(file, size, NULL, 5, PAYLOAD_TEXT, NULL,
                             &encoded, &encoded_size), STEG_ERR_USAGE);

    free(file);
}

Test(steg, clean_image_has_nothing_to_decode)
{
    size_t size = 0;
    uint8_t *file = make_carrier(30, 30, &size);
    StegPayload out;

    cr_assert_eq(steg_decode(file, size, &out), STEG_ERR_FORMAT);
    cr_assert_null(out.data);

    free(file);
}

/*
 * encodes "secret" and hands back the encoded image for a test to damage
 *
 * 32 pixels wide is 96 bytes a row with no padding, so carrier byte n
 * is simply file byte 54 + n
 */
static uint8_t *encode_secret(size_t *out_size)
{
    size_t size = 0;
    uint8_t *file = make_carrier(32, 32, &size);
    uint8_t *encoded = NULL;

    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"secret", 6, PAYLOAD_TEXT, NULL,
                             &encoded, out_size), STEG_OK);

    free(file);

    return encoded;
}

Test(steg, crc_mismatch_returns_nothing)
{
    size_t size = 0;
    uint8_t *encoded = encode_secret(&size);
    StegPayload out;

    /* the low bit of the carrier byte holding the first payload bit */
    encoded[54 + FORMAT_HEADER_SIZE * 8] ^= 1u;

    cr_assert_eq(steg_decode(encoded, size, &out), STEG_ERR_CORRUPT);
    cr_assert_null(out.data);
    cr_assert_eq(out.size, 0);

    free(encoded);
}

Test(steg, encrypted_flag_needs_a_crypto_build)
{
    size_t size = 0;
    uint8_t *encoded = encode_secret(&size);
    StegPayload out;

    /* flags is header byte 5, its lowest bit sits in carrier byte 5 * 8 + 7 */
    encoded[54 + 5 * 8 + 7] |= 1u;

    cr_assert_eq(steg_decode(encoded, size, &out), STEG_ERR_CRYPTO);
    cr_assert_null(out.data);

    free(encoded);
}

Test(steg, safe_names)
{
    cr_assert(steg_name_is_safe("notes.pdf", 9));
    cr_assert(steg_name_is_safe("...", 3));
    cr_assert(steg_name_is_safe(".hidden", 7));
}

Test(steg, unsafe_names)
{
    cr_assert_not(steg_name_is_safe("", 0));
    cr_assert_not(steg_name_is_safe(NULL, 0));
    cr_assert_not(steg_name_is_safe(".", 1));
    cr_assert_not(steg_name_is_safe("..", 2));
    cr_assert_not(steg_name_is_safe("../evil", 7));
    cr_assert_not(steg_name_is_safe("/etc/passwd", 11));
    cr_assert_not(steg_name_is_safe("a/b", 3));
    cr_assert_not(steg_name_is_safe("..\\evil", 7));
    cr_assert_not(steg_name_is_safe("a\nb", 3));
    cr_assert_not(steg_name_is_safe("a\x1b[2Jb", 6));
    cr_assert_not(steg_name_is_safe("a\x7f", 2));

    /* a nul inside the stored bytes would cut the name short at fopen */
    cr_assert_not(steg_name_is_safe("ok.txt\0../x", 11));
}
