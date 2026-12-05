#include <stdlib.h>
#include <string.h>

#include "decode.h"
#include "encode.h"
#include "format.h"
#include "keyed.h"
#include "utils.h"

/*
 * keyed.c
 *
 * bit k of the sealed data, counting the length block first and then
 * the body, goes into the low bit of pixel byte
 *
 *   KEYED_SALT_SAMPLES + permutation(k)
 *
 * the permutation runs over every pixel byte after the salt, so the
 * data can land anywhere in the image except the salt itself
 */

// bound into each tag along with its counter, so a block cannot be read as the other
static const uint8_t AD_LENGTH[] = { 's', 't', 'e', 'g', ' ', 'v', '2', ' ', 'l', 'e', 'n' };
static const uint8_t AD_BODY[] = { 's', 't', 'e', 'g', ' ', 'v', '2', ' ', 'b', 'o', 'd', 'y' };

#define COUNTER_LENGTH 0
#define COUNTER_BODY 1

StegStatus keyed_permutation_init(KeyedPermutation *perm,
                                  uint64_t count,
                                  const uint8_t key[CRYPTO_POSITION_KEY_SIZE])
{
    if (perm == NULL || key == NULL || count == 0 || count > (UINT64_C(1) << 62))
    {
        return STEG_ERR_USAGE;
    }

    memset(perm, 0, sizeof(*perm));

    /* the smallest h with 2^(2h) >= count, at least 1 so both halves exist */
    unsigned int half = 1;

    while ((UINT64_C(1) << (2 * half)) < count)
    {
        half++;
    }

    perm->count = count;
    perm->half_bits = half;
    perm->half_mask = (UINT64_C(1) << half) - 1;
    memcpy(perm->key, key, CRYPTO_POSITION_KEY_SIZE);

    return STEG_OK;
}

/* one pass of the feistel network, a bijection on 0 to 2^(2h) - 1 */
static uint64_t feistel(const KeyedPermutation *perm, uint64_t value)
{
    uint64_t left = value >> perm->half_bits;
    uint64_t right = value & perm->half_mask;

    for (unsigned int round = 0; round < KEYED_ROUNDS; round++)
    {
        uint8_t input[9];

        /* the round number goes in so every round uses a different function */
        input[0] = (uint8_t)round;

        for (int i = 0; i < 8; i++)
        {
            input[1 + i] = (uint8_t)(right >> (8 * i));
        }

        uint64_t mixed = left ^ (crypto_prf(perm->key, input, sizeof(input)) & perm->half_mask);

        left = right;
        right = mixed;
    }

    return (left << perm->half_bits) | right;
}

uint64_t keyed_permutation_apply(const KeyedPermutation *perm, uint64_t index)
{
    uint64_t value = feistel(perm, index);

    /*
     * index is below count and the network is a bijection on a bigger
     * set, so following the cycle from index has to come back below
     * count, at the latest when it reaches index itself
     */
    while (value >= perm->count)
    {
        value = feistel(perm, value);
    }

    return value;
}

void keyed_permutation_wipe(KeyedPermutation *perm)
{
    if (perm != NULL)
    {
        crypto_wipe(perm, sizeof(*perm));
    }
}

size_t keyed_capacity(const Image *image, size_t name_length)
{
    size_t samples = image_usable_bytes(image);

    if (samples < KEYED_SALT_SAMPLES)
    {
        return 0;
    }

    size_t total = (samples - KEYED_SALT_SAMPLES) / 8;
    size_t overhead = (size_t)KEYED_LENGTH_BLOCK + CRYPTO_TAG_SIZE + FORMAT_HEADER_SIZE + name_length;

    if (total < overhead)
    {
        return 0;
    }

    return total - overhead;
}

/* writes bytes starting at sealed bit number first, in permuted order */
static void write_bits(Image *image,
                       const KeyedPermutation *perm,
                       const EmbedMethod *method,
                       uint64_t first,
                       const uint8_t *bytes,
                       size_t count)
{
    for (size_t i = 0; i < count; i++)
    {
        for (int bit = 0; bit < 8; bit++)
        {
            uint64_t k = first + (uint64_t)i * 8u + (uint64_t)bit;
            size_t sample = KEYED_SALT_SAMPLES + (size_t)keyed_permutation_apply(perm, k);
            uint8_t *target = image_byte_at(image, sample);

            /* most significant bit first, the same as version 1 */
            *target = embed_bit(*target, get_bit(bytes[i], bit), method, sample);
        }
    }
}

static void read_bits(const Image *image,
                      const KeyedPermutation *perm,
                      uint64_t first,
                      size_t count,
                      uint8_t *out)
{
    for (size_t i = 0; i < count; i++)
    {
        unsigned int rebuilt = 0;

        for (int bit = 0; bit < 8; bit++)
        {
            uint64_t k = first + (uint64_t)i * 8u + (uint64_t)bit;
            size_t sample = KEYED_SALT_SAMPLES + (size_t)keyed_permutation_apply(perm, k);

            rebuilt = (rebuilt << 1) | (*image_byte_at(image, sample) & 1u);
        }

        out[i] = (uint8_t)rebuilt;
    }
}

StegStatus keyed_embed(Image *image,
                       const uint8_t salt[CRYPTO_SALT_SIZE],
                       const CryptoKeys *keys,
                       int match,
                       const uint8_t *inner,
                       size_t inner_size)
{
    if (image == NULL || salt == NULL || keys == NULL || inner == NULL)
    {
        return STEG_ERR_USAGE;
    }

    if (inner_size < FORMAT_HEADER_SIZE ||
        inner_size - FORMAT_HEADER_SIZE > keyed_capacity(image, 0))
    {
        return STEG_ERR_CAPACITY;
    }

    StegStatus status = STEG_OK;
    KeyedPermutation perm;
    EmbedMethod method;
    uint8_t length_plain[KEYED_LENGTH_SIZE];
    uint8_t length_block[KEYED_LENGTH_BLOCK];
    uint8_t *body = malloc(inner_size + CRYPTO_TAG_SIZE);

    memset(&perm, 0, sizeof(perm));
    method.match = match;
    memcpy(method.key, keys->matching, sizeof(method.key));

    if (body == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    for (int i = 0; i < KEYED_LENGTH_SIZE; i++)
    {
        length_plain[i] = (uint8_t)((uint64_t)inner_size >> (8 * i));
    }

    status = crypto_seal_with_key(keys->encryption, COUNTER_LENGTH, AD_LENGTH, sizeof(AD_LENGTH),
                                  length_plain, sizeof(length_plain), length_block);

    if (status == STEG_OK)
    {
        status = crypto_seal_with_key(keys->encryption, COUNTER_BODY, AD_BODY, sizeof(AD_BODY),
                                      inner, inner_size, body);
    }

    if (status == STEG_OK)
    {
        status = keyed_permutation_init(&perm, image_usable_bytes(image) - KEYED_SALT_SAMPLES,
                                        keys->position);
    }

    if (status == STEG_OK)
    {
        /* the salt goes first in plain order, it is needed before any key exists */
        status = encode_data(image, salt, CRYPTO_SALT_SIZE, &method);
    }

    if (status == STEG_OK)
    {
        write_bits(image, &perm, &method, 0, length_block, sizeof(length_block));
        write_bits(image, &perm, &method, (uint64_t)KEYED_LENGTH_BLOCK * 8u, body,
                   inner_size + CRYPTO_TAG_SIZE);
    }

    keyed_permutation_wipe(&perm);
    crypto_wipe(&method, sizeof(method));
    free(body);

    return status;
}

StegStatus keyed_read_salt(const Image *image, uint8_t salt[CRYPTO_SALT_SIZE])
{
    if (image == NULL || salt == NULL)
    {
        return STEG_ERR_USAGE;
    }

    return decode_bytes(image, 0, CRYPTO_SALT_SIZE, salt);
}

StegStatus keyed_extract(const Image *image,
                         const CryptoKeys *keys,
                         uint8_t **out_inner,
                         size_t *out_inner_size)
{
    if (image == NULL || keys == NULL || out_inner == NULL || out_inner_size == NULL)
    {
        return STEG_ERR_USAGE;
    }

    *out_inner = NULL;
    *out_inner_size = 0;

    size_t samples = image_usable_bytes(image);

    /* too small to hold a length block, which looks the same as a wrong password */
    if (samples < KEYED_SALT_SAMPLES ||
        (samples - KEYED_SALT_SAMPLES) / 8 < (size_t)KEYED_LENGTH_BLOCK + CRYPTO_TAG_SIZE + FORMAT_HEADER_SIZE)
    {
        return STEG_ERR_CRYPTO;
    }

    size_t room = (samples - KEYED_SALT_SAMPLES) / 8;
    StegStatus status = STEG_OK;
    KeyedPermutation perm;
    uint8_t length_block[KEYED_LENGTH_BLOCK];
    uint8_t length_plain[KEYED_LENGTH_SIZE];
    uint8_t *stored = NULL;
    uint8_t *inner = NULL;
    uint64_t inner_size = 0;
    size_t size = 0;

    memset(&perm, 0, sizeof(perm));

    status = keyed_permutation_init(&perm, samples - KEYED_SALT_SAMPLES, keys->position);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    read_bits(image, &perm, 0, sizeof(length_block), length_block);

    status = crypto_open_with_key(keys->encryption, COUNTER_LENGTH, AD_LENGTH, sizeof(AD_LENGTH),
                                  length_block, sizeof(length_block), length_plain);

    if (status != STEG_OK)
    {
        status = STEG_ERR_CRYPTO;
        goto cleanup;
    }

    for (int i = 0; i < KEYED_LENGTH_SIZE; i++)
    {
        inner_size |= (uint64_t)length_plain[i] << (8 * i);
    }

    /*
     * the length passed its tag, so only someone with the key wrote it,
     * it still gets checked against the image before it sizes a malloc,
     * since a bug on the writing side should not become one here
     */
    if (inner_size < FORMAT_HEADER_SIZE ||
        inner_size > (uint64_t)(room - KEYED_LENGTH_BLOCK - CRYPTO_TAG_SIZE))
    {
        status = STEG_ERR_CRYPTO;
        goto cleanup;
    }

    size = (size_t)inner_size;

    stored = malloc(size + CRYPTO_TAG_SIZE);
    inner = malloc(size);

    if (stored == NULL || inner == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    read_bits(image, &perm, (uint64_t)KEYED_LENGTH_BLOCK * 8u, size + CRYPTO_TAG_SIZE, stored);

    status = crypto_open_with_key(keys->encryption, COUNTER_BODY, AD_BODY, sizeof(AD_BODY),
                                  stored, size + CRYPTO_TAG_SIZE, inner);

    if (status != STEG_OK)
    {
        status = STEG_ERR_CRYPTO;
        goto cleanup;
    }

    *out_inner = inner;
    *out_inner_size = size;
    inner = NULL;

cleanup:
    keyed_permutation_wipe(&perm);

    if (inner != NULL)
    {
        crypto_wipe(inner, size);
    }

    free(inner);
    free(stored);

    return status;
}
