#include <stdlib.h>
#include <string.h>

#include "crypto.h"
#include "decode.h"
#include "encode.h"
#include "keyed.h"
#include "steg.h"
#include "utils.h"

/*
 * steg.c
 *
 * no bit work happens here, it only decides what goes where and
 * makes sure every check has passed before a single pixel changes
 */

size_t steg_capacity(const Image *image, size_t name_length, int encrypted)
{
    if (image == NULL)
    {
        return 0;
    }

    // encrypting means keyed mode now, which lays the image out differently
    if (encrypted)
    {
        return keyed_capacity(image, name_length);
    }

    /* every carrier byte holds one bit, so eight of them per payload byte */
    size_t total = image_usable_bytes(image) / 8;
    size_t overhead = (size_t)FORMAT_HEADER_SIZE + name_length;

    // compared first so the subtraction below can never wrap
    if (total < overhead)
    {
        return 0;
    }

    return total - overhead;
}

/*
 * the associated data is the fixed header with its crc bytes set to
 * zero, plus the filename
 *
 * the crc field is zeroed because the crc is worked out after
 * encrypting, so its real value does not exist yet when the tag is
 * made, every other header byte is covered, so changing the type,
 * length or name makes decryption fail, clearing the encrypted flag
 * skips decryption altogether and only hands back ciphertext
 */
static void build_ad(const uint8_t *head, size_t head_size, uint8_t *ad)
{
    memcpy(ad, head, head_size);

    // bytes 16 to 19 are the crc field
    memset(&ad[16], 0, 4);
}

typedef enum
{
    MODE_PLAIN,
    MODE_V1_ENCRYPTED,
    MODE_KEYED

} EncodeMode;

/*
 * keyed mode, the payload goes behind an ordinary version 1 header with
 * no flags set and that whole thing is what keyed.c seals and scatters
 *
 * the caller has already checked the payload fits
 */
static StegStatus embed_keyed(Image *image,
                              const FormatHeader *header,
                              const uint8_t *payload,
                              size_t payload_size,
                              const char *password,
                              int match)
{
    StegStatus status = STEG_OK;
    CryptoKeys keys;
    uint8_t salt[CRYPTO_SALT_SIZE];
    uint8_t *inner = NULL;
    size_t inner_size = 0;

    memset(&keys, 0, sizeof(keys));

    status = format_serialize(header, payload, payload_size, &inner, &inner_size);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    /* a fresh salt means a fresh key for every encode, which is what makes the fixed nonces safe */
    status = crypto_random(salt, sizeof(salt));

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    status = crypto_derive_keys(password, salt, &keys);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    status = keyed_embed(image, salt, &keys, match, inner, inner_size);

cleanup:
    crypto_wipe(&keys, sizeof(keys));

    if (inner != NULL)
    {
        crypto_wipe(inner, inner_size);
    }

    free(inner);

    return status;
}

/* password is null for a plain encode, match picks lsb matching over replacement */
static StegStatus encode_payload(const uint8_t *carrier,
                                 size_t carrier_size,
                                 const uint8_t *payload,
                                 size_t payload_size,
                                 uint8_t payload_type,
                                 const char *name,
                                 const char *password,
                                 EncodeMode mode,
                                 int match,
                                 uint8_t **out_image,
                                 size_t *out_image_size)
{
    if (carrier == NULL || out_image == NULL || out_image_size == NULL)
    {
        return STEG_ERR_USAGE;
    }

    if (payload == NULL && payload_size > 0)
    {
        return STEG_ERR_USAGE;
    }

    *out_image = NULL;
    *out_image_size = 0;

    size_t name_length = 0;

    if (name != NULL)
    {
        name_length = strlen(name);
    }

    if (name_length > FORMAT_MAX_NAME || payload_type > FORMAT_MAX_TYPE)
    {
        return STEG_ERR_USAGE;
    }

    int encrypted = mode == MODE_V1_ENCRYPTED;
    StegStatus status = STEG_OK;
    Image *image = NULL;
    uint8_t *blob = NULL;
    size_t blob_size = 0;
    uint8_t *stored = NULL;
    uint8_t ad[FORMAT_HEADER_SIZE + FORMAT_MAX_NAME];

    if ((mode == MODE_PLAIN) != (password == NULL))
    {
        return STEG_ERR_USAGE;
    }

    // matching needs real randomness for its steps, which only libsodium gives here
    if ((mode != MODE_PLAIN || match) && !crypto_available())
    {
        return STEG_ERR_CRYPTO;
    }

    status = image_parse(carrier, carrier_size, &image);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    /*
     * capacity is checked here, before anything is built or embedded, so
     * an encode either finishes or leaves nothing behind
     *
     * the header has to fit on its own too, otherwise a capacity of 0
     * would let an empty payload through into an image too small for it
     */
    size_t samples = image_usable_bytes(image);
    size_t needed = (size_t)FORMAT_HEADER_SIZE + name_length;
    size_t capacity = 0;

    if (mode == MODE_KEYED)
    {
        needed += KEYED_LENGTH_BLOCK + CRYPTO_TAG_SIZE;
        capacity = keyed_capacity(image, name_length);

        // the salt samples come off the top before anything else is counted
        samples = samples < KEYED_SALT_SAMPLES ? 0 : samples - KEYED_SALT_SAMPLES;
    }
    else
    {
        // version 1 encrypted is numerically the same as keyed, but it is worked out its own way
        if (encrypted)
        {
            needed += STEG_CRYPTO_OVERHEAD;
        }

        capacity = samples / 8 < needed ? 0 : samples / 8 - needed;
    }

    if (samples / 8 < needed || payload_size > capacity)
    {
        status = STEG_ERR_CAPACITY;
        goto cleanup;
    }

    FormatHeader header;
    memset(&header, 0, sizeof(header));

    header.version = FORMAT_VERSION;
    header.flags = encrypted ? FORMAT_FLAG_ENCRYPTED : 0;
    header.payload_type = payload_type;
    header.name_length = (uint16_t)name_length;

    if (name_length > 0)
    {
        memcpy(header.name, name, name_length);
    }

    if (mode == MODE_KEYED)
    {
        status = embed_keyed(image, &header, payload, payload_size, password, match);

        if (status == STEG_OK)
        {
            status = image_serialize(image, out_image, out_image_size);
        }

        goto cleanup;
    }

    if (encrypted)
    {
        /* capacity already held payload_size this far below the image size */
        size_t stored_size = payload_size + STEG_CRYPTO_OVERHEAD;

        stored = calloc(stored_size, 1);

        if (stored == NULL)
        {
            status = STEG_ERR_MEMORY;
            goto cleanup;
        }

        /*
         * serialized once with the stored bytes still zero, only to get
         * the header with the right length in it for the associated data
         */
        status = format_serialize(&header, stored, stored_size, &blob, &blob_size);

        if (status != STEG_OK)
        {
            goto cleanup;
        }

        build_ad(blob, FORMAT_HEADER_SIZE + name_length, ad);
        free(blob);
        blob = NULL;

        status = crypto_seal(password, ad, FORMAT_HEADER_SIZE + name_length,
                             payload, payload_size, stored);

        if (status != STEG_OK)
        {
            goto cleanup;
        }

        // the length and crc now cover salt, nonce, ciphertext and tag
        status = format_serialize(&header, stored, stored_size, &blob, &blob_size);
    }
    else
    {
        status = format_serialize(&header, payload, payload_size, &blob, &blob_size);
    }

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    EmbedMethod method;

    memset(&method, 0, sizeof(method));
    method.match = match;

    /* without a password nothing has to repeat the steps, so a fresh random key picks them */
    if (match)
    {
        status = crypto_random(method.key, sizeof(method.key));
    }

    if (status == STEG_OK)
    {
        status = encode_data(image, blob, blob_size, &method);
    }

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    status = image_serialize(image, out_image, out_image_size);

cleanup:
    free(stored);
    free(blob);
    free_image(image);

    return status;
}

StegStatus steg_encode(const uint8_t *carrier,
                       size_t carrier_size,
                       const uint8_t *payload,
                       size_t payload_size,
                       uint8_t payload_type,
                       const char *name,
                       uint8_t **out_image,
                       size_t *out_image_size)
{
    return encode_payload(carrier, carrier_size, payload, payload_size, payload_type,
                          name, NULL, MODE_PLAIN, 0, out_image, out_image_size);
}

StegStatus steg_encode_encrypted(const uint8_t *carrier,
                                 size_t carrier_size,
                                 const uint8_t *payload,
                                 size_t payload_size,
                                 uint8_t payload_type,
                                 const char *name,
                                 const char *password,
                                 uint8_t **out_image,
                                 size_t *out_image_size)
{
    if (password == NULL)
    {
        return STEG_ERR_USAGE;
    }

    return encode_payload(carrier, carrier_size, payload, payload_size, payload_type,
                          name, password, MODE_KEYED, 0, out_image, out_image_size);
}

StegStatus steg_encode_matched(const uint8_t *carrier,
                               size_t carrier_size,
                               const uint8_t *payload,
                               size_t payload_size,
                               uint8_t payload_type,
                               const char *name,
                               const char *password,
                               uint8_t **out_image,
                               size_t *out_image_size)
{
    return encode_payload(carrier, carrier_size, payload, payload_size, payload_type, name,
                          password, password == NULL ? MODE_PLAIN : MODE_KEYED, 1,
                          out_image, out_image_size);
}

StegStatus steg_encode_encrypted_v1(const uint8_t *carrier,
                                    size_t carrier_size,
                                    const uint8_t *payload,
                                    size_t payload_size,
                                    uint8_t payload_type,
                                    const char *name,
                                    const char *password,
                                    uint8_t **out_image,
                                    size_t *out_image_size)
{
    if (password == NULL)
    {
        return STEG_ERR_USAGE;
    }

    return encode_payload(carrier, carrier_size, payload, payload_size, payload_type,
                          name, password, MODE_V1_ENCRYPTED, 0, out_image, out_image_size);
}

/*
 * the keyed path, taken when there is a password and no plaintext header
 *
 * from here on every failure that is not running out of memory is
 * STEG_ERR_CRYPTO, an image with nothing in it has to look exactly like
 * a wrong password, otherwise the decoder itself would tell an attacker
 * which images are worth a dictionary attack
 */
static StegStatus decode_keyed(const Image *image, const char *password, StegPayload *out)
{
    StegStatus status = STEG_OK;
    CryptoKeys keys;
    uint8_t salt[CRYPTO_SALT_SIZE];
    uint8_t *inner = NULL;
    size_t inner_size = 0;
    uint8_t *data = NULL;

    memset(&keys, 0, sizeof(keys));

    // an image too small for the salt still has to answer like a wrong password
    if (image_usable_bytes(image) < KEYED_SALT_SAMPLES)
    {
        return STEG_ERR_CRYPTO;
    }

    status = keyed_read_salt(image, salt);

    if (status == STEG_OK)
    {
        status = crypto_derive_keys(password, salt, &keys);
    }

    if (status == STEG_OK)
    {
        status = keyed_extract(image, &keys, &inner, &inner_size);
    }

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    FormatHeader header;

    /*
     * the body passed its tag, so these checks only catch a writer that
     * got the inner header wrong, they still run so a bug there cannot
     * turn into a read past the end of inner
     */
    if (format_parse_header(inner, inner_size, inner_size, &header) != STEG_OK ||
        header.flags != 0 ||
        (uint64_t)inner_size - FORMAT_HEADER_SIZE - header.name_length != header.payload_length)
    {
        status = STEG_ERR_CRYPTO;
        goto cleanup;
    }

    size_t size = (size_t)header.payload_length;
    const uint8_t *body = &inner[FORMAT_HEADER_SIZE + header.name_length];

    if (crc32_compute(body, size) != header.crc)
    {
        status = STEG_ERR_CRYPTO;
        goto cleanup;
    }

    /* one extra byte so an empty payload still gets a real pointer */
    data = malloc(size + 1);

    if (data == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    memcpy(data, body, size);
    memcpy(out->name, &inner[FORMAT_HEADER_SIZE], header.name_length);
    out->name[header.name_length] = '\0';

    out->payload_type = header.payload_type;
    out->name_length = header.name_length;
    out->data = data;
    out->size = size;

cleanup:
    crypto_wipe(&keys, sizeof(keys));

    if (inner != NULL)
    {
        crypto_wipe(inner, inner_size);
    }

    free(inner);

    return status;
}

/* password is null when the caller has none, an encrypted payload is then refused */
static StegStatus decode_payload(const uint8_t *carrier,
                                 size_t carrier_size,
                                 const char *password,
                                 StegPayload *out)
{
    if (carrier == NULL || out == NULL)
    {
        return STEG_ERR_USAGE;
    }

    memset(out, 0, sizeof(*out));

    StegStatus status = STEG_OK;
    Image *image = NULL;
    uint8_t *data = NULL;
    uint8_t *plain = NULL;

    status = image_parse(carrier, carrier_size, &image);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    size_t total = image_usable_bytes(image) / 8;
    uint8_t fixed[FORMAT_HEADER_SIZE];
    FormatHeader header;

    // too small to even hold a header, so nothing version 1 can be hidden in it
    status = total < FORMAT_HEADER_SIZE ? STEG_ERR_FORMAT : STEG_OK;

    if (status == STEG_OK)
    {
        status = decode_bytes(image, 0, FORMAT_HEADER_SIZE, fixed);
    }

    /* the length gets checked against total in here, before any malloc */
    if (status == STEG_OK)
    {
        status = format_parse_header(fixed, sizeof(fixed), total, &header);
    }

    /*
     * no plaintext header, so with a password this is either a keyed
     * image or nothing at all, and only the keyed path can say which
     */
    if (status == STEG_ERR_FORMAT && password != NULL && crypto_available())
    {
        status = decode_keyed(image, password, out);
        goto cleanup;
    }

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    int encrypted = (header.flags & FORMAT_FLAG_ENCRYPTED) != 0;

    // no point reading on without a key, or without the code to use one
    if (encrypted && (password == NULL || !crypto_available()))
    {
        status = STEG_ERR_CRYPTO;
        goto cleanup;
    }

    if (header.name_length > 0)
    {
        status = decode_bytes(image, FORMAT_HEADER_SIZE, header.name_length, (uint8_t *)out->name);

        if (status != STEG_OK)
        {
            goto cleanup;
        }
    }

    out->name[header.name_length] = '\0';

    /* the parser already held the length under total, so this fits a size_t */
    size_t size = (size_t)header.payload_length;

    /* one extra byte so an empty payload still gets a real pointer */
    data = malloc(size + 1);

    if (data == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    status = decode_bytes(image, (size_t)FORMAT_HEADER_SIZE + header.name_length, size, data);

    if (status != STEG_OK)
    {
        goto cleanup;
    }

    /*
     * nothing is handed back until the crc says it is what went in
     *
     * for an encrypted payload it is a cheap check before the slow key
     * derivation, and a mismatch is reported the same as a wrong
     * password so the two cannot be told apart
     */
    if (crc32_compute(data, size) != header.crc)
    {
        status = encrypted ? STEG_ERR_CRYPTO : STEG_ERR_CORRUPT;
        goto cleanup;
    }

    if (encrypted)
    {
        if (size < STEG_CRYPTO_OVERHEAD)
        {
            status = STEG_ERR_CRYPTO;
            goto cleanup;
        }

        uint8_t ad[FORMAT_HEADER_SIZE + FORMAT_MAX_NAME];

        build_ad(fixed, FORMAT_HEADER_SIZE, ad);
        memcpy(&ad[FORMAT_HEADER_SIZE], out->name, header.name_length);

        /* one extra byte again so an empty message still gets a real pointer */
        plain = malloc(size - STEG_CRYPTO_OVERHEAD + 1);

        if (plain == NULL)
        {
            status = STEG_ERR_MEMORY;
            goto cleanup;
        }

        status = crypto_open(password, ad, FORMAT_HEADER_SIZE + header.name_length,
                             data, size, plain);

        if (status != STEG_OK)
        {
            goto cleanup;
        }

        // swap so the plaintext is what gets handed back
        free(data);
        data = plain;
        plain = NULL;
        size -= STEG_CRYPTO_OVERHEAD;
    }

    out->payload_type = header.payload_type;
    out->name_length = header.name_length;
    out->data = data;
    out->size = size;

    /* the caller owns it now so cleanup must not free it */
    data = NULL;

cleanup:
    free(plain);
    free(data);
    free_image(image);

    if (status != STEG_OK)
    {
        memset(out, 0, sizeof(*out));
    }

    return status;
}

StegStatus steg_decode(const uint8_t *carrier, size_t carrier_size, StegPayload *out)
{
    return decode_payload(carrier, carrier_size, NULL, out);
}

StegStatus steg_decode_encrypted(const uint8_t *carrier,
                                 size_t carrier_size,
                                 const char *password,
                                 StegPayload *out)
{
    if (password == NULL)
    {
        return STEG_ERR_USAGE;
    }

    return decode_payload(carrier, carrier_size, password, out);
}

void steg_free_payload(StegPayload *payload)
{
    if (payload == NULL)
    {
        return;
    }

    free(payload->data);

    payload->data = NULL;
    payload->size = 0;
}

int steg_name_is_safe(const char *name, size_t length)
{
    if (name == NULL || length == 0)
    {
        return 0;
    }

    // these two mean this folder and the one above it, not a file
    if ((length == 1 && name[0] == '.') ||
        (length == 2 && name[0] == '.' && name[1] == '.'))
    {
        return 0;
    }

    for (size_t i = 0; i < length; i++)
    {
        unsigned char c = (unsigned char)name[i];

        /*
         * a slash of either kind would let the name climb out of the
         * current folder, and a nul would cut the name short when it
         * gets passed to fopen, control characters and delete are
         * refused because they mess up the terminal when the name is printed
         */
        if (c == '/' || c == '\\' || c < 0x20 || c == 0x7F)
        {
            return 0;
        }
    }

    return 1;
}
