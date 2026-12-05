#ifndef ENCODE_H
#define ENCODE_H

#include <stddef.h>
#include <stdint.h>

#include "crypto.h"
#include "image.h"
#include "status.h"

/*
 * encode.h
 *
 * the actual steganography, least significant bit embedding
 *
 * every colour value in the image is one byte, so changing the
 * bottom bit moves that colour by one step out of two hundred
 * and fifty six, which the eye cannot pick up
 *
 * original byte
 * 10110100
 *
 * hide a 1 in it
 * 10110101
 *
 * only the last bit moved so the picture looks identical
 */

/*
 * how a bit gets into a byte whose low bit is wrong
 *
 * replacing sets the low bit, so a value only ever moves inside its
 * pair, 2k and 2k + 1, and chi-square and rs both measure exactly that
 *
 * matching steps the value up or down by one at random instead, the
 * parity comes out the same so the decoder reads it the same way, but
 * values can now cross into the next pair
 *
 *   matching a 0 into 10000001   either 10000000 or 10000010
 *   matching a 1 into 10000000   either 01111111 or 10000001
 *
 * the second line is why a matched byte can differ in every bit even
 * though it only moved by one
 */
typedef struct
{
    int match;

    // when match is set, picks up or down for each sample, nothing else
    uint8_t key[CRYPTO_POSITION_KEY_SIZE];

} EmbedMethod;

// returns byte with bit in its low bit, sample is the byte's index in the image
uint8_t embed_bit(uint8_t byte, uint8_t bit, const EmbedMethod *method, uint64_t sample);

// writes every bit of blob into the bottom bits of the image
StegStatus encode_data(Image *image, const uint8_t *blob, size_t blob_size, const EmbedMethod *method);

#endif
