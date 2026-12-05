#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "format.h"
#include "image.h"
#include "keyed.h"

/*
 * fuzz_keyed.c
 *
 * keyed decode on images nobody vouches for, with a fixed key pair in
 * place of a password, argon2id takes a large fraction of a second and
 * 64 mb per run on purpose, which would leave the fuzzer a handful of
 * inputs a second, the password to key step is libsodium's code and
 * everything after it is ours, so the keys are what get fixed
 *
 * each input is used twice
 *
 *   as it is, so the size checks, the permutation over whatever sample
 *   count the bmp has and the length block are run on hostile bytes
 *
 *   as a carrier, a small message is embedded with the same keys and
 *   read back, which has to give the same bytes, the fuzzer cannot
 *   forge a tag, so this is how it reaches the body path on every image
 *   shape it finds
 *
 * built and run by make fuzz, it is not part of the normal tests
 */

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void fixed_keys(CryptoKeys *keys)
{
    for (size_t i = 0; i < sizeof(keys->encryption); i++)
    {
        keys->encryption[i] = (uint8_t)(i * 7u + 1u);
    }

    for (size_t i = 0; i < sizeof(keys->position); i++)
    {
        keys->position[i] = (uint8_t)(i * 13u + 5u);
        keys->matching[i] = (uint8_t)(i * 17u + 3u);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Image *image = NULL;
    CryptoKeys keys;
    uint8_t *inner = NULL;
    size_t inner_size = 0;

    if (bmp_parse(data, size, &image) != STEG_OK)
    {
        return 0;
    }

    fixed_keys(&keys);

    if (keyed_extract(image, &keys, &inner, &inner_size) == STEG_OK)
    {
        FormatHeader header;

        (void)format_parse_header(inner, inner_size, inner_size, &header);
    }

    free(inner);
    inner = NULL;

    // a build without libsodium cannot seal, so only the first half means anything there
    if (!crypto_available())
    {
        free_image(image);
        return 0;
    }

    static const uint8_t message[] = "fuzz";
    static const uint8_t salt[CRYPTO_SALT_SIZE] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    FormatHeader header;
    uint8_t *blob = NULL;
    size_t blob_size = 0;

    memset(&header, 0, sizeof(header));
    header.version = FORMAT_VERSION;
    header.payload_type = PAYLOAD_TEXT;

    if (keyed_capacity(image, 0) >= sizeof(message) - 1 &&
        format_serialize(&header, message, sizeof(message) - 1, &blob, &blob_size) == STEG_OK)
    {
        // the input's length picks the method, so both get exercised
        if (keyed_embed(image, salt, &keys, (int)(size & 1u), blob, blob_size) != STEG_OK ||
            keyed_extract(image, &keys, &inner, &inner_size) != STEG_OK ||
            inner_size != blob_size || memcmp(inner, blob, blob_size) != 0)
        {
            // an image that had room has to give back what went in
            abort();
        }
    }

    free(inner);
    free(blob);
    free_image(image);

    return 0;
}
