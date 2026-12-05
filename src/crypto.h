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

// overwrites memory in a way the compiler is not allowed to skip
void crypto_wipe(void *buffer, size_t size);

#endif
