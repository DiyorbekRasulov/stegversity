#include <stddef.h>
#include <stdint.h>

#include "image.h"
#include "steg.h"

/*
 * fuzz_decode.c
 *
 * libfuzzer calls this over and over with bytes it keeps mutating,
 * and asan and ubsan stop the run on the first bad read, overflow or
 * leak, which is the point, every byte here could be from an attacker
 *
 * built and run by make fuzz, it is not part of the normal tests
 */

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Image *image = NULL;

    if (bmp_parse(data, size, &image) == STEG_OK)
    {
        free_image(image);
    }

    StegPayload payload;

    if (steg_decode(data, size, &payload) == STEG_OK)
    {
        steg_free_payload(&payload);
    }

    return 0;
}
