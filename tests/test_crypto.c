#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>

#include "bmp_helper.h"
#include "crypto.h"
#include "fileio.h"
#include "format.h"
#include "steg.h"
#include "utils.h"

/*
 * test_crypto.c
 *
 * the version 1 encrypted layout, plaintext header then salt, nonce,
 * ciphertext and tag, which --encrypt wrote before keyed mode and which
 * the decoder still has to read, plus the build without libsodium
 * refusing instead of storing plaintext, keyed mode is in test_keyed.c
 *
 * 32 pixels wide is 96 bytes a row with no padding, so hidden bit n
 * is file byte 54 + n, and hidden byte k starts at file byte 54 + 8k
 */

static const uint8_t message[] = "meet me at the old bridge";
#define MESSAGE_SIZE (sizeof(message) - 1)

static uint8_t *make_carrier(size_t *size)
{
    uint8_t *file = bmp_make(32, 32, 0, 54, 0, size);

    cr_assert_not_null(file);

    return file;
}

#ifdef HAVE_SODIUM

/* encrypts the message under a name in the version 1 layout and hands back the encoded image */
static uint8_t *seal(const char *name, size_t *out_size)
{
    size_t size = 0;
    uint8_t *file = make_carrier(&size);
    uint8_t *encoded = NULL;

    cr_assert_eq(steg_encode_encrypted_v1(file, size, message, MESSAGE_SIZE, PAYLOAD_FILE, name,
                                          "hunter2", &encoded, out_size), STEG_OK);

    free(file);

    return encoded;
}

/* flips the low bit of hidden bit number bit */
static void flip(uint8_t *image, size_t bit)
{
    image[54 + bit] ^= 1u;
}

static uint8_t read_hidden(const uint8_t *image, size_t k)
{
    unsigned int value = 0;

    for (size_t b = 0; b < 8; b++)
    {
        value = (value << 1) | (image[54 + k * 8 + b] & 1u);
    }

    return (uint8_t)value;
}

static void write_hidden(uint8_t *image, size_t k, uint8_t value)
{
    for (size_t b = 0; b < 8; b++)
    {
        unsigned int bit = ((unsigned int)value >> (7 - b)) & 1u;
        image[54 + k * 8 + b] = (uint8_t)((image[54 + k * 8 + b] & 0xFEu) | bit);
    }
}

/* decoding has to fail with crypto and hand nothing back */
static void assert_refused(const uint8_t *image, size_t size, const char *password)
{
    StegPayload out;

    cr_assert_eq(steg_decode_encrypted(image, size, password, &out), STEG_ERR_CRYPTO);
    cr_assert_null(out.data);
    cr_assert_eq(out.size, 0);
}

Test(crypto, round_trip_with_the_right_password)
{
    size_t size = 0;
    uint8_t *encoded = seal("plan.txt", &size);
    StegPayload out;

    cr_assert_eq(steg_decode_encrypted(encoded, size, "hunter2", &out), STEG_OK);
    cr_assert_eq(out.size, MESSAGE_SIZE);
    cr_assert_eq(memcmp(out.data, message, MESSAGE_SIZE), 0);
    cr_assert_eq(out.payload_type, PAYLOAD_FILE);
    cr_assert_str_eq(out.name, "plan.txt");

    steg_free_payload(&out);
    free(encoded);
}

Test(crypto, empty_message_round_trips)
{
    size_t size = 0;
    uint8_t *file = make_carrier(&size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    StegPayload out;

    cr_assert_eq(steg_encode_encrypted_v1(file, size, NULL, 0, PAYLOAD_TEXT, NULL, "pw",
                                          &encoded, &encoded_size), STEG_OK);
    cr_assert_eq(steg_decode_encrypted(encoded, encoded_size, "pw", &out), STEG_OK);
    cr_assert_eq(out.size, 0);
    cr_assert_not_null(out.data);

    steg_free_payload(&out);
    free(encoded);
    free(file);
}

Test(crypto, header_says_encrypted_and_counts_the_overhead)
{
    size_t size = 0;
    uint8_t *encoded = seal(NULL, &size);
    uint8_t fixed[FORMAT_HEADER_SIZE];
    FormatHeader header;

    for (size_t i = 0; i < FORMAT_HEADER_SIZE; i++)
    {
        fixed[i] = read_hidden(encoded, i);
    }

    cr_assert_eq(format_parse_header(fixed, sizeof(fixed), 384, &header), STEG_OK);
    cr_assert_eq(header.flags, FORMAT_FLAG_ENCRYPTED);
    cr_assert_eq(header.payload_length, MESSAGE_SIZE + STEG_CRYPTO_OVERHEAD);

    free(encoded);
}

Test(crypto, same_input_twice_gives_different_images)
{
    size_t size_a = 0;
    size_t size_b = 0;
    uint8_t *a = seal(NULL, &size_a);
    uint8_t *b = seal(NULL, &size_b);

    /* fresh salt and nonce every time, so nothing repeats between encodes */
    cr_assert_eq(size_a, size_b);
    cr_assert_neq(memcmp(a, b, size_a), 0);

    free(b);
    free(a);
}

Test(crypto, wrong_password_is_refused)
{
    size_t size = 0;
    uint8_t *encoded = seal(NULL, &size);

    assert_refused(encoded, size, "hunter3");
    assert_refused(encoded, size, "");

    free(encoded);
}

Test(crypto, no_password_is_refused)
{
    size_t size = 0;
    uint8_t *encoded = seal(NULL, &size);
    StegPayload out;

    cr_assert_eq(steg_decode(encoded, size, &out), STEG_ERR_CRYPTO);
    cr_assert_null(out.data);
    cr_assert_eq(steg_decode_encrypted(encoded, size, NULL, &out), STEG_ERR_USAGE);

    free(encoded);
}

/*
 * the crc would catch these on its own, so the crc is rewritten to
 * match the damaged bytes, which leaves the tag as the only thing
 * that can notice, the way it would be for someone changing the data
 * on purpose
 */
Test(crypto, tag_catches_changes_even_when_the_crc_is_fixed_up)
{
    size_t size = 0;
    uint8_t *encoded = seal("a.txt", &size);
    uint8_t *damaged = malloc(size);
    size_t start = FORMAT_HEADER_SIZE + 5;
    size_t stored_size = MESSAGE_SIZE + STEG_CRYPTO_OVERHEAD;
    uint8_t stored[MESSAGE_SIZE + STEG_CRYPTO_OVERHEAD];

    /*
     * the first salt byte, first nonce byte, first ciphertext byte and
     * last tag byte, every one costs a full argon2id run so not all of them
     */
    size_t picks[] = { 0, CRYPTO_SALT_SIZE, CRYPTO_SALT_SIZE + CRYPTO_NONCE_SIZE, stored_size - 1 };

    cr_assert_not_null(damaged);

    for (size_t p = 0; p < sizeof(picks) / sizeof(picks[0]); p++)
    {
        size_t k = picks[p];

        memcpy(damaged, encoded, size);

        for (size_t i = 0; i < stored_size; i++)
        {
            stored[i] = read_hidden(damaged, start + i);
        }

        stored[k] ^= 0x01u;
        write_hidden(damaged, start + k, stored[k]);

        uint8_t crc[4];
        write_le32(crc, crc32_compute(stored, stored_size));

        for (size_t i = 0; i < 4; i++)
        {
            write_hidden(damaged, 16 + i, crc[i]);
        }

        assert_refused(damaged, size, "hunter2");
    }

    free(damaged);
    free(encoded);
}

Test(crypto, every_changed_stored_byte_is_refused)
{
    size_t size = 0;
    uint8_t *encoded = seal("a.txt", &size);
    uint8_t *damaged = malloc(size);
    size_t start = FORMAT_HEADER_SIZE + 5;

    cr_assert_not_null(damaged);

    /* salt, nonce, ciphertext and tag, one flipped bit in each byte, all caught by the crc */
    for (size_t k = 0; k < MESSAGE_SIZE + STEG_CRYPTO_OVERHEAD; k++)
    {
        memcpy(damaged, encoded, size);
        flip(damaged, (start + k) * 8 + 7);
        assert_refused(damaged, size, "hunter2");
    }

    free(damaged);
    free(encoded);
}

Test(crypto, changed_header_bytes_are_refused)
{
    size_t size = 0;
    uint8_t *encoded = seal("a.txt", &size);
    uint8_t *damaged = malloc(size);

    cr_assert_not_null(damaged);

    /*
     * the low bit of the payload type turns file (2) into 3, which the
     * parser refuses, so the high bit of the type byte is used instead,
     * file (2) becomes raw (0), which only the tag can catch
     */
    memcpy(damaged, encoded, size);
    flip(damaged, 6 * 8 + 6);
    assert_refused(damaged, size, "hunter2");

    /* a byte of the stored name, also only covered by the tag */
    memcpy(damaged, encoded, size);
    flip(damaged, (FORMAT_HEADER_SIZE + 2) * 8 + 7);
    assert_refused(damaged, size, "hunter2");

    /* a crc byte, left out of the associated data but checked first */
    memcpy(damaged, encoded, size);
    flip(damaged, 16 * 8 + 7);
    assert_refused(damaged, size, "hunter2");

    free(damaged);
    free(encoded);
}

Test(crypto, exactly_at_encrypted_capacity_fits_and_one_more_does_not)
{
    size_t size = 0;
    uint8_t *file = make_carrier(&size);

    /*
     * 32 by 32 is 3072 bytes, so 384 bytes of room before the header,
     * keyed mode lands on the same number by a different route, which
     * is why steg_capacity with encrypted set fits both
     */
    size_t capacity = 384 - 22 - 56;

    uint8_t *payload = calloc(capacity + 1, 1);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    StegPayload out;

    cr_assert_not_null(payload);
    cr_assert_eq(steg_encode_encrypted_v1(file, size, payload, capacity + 1, PAYLOAD_RAW, NULL,
                                          "pw", &encoded, &encoded_size), STEG_ERR_CAPACITY);
    cr_assert_null(encoded);
    cr_assert_eq(steg_encode_encrypted_v1(file, size, payload, capacity, PAYLOAD_RAW, NULL,
                                          "pw", &encoded, &encoded_size), STEG_OK);
    cr_assert_eq(steg_decode_encrypted(encoded, encoded_size, "pw", &out), STEG_OK);
    cr_assert_eq(out.size, capacity);

    steg_free_payload(&out);
    free(encoded);
    free(payload);
    free(file);
}

Test(crypto, encrypted_flag_on_a_payload_too_short_for_the_overhead)
{
    size_t size = 0;
    uint8_t *file = make_carrier(&size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(steg_encode(file, size, (const uint8_t *)"secret", 6, PAYLOAD_TEXT, NULL,
                             &encoded, &encoded_size), STEG_OK);

    /* flags is header byte 5, its lowest bit is hidden bit 5 * 8 + 7 */
    flip(encoded, 5 * 8 + 7);

    /* 6 stored bytes cannot hold salt, nonce and tag, so it stops before any malloc */
    assert_refused(encoded, encoded_size, "pw");

    free(encoded);
    free(file);
}

Test(crypto, a_plain_file_decodes_with_a_password_too)
{
    size_t size = 0;
    uint8_t *file = make_carrier(&size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    StegPayload out;

    cr_assert_eq(steg_encode(file, size, message, MESSAGE_SIZE, PAYLOAD_TEXT, NULL,
                             &encoded, &encoded_size), STEG_OK);
    cr_assert_eq(steg_decode_encrypted(encoded, encoded_size, "anything", &out), STEG_OK);
    cr_assert_eq(out.size, MESSAGE_SIZE);

    steg_free_payload(&out);
    free(encoded);
    free(file);
}

/* written by the release before keyed mode, not by this code, see tests/fixtures/make_fixtures.py */
Test(crypto, an_image_the_old_release_encrypted_still_decodes)
{
    uint8_t *data = NULL;
    size_t size = 0;
    StegPayload out;

    cr_assert_eq(read_file("tests/fixtures/v1_encrypted.bmp", &data, &size), STEG_OK,
                 "could not read the fixture, run make test from the top of the repo");
    cr_assert_eq(steg_decode_encrypted(data, size, "hunter2", &out), STEG_OK);
    cr_assert_eq(out.size, 20);
    cr_assert_eq(memcmp(out.data, "written by version 1", 20), 0);
    cr_assert_eq(out.payload_type, PAYLOAD_TEXT);
    steg_free_payload(&out);

    assert_refused(data, size, "hunter3");

    free(data);
}

#else

Test(crypto, a_build_without_libsodium_refuses_to_encrypt)
{
    size_t size = 0;
    uint8_t *file = make_carrier(&size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    cr_assert_eq(crypto_available(), 0);
    cr_assert_eq(steg_encode_encrypted(file, size, message, MESSAGE_SIZE, PAYLOAD_TEXT, NULL,
                                       "pw", &encoded, &encoded_size), STEG_ERR_CRYPTO);
    cr_assert_null(encoded);
    cr_assert_eq(steg_encode_encrypted_v1(file, size, message, MESSAGE_SIZE, PAYLOAD_TEXT, NULL,
                                          "pw", &encoded, &encoded_size), STEG_ERR_CRYPTO);
    cr_assert_null(encoded);

    free(file);
}

#endif

Test(crypto, wipe_clears_every_byte)
{
    char secret[16] = "hunter2";

    crypto_wipe(secret, sizeof(secret));

    for (size_t i = 0; i < sizeof(secret); i++)
    {
        cr_assert_eq(secret[i], 0);
    }
}
