#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>

#include "bmp_helper.h"
#include "crypto.h"
#include "format.h"
#include "image.h"
#include "keyed.h"
#include "steg.h"
#include "utils.h"

/*
 * test_keyed.c
 *
 * keyed mode, the permutation on its own, then keyed.c with fixed keys
 * so corruption can be tried bit by bit without paying for argon2id
 * each time, then the whole thing through steg.c with real passwords
 *
 * 32 pixels wide is 96 bytes a row with no padding, so sample n is
 * file byte 54 + n
 */

#ifdef HAVE_SODIUM

static const uint8_t message[] = "meet me at the old bridge";
#define MESSAGE_SIZE (sizeof(message) - 1)

static uint8_t *make_carrier(uint32_t width, uint32_t height, size_t *size)
{
    uint8_t *file = bmp_make(width, height, 0, 54, 0, size);

    cr_assert_not_null(file);

    return file;
}

static void fill_key(uint8_t *key, size_t size, uint8_t seed)
{
    for (size_t i = 0; i < size; i++)
    {
        key[i] = (uint8_t)(seed + i * 7u);
    }
}

static void fixed_keys(CryptoKeys *keys, uint8_t seed)
{
    fill_key(keys->encryption, sizeof(keys->encryption), seed);
    fill_key(keys->position, sizeof(keys->position), (uint8_t)(seed + 100u));
    fill_key(keys->matching, sizeof(keys->matching), (uint8_t)(seed + 200u));
}

/* ---- the permutation ---- */

Test(keyed, permutation_is_a_bijection_for_every_count_up_to_3000)
{
    uint8_t key[CRYPTO_POSITION_KEY_SIZE];
    uint8_t *seen = malloc(3000);

    cr_assert_not_null(seen);
    fill_key(key, sizeof(key), 1);

    for (uint64_t count = 1; count <= 3000; count++)
    {
        KeyedPermutation perm;

        cr_assert_eq(keyed_permutation_init(&perm, count, key), STEG_OK);
        memset(seen, 0, (size_t)count);

        for (uint64_t i = 0; i < count; i++)
        {
            uint64_t out = keyed_permutation_apply(&perm, i);

            cr_assert_lt(out, count, "count %llu sent %llu to %llu",
                         (unsigned long long)count, (unsigned long long)i, (unsigned long long)out);
            cr_assert_eq(seen[out], 0, "count %llu hit %llu twice",
                         (unsigned long long)count, (unsigned long long)out);
            seen[out] = 1;
        }
    }

    free(seen);
}

Test(keyed, same_key_same_order_and_other_keys_differ)
{
    uint8_t key_a[CRYPTO_POSITION_KEY_SIZE];
    uint8_t key_b[CRYPTO_POSITION_KEY_SIZE];
    KeyedPermutation a;
    KeyedPermutation again;
    KeyedPermutation b;
    const uint64_t count = 100000;

    fill_key(key_a, sizeof(key_a), 1);
    memcpy(key_b, key_a, sizeof(key_b));

    // one bit of difference in the key should be enough to change everything
    key_b[0] ^= 1u;

    cr_assert_eq(keyed_permutation_init(&a, count, key_a), STEG_OK);
    cr_assert_eq(keyed_permutation_init(&again, count, key_a), STEG_OK);
    cr_assert_eq(keyed_permutation_init(&b, count, key_b), STEG_OK);

    size_t same = 0;

    for (uint64_t i = 0; i < 10000; i++)
    {
        uint64_t x = keyed_permutation_apply(&a, i);

        cr_assert_eq(x, keyed_permutation_apply(&again, i));

        if (x == keyed_permutation_apply(&b, i))
        {
            same++;
        }
    }

    /* two unrelated orders agree at about 1 in count places, so 10000 tries should match almost none */
    cr_assert_lt(same, 5, "%zu of 10000 positions matched under a different key", same);
}

Test(keyed, positions_spread_evenly)
{
    uint8_t key[CRYPTO_POSITION_KEY_SIZE];
    KeyedPermutation perm;
    const uint64_t count = 1000003;
    size_t buckets[100];

    fill_key(key, sizeof(key), 9);
    memset(buckets, 0, sizeof(buckets));
    cr_assert_eq(keyed_permutation_init(&perm, count, key), STEG_OK);

    // the first 100000 indices, which is where a short message would go
    for (uint64_t i = 0; i < 100000; i++)
    {
        uint64_t out = keyed_permutation_apply(&perm, i);

        buckets[out * 100 / count]++;
    }

    double chi = 0.0;

    for (size_t i = 0; i < 100; i++)
    {
        double diff = (double)buckets[i] - 1000.0;

        chi += diff * diff / 1000.0;
    }

    /* 99 degrees of freedom, 148.2 is the 0.1 percent tail, the key is fixed so this cannot flake */
    cr_assert_lt(chi, 148.2, "chi-square %.1f over 100 buckets", chi);
}

Test(keyed, permutation_refuses_counts_out_of_range)
{
    uint8_t key[CRYPTO_POSITION_KEY_SIZE];
    KeyedPermutation perm;

    fill_key(key, sizeof(key), 1);

    cr_assert_eq(keyed_permutation_init(&perm, 0, key), STEG_ERR_USAGE);
    cr_assert_eq(keyed_permutation_init(&perm, (UINT64_C(1) << 62) + 1, key), STEG_ERR_USAGE);
    cr_assert_eq(keyed_permutation_init(&perm, UINT64_C(1) << 62, key), STEG_OK);
    cr_assert_eq(perm.half_bits, 31);
}

/* ---- keyed.c with fixed keys ---- */

typedef struct
{
    uint8_t *file;
    size_t file_size;
    Image *image;
    uint8_t *inner;
    size_t inner_size;
    CryptoKeys keys;

} Sealed;

/* embeds a version 1 header plus message with fixed keys, straight through keyed.c */
static void seal_fixed(Sealed *s, uint32_t width, uint32_t height)
{
    FormatHeader header;
    uint8_t salt[CRYPTO_SALT_SIZE];

    memset(s, 0, sizeof(*s));
    memset(&header, 0, sizeof(header));
    fill_key(salt, sizeof(salt), 42);
    fixed_keys(&s->keys, 3);

    header.version = FORMAT_VERSION;
    header.payload_type = PAYLOAD_TEXT;

    cr_assert_eq(format_serialize(&header, message, MESSAGE_SIZE, &s->inner, &s->inner_size), STEG_OK);

    s->file = make_carrier(width, height, &s->file_size);

    cr_assert_eq(bmp_parse(s->file, s->file_size, &s->image), STEG_OK);
    cr_assert_eq(keyed_embed(s->image, salt, &s->keys, 0, s->inner, s->inner_size), STEG_OK);
}

static void free_sealed(Sealed *s)
{
    free_image(s->image);
    free(s->inner);
    free(s->file);
}

/* the sample that holds sealed bit k */
static size_t sample_of(const Sealed *s, uint64_t k)
{
    KeyedPermutation perm;

    cr_assert_eq(keyed_permutation_init(&perm, image_usable_bytes(s->image) - KEYED_SALT_SAMPLES,
                                        s->keys.position), STEG_OK);

    return KEYED_SALT_SAMPLES + (size_t)keyed_permutation_apply(&perm, k);
}

static void assert_extract(const Sealed *s, StegStatus expected)
{
    uint8_t *inner = NULL;
    size_t size = 0;

    cr_assert_eq(keyed_extract(s->image, &s->keys, &inner, &size), expected);

    if (expected == STEG_OK)
    {
        cr_assert_eq(size, s->inner_size);
        cr_assert_eq(memcmp(inner, s->inner, size), 0);
    }
    else
    {
        cr_assert_null(inner);
        cr_assert_eq(size, 0);
    }

    free(inner);
}

Test(keyed, fixed_keys_round_trip)
{
    Sealed s;

    seal_fixed(&s, 32, 32);
    assert_extract(&s, STEG_OK);

    uint8_t salt[CRYPTO_SALT_SIZE];
    uint8_t expected[CRYPTO_SALT_SIZE];

    fill_key(expected, sizeof(expected), 42);
    cr_assert_eq(keyed_read_salt(s.image, salt), STEG_OK);
    cr_assert_eq(memcmp(salt, expected, sizeof(salt)), 0);

    free_sealed(&s);
}

/* every bit written outside the salt, one at a time, has to break it */
Test(keyed, every_written_bit_is_covered_by_a_tag)
{
    Sealed s;

    seal_fixed(&s, 32, 32);

    uint64_t written = ((uint64_t)KEYED_LENGTH_BLOCK + s.inner_size + CRYPTO_TAG_SIZE) * 8u;

    for (uint64_t k = 0; k < written; k++)
    {
        uint8_t *byte = image_byte_at(s.image, sample_of(&s, k));

        *byte ^= 1u;
        assert_extract(&s, STEG_ERR_CRYPTO);
        *byte ^= 1u;
    }

    assert_extract(&s, STEG_OK);
    free_sealed(&s);
}

/* the samples after the written ones carry nothing, changing them changes nothing */
Test(keyed, unused_samples_are_ignored)
{
    Sealed s;

    seal_fixed(&s, 32, 32);

    uint64_t written = ((uint64_t)KEYED_LENGTH_BLOCK + s.inner_size + CRYPTO_TAG_SIZE) * 8u;
    uint64_t count = image_usable_bytes(s.image) - KEYED_SALT_SAMPLES;

    for (uint64_t k = written; k < count; k++)
    {
        *image_byte_at(s.image, sample_of(&s, k)) ^= 1u;
    }

    assert_extract(&s, STEG_OK);
    free_sealed(&s);
}

Test(keyed, wrong_keys_and_empty_images_look_the_same)
{
    Sealed s;

    seal_fixed(&s, 32, 32);

    CryptoKeys right = s.keys;

    // the right positions with the wrong encryption key, then the other way round
    s.keys.encryption[5] ^= 1u;
    assert_extract(&s, STEG_ERR_CRYPTO);
    s.keys = right;
    s.keys.position[5] ^= 1u;
    assert_extract(&s, STEG_ERR_CRYPTO);
    s.keys = right;

    free_image(s.image);
    s.image = NULL;

    /* the carrier before anything went in */
    cr_assert_eq(bmp_parse(s.file, s.file_size, &s.image), STEG_OK);
    assert_extract(&s, STEG_ERR_CRYPTO);

    free_sealed(&s);
}

/*
 * a length block that passes its tag but claims more than the image
 * holds, which only a broken writer could produce, is refused before
 * it sizes a malloc
 */
Test(keyed, a_sealed_length_too_big_for_the_image_is_refused)
{
    static const uint8_t ad[] = { 's', 't', 'e', 'g', ' ', 'v', '2', ' ', 'l', 'e', 'n' };
    Sealed s;
    uint64_t lengths[] = { 0, FORMAT_HEADER_SIZE - 1, UINT64_C(1) << 40, UINT64_MAX };

    seal_fixed(&s, 32, 32);

    for (size_t n = 0; n < sizeof(lengths) / sizeof(lengths[0]); n++)
    {
        uint8_t plain[KEYED_LENGTH_SIZE];
        uint8_t block[KEYED_LENGTH_BLOCK];

        write_le64(plain, lengths[n]);
        cr_assert_eq(crypto_seal_with_key(s.keys.encryption, 0, ad, sizeof(ad),
                                          plain, sizeof(plain), block), STEG_OK);

        for (uint64_t k = 0; k < (uint64_t)KEYED_LENGTH_BLOCK * 8u; k++)
        {
            uint8_t *byte = image_byte_at(s.image, sample_of(&s, k));

            *byte = set_lsb(*byte, get_bit(block[k / 8], (int)(k % 8)));
        }

        assert_extract(&s, STEG_ERR_CRYPTO);
    }

    free_sealed(&s);
}

Test(keyed, images_too_small_for_the_salt_or_length_block)
{
    CryptoKeys keys;
    uint8_t *inner = NULL;
    size_t size = 0;
    uint32_t widths[] = { 1, 6, 12 };

    fixed_keys(&keys, 3);

    // 1x1 has 3 samples and 6x6 has 108, under the salt, 12x12 has 432, 38 bytes after the salt and 62 are needed
    for (size_t n = 0; n < sizeof(widths) / sizeof(widths[0]); n++)
    {
        size_t file_size = 0;
        uint8_t *file = make_carrier(widths[n], widths[n], &file_size);
        Image *image = NULL;

        cr_assert_eq(bmp_parse(file, file_size, &image), STEG_OK);
        cr_assert_eq(keyed_capacity(image, 0), 0);
        cr_assert_eq(keyed_extract(image, &keys, &inner, &size), STEG_ERR_CRYPTO);
        cr_assert_null(inner);

        free_image(image);
        free(file);
    }
}

/* ---- the whole thing through steg.c ---- */

static uint8_t *seal(uint32_t width, const char *name, const char *password, size_t *out_size)
{
    size_t size = 0;
    uint8_t *file = make_carrier(width, width, &size);
    uint8_t *encoded = NULL;

    cr_assert_eq(steg_encode_encrypted(file, size, message, MESSAGE_SIZE, PAYLOAD_FILE, name,
                                       password, &encoded, out_size), STEG_OK);

    free(file);

    return encoded;
}

static uint8_t hidden_byte(const uint8_t *image, size_t first_bit)
{
    unsigned int value = 0;

    for (size_t b = 0; b < 8; b++)
    {
        value = (value << 1) | (image[54 + first_bit + b] & 1u);
    }

    return (uint8_t)value;
}

Test(keyed, password_round_trip_keeps_type_and_name)
{
    size_t size = 0;
    uint8_t *encoded = seal(32, "plan.txt", "hunter2", &size);
    StegPayload out;

    cr_assert_eq(steg_decode_encrypted(encoded, size, "hunter2", &out), STEG_OK);
    cr_assert_eq(out.size, MESSAGE_SIZE);
    cr_assert_eq(memcmp(out.data, message, MESSAGE_SIZE), 0);
    cr_assert_eq(out.payload_type, PAYLOAD_FILE);
    cr_assert_str_eq(out.name, "plan.txt");

    steg_free_payload(&out);
    free(encoded);
}

/*
 * read in plain order, at every bit offset, the low bits of a keyed
 * image never spell STEG, and the start does not parse as a header
 */
Test(keyed, no_magic_anywhere_in_plain_order)
{
    size_t size = 0;
    uint8_t *encoded = seal(32, "plan.txt", "hunter2", &size);
    size_t bits = 32 * 32 * 3;
    StegPayload out;

    for (size_t start = 0; start + 32 <= bits; start++)
    {
        int match = hidden_byte(encoded, start) == 'S' &&
                    hidden_byte(encoded, start + 8) == 'T' &&
                    hidden_byte(encoded, start + 16) == 'E' &&
                    hidden_byte(encoded, start + 24) == 'G';

        cr_assert_eq(match, 0, "STEG at hidden bit %zu", start);
    }

    /* and without a password it is the same answer as a carrier with nothing in it */
    cr_assert_eq(steg_decode(encoded, size, &out), STEG_ERR_FORMAT);
    cr_assert_null(out.data);

    free(encoded);
}

Test(keyed, wrong_password_and_no_data_give_the_same_answer)
{
    size_t size = 0;
    uint8_t *encoded = seal(32, NULL, "hunter2", &size);
    size_t carrier_size = 0;
    uint8_t *carrier = make_carrier(32, 32, &carrier_size);
    size_t tiny_size = 0;
    uint8_t *tiny = make_carrier(2, 2, &tiny_size);
    StegPayload wrong;
    StegPayload empty;
    StegPayload small;

    cr_assert_eq(steg_decode_encrypted(encoded, size, "hunter3", &wrong), STEG_ERR_CRYPTO);
    cr_assert_eq(steg_decode_encrypted(carrier, carrier_size, "hunter2", &empty), STEG_ERR_CRYPTO);

    // even an image too small to hold anything keyed gives the same status
    cr_assert_eq(steg_decode_encrypted(tiny, tiny_size, "hunter2", &small), STEG_ERR_CRYPTO);

    /* nothing comes back from any of them, down to the last byte of the struct */
    cr_assert_eq(memcmp(&wrong, &empty, sizeof(wrong)), 0);
    cr_assert_eq(memcmp(&wrong, &small, sizeof(wrong)), 0);
    cr_assert_null(wrong.data);

    free(tiny);
    free(carrier);
    free(encoded);
}

Test(keyed, every_encode_uses_a_new_salt)
{
    size_t size_a = 0;
    size_t size_b = 0;
    uint8_t *a = seal(32, NULL, "hunter2", &size_a);
    uint8_t *b = seal(32, NULL, "hunter2", &size_b);
    size_t salt_same = 0;

    cr_assert_eq(size_a, size_b);

    for (size_t i = 0; i < KEYED_SALT_SAMPLES; i++)
    {
        salt_same += (a[54 + i] & 1u) == (b[54 + i] & 1u);
    }

    /* two random 128 bit salts agree in about 64 places, all 128 would mean no fresh salt */
    cr_assert_lt(salt_same, KEYED_SALT_SAMPLES);
    cr_assert_neq(memcmp(a, b, size_a), 0);

    free(b);
    free(a);
}

/* sequential mode would fill the start of the image, keyed mode reaches the far end too */
Test(keyed, a_short_message_reaches_every_part_of_the_image)
{
    size_t size = 0;
    uint8_t *file = make_carrier(64, 64, &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    size_t changed[4] = { 0, 0, 0, 0 };
    size_t samples = 64 * 64 * 3;

    cr_assert_eq(steg_encode_encrypted(file, size, message, MESSAGE_SIZE, PAYLOAD_TEXT, NULL,
                                       "hunter2", &encoded, &encoded_size), STEG_OK);

    for (size_t i = KEYED_SALT_SAMPLES; i < samples; i++)
    {
        if (file[54 + i] != encoded[54 + i])
        {
            changed[i * 4 / samples]++;
        }
    }

    /* about 870 bits written, half of them change, so each quarter should see around 100 */
    for (size_t q = 0; q < 4; q++)
    {
        cr_assert_gt(changed[q], 30, "quarter %zu has %zu changed samples", q, changed[q]);
    }

    free(encoded);
    free(file);
}

Test(keyed, capacity_is_exact_at_the_limit_and_one_over)
{
    size_t size = 0;
    uint8_t *file = make_carrier(32, 32, &size);
    Image *image = NULL;

    cr_assert_eq(bmp_parse(file, size, &image), STEG_OK);

    /*
     * 3072 samples, 128 for the salt leaves 368 bytes, less the 24 byte
     * length block, the 16 byte body tag and the 22 byte inner header
     */
    cr_assert_eq(steg_capacity(image, 0, 1), 368 - 24 - 16 - 22);
    cr_assert_eq(steg_capacity(image, 8, 1), 368 - 24 - 16 - 22 - 8);

    size_t capacity = steg_capacity(image, 8, 1);

    free_image(image);

    uint8_t *payload = malloc(capacity + 1);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;
    StegPayload out;

    cr_assert_not_null(payload);

    for (size_t i = 0; i <= capacity; i++)
    {
        payload[i] = (uint8_t)(i * 31u);
    }

    cr_assert_eq(steg_encode_encrypted(file, size, payload, capacity + 1, PAYLOAD_FILE, "full.bin",
                                       "pw", &encoded, &encoded_size), STEG_ERR_CAPACITY);
    cr_assert_null(encoded);
    cr_assert_eq(steg_encode_encrypted(file, size, payload, capacity, PAYLOAD_FILE, "full.bin",
                                       "pw", &encoded, &encoded_size), STEG_OK);
    cr_assert_eq(steg_decode_encrypted(encoded, encoded_size, "pw", &out), STEG_OK);
    cr_assert_eq(out.size, capacity);
    cr_assert_eq(memcmp(out.data, payload, capacity), 0);
    cr_assert_str_eq(out.name, "full.bin");

    steg_free_payload(&out);
    free(encoded);
    free(payload);
    free(file);
}

Test(keyed, an_image_too_small_for_keyed_mode_is_refused)
{
    size_t size = 0;
    uint8_t *file = make_carrier(16, 16, &size);
    uint8_t *encoded = NULL;
    size_t encoded_size = 0;

    // 768 samples, 80 bytes after the salt, 62 are overhead, so 18 fit with no name
    cr_assert_eq(steg_encode_encrypted(file, size, message, 19, PAYLOAD_TEXT, NULL,
                                       "pw", &encoded, &encoded_size), STEG_ERR_CAPACITY);
    cr_assert_null(encoded);

    free(file);
}

#else

Test(keyed, a_build_without_libsodium_never_tries_keyed_mode)
{
    size_t size = 0;
    uint8_t *file = bmp_make(32, 32, 0, 54, 0, &size);
    StegPayload out;

    cr_assert_not_null(file);

    // no header and no way to derive a key, so it can only be no data
    cr_assert_eq(steg_decode_encrypted(file, size, "pw", &out), STEG_ERR_FORMAT);

    free(file);
}

#endif
