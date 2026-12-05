#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

Test(steg, encrypted_flag_without_a_password_is_refused)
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

/*
 * seeded random round trips
 *
 * the seed comes from STEG_TEST_SEED if it is set and the clock if
 * not, and every assert that depends on the seed prints it, so a
 * failure can be run again exactly with STEG_TEST_SEED=<seed> make test
 */

/* xorshift32, plenty for picking test sizes and the same on every machine */
static uint32_t next_random(uint32_t *state)
{
    uint32_t x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    *state = x;

    return x;
}

static uint32_t test_seed(void)
{
    const char *from_env = getenv("STEG_TEST_SEED");

    if (from_env != NULL)
    {
        return (uint32_t)strtoul(from_env, NULL, 10);
    }

    return (uint32_t)time(NULL);
}

/* one encode and decode of size random bytes, checking the result */
static void random_round_trip(uint32_t width, uint32_t height, int top_down,
                              size_t payload_size, uint32_t *state, uint32_t seed)
{
    size_t size = 0;
    uint8_t *file = bmp_make(width, height, top_down, 54, 0, &size);
    uint8_t *payload = malloc(payload_size + 1);

    cr_assert_not_null(file);
    cr_assert_not_null(payload);

    for (size_t i = 0; i < payload_size; i++)
    {
        payload[i] = (uint8_t)next_random(state);
    }

    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(steg_encode(file, size, payload, payload_size, PAYLOAD_RAW, NULL,
                             &encoded, &encoded_size), STEG_OK,
                 "seed %u width %u height %u top_down %d size %zu",
                 seed, width, height, top_down, payload_size);

    StegPayload out;

    cr_assert_eq(steg_decode(encoded, encoded_size, &out), STEG_OK,
                 "seed %u width %u height %u top_down %d size %zu",
                 seed, width, height, top_down, payload_size);
    cr_assert_eq(out.size, payload_size, "seed %u", seed);
    cr_assert_eq(memcmp(out.data, payload, payload_size), 0,
                 "seed %u width %u height %u top_down %d size %zu",
                 seed, width, height, top_down, payload_size);

    steg_free_payload(&out);
    free(encoded);
    free(payload);
    free(file);
}

Test(steg, seeded_random_round_trips)
{
    uint32_t seed = test_seed();

    /* xorshift gets stuck on zero forever so zero is nudged */
    uint32_t state = seed == 0 ? 1u : seed;

    for (uint32_t width = 1; width <= 64; width++)
    {
        for (int top_down = 0; top_down <= 1; top_down++)
        {
            uint32_t height = 1 + next_random(&state) % 24;
            size_t usable = (size_t)width * 3u * height;

            /* too small for the header, encode has to say so and stop */
            if (usable / 8 < FORMAT_HEADER_SIZE)
            {
                size_t size = 0;
                uint8_t *file = bmp_make(width, height, top_down, 54, 0, &size);
                uint8_t *encoded = NULL;
                size_t encoded_size = 0;

                cr_assert_not_null(file);
                cr_assert_eq(steg_encode(file, size, NULL, 0, PAYLOAD_RAW, NULL,
                                         &encoded, &encoded_size), STEG_ERR_CAPACITY,
                             "seed %u width %u height %u", seed, width, height);

                free(file);
                continue;
            }

            size_t capacity = usable / 8 - FORMAT_HEADER_SIZE;

            /* both ends every time, plus two sizes somewhere in between */
            random_round_trip(width, height, top_down, 0, &state, seed);
            random_round_trip(width, height, top_down, capacity, &state, seed);
            random_round_trip(width, height, top_down, next_random(&state) % (capacity + 1), &state, seed);
            random_round_trip(width, height, top_down, next_random(&state) % (capacity + 1), &state, seed);
        }
    }
}

/*
 * every prefix of a valid encoded image has to be refused cleanly
 *
 * each prefix gets its own buffer of exactly that length, so under
 * make sanitize a read even one byte past the end stops the test
 */
Test(steg, every_truncation_is_an_error)
{
    size_t size = 0;
    uint8_t *file = make_carrier(24, 16, &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"hidden", 6, PAYLOAD_TEXT, NULL,
                             &encoded, &encoded_size), STEG_OK);

    for (size_t length = 0; length < encoded_size; length++)
    {
        /* plus one so a zero length prefix still gets a real pointer */
        uint8_t *prefix = malloc(length + 1);

        cr_assert_not_null(prefix);
        memcpy(prefix, encoded, length);

        StegPayload out;
        Image *image = NULL;

        cr_assert_neq(steg_decode(prefix, length, &out), STEG_OK, "prefix of %zu bytes", length);
        cr_assert_null(out.data);

        cr_assert_neq(bmp_parse(prefix, length, &image), STEG_OK, "prefix of %zu bytes", length);
        cr_assert_null(image);

        free(prefix);
    }

    free(encoded);
    free(file);
}

/*
 * flips each of the 176 bits of the fixed header one at a time
 *
 * the crc only covers the payload, so a flip that leaves every header
 * field valid and leaves the payload where it was gets through, for
 * this text payload that is exactly one bit, the low bit of the payload
 * type, which turns text into raw and the decode succeeds with the wrong
 * type, a file payload would let a different type bit through instead
 *
 * every other flip is caught, by the magic, version, flag, type and
 * reserved checks, by the length limit, or by the crc when the length,
 * name length or crc field changes
 *
 * a crc over the header as well would catch the type flip, it was left
 * out to keep the version 1 layout the same, encryption should
 * authenticate the header when it is added
 */
Test(steg, header_bit_flips_are_caught_except_payload_type)
{
    const uint8_t message[] = "attack at dawn";
    size_t message_size = sizeof(message) - 1;

    /* 32 wide has no row padding so hidden bit n is file byte 54 + n */
    size_t size = 0;
    uint8_t *file = make_carrier(32, 32, &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(steg_encode(file, size, message, message_size, PAYLOAD_TEXT, "note.txt",
                             &encoded, &encoded_size), STEG_OK);

    uint8_t *damaged = malloc(encoded_size);

    cr_assert_not_null(damaged);

    int got_through = 0;

    for (size_t bit = 0; bit < FORMAT_HEADER_SIZE * 8; bit++)
    {
        memcpy(damaged, encoded, encoded_size);
        damaged[54 + bit] ^= 1u;

        StegPayload out;
        StegStatus status = steg_decode(damaged, encoded_size, &out);

        if (status != STEG_OK)
        {
            cr_assert_null(out.data, "bit %zu", bit);
            continue;
        }

        got_through++;

        /* header byte 6, sent high bit first, so its low bit is bit 55 */
        cr_assert_eq(bit, 6 * 8 + 7, "header bit %zu got through", bit);
        cr_assert_eq(out.payload_type, PAYLOAD_RAW);
        cr_assert_eq(out.size, message_size);
        cr_assert_eq(memcmp(out.data, message, message_size), 0);

        steg_free_payload(&out);
    }

    cr_assert_eq(got_through, 1);

    /* the stored name is not covered by the crc either, a flip there changes the name */
    memcpy(damaged, encoded, encoded_size);
    damaged[54 + FORMAT_HEADER_SIZE * 8 + 7] ^= 1u;

    StegPayload out;

    cr_assert_eq(steg_decode(damaged, encoded_size, &out), STEG_OK);
    cr_assert_str_eq(out.name, "oote.txt");

    steg_free_payload(&out);
    free(damaged);
    free(encoded);
    free(file);
}

/*
 * every method with and without a password, at full capacity with a
 * name, has to give back exactly what went in, the decoder is never
 * told which method was used
 */
#ifdef HAVE_SODIUM

Test(steg, every_method_and_password_combination_round_trips)
{
    size_t size = 0;
    uint8_t *file = make_carrier(48, 40, &size);

    for (int match = 0; match <= 1; match++)
    {
        for (int keyed = 0; keyed <= 1; keyed++)
        {
            const char *password = keyed ? "hunter2" : NULL;
            size_t capacity = capacity_of(file, size, 8, keyed);
            uint8_t *payload = malloc(capacity);
            uint8_t *encoded = NULL;
            size_t encoded_size = 0;
            StegPayload out;
            StegStatus status;

            cr_assert_not_null(payload);

            for (size_t i = 0; i < capacity; i++)
            {
                payload[i] = (uint8_t)(i * 29u + (unsigned int)(match * 2 + keyed));
            }

            if (match)
            {
                status = steg_encode_matched(file, size, payload, capacity, PAYLOAD_FILE, "data.bin",
                                             password, &encoded, &encoded_size);
            }
            else if (keyed)
            {
                status = steg_encode_encrypted(file, size, payload, capacity, PAYLOAD_FILE, "data.bin",
                                               password, &encoded, &encoded_size);
            }
            else
            {
                status = steg_encode(file, size, payload, capacity, PAYLOAD_FILE, "data.bin",
                                     &encoded, &encoded_size);
            }

            cr_assert_eq(status, STEG_OK, "match %d keyed %d", match, keyed);

            status = keyed ? steg_decode_encrypted(encoded, encoded_size, password, &out)
                           : steg_decode(encoded, encoded_size, &out);

            cr_assert_eq(status, STEG_OK, "match %d keyed %d", match, keyed);
            cr_assert_eq(out.size, capacity);
            cr_assert_eq(memcmp(out.data, payload, capacity), 0, "match %d keyed %d", match, keyed);
            cr_assert_str_eq(out.name, "data.bin");

            // the same pixel bytes, each moved by at most one whichever method wrote them
            for (size_t i = 54; i < size; i++)
            {
                int delta = (int)encoded[i] - (int)file[i];

                cr_assert(delta >= -1 && delta <= 1, "byte %zu moved by %d", i, delta);
            }

            steg_free_payload(&out);
            free(encoded);
            free(payload);
        }
    }

    free(file);
}

Test(steg, matching_refuses_what_replacing_refuses)
{
    size_t size = 0;
    uint8_t *file = make_carrier(16, 16, &size);
    size_t capacity = capacity_of(file, size, 0, 0);
    uint8_t *payload = calloc(capacity + 1, 1);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_not_null(payload);
    cr_assert_eq(steg_encode_matched(file, size, payload, capacity + 1, PAYLOAD_RAW, NULL, NULL,
                                     &encoded, &encoded_size), STEG_ERR_CAPACITY);
    cr_assert_null(encoded);

    free(payload);
    free(file);
}

#else

Test(steg, a_build_without_libsodium_refuses_matching)
{
    size_t size = 0;
    uint8_t *file = make_carrier(16, 16, &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(steg_encode_matched(file, size, (const uint8_t *)"a", 1, PAYLOAD_TEXT, NULL, NULL,
                                     &encoded, &encoded_size), STEG_ERR_CRYPTO);
    cr_assert_null(encoded);

    free(file);
}

#endif
