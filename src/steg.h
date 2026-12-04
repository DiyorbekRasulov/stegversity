#ifndef STEG_H
#define STEG_H

#include <stddef.h>
#include <stdint.h>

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

// salt, nonce and tag that encryption will add in front of the payload
#define STEG_CRYPTO_OVERHEAD (16 + 24 + 16)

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
 * and a name of name_length bytes are in, minus the encryption
 * overhead when encrypted is nonzero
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
 * pulls the hidden payload back out of a bmp
 *
 * nothing comes back unless the crc matches
 */
StegStatus steg_decode(const uint8_t *carrier, size_t carrier_size, StegPayload *out);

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
