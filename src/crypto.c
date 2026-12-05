#include <string.h>

#include "crypto.h"

#ifdef HAVE_SODIUM
#include <sodium.h>
#endif

/*
 * crypto.c
 *
 * argon2id turns the password into a key, it is slow and needs a lot
 * of memory on purpose so guessing passwords is expensive, then
 * xchacha20poly1305 encrypts and the tag catches any change
 *
 * the nonce is 24 random bytes, so the chance of two ever matching is
 * negligible, with a 12 byte nonce a repeat becomes likely after about
 * 2^32 messages under one key, every encode also gets a fresh salt and
 * so a fresh key on top of that
 */

#ifdef HAVE_SODIUM

int crypto_available(void)
{
    return 1;
}

/* same password and salt always give the same key, that is how decode finds it again */
static StegStatus derive_key(const char *password, const uint8_t *salt, uint8_t *key)
{
    if (crypto_pwhash(key, crypto_aead_xchacha20poly1305_ietf_KEYBYTES,
                      password, strlen(password), salt,
                      crypto_pwhash_OPSLIMIT_INTERACTIVE,
                      crypto_pwhash_MEMLIMIT_INTERACTIVE,
                      crypto_pwhash_ALG_ARGON2ID13) != 0)
    {
        // libsodium could not get the memory argon2id asked for
        return STEG_ERR_MEMORY;
    }

    return STEG_OK;
}

StegStatus crypto_seal(const char *password,
                       const uint8_t *ad,
                       size_t ad_size,
                       const uint8_t *plain,
                       size_t plain_size,
                       uint8_t *stored)
{
    if (password == NULL || stored == NULL || (plain == NULL && plain_size > 0))
    {
        return STEG_ERR_USAGE;
    }

    uint8_t key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES];
    uint8_t *salt = stored;
    uint8_t *nonce = stored + CRYPTO_SALT_SIZE;
    uint8_t *cipher = nonce + CRYPTO_NONCE_SIZE;

    if (sodium_init() < 0)
    {
        return STEG_ERR_CRYPTO;
    }

    randombytes_buf(salt, CRYPTO_SALT_SIZE);
    randombytes_buf(nonce, CRYPTO_NONCE_SIZE);

    StegStatus status = derive_key(password, salt, key);

    if (status == STEG_OK)
    {
        crypto_aead_xchacha20poly1305_ietf_encrypt(cipher, NULL, plain, plain_size,
                                                   ad, ad_size, NULL, nonce, key);
    }

    sodium_memzero(key, sizeof(key));

    return status;
}

StegStatus crypto_open(const char *password,
                       const uint8_t *ad,
                       size_t ad_size,
                       const uint8_t *stored,
                       size_t stored_size,
                       uint8_t *plain)
{
    if (password == NULL || stored == NULL || plain == NULL)
    {
        return STEG_ERR_USAGE;
    }

    if (stored_size < CRYPTO_OVERHEAD)
    {
        return STEG_ERR_CRYPTO;
    }

    uint8_t key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES];
    const uint8_t *nonce = stored + CRYPTO_SALT_SIZE;
    const uint8_t *cipher = nonce + CRYPTO_NONCE_SIZE;
    size_t cipher_size = stored_size - CRYPTO_SALT_SIZE - CRYPTO_NONCE_SIZE;

    if (sodium_init() < 0)
    {
        return STEG_ERR_CRYPTO;
    }

    StegStatus status = derive_key(password, stored, key);

    if (status == STEG_OK &&
        crypto_aead_xchacha20poly1305_ietf_decrypt(plain, NULL, NULL, cipher, cipher_size,
                                                   ad, ad_size, nonce, key) != 0)
    {
        status = STEG_ERR_CRYPTO;
    }

    sodium_memzero(key, sizeof(key));

    return status;
}

StegStatus crypto_random(uint8_t *buffer, size_t size)
{
    if (buffer == NULL || sodium_init() < 0)
    {
        return STEG_ERR_CRYPTO;
    }

    randombytes_buf(buffer, size);

    return STEG_OK;
}

// the kdf context has to be exactly 8 characters, it names what the keys are for
#define KEYED_CONTEXT "stegkey2"

StegStatus crypto_derive_keys(const char *password,
                              const uint8_t salt[CRYPTO_SALT_SIZE],
                              CryptoKeys *out)
{
    if (password == NULL || salt == NULL || out == NULL)
    {
        return STEG_ERR_USAGE;
    }

    if (sodium_init() < 0)
    {
        return STEG_ERR_CRYPTO;
    }

    uint8_t master[crypto_kdf_KEYBYTES];

    StegStatus status = derive_key(password, salt, master);

    /*
     * subkey 1 encrypts, subkey 2 picks positions, subkey 3 picks the
     * matching steps, the same master key never does any of them
     */
    if (status == STEG_OK &&
        (crypto_kdf_derive_from_key(out->encryption, sizeof(out->encryption), 1, KEYED_CONTEXT,
                                    master) != 0 ||
         crypto_kdf_derive_from_key(out->position, sizeof(out->position), 2, KEYED_CONTEXT,
                                    master) != 0 ||
         crypto_kdf_derive_from_key(out->matching, sizeof(out->matching), 3, KEYED_CONTEXT,
                                    master) != 0))
    {
        status = STEG_ERR_CRYPTO;
    }

    sodium_memzero(master, sizeof(master));

    if (status != STEG_OK)
    {
        sodium_memzero(out, sizeof(*out));
    }

    return status;
}

/* the counter goes in the first 8 bytes of the 24 byte nonce, the rest stay zero */
static void counter_nonce(uint64_t counter, uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES])
{
    memset(nonce, 0, crypto_aead_xchacha20poly1305_ietf_NPUBBYTES);

    for (int i = 0; i < 8; i++)
    {
        nonce[i] = (uint8_t)(counter >> (8 * i));
    }
}

StegStatus crypto_seal_with_key(const uint8_t key[CRYPTO_KEY_SIZE],
                                uint64_t counter,
                                const uint8_t *ad,
                                size_t ad_size,
                                const uint8_t *plain,
                                size_t plain_size,
                                uint8_t *out)
{
    if (key == NULL || out == NULL || (plain == NULL && plain_size > 0))
    {
        return STEG_ERR_USAGE;
    }

    uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES];

    counter_nonce(counter, nonce);

    crypto_aead_xchacha20poly1305_ietf_encrypt(out, NULL, plain, plain_size, ad, ad_size, NULL,
                                               nonce, key);

    return STEG_OK;
}

StegStatus crypto_open_with_key(const uint8_t key[CRYPTO_KEY_SIZE],
                                uint64_t counter,
                                const uint8_t *ad,
                                size_t ad_size,
                                const uint8_t *stored,
                                size_t stored_size,
                                uint8_t *plain)
{
    if (key == NULL || stored == NULL || plain == NULL)
    {
        return STEG_ERR_USAGE;
    }

    if (stored_size < CRYPTO_TAG_SIZE)
    {
        return STEG_ERR_CRYPTO;
    }

    uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES];

    counter_nonce(counter, nonce);

    if (crypto_aead_xchacha20poly1305_ietf_decrypt(plain, NULL, NULL, stored, stored_size, ad,
                                                   ad_size, nonce, key) != 0)
    {
        return STEG_ERR_CRYPTO;
    }

    return STEG_OK;
}

uint64_t crypto_prf(const uint8_t key[CRYPTO_POSITION_KEY_SIZE], const uint8_t *data, size_t size)
{
    uint8_t hash[crypto_shorthash_siphash24_BYTES];

    crypto_shorthash_siphash24(hash, data, size, key);

    uint64_t value = 0;

    for (int i = 0; i < 8; i++)
    {
        value |= (uint64_t)hash[i] << (8 * i);
    }

    return value;
}

void crypto_wipe(void *buffer, size_t size)
{
    sodium_memzero(buffer, size);
}

#else

int crypto_available(void)
{
    return 0;
}

StegStatus crypto_seal(const char *password,
                       const uint8_t *ad,
                       size_t ad_size,
                       const uint8_t *plain,
                       size_t plain_size,
                       uint8_t *stored)
{
    (void)password;
    (void)ad;
    (void)ad_size;
    (void)plain;
    (void)plain_size;
    (void)stored;

    return STEG_ERR_CRYPTO;
}

StegStatus crypto_open(const char *password,
                       const uint8_t *ad,
                       size_t ad_size,
                       const uint8_t *stored,
                       size_t stored_size,
                       uint8_t *plain)
{
    (void)password;
    (void)ad;
    (void)ad_size;
    (void)stored;
    (void)stored_size;
    (void)plain;

    return STEG_ERR_CRYPTO;
}

StegStatus crypto_random(uint8_t *buffer, size_t size)
{
    (void)buffer;
    (void)size;

    return STEG_ERR_CRYPTO;
}

StegStatus crypto_derive_keys(const char *password,
                              const uint8_t salt[CRYPTO_SALT_SIZE],
                              CryptoKeys *out)
{
    (void)password;
    (void)salt;
    (void)out;

    return STEG_ERR_CRYPTO;
}

StegStatus crypto_seal_with_key(const uint8_t key[CRYPTO_KEY_SIZE],
                                uint64_t counter,
                                const uint8_t *ad,
                                size_t ad_size,
                                const uint8_t *plain,
                                size_t plain_size,
                                uint8_t *out)
{
    (void)key;
    (void)counter;
    (void)ad;
    (void)ad_size;
    (void)plain;
    (void)plain_size;
    (void)out;

    return STEG_ERR_CRYPTO;
}

StegStatus crypto_open_with_key(const uint8_t key[CRYPTO_KEY_SIZE],
                                uint64_t counter,
                                const uint8_t *ad,
                                size_t ad_size,
                                const uint8_t *stored,
                                size_t stored_size,
                                uint8_t *plain)
{
    (void)key;
    (void)counter;
    (void)ad;
    (void)ad_size;
    (void)stored;
    (void)stored_size;
    (void)plain;

    return STEG_ERR_CRYPTO;
}

uint64_t crypto_prf(const uint8_t key[CRYPTO_POSITION_KEY_SIZE], const uint8_t *data, size_t size)
{
    (void)key;
    (void)data;
    (void)size;

    return 0;
}

/* volatile stops the compiler deciding the writes are pointless and dropping them */
void crypto_wipe(void *buffer, size_t size)
{
    volatile uint8_t *bytes = buffer;

    for (size_t i = 0; i < size; i++)
    {
        bytes[i] = 0;
    }
}

#endif
