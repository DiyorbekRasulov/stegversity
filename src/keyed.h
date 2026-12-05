#ifndef KEYED_H
#define KEYED_H

#include <stddef.h>
#include <stdint.h>

#include "crypto.h"
#include "image.h"
#include "status.h"

/*
 * keyed.h
 *
 * keyed mode, format version 2, what --encrypt writes
 *
 * version 1 puts a plaintext header at the start of the low bits, so
 * anyone can see an image holds data, even when the data is encrypted,
 * keyed mode leaves nothing readable without the password
 *
 *   samples 0 to 127      a random 16 byte salt, in plain order
 *   every other sample    a position chosen by a keyed permutation of
 *                         the remaining samples, holding
 *                           the length block, 8 bytes sealed, 24 stored
 *                           the body, an ordinary version 1 header plus
 *                           name plus payload, sealed
 *
 * random salt bytes in the low bits look like any other noise, and so
 * does ciphertext, so a reader without the password sees no structure
 * at all, docs/FORMAT.md has the layout byte for byte
 *
 * this file knows nothing about passwords, it works with keys that
 * steg.c derived, which is also what lets the fuzzer reach it without
 * running argon2id on every input
 */

// low bits taken by the salt at the start of the image
#define KEYED_SALT_SAMPLES ((size_t)CRYPTO_SALT_SIZE * 8u)

// the length block, an 8 byte length and its tag
#define KEYED_LENGTH_SIZE 8
#define KEYED_LENGTH_BLOCK (KEYED_LENGTH_SIZE + CRYPTO_TAG_SIZE)

// everything keyed mode adds on top of the body, salt, length block, body tag
#define KEYED_OVERHEAD (CRYPTO_SALT_SIZE + KEYED_LENGTH_BLOCK + CRYPTO_TAG_SIZE)

/*
 * a bijection on 0 to count - 1 chosen by a key
 *
 * a balanced feistel network over the smallest even number of bits
 * that covers count, with siphash as the round function, an output at
 * or above count is fed back in until it lands below (cycle walking),
 * which needs fewer than four rounds on average because the domain is
 * under four times count
 *
 * it takes no memory however big the image is, and any position can be
 * worked out on its own, a shuffled index array would need 8 bytes per
 * sample, 288 mb for a 12 megapixel photo
 *
 * it is not the security boundary, the aead is, an attacker who could
 * invert it would learn where the ciphertext bits are and still not be
 * able to read them, it only has to spread the bits in an order that
 * cannot be reproduced without the key
 */
typedef struct
{
    uint64_t count;
    unsigned int half_bits;
    uint64_t half_mask;
    uint8_t key[CRYPTO_POSITION_KEY_SIZE];

} KeyedPermutation;

#define KEYED_ROUNDS 8

// count has to be at least 1 and at most 2^62
StegStatus keyed_permutation_init(KeyedPermutation *perm,
                                  uint64_t count,
                                  const uint8_t key[CRYPTO_POSITION_KEY_SIZE]);

// where index goes, index has to be below count
uint64_t keyed_permutation_apply(const KeyedPermutation *perm, uint64_t index);

void keyed_permutation_wipe(KeyedPermutation *perm);

/*
 * payload bytes that fit in an image in keyed mode once the length
 * block, the tags and a version 1 header with a name of name_length
 * are taken out, 0 if not even that fits
 */
size_t keyed_capacity(const Image *image, size_t name_length);

/*
 * writes salt and the sealed length and body into image, inner is the
 * version 1 header, name and payload, the caller has already checked
 * it fits with keyed_capacity
 *
 * with match set every bit, the salt too, is written by lsb matching
 * with the steps picked by keys->matching, see encode.h
 */
StegStatus keyed_embed(Image *image,
                       const uint8_t salt[CRYPTO_SALT_SIZE],
                       const CryptoKeys *keys,
                       int match,
                       const uint8_t *inner,
                       size_t inner_size);

// reads the salt back out, the first step of a keyed decode
StegStatus keyed_read_salt(const Image *image, uint8_t salt[CRYPTO_SALT_SIZE]);

/*
 * opens the length block and the body, out_inner gets the version 1
 * header, name and payload, which the caller frees
 *
 * every way this can fail once the keys exist, a wrong password, an
 * image with nothing in it, a damaged block or a length that does not
 * fit, is STEG_ERR_CRYPTO, so none of them can be told apart
 */
StegStatus keyed_extract(const Image *image,
                         const CryptoKeys *keys,
                         uint8_t **out_inner,
                         size_t *out_inner_size);

#endif
