#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "steg.h"

/*
 * fuzz_png.c
 *
 * the bmp harnesses never reach pngfile.c, because a mutated bmp almost
 * never grows a png signature, so this one starts from png fixtures
 *
 * libpng does the decoding and is not instrumented, what this checks is
 * our side, the size caps before the pixel buffer is allocated, the
 * alpha split and the visible pixel list, and that whatever we accept
 * also survives being written back out and read again
 *
 * built and run by make fuzz, it is not part of the normal tests
 */

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Image *image = NULL;
    Image *again = NULL;
    uint8_t *written = NULL;
    size_t written_size = 0;

    if (png_parse(data, size, &image) == STEG_OK)
    {
        // a png we wrote ourselves must always read back the same
        if (png_serialize(image, &written, &written_size) != STEG_OK ||
            png_parse(written, written_size, &again) != STEG_OK ||
            again->width != image->width || again->height != image->height ||
            again->visible_count != image->visible_count ||
            again->data_size != image->data_size ||
            memcmp(again->data, image->data, image->data_size) != 0)
        {
            abort();
        }

        free_image(again);
        free(written);
        free_image(image);
    }

    StegPayload payload;

    if (steg_decode(data, size, &payload) == STEG_OK)
    {
        steg_free_payload(&payload);
    }

    return 0;
}
