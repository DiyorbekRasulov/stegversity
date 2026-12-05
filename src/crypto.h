#ifndef CRYPTO_H
#define CRYPTO_H

#include <stddef.h>
#include <stdint.h>

#include "status.h"

/*
 * crypto.h
 *
 * password encryption for the payload, all of the actual cryptography
 * comes from libsodium, none of it is written by hand
 *
 * the stored bytes are salt, then nonce, then the ciphertext with its
 * tag on the end, so they are always CRYPTO_OVERHEAD longer than the
 * plaintext
 *
 * when the build cannot find libsodium every function here returns
 * STEG_ERR_CRYPTO and crypto_available says 0
 */

#define CRYPTO_SALT_SIZE 16
#define CRYPTO_NONCE_SIZE 24
#define CRYPTO_TAG_SIZE 16
#define CRYPTO_OVERHEAD (CRYPTO_SALT_SIZE + CRYPTO_NONCE_SIZE + CRYPTO_TAG_SIZE)

// 1 if this build was linked against libsodium
int crypto_available(void);

/*
 * encrypts plain into stored, which must have room for
 * plain_size + CRYPTO_OVERHEAD bytes
 *
 * ad is authenticated but not encrypted, changing any byte of it
 * makes crypto_open fail
 */
StegStatus crypto_seal(const char *password,
                       const uint8_t *ad,
                       size_t ad_size,
                       const uint8_t *plain,
                       size_t plain_size,
                       uint8_t *stored);

/*
 * the reverse, plain needs room for stored_size - CRYPTO_OVERHEAD bytes
 *
 * a wrong password and damaged data look exactly the same here, both
 * are STEG_ERR_CRYPTO
 */
StegStatus crypto_open(const char *password,
                       const uint8_t *ad,
                       size_t ad_size,
                       const uint8_t *stored,
                       size_t stored_size,
                       uint8_t *plain);

/*
 * keyed mode, format version 2
 *
 * one argon2id run on the password and salt gives a master key, and
 * libsodium's kdf splits it into an encryption key, a position key and
 * a matching key, so the key that decides where bits go is never the
 * key that encrypts them
 */

#define CRYPTO_KEY_SIZE 32
#define CRYPTO_POSITION_KEY_SIZE 16

typedef struct
{
    uint8_t encryption[CRYPTO_KEY_SIZE];
    uint8_t position[CRYPTO_POSITION_KEY_SIZE];

    // only used by --method match, picks up or down for each changed sample
    uint8_t matching[CRYPTO_POSITION_KEY_SIZE];

} CryptoKeys;

// fills buffer with random bytes from the operating system
StegStatus crypto_random(uint8_t *buffer, size_t size);

// argon2id of password and salt, then the kdf split described above
StegStatus crypto_derive_keys(const char *password,
                              const uint8_t salt[CRYPTO_SALT_SIZE],
                              CryptoKeys *out);

/*
 * xchacha20poly1305 under an already derived key, with the nonce set
 * to counter as a little endian number, out needs room for plain_size
 * + CRYPTO_TAG_SIZE bytes
 *
 * a counter must never be used twice under one key, keyed mode makes a
 * new key for every encode and uses counters 0 and 1 once each
 */
StegStatus crypto_seal_with_key(const uint8_t key[CRYPTO_KEY_SIZE],
                                uint64_t counter,
                                const uint8_t *ad,
                                size_t ad_size,
                                const uint8_t *plain,
                                size_t plain_size,
                                uint8_t *out);

// the reverse, plain needs room for stored_size - CRYPTO_TAG_SIZE bytes
StegStatus crypto_open_with_key(const uint8_t key[CRYPTO_KEY_SIZE],
                                uint64_t counter,
                                const uint8_t *ad,
                                size_t ad_size,
                                const uint8_t *stored,
                                size_t stored_size,
                                uint8_t *plain);

/*
 * siphash-2-4 of data under key, the round function of the position
 * permutation, it returns 0 on a build without libsodium, where keyed
 * mode cannot run anyway
 */
uint64_t crypto_prf(const uint8_t key[CRYPTO_POSITION_KEY_SIZE], const uint8_t *data, size_t size);

// overwrites memory in a way the compiler is not allowed to skip
void crypto_wipe(void *buffer, size_t size);

#endif
