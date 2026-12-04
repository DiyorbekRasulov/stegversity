#ifndef STEG_H
#define STEG_H

/*
 * steg.h
 *
 * the layer main.c talks to
 *
 * it ties the other pieces together, load the carrier, build the
 * header, check it fits, embed it and save, or the same thing in
 * reverse for decoding
 *
 * none of the bit work happens in here, that stays in encode.c and
 * decode.c so it can be tested on its own
 */

// hides secret_file inside input_image and writes the result to output_image
int steg_encode(const char *input_image,
                const char *secret_file,
                const char *output_image);

// pulls whatever is hidden in encoded_image back out into output_file
int steg_decode(const char *encoded_image,
                const char *output_file);

#endif
