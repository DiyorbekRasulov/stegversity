#include "encode.h"
#include "utils.h"

/*
 * encode.c
 *
 * one of the two files that actually matter
 *
 * the caller has already checked capacity, but this checks again
 * because a function that walks a buffer should not trust somebody
 * else to have kept it in bounds
 */

uint8_t embed_bit(uint8_t byte, uint8_t bit, const EmbedMethod *method, uint64_t sample)
{
    if (!method->match || (byte & 1u) == bit)
    {
        return set_lsb(byte, bit);
    }

    // at the ends only one direction stays inside 0 to 255
    if (byte == 0)
    {
        return 1;
    }

    if (byte == 255)
    {
        return 254;
    }

    uint8_t input[8];

    write_le64(input, sample);

    /* keyed by the sample index, so the same sample always gets the same coin under one key */
    if (crypto_prf(method->key, input, sizeof(input)) & 1u)
    {
        return (uint8_t)(byte + 1u);
    }

    return (uint8_t)(byte - 1u);
}

StegStatus encode_data(Image *image, const uint8_t *blob, size_t blob_size, const EmbedMethod *method)
{
    if (image == NULL || blob == NULL || method == NULL)
    {
        return STEG_ERR_USAGE;
    }

    size_t available = image_usable_bytes(image);

    /* one carrier byte holds one bit so we need eight per payload byte */
    if (blob_size > available / 8)
    {
        return STEG_ERR_CAPACITY;
    }

    size_t position = 0;

    for (size_t i = 0; i < blob_size; i++)
    {
        /* walk the byte from its highest bit down to its lowest */
        for (int bit = 0; bit < 8; bit++)
        {
            uint8_t value = get_bit(blob[i], bit);

            uint8_t *target = image_byte_at(image, position);

            *target = embed_bit(*target, value, method, position);

            position++;
        }
    }

    return STEG_OK;
}
