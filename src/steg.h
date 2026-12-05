#ifndef STEG_H
#define STEG_H

#include <stddef.h>
#include <stdint.h>

#include "crypto.h"
#include "format.h"
#include "image.h"
#include "status.h"

/*
 * steg.h
 *
 * the layer main.c talks to
 *
 * it ties the other pieces together, parse the carrier, build the
 * header, check it fits, embed it and serialize, or the same thing
 * in reverse for decoding
 *
 * everything in here takes and returns buffers, file paths only
 * exist in main.c, so the tests and the web page can call it with
 * bytes they already have
 */

// salt, nonce and tag that version 1 encryption adds to the payload
#define STEG_CRYPTO_OVERHEAD CRYPTO_OVERHEAD

// what comes back out of a decode
typedef struct
{
    uint8_t payload_type;

    // the stored filename, nul terminated, empty if there was none
    char name[FORMAT_MAX_NAME + 1];
    size_t name_length;

    // the payload itself, the caller frees it with steg_free_payload
    uint8_t *data;
    size_t size;

} StegPayload;

/*
 * exactly how many payload bytes fit in this image once the header
 * and a name of name_length bytes are in, with encrypted nonzero it is
 * the keyed mode capacity instead, which also takes off the salt, the
 * length block and the tags
 *
 * returns 0 if not even the header fits
 */
size_t steg_capacity(const Image *image, size_t name_length, int encrypted);

/*
 * hides payload inside the bmp in carrier and hands back a new bmp
 *
 * name can be null for no stored filename, the caller frees
 * out_image, and the carrier buffer itself is never changed
 */
StegStatus steg_encode(const uint8_t *carrier,
                       size_t carrier_size,
                       const uint8_t *payload,
                       size_t payload_size,
                       uint8_t payload_type,
                       const char *name,
                       uint8_t **out_image,
                       size_t *out_image_size);

/*
 * the same as steg_encode but in keyed mode, format version 2, the
 * payload is sealed with a key derived from password and scattered in
 * an order only that password reproduces, see keyed.h
 *
 * nothing readable is left in the image, not even the magic, and the
 * capacity is steg_capacity with encrypted set
 *
 * returns STEG_ERR_CRYPTO on a build without libsodium
 */
StegStatus steg_encode_encrypted(const uint8_t *carrier,
                                 size_t carrier_size,
                                 const uint8_t *payload,
                                 size_t payload_size,
                                 uint8_t payload_type,
                                 const char *name,
                                 const char *password,
                                 uint8_t **out_image,
                                 size_t *out_image_size);

/*
 * the same as steg_encode, or steg_encode_encrypted when password is
 * not null, but each bit goes in by lsb matching instead of replacing
 * the low bit, see encode.h, the image decodes exactly the same way
 *
 * returns STEG_ERR_CRYPTO on a build without libsodium, which is where
 * the random steps come from
 */
StegStatus steg_encode_matched(const uint8_t *carrier,
                               size_t carrier_size,
                               const uint8_t *payload,
                               size_t payload_size,
                               uint8_t payload_type,
                               const char *name,
                               const char *password,
                               uint8_t **out_image,
                               size_t *out_image_size);

/*
 * the version 1 encrypted layout, a plaintext header in front of the
 * ciphertext, which is what --encrypt wrote before keyed mode
 *
 * the cli no longer calls it, it stays so the tests can make version 1
 * encrypted images and prove the decoder still reads them
 */
StegStatus steg_encode_encrypted_v1(const uint8_t *carrier,
                                    size_t carrier_size,
                                    const uint8_t *payload,
                                    size_t payload_size,
                                    uint8_t payload_type,
                                    const char *name,
                                    const char *password,
                                    uint8_t **out_image,
                                    size_t *out_image_size);

/*
 * pulls the hidden payload back out of a bmp
 *
 * nothing comes back unless the crc matches, and an encrypted payload
 * gives STEG_ERR_CRYPTO, use steg_decode_encrypted for those
 */
StegStatus steg_decode(const uint8_t *carrier, size_t carrier_size, StegPayload *out);

/*
 * the same as steg_decode but with a password
 *
 * a plaintext version 1 header is used if there is one, encrypted or
 * not, otherwise the image is read as keyed mode
 *
 * a wrong password, a changed byte anywhere in what was written, and an
 * image with nothing hidden in it at all give STEG_ERR_CRYPTO, so none
 * of them can be told apart
 */
StegStatus steg_decode_encrypted(const uint8_t *carrier,
                                 size_t carrier_size,
                                 const char *password,
                                 StegPayload *out);

// frees what steg_decode allocated
void steg_free_payload(StegPayload *payload);

/*
 * says whether a filename that came out of an image is safe to
 * create in the current directory
 *
 * the name was written by whoever made the image, so anything that
 * could point somewhere else, like ../.bashrc, is refused
 */
int steg_name_is_safe(const char *name, size_t length);

#endif
